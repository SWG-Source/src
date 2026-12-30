#pragma once

#include <array>
#include <functional>
#include <string>

// Driven exclusively by the calling server event loop. Owners cancel pending
// lookups before destruction. Login notifications hold no client references.
namespace AccountTimeApi
{
    using Days = std::array<unsigned int, 4>;
    using Callback = std::function<void(bool, Days)>;
    // Startup only. A native section supersedes the environment-only adapter.
    bool configure(std::string const &enabledValue, std::string endpoint, std::string const &galaxy,
                   std::string const &key, bool validateStationKey, std::string const &transport = {}, std::string const &ca = {});
    bool requiresTransport();
    inline bool validLogin(std::string const &login)
    {
        return login.size() >= 3 && login.size() <= 15 && login.front() >= 'a' && login.front() <= 'z' &&
            login.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789") == std::string::npos;
    }
    inline bool matchesTransport(unsigned int station, char const (&name)[16], unsigned int expected,
                                 std::string const &login)
    {
        return station && station == expected && name[15] == 0 && validLogin(login) && login == name;
    }
    bool checkTransport(void const *owner, unsigned int station, std::string const &login, Callback callback);
    bool enabled();
    bool shouldResolve(bool externalAuth);
    bool pending(void const *owner);
    void cancel(void const *owner);
    bool lookup(void const *owner, unsigned int station, std::string const &login, Callback callback);
    bool resolve(void const *owner, unsigned int station, std::string const &login, Callback callback,
                 std::string const &gameCode = {});
    struct Admission
    {
        std::string token;
        bool canCreate = true;
    };
    bool admit(void const *owner, unsigned int station, std::string const &login, Admission &admission, Callback callback);
    enum class Action { Create, Activate, Renew, Release };
    bool session(void const *owner, unsigned int station, Admission const &admission, Action action,
                 Callback callback = {}, std::string const &character = {});
    bool notifyLogin(unsigned int station);
    void update();
}
