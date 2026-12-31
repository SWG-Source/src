// Optional in-process driver for the isolated Win64 and Linux world test.
// Logical game routes stay private. The optional remote profile selects the QUIC wire address only.
#define NOMINMAX
#include <msquic.h>
#include <cstdlib>
#ifdef _WIN32
#include <ws2tcpip.h>
#endif
#include <array>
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
#include <string>
#include "UdpLibrary.h"
#ifndef _WIN32
#include <curl/curl.h>
#include <fstream>
#endif

namespace {
using namespace std::chrono_literals;
using ClockType = std::chrono::steady_clock;
constexpr int limit = 1200;
constexpr unsigned queueLimit = 256;
static void check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}
static void requireStatus(QUIC_STATUS status, const char* stage) {
    if (QUIC_FAILED(status)) {
        std::fprintf(stderr, "QUIC %s: 0x%x\n", stage, unsigned(status));
        throw std::runtime_error(stage);
    }
}
// One admission exchange on a server-initiated reliable bidirectional stream.
// Fixed widths: 64 hex challenge -> 64 hex ticket -> single success byte.
// Only the callback appends input. The manager thread owns the send buffers.
struct Admission {
    struct Send {
        std::string bytes;
        QUIC_BUFFER buffer{};
    } first, last;
    const QUIC_API_TABLE* api = nullptr;
    HQUIC stream = nullptr;
    std::mutex lock;
    std::string input;
    bool failed = false, closing = false, finished = false;
    bool initiator = false;
    std::atomic<bool> admitted{false};
    SwgDatagramDriver::Login identity{};
    bool claimed = false;

    static QUIC_STATUS QUIC_API receive(HQUIC, void* context, QUIC_STREAM_EVENT* event) {
        auto& self = *static_cast<Admission*>(context);
        std::lock_guard<std::mutex> guard(self.lock);
        switch (event->Type) {
        case QUIC_STREAM_EVENT_RECEIVE: {
            auto& part = event->RECEIVE;
            const auto maximum = self.initiator ? 64u : 65u;
            if (part.AbsoluteOffset != self.input.size() || part.TotalBufferLength > maximum - self.input.size()) {
                self.failed = true;
                break;
            }
            for (uint32_t i = 0; i < part.BufferCount; ++i)
                self.input.append(reinterpret_cast<const char*>(part.Buffers[i].Buffer), part.Buffers[i].Length);
            break;
        }
        case QUIC_STREAM_EVENT_PEER_SEND_SHUTDOWN: self.finished = true; break;
        case QUIC_STREAM_EVENT_PEER_SEND_ABORTED:
        case QUIC_STREAM_EVENT_PEER_RECEIVE_ABORTED: self.failed = true; break;
        default: break;
        }
        return QUIC_STATUS_SUCCESS;
    }

    QUIC_STATUS accept(HQUIC incoming) {
        std::lock_guard<std::mutex> guard(lock);
        if (closing || stream || initiator) return QUIC_STATUS_INVALID_STATE;
        stream = incoming;
        api->SetCallbackHandler(stream, reinterpret_cast<void*>(receive), this);
        return QUIC_STATUS_SUCCESS;
    }

    void close() {
        HQUIC handle;
        {
            std::lock_guard<std::mutex> guard(lock);
            closing = true;
            handle = stream;
        }
        if (handle) api->StreamClose(handle);
    }

    void send(Send& storage, std::string value, QUIC_SEND_FLAGS flags) {
        storage.bytes = std::move(value);
        storage.buffer = {uint32_t(storage.bytes.size()), reinterpret_cast<uint8_t*>(storage.bytes.data())};
        requireStatus(api->StreamSend(stream, &storage.buffer, 1, flags, nullptr), "control send");
    }

    std::string read(size_t length, bool final) {
        auto deadline = ClockType::now() + 10s;
        while (ClockType::now() < deadline) {
            {
                std::lock_guard<std::mutex> guard(lock);
                check(!failed && input.size() <= length, "invalid control frame");
                if (input.size() == length && finished == final) return input;
                check(!finished, "short control frame");
            }
            std::this_thread::sleep_for(1ms);
        }
        throw std::runtime_error("admission timed out");
    }

