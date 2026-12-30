// Isolated multi-peer transport experiment. Never linked into game binaries.
#define NOMINMAX
#include <msquic.h>
#include <algorithm>
#include <array>
#include <map>
#include <string>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>
#include "UdpLibrary.h"


using namespace std::chrono_literals;
using ClockType = std::chrono::steady_clock;
constexpr int limit = 496, innerPort = 44455;
constexpr unsigned queueLimit = 128;

static void check(bool ok, const char* error) {
    if (!ok) throw std::runtime_error(error);
}

static void requireStatus(QUIC_STATUS s, const char* stage) {
    if (QUIC_FAILED(s)) {
        std::fprintf(stderr, "%s: 0x%x\n", stage, unsigned(s));
        throw std::runtime_error(stage);
    }
}

#include "Admission.h"

// Only the outer connections own real sockets. The manager thread owns routing
// and reclamation. Each QUIC callback has a stable slot until ConnectionClose.
// Only the probe build opts the game library into the new driver hook.
class Tunnel final : public SwgDatagramDriver {
    struct Frame {
        QUIC_BUFFER buffer;
        uint8_t bytes[limit];
    };
    const QUIC_API_TABLE* api = nullptr;
    HQUIC registration = nullptr, configuration = nullptr, listener = nullptr;
    struct Peer {
        std::unique_ptr<Admission> admission;
        HQUIC handle = nullptr;
        int route = 0;
        std::atomic<bool> claimed{false}, published{false}, connected{false}, closed{false}, complete{false};
        std::atomic<unsigned> pending{0}, capacity{0}, overflows{0};
        std::mutex lock;
        std::deque<std::vector<uint8_t>> incoming;

        bool ready() const { return published && connected && !closed && capacity >= limit; }
        void retire(const QUIC_API_TABLE* api) {
            published = false;
            if (admission) admission->close();
            if (handle) api->ConnectionClose(handle);
            admission.reset();
            handle = nullptr;
            incoming.clear();
            connected = closed = complete = false;
            capacity = 0;
            claimed = false;
        }
    };
    static constexpr unsigned slots = 3;
    std::array<Peer, slots> peers{};
    std::atomic<unsigned> refused{0};
    std::atomic<unsigned> nextRoute{innerPort + 1};
    unsigned cursor = 0;
    bool accepting = false;
    bool authenticate = false;
    UdpIpAddress loopback;
    int localPort = 0;

    static QUIC_STATUS QUIC_API onConnection(HQUIC, void* context, QUIC_CONNECTION_EVENT* event) {
        auto& t = *static_cast<Peer*>(context);
        switch (event->Type) {
        case QUIC_CONNECTION_EVENT_CONNECTED:
            t.connected = true;
            break;
        case QUIC_CONNECTION_EVENT_DATAGRAM_STATE_CHANGED:
            t.capacity = event->DATAGRAM_STATE_CHANGED.SendEnabled ?
                event->DATAGRAM_STATE_CHANGED.MaxSendLength : 0;
            break;
        case QUIC_CONNECTION_EVENT_PEER_STREAM_STARTED:
            if (!t.admission) return QUIC_STATUS_INVALID_STATE;
            return t.admission->accept(event->PEER_STREAM_STARTED.Stream);
        case QUIC_CONNECTION_EVENT_DATAGRAM_RECEIVED: {
            if (t.admission && !t.admission->admitted) break;
            const auto& data = *event->DATAGRAM_RECEIVED.Buffer;
            if (!t.connected || t.closed || !data.Length || data.Length > limit) break;
            std::lock_guard<std::mutex> guard(t.lock);
            if (t.incoming.size() < queueLimit)
                t.incoming.emplace_back(data.Buffer, data.Buffer + data.Length);
            else ++t.overflows;
            break;
        }
        case QUIC_CONNECTION_EVENT_DATAGRAM_SEND_STATE_CHANGED:
            if (QUIC_DATAGRAM_SEND_STATE_IS_FINAL(event->DATAGRAM_SEND_STATE_CHANGED.State)) {
                delete static_cast<Frame*>(event->DATAGRAM_SEND_STATE_CHANGED.ClientContext);
                --t.pending;
            }
            break;
        case QUIC_CONNECTION_EVENT_SHUTDOWN_INITIATED_BY_TRANSPORT:
            std::fprintf(stderr, "transport status 0x%x\n", unsigned(event->SHUTDOWN_INITIATED_BY_TRANSPORT.Status));
            t.closed = true;
            break;
        case QUIC_CONNECTION_EVENT_SHUTDOWN_INITIATED_BY_PEER:
            t.closed = true;
            break;
        case QUIC_CONNECTION_EVENT_SHUTDOWN_COMPLETE:
            t.closed = true;
            t.complete = true;
            break;
        default: break;
        }
        return QUIC_STATUS_SUCCESS;
    }

