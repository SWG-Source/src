// Disposable Keycloak test only. Read the game code from stdin, never command arguments.
#include "../../engine/server/application/ConnectionServer/src/shared/AccountTimeApi.h"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

int main(int argc, char **argv)
{
    using namespace AccountTimeApi;
    auto const *key = std::getenv("SWG_ACCOUNT_GAME_KEY");
    assert(argc == 2 && key && configure("true", argv[1], "kuat", key, false));
    std::string code;
    assert(std::cin >> code);
    int owner{};
    assert(!resolve(&owner, 1603943322u, "alice", [](bool, Days) {}, "ordinary-password"));
    for (bool expected : {true, false})
    {
        bool done = false;
        assert(resolve(&owner, 1603943322u, "alice", [&](bool ok, Days) {
            assert(ok == expected);
            done = true;
        }, code));
        for (int i = 0; i < 500 && !done; ++i)
        {
            update();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        assert(done);
    }
    std::cout << "Native game code accepted once and replay denied\n";
}