    static bool valid(const std::string& value) {
        return value.size() == 64 && value.find_first_not_of("0123456789ABCDEF") == std::string::npos;
    }

#ifdef _WIN32
    void exchange(HQUIC, HANDLE inputPipe, HANDLE outputPipe) {
        auto challenge = read(64, false);
        check(valid(challenge), "challenge format");
        DWORD bytes = 0;
        check(WriteFile(outputPipe, challenge.data(), 64, &bytes, nullptr) && bytes == 64, "send challenge");
        std::string ticket(64, '\0');
        auto deadline = ClockType::now() + 10s;
        for (;;) {
            check(PeekNamedPipe(inputPipe, nullptr, 0, nullptr, &bytes, nullptr), "helper exited");
            if (bytes >= 64) break;
            check(ClockType::now() < deadline, "ticket timeout");
            std::this_thread::sleep_for(5ms);
        }
        check(ReadFile(inputPipe, &ticket[0], 64, &bytes, nullptr) && bytes == 64 && valid(ticket), "ticket");
        send(first, ticket, QUIC_SEND_FLAG_FIN);
        check(read(65, true) == challenge + "Y", "denied");
        admitted = true;
    }
#else
    static size_t collect(char* data, size_t width, size_t count, void* context) {
        auto& result = *static_cast<std::string*>(context);
        if (width * count > 128 - result.size()) return 0;
        result.append(data, width * count);
        return width * count;
    }
    static std::string post(std::string url, const std::string& body, const std::string& key, const std::string& ca) {
        std::string header = "Authorization: Bearer " + key;
        std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(
            curl_slist_append(nullptr, header.c_str()), curl_slist_free_all);
        std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> easy(curl_easy_init(), curl_easy_cleanup);
        auto* h = easy.get();
        std::string result;
        const char* clientPem = std::getenv("SWG_ACCOUNT_CLIENT_PEM");
        check(h && headers && url.compare(0,8,"https://")==0 &&
            !curl_easy_setopt(h, CURLOPT_URL, url.c_str()) &&
            !curl_easy_setopt(h, CURLOPT_PROXY, "") &&
            !curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L) &&
            !curl_easy_setopt(h, CURLOPT_CAINFO, ca.c_str()) &&
            (!clientPem || !curl_easy_setopt(h, CURLOPT_SSLCERT, clientPem)) &&
            !curl_easy_setopt(h, CURLOPT_HTTPHEADER, headers.get()) &&
            !curl_easy_setopt(h, CURLOPT_POSTFIELDS, body.c_str()) &&
            !curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, 4000L) &&
            !curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, collect) &&
            !curl_easy_setopt(h, CURLOPT_WRITEDATA, &result), "API setup");
        long status = 0;
        check(curl_easy_perform(h)==CURLE_OK && curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status)==CURLE_OK &&
            status == 200, "listener admission rejected");
        return result;
    }
    void exchange(HQUIC connection, const std::string& base, const std::string& key, const std::string& ca) {
        auto challenge = post(base+"begin", "", key, ca);
        check(valid(challenge), "challenge");
        requireStatus(api->StreamOpen(connection, QUIC_STREAM_OPEN_FLAG_NONE, receive, this, &stream), "open control");
        send(first, challenge, QUIC_SEND_FLAG_START);
        auto ticket = read(64, true);
        check(valid(ticket), "ticket");
        auto value = post(base+"redeem", challenge+ticket, key, ca);
        auto split = value.find(' ');
        check(split>0 && split<=10 && value.find_first_not_of("0123456789")==split,"station");
        auto station = std::stoull(value.substr(0,split));
        auto name = value.substr(split+1);
        check(station && station<=0xffffffffULL && name.size()>=3 && name.size()<sizeof(identity.name) &&
            name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789")==std::string::npos,"login");
        identity.stationId = unsigned(station);
        std::memcpy(identity.name,name.c_str(),name.size()+1);
        admitted = true;
        send(last,"Y",QUIC_SEND_FLAG_FIN);
    }
#endif
};
#ifdef _WIN32
class Tunnel;
static std::mutex statsLock;
static Tunnel* currentWorld = nullptr;
#endif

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
    static constexpr unsigned slots = 8;
    std::array<Peer, slots> peers{};
    std::atomic<unsigned> nextRoute{20000};
    unsigned cursor = 0;
    std::deque<int> closedRoutes; // guarded by access, route numbers never reused
    bool accepting = false;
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
            if (p.claimed.exchange(true)) continue;
            {
                p.admission.reset(new (std::nothrow) Admission);
                if (!p.admission) { p.claimed=false; return QUIC_STATUS_OUT_OF_MEMORY; }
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
            QUIC_STATUS status;
            {
                std::lock_guard<std::mutex> lock(t.configurationLock);
                status = t.api->ConnectionSetConfiguration(connection, t.configuration);
            }
            if (QUIC_FAILED(status)) {
                p.handle = nullptr;
                p.claimed = false;
            } else {
                p.published = true;
            }
            return status;
        }
        return QUIC_STATUS_CONNECTION_REFUSED;
    }

    std::mutex configurationLock;
