// Isolated one-peer transport experiment. Never linked into game binaries.
#define NOMINMAX
#include <msquic.h>
#include <algorithm>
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

using namespace UdpLibrary;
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

// One synthetic inner peer. Only the outer connection owns a real socket.
// Platform helpers supply clock, address conversion and sleep.
class Tunnel final : public UdpPlatformDriver {
    struct Frame {
        QUIC_BUFFER buffer;
        uint8_t bytes[limit];
    };
    const QUIC_API_TABLE* api = nullptr;
    HQUIC registration = nullptr, configuration = nullptr, listener = nullptr;
    std::atomic<HQUIC> peer{nullptr};
    std::atomic<bool> connected{false}, closed{false};
    std::atomic<unsigned> pending{0}, capacity{0};
    std::mutex lock;
    std::deque<std::vector<uint8_t>> incoming;
    bool accepting = false;
    UdpPlatformAddress loopback;
    int localPort = 0;

    static QUIC_STATUS QUIC_API onConnection(HQUIC, void* context, QUIC_CONNECTION_EVENT* event) {
        auto& t = *static_cast<Tunnel*>(context);
        switch (event->Type) {
        case QUIC_CONNECTION_EVENT_CONNECTED:
            t.connected = true;
            break;
        case QUIC_CONNECTION_EVENT_DATAGRAM_STATE_CHANGED:
            t.capacity = event->DATAGRAM_STATE_CHANGED.SendEnabled ?
                event->DATAGRAM_STATE_CHANGED.MaxSendLength : 0;
            break;
        case QUIC_CONNECTION_EVENT_DATAGRAM_RECEIVED: {
            const auto& data = *event->DATAGRAM_RECEIVED.Buffer;
            if (!t.connected || !data.Length || data.Length > limit) break;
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
        case QUIC_CONNECTION_EVENT_SHUTDOWN_COMPLETE:
            t.closed = true;
            break;
        default: break;
        }
        return QUIC_STATUS_SUCCESS;
    }

    static QUIC_STATUS QUIC_API onListener(HQUIC, void* context, QUIC_LISTENER_EVENT* event) {
        if (event->Type != QUIC_LISTENER_EVENT_NEW_CONNECTION) return QUIC_STATUS_SUCCESS;
        auto& t = *static_cast<Tunnel*>(context);
        auto connection = event->NEW_CONNECTION.Connection;
        HQUIC empty = nullptr;
        if (!t.peer.compare_exchange_strong(empty, connection)) return QUIC_STATUS_CONNECTION_REFUSED;
        t.api->SetCallbackHandler(connection, reinterpret_cast<void*>(onConnection), &t);
        auto status = t.api->ConnectionSetConfiguration(connection, t.configuration);
        if (QUIC_FAILED(status)) t.peer = nullptr;
        return status;
    }

public:
    std::atomic<unsigned> overflows{0};
    unsigned sent = 0, largest = 0;
    bool loseFullFrame = false;

    ~Tunnel() override {
        if (listener) api->ListenerClose(listener);
        if (peer) api->ConnectionClose(peer);
        if (configuration) api->ConfigurationClose(configuration);
        if (registration) api->RegistrationClose(registration);
        if (api) MsQuicClose(api);
    }

    void start(bool server, uint16_t port, const char* trust, const char* protocol) {
        accepting = server;
        localPort = server ? innerPort : innerPort + 1;
        loopback.SetAddress("127.0.0.1");
        requireStatus(MsQuicOpen2(&api), "open");
        requireStatus(api->RegistrationOpen(nullptr, &registration), "registration");
        QUIC_BUFFER alpn{uint32_t(std::strlen(protocol)), (uint8_t*)protocol};
        QUIC_SETTINGS settings{};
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
            HQUIC connection{};
            requireStatus(api->ConnectionOpen(registration, onConnection, this, &connection), "connection");
            peer = connection;
            requireStatus(api->ConnectionStart(connection, configuration, QUIC_ADDRESS_FAMILY_INET,
                "localhost", port), "dial");
        }
        auto deadline = ClockType::now() + 15s;
        while (!closed && !ready() && ClockType::now() < deadline) std::this_thread::sleep_for(1ms);
        check(ready(), "secure handshake failed");
        std::printf("QUIC connected, DATAGRAM capacity %u\n", capacity.load());
    }

