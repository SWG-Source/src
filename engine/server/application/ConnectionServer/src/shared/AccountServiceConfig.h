#pragma once

#include "AccountTimeApi.h"
#include "sharedFoundation/ConfigFile.h"

// Both processes read the same server-only section once during installation.
namespace AccountTimeApi
{
    inline bool installConfig(bool validateStationKey)
    {
        if (!ConfigFile::getSection("AccountService"))
            return true; // Retain the original environment-only adapter.

        auto read = [](char const *key) {
            return ConfigFile::getKeyString("AccountService", key, "");
        };
        return configure(read("enabled"), read("endpoint"), read("galaxy"), read("apiKey"), validateStationKey);
    }
}