#ifndef _WIN32
    std::thread renewal;
    static std::string readRevision(const std::string& file) {
        std::ifstream input(file);
        std::string revision;
        input >> revision;
        return revision;
    }
    void watchCertificate(std::string file, std::string active, std::string certPath,
                          std::string keyPath, const char* protocol, QUIC_SETTINGS settings) {
        QUIC_BUFFER alpn{uint32_t(std::strlen(protocol)), (uint8_t*)protocol};
        QUIC_CERTIFICATE_FILE cert{keyPath.c_str(), certPath.c_str()};
        QUIC_CREDENTIAL_CONFIG credentials{};
        credentials.Type = QUIC_CREDENTIAL_TYPE_CERTIFICATE_FILE;
        credentials.CertificateFile = &cert;
        while (!stopping) {
            for (int i=0; i<50 && !stopping; ++i) std::this_thread::sleep_for(100ms);
            if (stopping) break;
            auto next = readRevision(file);
            if (next.empty() || next == active) continue;
            // Build the replacement off the callback thread. Existing connections
            // retain their original configuration until MsQuic releases them.
            HQUIC replacement = nullptr;
            auto status = api->ConfigurationOpen(registration, &alpn, 1, &settings, sizeof(settings),
                                                  nullptr, &replacement);
            if (QUIC_SUCCEEDED(status)) status = api->ConfigurationLoadCredential(replacement, &credentials);
            if (QUIC_SUCCEEDED(status)) {
                std::lock_guard<std::mutex> lock(configurationLock);
                std::swap(configuration, replacement);
                active = next;
                std::fprintf(stderr, "QUIC %d certificate reloaded\n", outer);
            } else {
                std::fprintf(stderr, "QUIC %d certificate reload failed, retaining current credentials\n", outer);
            }
            if (replacement) api->ConfigurationClose(replacement);
        }
    }
#endif
    std::mutex access;
    std::atomic<bool> stopping{false};
    std::string base, key, ca;
    std::array<std::thread,slots> workers;
    int outer = 0;
#ifndef _WIN32
    void serve(Peer& p) {
        while (!stopping) {
            if (!p.published) { std::this_thread::sleep_for(10ms); continue; }
            try {
                auto deadline = ClockType::now()+8s;
                while (!p.ready() && !p.closed && !stopping && ClockType::now()<deadline)
                    std::this_thread::sleep_for(2ms);
                check(p.ready(), "transport not ready");
                p.admission->exchange(p.handle,base,key,ca);
                std::fprintf(stderr,"QUIC %d peer admitted\n",outer);
            } catch(const std::exception& e) {
                std::fprintf(stderr,"QUIC admission: %s\n",e.what());
                if (!p.closed) api->ConnectionShutdown(p.handle,QUIC_CONNECTION_SHUTDOWN_FLAG_NONE,1);
            }
            while (!stopping && !p.complete) std::this_thread::sleep_for(10ms);
            if (stopping) return;
            std::lock_guard<std::mutex> guard(access);
            if (p.admission && p.admission->admitted)
            {
                closedRoutes.push_back(p.route);
                std::fprintf(stderr, "QUIC %d retired route %d\n", outer, p.route);
            }
            p.retire(api);
        }
    }
