// Run only against a disposable stack with station 42 (pilot) created 90 days ago.
#include "../../engine/server/application/ConnectionServer/src/shared/AccountTimeApi.h"
#include <cassert>
#include <chrono>
#include <iostream>
#include <thread>

int main()
{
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
    std::cout << "Native time lookup and rejection checks passed\n";
}