    static QUIC_STATUS QUIC_API onListener(HQUIC, void* context, QUIC_LISTENER_EVENT* event) {
        if (event->Type != QUIC_LISTENER_EVENT_NEW_CONNECTION) return QUIC_STATUS_SUCCESS;
        auto& t = *static_cast<Tunnel*>(context);
        auto connection = event->NEW_CONNECTION.Connection;
        if (t.nextRoute > 65535) return QUIC_STATUS_CONNECTION_REFUSED;
        for (auto& p : t.peers) {
            if (t.authenticate && &p != &t.peers.front()) break;
            if (p.claimed.exchange(true)) continue;
            if (t.authenticate) {
                p.admission = std::make_unique<Admission>();
                p.admission->api = t.api;
                p.admission->initiator = true;
            }
            // Never recycle an inner address in this listener's lifetime. A
            // delayed send on an old UdpConnection must not reach its successor.
            unsigned route = t.nextRoute.fetch_add(1);
            if (route > 65535) {
                p.claimed = false;
                return QUIC_STATUS_CONNECTION_REFUSED;
            }
            p.route = int(route);
            p.handle = connection;
            t.api->SetCallbackHandler(connection, reinterpret_cast<void*>(onConnection), &p);
            auto status = t.api->ConnectionSetConfiguration(connection, t.configuration);
            if (QUIC_FAILED(status)) {
                p.handle = nullptr;
                p.claimed = false;
            } else {
                p.published = true;
            }
            return status;
        }
        ++t.refused;
        return QUIC_STATUS_CONNECTION_REFUSED;
    }

public:
    unsigned capacityRefusals() const { return refused.load(); }
    unsigned overflows() const {
        unsigned count = 0;
        for (auto& p : peers) count += p.overflows;
        return count;
    }
    unsigned sent = 0, largest = 0;
    bool loseFullFrame = false;

    ~Tunnel() override {
        if (listener) api->ListenerClose(listener);
        for (auto& p : peers) p.retire(api);
        if (configuration) api->ConfigurationClose(configuration);
        if (registration) api->RegistrationClose(registration);
        if (api) MsQuicClose(api);
    }

