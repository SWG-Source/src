#include "../../engine/server/application/ConnectionServer/src/shared/AccountTimeApi.h"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <thread>

int main()
{
    using namespace AccountTimeApi;
    std::string const key(64, 'a');
    unsetenv("SWG_ACCOUNT_TIME_URL");
    unsetenv("SWG_ACCOUNT_PROVISIONING");
    assert(!enabled() && !shouldResolve(false));

    setenv("SWG_ACCOUNT_TIME_URL", "http://example.invalid", 1);
    assert(enabled() && !shouldResolve(false));
    setenv("SWG_ACCOUNT_PROVISIONING", "passthrough", 1);
    assert(shouldResolve(false) && !shouldResolve(true));

    assert(configure("false", "", "", "", true));
    assert(!enabled() && !shouldResolve(false) && !notifyLogin(42));
    assert(!configure("typo", "https://example.org", "kuat", key, false));
    assert(!configure("true", "https://example.org", "kuat", key, true));
    assert(!configure("true", "https://example.org", "kuat", "short", false));
    assert(!configure("true", "https://example.org", "bad/name", key, false));
    for (auto endpoint : {"", "http://", "http://host:99999", "ftp://host", "https://host/path",
                          "https://user@host", "https://host?x", "https://host#x"})
        assert(!configure("true", endpoint, "kuat", key, false));

    char name[16] = "alice";
    assert(matchesTransport(42, name, 42, "alice"));
    assert(!matchesTransport(42, name, 43, "alice"));
    assert(!matchesTransport(42, name, 42, "pilot"));
    assert(!matchesTransport(0, name, 0, "alice"));
    name[15] = 'x';
    assert(!matchesTransport(42, name, 42, "alice"));

    assert(!configure("true", "https://example.org", "kuat", key, false, "typo"));
    assert(!configure("false", "", "", "", false, "required"));
    assert(!configure("true", "http://example.org", "kuat", key, false, "required"));
    assert(!configure("true", "https://example.org", "kuat", key, true, "required"));
#if defined(SWG_DATAGRAM_DRIVER)
    assert(configure("true", "https://example.org", "kuat", key, false, "required"));
    assert(requiresTransport() && !shouldResolve(false));
    assert(!resolve(name, 42, "alice", [](bool, Days) { assert(false); }));
#else
    assert(!configure("true", "https://example.org", "kuat", key, false, "required"));
#endif
    assert(configure("true", "http://example.org", "kuat", key, false, "legacy"));
    assert(!requiresTransport() && !checkTransport(&name, 42, "alice", [](bool, Days) { assert(false); }));

    setenv("SWG_ACCOUNT_PROVISIONING", "off", 1);
    assert(configure("true", "https://accounts.example.org/", "kuat", key, false));
    assert(enabled() && shouldResolve(false) && !shouldResolve(true));

    // Closed loopback port: a failed request must never authorize a login.
    assert(configure("1", "http://127.0.0.1:1", "kuat", key, false));
    bool rejected = false;
    assert(resolve(&rejected, 42, "pilot", [&](bool ok, Days) { rejected = !ok; }));
    for (int i = 0; i < 500 && pending(&rejected); ++i)
    {
        update();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(rejected && !pending(&rejected));
}
