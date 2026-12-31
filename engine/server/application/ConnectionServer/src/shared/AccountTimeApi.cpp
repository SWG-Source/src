#include "AccountTimeApi.h"

#include <curl/curl.h>
#include <cstdlib>
#include <cstdio>
#include <map>
#include <memory>
#include <sstream>
#include <utility>

namespace
{
    struct Settings
    {
        bool configured = false;
        bool active = false;
        std::string endpoint;
        std::string galaxy;
        std::string key;
        bool secure = false;
        std::string ca;
    };

    Settings settings;

    struct Request
    {
        CURL *easy = curl_easy_init();
        curl_slist *headers = nullptr;
        void const *owner = nullptr;
        AccountTimeApi::Callback callback;
        bool noContent = false;
        AccountTimeApi::Admission *admission = nullptr;
        std::string response;

        ~Request()
        {
            if (easy) curl_easy_cleanup(easy);
            curl_slist_free_all(headers);
        }

        bool add(std::string const &header)
        {
            auto *next = curl_slist_append(headers, header.c_str());
            if (!next) return false;
            headers = next;
            return true;
        }
    };

    struct Queue
    {
        CURLM *multi = curl_multi_init();
        std::map<CURL *, std::unique_ptr<Request>> requests;
        ~Queue()
        {
            for (auto const &item : requests)
                curl_multi_remove_handle(multi, item.first);
            if (multi) curl_multi_cleanup(multi);
        }
    };

    Queue &queue()
    {
        static Queue instance;
        return instance;
    }

    size_t receive(char *data, size_t size, size_t count, void *handle)
    {
        auto &body = static_cast<Request *>(handle)->response;
        size_t const length = size * count;
        if (length > 128 - body.size()) return 0;
        body.append(data, length);
        return length;
    }

    bool submit(void const *owner, unsigned int station, std::string const &login, AccountTimeApi::Callback callback,
                std::string const &path = "/time", AccountTimeApi::Admission *admission = nullptr,
                std::string const &token = {}, std::string const &character = {}, std::string const &gameCode = {})
    {
        if (!AccountTimeApi::enabled()) return false;
        auto const *base = settings.configured ? settings.endpoint.c_str() : std::getenv("SWG_ACCOUNT_TIME_URL");
        auto const *key = settings.configured ? settings.key.c_str() : std::getenv("SWG_ACCOUNT_GAME_KEY");
        auto const *galaxy = settings.configured ? settings.galaxy.c_str() : std::getenv("SWG_ACCOUNT_GALAXY");
        if (!base || !key || !galaxy || !*galaxy || std::string(key).size() < 32 ||
            std::string(key).find_first_of("\r\n") != std::string::npos ||
            std::string(galaxy).find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != std::string::npos)
            return false;
        std::string const origin(base);
        if (origin.compare(0, 8, "https://") != 0 && origin.compare(0, 7, "http://") != 0)
            return false;
        auto &q = queue();
        if (!q.multi || q.requests.size() >= 128) return false;
        auto request = std::make_unique<Request>();
        CURL *easy = request->easy;
        if (!easy || !request->add(std::string("Authorization: Bearer ") + key) ||
            !request->add("Accept: text/plain")) return false;
        if (owner && token.empty() && (login.empty() || login.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789") != std::string::npos ||
            !request->add("X-SWG-Login: " + login))) return false;
        if (!gameCode.empty() && !request->add("X-SWG-Game-Code: " + gameCode)) return false;
        if (!token.empty() && !request->add("X-SWG-Session: " + token)) return false;
        if (!character.empty() && !request->add("X-SWG-Character: " + character)) return false;
        request->noContent = path != "/time" && path != "/admit";
        request->admission = admission;
        request->owner = owner;
        request->callback = std::move(callback);
        std::string const url = origin + "/api/v1/game/" + galaxy + "/accounts/" +
            std::to_string(station) + path;
        const char* clientPem = settings.secure ? std::getenv("SWG_ACCOUNT_CLIENT_PEM") : nullptr;
        if (curl_easy_setopt(easy, CURLOPT_URL, url.c_str()) ||
            (clientPem && curl_easy_setopt(easy, CURLOPT_SSLCERT, clientPem)) ||
            (settings.secure && !settings.ca.empty() && curl_easy_setopt(easy, CURLOPT_CAINFO, settings.ca.c_str())) ||
            curl_easy_setopt(easy, CURLOPT_HTTPHEADER, request->headers) ||
            curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L) ||
            curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, 1000L) ||
            curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, 3000L) ||
            curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, receive) ||
            curl_easy_setopt(easy, CURLOPT_WRITEDATA, request.get()) ||
            (path != "/time" && curl_easy_setopt(easy, CURLOPT_POSTFIELDS, "")) ||
            curl_multi_add_handle(q.multi, easy) != CURLM_OK) return false;
        q.requests.emplace(easy, std::move(request));
        return true;
    }
}

