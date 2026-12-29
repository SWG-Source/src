// Run only against a disposable stack with station 42 (pilot) created 90 days ago.
#include "../../engine/server/application/ConnectionServer/src/shared/AccountTimeApi.h"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

int main(int argc, char **argv)
{
    if (argc == 2)
    {
        auto const *key = std::getenv("SWG_ACCOUNT_GAME_KEY");
        assert(key && AccountTimeApi::configure("true", argv[1], "kuat", key, false));
    }
    else
        assert(argc == 1);
    using namespace AccountTimeApi;
    int owner[4]{};
    int finished = 0;
    assert(enabled());
    assert(lookup(owner, 42, "pilot", [&](bool ok, Days days) {
        assert(ok && days == Days({90, 90, 0, 0}));
        assert(notifyLogin(42));
        ++finished;
    }));
    assert(!lookup(owner, 42, "pilot", [](bool, Days) { assert(false); }));
    auto denied = [&](bool ok, Days) { assert(!ok); ++finished; };
    assert(lookup(owner + 1, 42, "other", denied));
    assert(lookup(owner + 2, 43, "pilot", denied));
    assert(lookup(owner + 3, 42, "pilot", [](bool, Days) { assert(false); }));
    cancel(owner + 3);
    assert(!pending(owner + 3));
    for (int tick = 0; tick < 500; ++tick)
    {
        update();
        if (finished == 3 && !pending(nullptr)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(finished == 3 && !pending(nullptr));
    bool resolved = false;
    assert(resolve(owner, 1603943322u, "alice", [&](bool ok, Days) { resolved = ok; }));
    for (int i = 0; i < 500 && pending(owner); ++i)
    {
        update();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(resolved);
    // The same Station ID and login can reconnect without a duplicate account.
    resolved = false;
    assert(resolve(owner, 1603943322u, "alice", [&](bool ok, Days) { resolved = ok; }));
    for (int i = 0; i < 500 && pending(owner); ++i)
    {
        update();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(resolved);
    bool confirmed = false;
    assert(lookup(owner, 1603943322u, "alice", [&](bool ok, Days days) {
        confirmed = ok && days == Days({});
    }));
    assert(resolve(owner + 1, 1603943322u, "other", denied));
    for (int i = 0; i < 500 && (pending(owner) || pending(owner + 1)); ++i)
    {
        update();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(finished == 4 && confirmed);
    std::cout << "Native provisioning, repeat login, time lookup and rejection checks passed\n";
}