    bool start(bool server, uint16_t port, const char* trust, const char* protocol) {
        accepting = server;
        authenticate = std::strcmp(protocol, "swg-admission-v1") == 0;
        localPort = server ? innerPort : innerPort + 1;
        loopback = UdpMisc::GetHostByName("127.0.0.1");
        requireStatus(MsQuicOpen2(&api), "open");
        requireStatus(api->RegistrationOpen(nullptr, &registration), "registration");
        QUIC_BUFFER alpn{uint32_t(std::strlen(protocol)), (uint8_t*)protocol};
        QUIC_SETTINGS settings{};
        if (authenticate && !server) {
            settings.IsSet.PeerBidiStreamCount = TRUE;
            settings.PeerBidiStreamCount = 1;
        }
        settings.IsSet.DatagramReceiveEnabled = TRUE;
        settings.DatagramReceiveEnabled = TRUE;
        settings.IsSet.MigrationEnabled = TRUE;
        settings.MigrationEnabled = FALSE;
        settings.IsSet.IdleTimeoutMs = TRUE;
        settings.IdleTimeoutMs = 15000;
        requireStatus(api->ConfigurationOpen(registration, &alpn, 1, &settings, sizeof(settings),
            nullptr, &configuration), "configuration");
        QUIC_CREDENTIAL_CONFIG credentials{};
        QUIC_CERTIFICATE_FILE cert{"server.key", "server.crt"};
        if (server) {
            credentials.Type = QUIC_CREDENTIAL_TYPE_CERTIFICATE_FILE;
            credentials.CertificateFile = &cert;
        } else {
            credentials.Flags = QUIC_CREDENTIAL_FLAG_CLIENT | QUIC_CREDENTIAL_FLAG_SET_CA_CERTIFICATE_FILE;
            credentials.CaCertificateFile = trust;
        }
        requireStatus(api->ConfigurationLoadCredential(configuration, &credentials), "credentials");
        if (server) {
            requireStatus(api->ListenerOpen(registration, onListener, this, &listener), "listener");
            QUIC_ADDR addr{};
            QuicAddrSetFamily(&addr, QUIC_ADDRESS_FAMILY_INET);
            QuicAddrSetPort(&addr, port);
            requireStatus(api->ListenerStart(listener, &alpn, 1, &addr), "listen");
            std::puts("listening");
            std::fflush(stdout);
        } else {
            auto& p = peers.front();
            if (authenticate) {
                p.admission = std::make_unique<Admission>();
                p.admission->api = api;
            }
            p.route = innerPort;
            requireStatus(api->ConnectionOpen(registration, onConnection, &p, &p.handle), "connection");
            auto connection = p.handle;
            p.published = true;
            requireStatus(api->ConnectionStart(connection, configuration, QUIC_ADDRESS_FAMILY_INET,
                "localhost", port), "dial");
        }
        auto deadline = ClockType::now() + (authenticate && server ? 90s : 15s);
        while ((server || !peers.front().closed) && !ready() && ClockType::now() < deadline) std::this_thread::sleep_for(1ms);
        if (!ready()) return false;
        if (authenticate) {
            auto& p = peers.front();
            check(!SocketSend("early", 5, &loopback, p.route), "pre-admission send accepted");
            p.admission->exchange(p.handle);
            check(p.ready(), "disconnected during admission");
        }
        std::printf("QUIC connected, DATAGRAM capacity %u\n", peers.front().capacity.load());
        return true;
    }

    bool requiresLogin() const { return authenticate; }
    bool TakeLogin(UdpIpAddress ip, int port, Login& out) override {
        if (!accepting || !authenticate || !(ip == loopback)) return false;
        auto& p = peers.front();
        if (!p.ready() || p.route != port || !p.admission || !p.admission->admitted || p.admission->claimed)
            return false;
        p.admission->claimed = true;
        out = p.admission->identity;
        return true;
    }

    bool ready() const {
        for (auto& p : peers) if (p.ready()) return true;
        return false;
    }

    void shutdownClient() {
        api->ConnectionShutdown(peers.front().handle, QUIC_CONNECTION_SHUTDOWN_FLAG_NONE, 0);
    }

