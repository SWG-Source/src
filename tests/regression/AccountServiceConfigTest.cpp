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