#endif
public:
    ~Tunnel() override {
        stopping = true;
        if (listener) api->ListenerClose(listener);
#ifndef _WIN32
        if (renewal.joinable()) renewal.join();
#endif
        for (auto& t:workers) if(t.joinable()) t.join();
        for (auto& p:peers) p.retire(api);
        if (configuration) api->ConfigurationClose(configuration);
        if (registration) api->RegistrationClose(registration);
        if (api) MsQuicClose(api);
    }
    void start(bool server, bool world, int port, const char* trust, const char* certFile, const char* keyFile,
               const char* origin, const char* secret) {
        accepting = server;
        outer = port;
        localPort = server ? port : (world ? 39464 : 39454);
        loopback = UdpIpAddress(0x0100007f);
        const char* protocol = world ? "swg-world-v1" : "swg-login-v1";
        if (server) {
            check(origin && secret && trust && certFile && keyFile && *certFile && *keyFile && *trust &&
                Admission::valid(secret), "server configuration");
            base = std::string(origin)+"/player/native/world-test/quic/";
            key = secret; ca = trust;
        }
        requireStatus(MsQuicOpen2(&api), "open");
        requireStatus(api->RegistrationOpen(nullptr, &registration), "registration");
        QUIC_BUFFER alpn{uint32_t(std::strlen(protocol)), (uint8_t*)protocol};
        QUIC_SETTINGS settings{};
        if (!server) {
            settings.IsSet.PeerBidiStreamCount = TRUE;
            settings.PeerBidiStreamCount = 1;
        }
        settings.IsSet.DatagramReceiveEnabled = TRUE;
        settings.DatagramReceiveEnabled = TRUE;
        settings.IsSet.MigrationEnabled = TRUE;
        settings.MigrationEnabled = FALSE;
        settings.IsSet.IdleTimeoutMs = TRUE;
        settings.IdleTimeoutMs = 120000;
        settings.IsSet.KeepAliveIntervalMs = TRUE;
        settings.KeepAliveIntervalMs = 15000;
        requireStatus(api->ConfigurationOpen(registration, &alpn, 1, &settings, sizeof(settings),
            nullptr, &configuration), "configuration");
        QUIC_CREDENTIAL_CONFIG credentials{};
        QUIC_CERTIFICATE_FILE cert{keyFile, certFile};
        if (server) {
            credentials.Type = QUIC_CREDENTIAL_TYPE_CERTIFICATE_FILE;
            credentials.CertificateFile = &cert;
        } else {
            credentials.Flags = QUIC_CREDENTIAL_FLAG_CLIENT | QUIC_CREDENTIAL_FLAG_SET_CA_CERTIFICATE_FILE;
            credentials.CaCertificateFile = trust;
        }
#ifndef _WIN32
        const char* revisionFile = server ? std::getenv("SWG_QUIC_REVISION") : nullptr;
        auto initialRevision = revisionFile ? readRevision(revisionFile) : std::string{};
#endif
        requireStatus(api->ConfigurationLoadCredential(configuration, &credentials), "credentials");
        if (server) {
            requireStatus(api->ListenerOpen(registration, onListener, this, &listener), "listener");
            QUIC_ADDR addr{};
            QuicAddrSetFamily(&addr, QUIC_ADDRESS_FAMILY_INET);
            QuicAddrSetPort(&addr, port);
            requireStatus(api->ListenerStart(listener, &alpn, 1, &addr), "listen");
#ifndef _WIN32
            if (revisionFile)
                renewal = std::thread(&Tunnel::watchCertificate, this, std::string(revisionFile),
                    initialRevision, std::string(certFile), std::string(keyFile), protocol, settings);
            for (unsigned i=0;i<slots;++i) workers[i]=std::thread([this,i]{serve(peers[i]);});
#endif
        } else {
            auto& p=peers.front();
            p.admission=std::make_unique<Admission>();
            p.admission->api=api;
            p.route=port;
            requireStatus(api->ConnectionOpen(registration,onConnection,&p,&p.handle),"connection");
            p.published=true;
            const char* serverName = "localhost";
            auto networkPort = uint16_t(port);
#ifdef _WIN32
            if (auto* ip = std::getenv("SWG_QUIC_IPV4")) {
                QUIC_ADDR remote{};
                QuicAddrSetFamily(&remote, QUIC_ADDRESS_FAMILY_INET);
                check(InetPtonA(AF_INET, ip, &remote.Ipv4.sin_addr) == 1, "remote IPv4");
                networkPort = world ? 45463 : 45453;
                QuicAddrSetPort(&remote, networkPort);
                requireStatus(api->SetParam(p.handle, QUIC_PARAM_CONN_REMOTE_ADDRESS,
                    sizeof(remote), &remote), "remote address");
                serverName = "swg-test.invalid";
            }
#endif
            requireStatus(api->ConnectionStart(p.handle,configuration,QUIC_ADDRESS_FAMILY_INET,serverName,networkPort),"dial");
        }
    }