    // Called by the single polling thread, outside GiveTime and library callbacks.
    int reap() {
        for (auto& p : peers) {
            if (!p.published || !p.complete) continue;
            int old = p.route;
            p.retire(api);
            check(p.pending == 0, "send buffers survived shutdown");
            return old;
        }
        return 0;
    }
    bool SocketOpen(int port, int, int, const char*) override { return ready() && (!port || port == localPort); }
    void SocketClose() override {}
    int SocketGetLocalPort() override { return localPort; }
    bool SocketGetLocalIp(UdpIpAddress* ip) override { *ip = loopback; return true; }
    int SocketReceive(char* out, int size, UdpIpAddress* ip, int* port) override {
        for (unsigned i = 0; i < slots; ++i) {
            auto& p = peers[cursor++ % slots];
            if (!p.ready()) continue;
            std::lock_guard<std::mutex> guard(p.lock);
            if (p.incoming.empty() || p.closed) continue;
            auto bytes = std::move(p.incoming.front());
            p.incoming.pop_front();
            if (int(bytes.size()) > size) return -1;
            *ip = loopback;
            *port = p.route;
            std::memcpy(out, bytes.data(), bytes.size());
            return int(bytes.size());
        }
        return -1;
    }
    bool SocketSend(const char* data, int size, const UdpIpAddress* ip, int port) override {
        if (!data || !ip || !(*ip == loopback) || size <= 0 || size > limit) return false;
        Peer* target = nullptr;
        for (auto& p : peers) {
            if (p.ready() && p.route == port) { target = &p; break; }
        }
        if (!target || target->pending >= queueLimit ||
            (target->admission && !target->admission->admitted)) return false;
        if (loseFullFrame && size == limit) { loseFullFrame = false; return true; }
        auto f = new Frame;
        f->buffer = {uint32_t(size), f->bytes};
        std::memcpy(f->bytes, data, size);
        ++target->pending;
        if (QUIC_FAILED(api->DatagramSend(target->handle, &f->buffer, 1, QUIC_SEND_FLAG_NONE, f))) {
            --target->pending;
            delete f;
            return false;
        }
        largest = std::max(largest, unsigned(size));
        ++sent;
        return true;
    }
    void SocketSendPortAlive(const char* bytes, int size, const UdpIpAddress* ip, int port) override {
        SocketSend(bytes, size, ip, port);
    }
};

struct Echo : UdpManagerHandler, UdpConnectionHandler {
    UdpConnection* connection = nullptr;
    bool server;
    unsigned received = 0;
    std::vector<uint8_t> expected;
    Tunnel* driver;
    Echo(bool listen, Tunnel* tunnel) : server(listen), driver(tunnel) {}
    ~Echo() {
        if (connection) {
            connection->SetHandler(nullptr);
            connection->Release();
        }
    }
    void OnConnectRequest(UdpConnection* c) override {
        if (!server || connection) return;
        SwgDatagramDriver::Login login{};
        if (driver && driver->requiresLogin()) {
            check(c->TakeLogin(login, true) == SwgDatagramDriver::Denied, "client credentials accepted");
            check(c->TakeLogin(login, false) == SwgDatagramDriver::Verified, "identity unavailable");
            check(login.stationId == 1603943322 && std::string(login.name) == "alice", "wrong inner identity");
            check(c->TakeLogin(login, false) == SwgDatagramDriver::Denied, "inner identity replay");
            std::puts("PASS game connection claimed the verified identity exactly once");
        } else {
            auto expected = driver ? SwgDatagramDriver::Denied : SwgDatagramDriver::Legacy;
            check(c->TakeLogin(login, false) == expected, "transport login state");
        }
        c->AddRef();
        connection = c;
        c->SetHandler(this);
    }
    void OnRoutePacket(UdpConnection* c, const uchar* data, int size) override {
        if (server) {
            check(c->Send(data[0] == 12 ? cUdpChannelUnreliableUnbuffered : cUdpChannelReliable1, data, size), "echo rejected");
            if (received >= 5) c->FlushChannels();
        } else {
            check(size == int(expected.size()) && !std::memcmp(data, expected.data(), size), "corrupt echo");
        }
        ++received;
    }
};

