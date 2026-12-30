#pragma once
#include "AccountServiceConfig.h"
#include "UdpLibrary.h"
#include <memory>

SwgDatagramDriver* openSwgListener(bool, int, const char*, const char*, const char*, const char*, const char*);

namespace AccountTimeApi
{
    // Keep the driver alive through network manager teardown.
    inline std::unique_ptr<SwgDatagramDriver> listen(bool world, unsigned short port)
    {
        auto field = [](char const* name) {
            return ConfigFile::getKeyString("AccountService", name, "");
        };
        std::string origin(field("endpoint"));
        if (!origin.empty() && origin.back() == '/') origin.pop_back();
        auto* driver = openSwgListener(world, port, field("quicAuthority"), field("quicCertificate"),
            field("quicPrivateKey"), origin.c_str(), field(world ? "quicWorldKey" : "quicLoginKey"));
        requireStartup(driver != nullptr, "Cannot open authenticated QUIC listener");
        return std::unique_ptr<SwgDatagramDriver>(driver);
    }
}