#ifdef _WIN32
    void admit(HANDLE input,HANDLE output) {
        auto& p=peers.front();
        auto end=ClockType::now()+10s;
        while (!p.ready() && !p.closed && ClockType::now()<end) std::this_thread::sleep_for(2ms);
        check(p.ready(),"QUIC connection failed");
        p.admission->exchange(p.handle,input,output);
    }
#endif
    bool TakeLogin(UdpIpAddress ip,int port,Login& out) override {
        std::lock_guard<std::mutex> guard(access);
        if (!accepting || !(ip==loopback)) return false;
        for (auto& p:peers) {
            if (!p.ready() || p.route!=port || !p.admission->admitted || p.admission->claimed) continue;
            p.admission->claimed=true;
            out=p.admission->identity;
            return true;
        }
        return false;
    }
    bool SocketOpen(int port,int,int,const char*) override {
        if (accepting) return port==localPort;
        if (!peers.front().ready() || !peers.front().admission->admitted) return false;
#ifdef _WIN32
        if (outer == 44463) {
            std::lock_guard<std::mutex> guard(statsLock);
            currentWorld = this;
        }
#endif
        return true;
    }
#ifdef _WIN32
    bool stats(int& ping, int& loss) {
        QUIC_STATISTICS_V2 stats{};
        uint32_t size=sizeof(stats);
        if (!peers.front().ready() || QUIC_FAILED(api->GetParam(peers.front().handle,
            QUIC_PARAM_CONN_STATISTICS_V2,&size,&stats)) || !stats.SendTotalPackets) return false;
        const auto lost=stats.SendSuspectedLostPackets>stats.SendSpuriousLostPackets ?
            stats.SendSuspectedLostPackets-stats.SendSpuriousLostPackets : 0;
        ping=int((stats.Rtt+500)/1000);
        loss=int(100.0*double(lost)/double(stats.SendTotalPackets)+0.5);
        return true;
    }