// Check the special port-alive driver path with a synthetic two-byte marker
// before starting the inner protocol. Never dispatch the marker to UdpManager.
static void checkAlive(Tunnel& driver, bool server) {
    UdpIpAddress ip;
    ip = UdpMisc::GetHostByName("127.0.0.1");
    const char marker[] = {'Q', 'T'};
    int port = 0;
    char reply[limit];
    if (!server) driver.SocketSendPortAlive(marker, 2, &ip, innerPort);
    auto deadline = ClockType::now() + 2s;
    for (;;) {
        auto count = driver.SocketReceive(reply, limit, &ip, &port);
        if (count >= 0) {
            check(count == 2 && !std::memcmp(reply, marker, 2), "port alive mismatch");
            if (server) driver.SocketSendPortAlive(reply, count, &ip, port);
            return;
        }
        check(ClockType::now() < deadline, "port alive timeout");
        std::this_thread::sleep_for(1ms);
    }
}

static void exercise(Tunnel* driver, bool server, int portNumber) {
    Echo handler(server, driver);
    UdpManager::Params params;
    params.udpDriver = driver; // nullptr exercises the unmodified platform driver.
    params.handler = &handler;
    params.port = driver ? driver->SocketGetLocalPort() : (server ? portNumber : 0);
    params.portRange = 0;
    params.maxConnections = 1;
    params.maxRawPacketSize = limit;
    params.allowPortRemapping = false;
    UdpIpAddress ip;
    ip = UdpMisc::GetHostByName("127.0.0.1");
    char buf[limit+1]{};
    int port = 0;
    if (driver && !server) {
        check(driver->SocketReceive(buf, sizeof(buf), &ip, &port) == -1, "empty queue");
        check(!driver->SocketSend(buf, sizeof(buf), &ip, innerPort), "oversize accepted");
        check(!driver->SocketSend(buf, 2, &ip, innerPort+2), "wrong peer accepted");
    }
    auto release = [](UdpManager* m) { m->Release(); };
    std::unique_ptr<UdpManager, decltype(release)> manager(new UdpManager(&params), release);
    constexpr unsigned rounds = 12;
    auto pump = [&](auto done, int seconds) {
        auto deadline = ClockType::now() + std::chrono::seconds(seconds);
        while (!done()) {
            check(ClockType::now() < deadline && (!driver || driver->ready()), "inner protocol timed out");
            manager->GiveTime();
            std::this_thread::sleep_for(1ms);
        }
    };
    if (server) {
        if (!driver) { std::puts("listening"); std::fflush(stdout); }
        pump([&] { return handler.received == rounds; }, 25);
        // Give the final echo time to leave the reliable channel.
        auto deadline = ClockType::now() + 500ms;
        while ((!driver || driver->ready()) && ClockType::now() < deadline) {
            manager->GiveTime();
            std::this_thread::sleep_for(1ms);
        }
    } else {
        auto c = manager->EstablishConnection("127.0.0.1", driver ? innerPort : portNumber, 5000);
        check(c != nullptr, "inner connect");
        handler.connection = c;
        c->SetHandler(&handler);
        pump([&] { return c->GetStatus() == UdpConnection::cStatusConnected; }, 6);
        for (unsigned i = 0; i < rounds; ++i) {
            unsigned length = i == 9 ? 496 : i == 10 ? 4096 : 32;
            handler.expected.resize(length);
            for (unsigned j = 0; j < length; ++j) handler.expected[j] = uint8_t(1 + i + j);
            if (driver && i == 10) driver->loseFullFrame = true;
            auto start = ClockType::now();
            check(c->Send(i == 11 ? cUdpChannelUnreliableUnbuffered : cUdpChannelReliable1, handler.expected.data(), length), "send failed");
            if (i >= 5) c->FlushChannels();
            pump([&] { return handler.received > i; }, 6);
            check(!driver || !driver->loseFullFrame, "loss injection skipped");
            std::printf("%u bytes%s: %lld us\n", length, i == 11 ? " unreliable" : driver && i == 10 ? " with loss" : (i >= 5 ? " flushed" : " buffered"),
                (long long)std::chrono::duration_cast<std::chrono::microseconds>(ClockType::now()-start).count());
        }
    }
    check(handler.received == rounds, "unexpected traffic");
    if (!driver) { std::puts("PASS legacy UDP"); return; }
    check(!driver->overflows() && driver->sent && driver->largest == limit, "datagram coverage");
    std::printf("PASS %u messages, %u datagrams sent, largest %u bytes\n",
        handler.received, driver->sent, driver->largest);
}