    bool ready() const { return connected && !closed && capacity >= limit; }
    bool SocketOpen(int port, int, int, const char*) override { return ready() && (!port || port == localPort); }
    void SocketClose() override {}
    int SocketGetLocalPort() override { return localPort; }
    bool SocketGetLocalIp(UdpPlatformAddress* ip) override { *ip = loopback; return true; }
    int SocketReceive(char* out, int size, UdpPlatformAddress* ip, int* port) override {
        std::lock_guard<std::mutex> guard(lock);
        if (incoming.empty()) return -1;
        auto bytes = std::move(incoming.front());
        incoming.pop_front();
        if (int(bytes.size()) > size) return -1;
        *ip = loopback;
        *port = accepting ? innerPort + 1 : innerPort;
        std::memcpy(out, bytes.data(), bytes.size());
        return int(bytes.size());
    }
    bool SocketSend(const char* data, int size, const UdpPlatformAddress* ip, int port) override {
        if (!ready() || !data || !ip || !(*ip == loopback) || port != (accepting ? innerPort+1 : innerPort)
            || size <= 0 || size > limit || pending >= queueLimit) return false;
        if (loseFullFrame && size == limit) { loseFullFrame = false; return true; }
        auto f = new Frame;
        f->buffer = {uint32_t(size), f->bytes};
        std::memcpy(f->bytes, data, size);
        ++pending;
        if (QUIC_FAILED(api->DatagramSend(peer, &f->buffer, 1, QUIC_SEND_FLAG_NONE, f))) {
            --pending;
            delete f;
            return false;
        }
        largest = std::max(largest, unsigned(size));
        ++sent;
        return true;
    }
    void SocketSendPortAlive(const char* bytes, int size, const UdpPlatformAddress* ip, int port) override {
        SocketSend(bytes, size, ip, port);
    }
};

struct Echo : UdpManagerHandler, UdpConnectionHandler {
    UdpConnection* connection = nullptr;
    bool server;
    unsigned received = 0;
    std::vector<uint8_t> expected;
    explicit Echo(bool listen) : server(listen) {}
    ~Echo() {
        if (connection) {
            connection->SetHandler(nullptr);
            connection->Release();
        }
    }
    void OnConnectRequest(UdpConnection* c) override {
        if (!server || connection) return;
        c->AddRef();
        connection = c;
        c->SetHandler(this);
    }
    void OnRoutePacket(UdpConnection* c, const udp_uchar* data, int size) override {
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
    UdpPlatformAddress ip;
    ip.SetAddress("127.0.0.1");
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
    Echo handler(server);
    UdpParams params;
    params.udpDriver = driver; // nullptr exercises the unmodified platform driver.
    params.handler = &handler;
    params.port = driver ? driver->SocketGetLocalPort() : (server ? portNumber : 0);
    params.portRange = 0;
    params.maxConnections = 1;
    params.maxRawPacketSize = limit;
    params.allowPortRemapping = false;
    UdpPlatformAddress ip;
    ip.SetAddress("127.0.0.1");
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
    check(!driver->overflows && driver->sent && driver->largest == limit, "datagram coverage");
    std::printf("PASS %u messages, %u datagrams sent, largest %u bytes\n",
        handler.received, driver->sent, driver->largest);
}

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
        Tunnel tunnel;
        tunnel.start(server, uint16_t(port), argv[3], argv[4]);
        checkAlive(tunnel, server);
        exercise(&tunnel, server, port);
        return 0;
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "%s\n", ex.what());
        return 1;
    }
}
