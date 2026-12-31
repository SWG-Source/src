// Build with SWG_DATAGRAM_DRIVER and link udplibrary. No sockets or game database required.
#include "UdpLibrary.h"
#include <cassert>
#include <cstring>
#include <deque>
#include <vector>
#include <cstdio>

struct Wire final : SwgDatagramDriver {
    int local, retired = 0;
    Wire *peer = nullptr;
    std::deque<std::vector<char>> packets;
    explicit Wire(int port) : local(port) {}
    bool SocketOpen(int,int,int,const char*) override { return true; }
    void SocketClose() override {}
    int SocketGetLocalPort() override { return local; }
    bool SocketGetLocalIp(UdpIpAddress *ip) override {
        *ip = UdpMisc::GetHostByName("127.0.0.1");
        return true;
    }
    int SocketReceive(char *out, int capacity, UdpIpAddress *ip, int *port) override {
        SocketGetLocalIp(ip);
        if (retired) {
            *port = retired;
            retired = 0;
            return RouteClosed;
        }
        if (packets.empty()) return -1;
        auto bytes = packets.front();
        packets.pop_front();
        assert(int(bytes.size()) <= capacity);
        *port = peer->local;
        std::memcpy(out, bytes.data(), bytes.size());
        return int(bytes.size());
    }
    bool SocketSend(const char *data, int n, const UdpIpAddress*, int port) override {
        if (port != peer->local) return false;
        peer->packets.emplace_back(data,data+n);
        return true;
    }
    void SocketSendPortAlive(const char*,int,const UdpIpAddress*,int) override {}
};

struct Capture final : UdpManagerHandler, UdpConnectionHandler {
    UdpConnection *active = nullptr;
    int terminated = 0;
    void OnRoutePacket(UdpConnection*,const uchar*,int) override {}
    void OnConnectRequest(UdpConnection *c) override {
        assert(!active);
        active = c;
        c->AddRef();
        c->SetHandler(this);
    }
    void OnTerminated(UdpConnection *c) override {
        assert(active == c);
        ++terminated;
        active = nullptr;
        c->Release();
    }
};

int main() {
    Wire server(44463), remote(20000);
    server.peer = &remote;
    remote.peer = &server;
    Capture capture;
    UdpManager::Params p;
    p.udpDriver = &server;
    p.handler = &capture;
    p.maxConnections = 1;
    p.noDataTimeout = 600000;
    p.port = server.local;
    p.portRange = 0;
    p.allowPortRemapping = false;
    auto listener = new UdpManager(&p);
    p.handler = nullptr;
    p.udpDriver = &remote;
    for (int i=0; i<2; ++i) {
        p.port = remote.local = 20000+i;
        auto client = new UdpManager(&p);
        auto con = client->EstablishConnection("127.0.0.1",server.local,5000);
        assert(con);
        for (int j=0; j<1000 && con->GetStatus()!=UdpConnection::cStatusConnected; ++j) {
            client->GiveTime();
            listener->GiveTime();
        }
        assert(con->GetStatus()==UdpConnection::cStatusConnected && capture.active);
        server.retired = remote.local-1;
        listener->GiveTime();
        assert(capture.active && capture.terminated==i);
        server.retired = remote.local;
        listener->GiveTime();
        assert(!capture.active && capture.terminated==i+1);
        con->Release();
        client->Release();
        server.packets.clear();
        remote.packets.clear();
    }
    listener->Release();
    std::puts("PASS closed route releases one session and late close leaves replacement connected");
}