// A shared server UdpManager and three independent client UdpManagers. Messages
// carry test labels only. These are not authenticated player identities.
namespace ManyPeers {
constexpr unsigned count = 3;
constexpr uint8_t retired = 0x7f;

struct Release {
    void operator()(UdpManager* manager) const { manager->Release(); }
};
using Manager = std::unique_ptr<UdpManager, Release>;

static Manager makeManager(Tunnel& driver, UdpManagerHandler* handler) {
    UdpManager::Params params;
    params.udpDriver = &driver;
    params.handler = handler;
    params.port = driver.SocketGetLocalPort();
    params.portRange = 0;
    params.maxConnections = handler ? count : 1;
    params.maxRawPacketSize = limit;
    params.allowPortRemapping = false;
    return Manager(new UdpManager(&params));
}

struct Server : UdpManagerHandler, UdpConnectionHandler {
    std::map<int, UdpConnection*> active;
    std::map<int, unsigned> labels;
    int stale = 0;
    unsigned accepted = 0, echoes = 0;

    void OnConnectRequest(UdpConnection* c) override {
        int route = c->GetDestinationPort();
        check(route != stale && active.emplace(route, c).second, "route collision");
        c->AddRef();
        c->SetHandler(this);
        ++accepted;
    }
    void OnRoutePacket(UdpConnection* c, const uchar* data, int size) override {
        check(size >= 2 && active.size() == count, "expected three live peers");
        int route = c->GetDestinationPort();
        check(labels.emplace(route, data[0]).first->second == data[0], "peer identity changed");
        check(c->Send(cUdpChannelReliable1, data, size), "echo send failed");
        c->FlushChannels();
        ++echoes;
    }
    void remove(int route) {
        auto c = active.at(route);
        active.erase(route);
        c->SetHandler(nullptr);
        c->Disconnect();
        c->Release();
    }
    ~Server() {
        while (!active.empty()) remove(active.begin()->first);
    }
};

static void serve(Tunnel& driver) {
    Server server;
    auto manager = makeManager(driver, &server);
    auto deadline = ClockType::now() + 30s;
    bool checkedStale = false;
    while (server.accepted < count + 1 || !server.active.empty()) {
        check(ClockType::now() < deadline, "server timeout");
        manager->GiveTime();
        while (int route = driver.reap()) {
            server.remove(route);
            if (!server.stale) {
                check(server.labels.at(route) == 1 && server.active.size() == 2, "wrong disconnect");
                server.stale = route;
                for (auto& pair : server.active) {
                    check(pair.second->Send(cUdpChannelReliable1, &retired, 1), "retirement signal");
                    pair.second->FlushChannels();
                }
            }
        }
        if (!checkedStale && server.stale && server.active.size() == count) {
            UdpIpAddress ip;
            ip = UdpMisc::GetHostByName("127.0.0.1");
            check(!driver.SocketSend("stale", 5, &ip, server.stale), "old route reachable");
            checkedStale = true;
        }
        std::this_thread::sleep_for(1ms);
    }
    check(driver.capacityRefusals() == 1, "expected one full-listener rejection");
    check(checkedStale && server.labels.size() == count+1 && server.echoes == 12 &&
        !driver.overflows(), "incomplete server coverage");
    std::puts("PASS shared listener: fourth client refused at capacity, four routes retired, stale send rejected, 12 echoes");
}

struct Client : UdpConnectionHandler {
    Tunnel driver;
    Manager manager;
    UdpConnection* connection = nullptr;
    std::vector<uint8_t> expected;
    bool notified = false;
    uint8_t label;

