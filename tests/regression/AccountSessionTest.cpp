// Run only against disposable accounts with limits enabled and pilot/42 below the cap.
#include "../../engine/server/application/ConnectionServer/src/shared/AccountTimeApi.h"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

int main(int argc, char **argv)
{
    using namespace AccountTimeApi;
    auto key = std::getenv("SWG_ACCOUNT_GAME_KEY");
    assert(argc == 2 && key && configure("true", argv[1], "kuat", key, false));
    Admission sessions[5];
    auto wait = [](Admission *entry)
    {
        for (int i = 0; i < 500 && pending(entry); ++i)
        {
            update();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        assert(!pending(entry));
    };
    auto open = [&](int index, bool expected)
    {
        auto &entry = sessions[index];
        bool done = false;
        assert(admit(&entry, 42, "pilot", entry, [&](bool ok, Days) {
            assert(ok == expected);
            if (ok) assert(entry.token.size() == 32 && entry.canCreate);
            done = true;
        }));
        wait(&entry);
        assert(done);
    };
    auto act = [&](int index, Action action, bool expected, std::string character = "")
    {
        auto &entry = sessions[index];
        bool done = false;
        assert(session(&entry, 42, entry, action, [&](bool ok, Days) {
            assert(ok == expected);
            done = true;
        }, character));
        wait(&entry);
        assert(done);
    };

    open(0, true);
    open(1, false);
    act(0, Action::Create, true);
    act(0, Action::Activate, true, "1");
    for (int i = 1; i < 4; ++i)
    {
        open(i, true);
        act(i, Action::Activate, false, "1");
        act(i, Action::Activate, true, std::to_string(i+1));
    }
    open(4, false);
    act(0, Action::Renew, true);
    act(0, Action::Release, true);
    open(4, true);
    act(4, Action::Activate, true, "1");
    act(0, Action::Release, false);
    for (int i = 1; i < 5; ++i) act(i, Action::Release, true);
    std::cout << "Native admission, creation, concurrent play, duplicate rejection and release passed\n";
}