bool AccountTimeApi::configure(std::string const &enabledValue, std::string endpoint,
                               std::string const &galaxy, std::string const &key, bool validateStationKey, std::string const &transport, std::string const &ca)
{
    bool const secure = transport == "required";
    if (!secure && !transport.empty() && transport != "legacy") return false;
#if !defined(SWG_DATAGRAM_DRIVER)
    if (secure) return false;
#endif
    if (secure && (endpoint.compare(0, 8, "https://") != 0 ||
                   enabledValue == "0" || enabledValue == "false")) return false;
    if (enabledValue == "false" || enabledValue == "0")
    {
        settings = {true, false, {}, {}, {}};
        return true;
    }
    if ((enabledValue != "true" && enabledValue != "1") || validateStationKey ||
        galaxy.empty() || galaxy.size() > 64 ||
        galaxy.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != std::string::npos ||
        key.size() < 32 || key.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~+/=") != std::string::npos)
        return false;

    if (!endpoint.empty() && endpoint.back() == '/') endpoint.pop_back();
    auto const prefix = endpoint.compare(0, 8, "https://") == 0 ? 8u :
                        endpoint.compare(0, 7, "http://") == 0 ? 7u : 0u;
    if (!prefix || endpoint.size() <= prefix || endpoint.find_first_of("/?#@\\ \t\r\n", prefix) != std::string::npos)
        return false;
    std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> parsed(curl_url(), curl_url_cleanup);
    if (!parsed || curl_url_set(parsed.get(), CURLUPART_URL, endpoint.c_str(), 0) != CURLUE_OK)
        return false;

    settings = {true, true, std::move(endpoint), galaxy, key, secure, ca};
    return true;
}

bool AccountTimeApi::requiresTransport()
{
    return settings.secure;
}

bool AccountTimeApi::checkTransport(void const *owner, unsigned int station, std::string const &login, Callback callback)
{
    return requiresTransport() && owner && station && validLogin(login) && callback && !pending(owner) &&
        submit(owner, station, login, std::move(callback), "/transport-check");
}

bool AccountTimeApi::enabled()
{
    return settings.configured ? settings.active : std::getenv("SWG_ACCOUNT_TIME_URL") != nullptr;
}

bool AccountTimeApi::shouldResolve(bool externalAuth)
{
    if (externalAuth || requiresTransport()) return false;
    if (settings.configured) return settings.active;
    auto const *mode = std::getenv("SWG_ACCOUNT_PROVISIONING");
    return mode && std::string(mode) != "off";
}

bool AccountTimeApi::pending(void const *owner)
{
    if (!enabled()) return false;
    for (auto const &item : queue().requests)
        if (item.second->owner == owner) return true;
    return false;
}

void AccountTimeApi::cancel(void const *owner)
{
    if (!enabled()) return;
    auto &q = queue();
    for (auto &item : q.requests)
        if (item.second->owner == owner)
        {
            curl_multi_remove_handle(q.multi, item.first);
            q.requests.erase(item.first);
            return;
        }
}

bool AccountTimeApi::lookup(void const *owner, unsigned int station, std::string const &login, Callback callback)
{
    return owner && callback && !pending(owner) && submit(owner, station, login, std::move(callback));
}

bool AccountTimeApi::resolve(void const *owner, unsigned int station, std::string const &login, Callback callback,
                             std::string const &gameCode)
{
    // Never forward a regular password to the account service.
    if (requiresTransport()) return false;
    if (!gameCode.empty() && (gameCode.size() != 16 || gameCode.compare(0, 3, "SWG") != 0 ||
        gameCode.find_first_not_of("ABCDEFGHJKLMNPQRSTUVWXYZ23456789", 3) != std::string::npos)) return false;
    if (!settings.configured)
    {
        auto const *mode = std::getenv("SWG_ACCOUNT_PROVISIONING");
        if (!mode || std::string(mode) != "passthrough") return false;
    }
    return owner && callback && !pending(owner) && submit(owner, station, login, std::move(callback), "/resolve", nullptr, {}, {}, gameCode);
}

bool AccountTimeApi::admit(void const *owner, unsigned int station, std::string const &login,
                           Admission &admission, Callback callback)
{
    if (!settings.configured) return lookup(owner, station, login, std::move(callback));
    return owner && callback && !pending(owner) &&
        submit(owner, station, login, std::move(callback), "/admit", &admission);
}

bool AccountTimeApi::session(void const *owner, unsigned int station, Admission const &admission,
                             Action action, Callback callback, std::string const &character)
{
    if (admission.token.size() != 32 ||
        admission.token.find_first_not_of("0123456789abcdef") != std::string::npos) return false;
    if (action != Action::Release && (!owner || !callback || pending(owner))) return false;
    std::string path;
    switch (action)
    {
        case Action::Activate:
            if (character.empty() || character.find_first_not_of("0123456789") != std::string::npos) return false;
            path = "/session/activate";
            break;
        case Action::Renew: path = "/session/renew"; break;
        case Action::Release: path = "/session/release"; break;
        case Action::Create: path = "/session/create"; break;
        default: return false;
    }
    return submit(owner, station, "", std::move(callback), path, nullptr, admission.token, character);
}

bool AccountTimeApi::notifyLogin(unsigned int station)
{
    return submit(nullptr, station, "", {}, "/gameplay-login");
}

void AccountTimeApi::update()
{
    if (!enabled()) return;
    auto &q = queue();
    if (q.requests.empty()) return;
    int running = 0;
    if (curl_multi_perform(q.multi, &running) != CURLM_OK)
    {
        auto failed = std::move(q.requests);
        for (auto &item : failed)
        {
            curl_multi_remove_handle(q.multi, item.first);
            if (item.second->callback) item.second->callback(false, {});
        }
        return;
    }
    int remaining = 0;
    while (auto *message = curl_multi_info_read(q.multi, &remaining))
    {
        if (message->msg != CURLMSG_DONE) continue;
        auto *easy = message->easy_handle;
        auto request = std::move(q.requests.at(easy));
        q.requests.erase(easy);
        long status = 0;
        curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status);
        auto const messageResult = message->data.result;
        bool ok = messageResult == CURLE_OK && status == 200;
        curl_multi_remove_handle(q.multi, easy);
        if (!request->callback)
        {
            if (status != 204 || messageResult != CURLE_OK)
                std::fprintf(stderr, "Account time login notification failed (HTTP %ld)\n", status);
            continue;
        }
        if (request->noContent)
        {
            request->callback(status == 204 && messageResult == CURLE_OK, {});
            continue;
        }
        Days days{};
        std::istringstream body(request->response);
        for (auto &d : days)
            if (!(body >> d) || d > 4000000) ok = false;
        body >> std::ws;
        if (ok && request->admission && !body.eof())
        {
            std::string token;
            int allowed = -1;
            if (!(body >> token >> allowed) || token.size() != 32 ||
                token.find_first_not_of("0123456789abcdef") != std::string::npos ||
                (allowed != 0 && allowed != 1)) ok = false;
            body >> std::ws;
            if (ok && body.eof()) *request->admission = {token, allowed == 1};
        }
        request->callback(ok && body.eof(), days);
    }
}