    Client(uint16_t port, const char* trust, const char* protocol, uint8_t id) : label(id) {
        check(driver.start(false, port, trust, protocol), "client handshake failed");
        manager = makeManager(driver, nullptr);
        connection = manager->EstablishConnection("127.0.0.1", innerPort, 5000);
        check(connection != nullptr, "connect failed");
        connection->SetHandler(this);
    }
    ~Client() {
        connection->SetHandler(nullptr);
        connection->Release();
    }
    void send(unsigned round) {
        expected.resize(round % 2 ? 4096 : 32);
        for (unsigned i = 0; i < expected.size(); ++i)
            expected[i] = uint8_t(label + i * 17 + round * 31);
        expected[0] = label;
        check(connection->Send(cUdpChannelReliable1, expected.data(), int(expected.size())), "client send failed");
        connection->FlushChannels();
    }
    void OnRoutePacket(UdpConnection*, const uchar* data, int size) override {
        if (size == 1 && data[0] == retired) {
            check((label == 2 || label == 3) && !notified, "unexpected retirement");
            notified = true;
            return;
        }
        check(!expected.empty() && size == int(expected.size()) &&
              std::equal(expected.begin(), expected.end(), data), "crossed or duplicate response");
        expected.clear();
    }
};

static void run(uint16_t port, const char* trust, const char* protocol) {
    std::array<std::unique_ptr<Client>, count> clients;
    for (unsigned i = 0; i < count; ++i)
        clients[i] = std::make_unique<Client>(port, trust, protocol, uint8_t(i+1));
    auto waitAll = [&](auto done) {
        auto deadline = ClockType::now() + 7s;
        for (;;) {
            check(ClockType::now() < deadline, "multi-client timeout");
            bool all = true;
            for (auto& c : clients) {
                if (!c) continue;
                check(c->driver.ready() && !c->driver.overflows(), "peer failed");
                c->manager->GiveTime();
                if (!done(*c)) all = false;
            }
            if (all) return;
            std::this_thread::sleep_for(1ms);
        }
    };
    for (unsigned round = 0; round < 4; ++round) {
        if (round == 2) {
            clients[0]->driver.shutdownClient();
            clients[0].reset();
            waitAll([](const Client& c) { return c.notified; });
            clients[0] = std::make_unique<Client>(port, trust, protocol, 4);
        }
        waitAll([](const Client& c) { return c.connection->GetStatus() == UdpConnection::cStatusConnected; });
        if (round == 1) {
            Tunnel excess;
            check(!excess.start(false, port, trust, protocol), "capacity exceeded");
        }
        for (auto& c : clients) c->send(round);
        waitAll([](const Client& c) { return c.expected.empty(); });
    }
    for (auto& c : clients) c->driver.shutdownClient();
    std::puts("PASS three concurrent clients, replacement and isolated payloads");
}
} // namespace ManyPeers

int main(int argc, char** argv) {
    try {
        check(argc == 5, "usage: probe server|client port ca-file alpn");
        bool server = std::strcmp(argv[1], "server") == 0;
        int port = std::stoi(argv[2]);
        check(port > 0 && port <= 65535, "port");
        if (std::strcmp(argv[4], "legacy") == 0) {
            exercise(nullptr, server, port);
            return 0;
        }
        if (!server && std::strcmp(argv[4], "swg-multi-v1") == 0) {
            ManyPeers::run(uint16_t(port), argv[3], argv[4]);
            return 0;
        }
        Tunnel tunnel;
        check(tunnel.start(server, uint16_t(port), argv[3], argv[4]), "secure handshake failed");
        if (std::strcmp(argv[4], "swg-multi-v1") == 0) {
            ManyPeers::serve(tunnel);
            return 0;
        }
        checkAlive(tunnel, server);
        exercise(&tunnel, server, port);
        return 0;
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "%s\n", ex.what());
        return 1;
    }
}