#endif
    void SocketClose() override {
        if (!accepting && peers.front().published && !peers.front().closed)
            api->ConnectionShutdown(peers.front().handle,QUIC_CONNECTION_SHUTDOWN_FLAG_NONE,0);
#ifdef _WIN32
        {
            std::lock_guard<std::mutex> guard(statsLock);
            if (currentWorld==this) currentWorld=nullptr;
        }
        // Called exactly once by the client UdpManager destructor after all
        // UdpConnections have detached. Server listener ownership is external.
        delete this;
#endif
    }
    int SocketGetLocalPort() override { return localPort; }
    bool SocketGetLocalIp(UdpIpAddress* ip) override { *ip = loopback; return true; }
    int SocketReceive(char* out, int size, UdpIpAddress* ip, int* port) override {
        std::lock_guard<std::mutex> routeGuard(access);
        if (!closedRoutes.empty()) {
            *ip = loopback;
            *port = closedRoutes.front();
            closedRoutes.pop_front();
            return RouteClosed;
        }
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
        std::lock_guard<std::mutex> routeGuard(access);
        Peer* target = nullptr;
        for (auto& p : peers) {
            if (p.ready() && p.route == port) { target = &p; break; }
        }
        if (!target || target->pending >= queueLimit ||
            (target->admission && !target->admission->admitted)) return false;
        auto f = new Frame;
        f->buffer = {uint32_t(size), f->bytes};
        std::memcpy(f->bytes, data, size);
        ++target->pending;
        if (QUIC_FAILED(api->DatagramSend(target->handle, &f->buffer, 1, QUIC_SEND_FLAG_NONE, f))) {
            --target->pending;
            delete f;
            return false;
        }
        return true;
    }
    void SocketSendPortAlive(const char* bytes, int size, const UdpIpAddress* ip, int port) override {
        SocketSend(bytes, size, ip, port);
    }
};
} // namespace

#ifdef _WIN32
extern "C" __declspec(dllexport) int SwgQuicStats(int* ping, int* loss) {
    std::lock_guard<std::mutex> guard(statsLock);
    return currentWorld && currentWorld->stats(*ping,*loss);
}
extern "C" __declspec(dllexport) void DiscardSwgDriver(SwgDatagramDriver* driver) { delete driver; }
// Called by the browser pipe worker. Only the C++ driver interface crosses
// the DLL boundary. The game owns the pointer through deferred UDP shutdown.
extern "C" __declspec(dllexport) SwgDatagramDriver* OpenSwgQuic(int world, HANDLE input, HANDLE output, const char* trust) {
    try {
        auto t = std::make_unique<Tunnel>();
        t->start(false,world!=0,world ? 44463 : 44453,trust,nullptr,nullptr,nullptr,nullptr);
        t->admit(input,output);
        return t.release();
    } catch (...) { return nullptr; }
}

#include <process.h>
struct DesktopLogin {
    HANDLE input, output;
    SwgDatagramDriver** login;
    SwgDatagramDriver** world;
};
static unsigned __stdcall connectDesktop(void* context) {
    std::unique_ptr<DesktopLogin> request(static_cast<DesktopLogin*>(context));
    char trust[MAX_PATH];
    auto n=GetModuleFileNameA(nullptr,trust,MAX_PATH);
    if (!n || n>=MAX_PATH || !std::strrchr(trust,'\\')) return 1;
    auto* end=std::strrchr(trust,'\\')+1;
    if (strcpy_s(end,MAX_PATH-size_t(end-trust),std::getenv("SWG_QUIC_IPV4") ? "quic-remote-ca.crt" : "quic-ca.crt")) return 1;
    std::unique_ptr<SwgDatagramDriver> first(OpenSwgQuic(0,request->input,request->output,trust));
    if (!first) return 2;
    auto* second=OpenSwgQuic(1,request->input,request->output,trust);
    if (!second) return 3;
    *request->world=second;
    *request->login=first.release();
    return 0;
}
extern "C" __declspec(dllexport) HANDLE BeginSwgLogin(HANDLE input,HANDLE output,
        SwgDatagramDriver** login,SwgDatagramDriver** world) {
    auto* request=new(std::nothrow) DesktopLogin{input,output,login,world};
    if (!request) return nullptr;
    auto handle=_beginthreadex(nullptr,0,connectDesktop,request,0,nullptr);
    if (!handle) delete request;
    return reinterpret_cast<HANDLE>(handle);
}
#else
SwgDatagramDriver* openSwgListener(bool world,int port,const char* ca,const char* cert,const char* privateKey,
                                  const char* origin,const char* credential) {
    try {
        auto t = std::make_unique<Tunnel>();
        t->start(true,world,port,ca,cert,privateKey,origin,credential);
        return t.release();
    } catch (const std::exception& error) {
        std::fprintf(stderr,"QUIC listener failed: %s\n",error.what());
        return nullptr;
    }
}
#endif
