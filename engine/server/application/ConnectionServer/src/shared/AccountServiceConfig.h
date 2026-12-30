#pragma once

#include "AccountTimeApi.h"
#include <cstdio>
#include <cstdlib>
#include "sharedFoundation/ConfigFile.h"

// Both processes read the same server-only section once during installation.
namespace AccountTimeApi
{
    // This is an operator configuration error, not an engine crash. Do not
    // invoke the fatal crash reporter or generate a dump of server secrets.
    inline void requireStartup(bool valid, char const *reason)
    {
        if (valid) return;
        std::fprintf(stderr, "[AccountService] %s\n", reason);
        std::fflush(stderr);
        std::_Exit(EXIT_FAILURE);
    }

    inline bool installConfig(bool validateStationKey)
    {
        if (!ConfigFile::getSection("AccountService"))
            return true; // Retain the original environment-only adapter.

        auto read = [](char const *key) {
            return ConfigFile::getKeyString("AccountService", key, "");
        };
        return configure(read("enabled"), read("endpoint"), read("galaxy"), read("apiKey"), validateStationKey, read("authenticationMode"), read("quicAuthority"));
    }
}
