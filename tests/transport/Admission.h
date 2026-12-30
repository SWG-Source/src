#pragma once
#ifndef _WIN32
#include <curl/curl.h>
#endif
#include <cstdlib>

// One admission exchange on a server-initiated reliable bidirectional stream.
// Fixed widths: 64 hex challenge -> 64 hex ticket -> single success byte.
// Only the callback appends input. The manager thread owns the send buffers.
struct Admission {
    struct Send {
        std::string bytes;
        QUIC_BUFFER buffer{};
    } first, last;
    const QUIC_API_TABLE* api = nullptr;
    HQUIC stream = nullptr;
    std::mutex lock;
    std::string input;
    bool failed = false, closing = false, finished = false;
    bool initiator = false;
    std::atomic<bool> admitted{false};
    SwgDatagramDriver::Login identity{};
    bool claimed = false;

    static QUIC_STATUS QUIC_API receive(HQUIC, void* context, QUIC_STREAM_EVENT* event) {
        auto& self = *static_cast<Admission*>(context);
        std::lock_guard<std::mutex> guard(self.lock);
        switch (event->Type) {
        case QUIC_STREAM_EVENT_RECEIVE: {
            auto& part = event->RECEIVE;
            const auto maximum = self.initiator ? 64u : 65u;
            if (part.AbsoluteOffset != self.input.size() || part.TotalBufferLength > maximum - self.input.size()) {
                self.failed = true;
                break;
            }
            for (uint32_t i = 0; i < part.BufferCount; ++i)
                self.input.append(reinterpret_cast<const char*>(part.Buffers[i].Buffer), part.Buffers[i].Length);
            break;
        }
        case QUIC_STREAM_EVENT_PEER_SEND_SHUTDOWN: self.finished = true; break;
        case QUIC_STREAM_EVENT_PEER_SEND_ABORTED:
        case QUIC_STREAM_EVENT_PEER_RECEIVE_ABORTED: self.failed = true; break;
        default: break;
        }
        return QUIC_STATUS_SUCCESS;
    }

    QUIC_STATUS accept(HQUIC incoming) {
        std::lock_guard<std::mutex> guard(lock);
        if (closing || stream || initiator) return QUIC_STATUS_INVALID_STATE;
        stream = incoming;
        api->SetCallbackHandler(stream, reinterpret_cast<void*>(receive), this);
        return QUIC_STATUS_SUCCESS;
    }

    void close() {
        HQUIC handle;
        {
            std::lock_guard<std::mutex> guard(lock);
            closing = true;
            handle = stream;
        }
        if (handle) api->StreamClose(handle);
    }

    void send(Send& storage, std::string value, QUIC_SEND_FLAGS flags) {
        storage.bytes = std::move(value);
        storage.buffer = {uint32_t(storage.bytes.size()), reinterpret_cast<uint8_t*>(storage.bytes.data())};
        requireStatus(api->StreamSend(stream, &storage.buffer, 1, flags, nullptr), "control send");
    }

    std::string read(size_t length, bool final) {
        auto deadline = ClockType::now() + 10s;
        while (ClockType::now() < deadline) {
            {
                std::lock_guard<std::mutex> guard(lock);
                check(!failed && input.size() <= length, "invalid control frame");
                if (input.size() == length && finished == final) return input;
                check(!finished, "short control frame");
            }
            std::this_thread::sleep_for(1ms);
        }
        throw std::runtime_error("admission timed out");
    }

    static bool valid(const std::string& value) {
        return value.size() == 64 && value.find_first_not_of("0123456789ABCDEF") == std::string::npos;
    }

#ifdef _WIN32
    void exchange(HQUIC) {
        // Only run under the desktop harness, which supplies anonymous pipes.
        check(GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_PIPE &&
              GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_PIPE, "desktop pipes required");
        auto challenge = read(64, false);
        check(valid(challenge), "challenge format");
        std::printf("CHALLENGE %s\n", challenge.c_str());
        std::fflush(stdout);
        char line[67]{};
        check(std::fgets(line, sizeof(line), stdin) != nullptr, "desktop disconnected");
        std::string ticket(line, std::strcspn(line, "\r\n"));
        check(valid(ticket), "ticket format");
        send(first, ticket, QUIC_SEND_FLAG_FIN);
        check(read(65, true) == challenge + "Y", "admission denied");
        admitted = true;
    }
#else
    static size_t collect(char* data, size_t width, size_t count, void* context) {
        auto& result = *static_cast<std::string*>(context);
        if (width * count > 128 - result.size()) return 0;
        result.append(data, width * count);
        return width * count;
    }

    // Runs only inside the disposable account API network namespace.
    static std::string post(const char* path, const std::string& body, long expected) {
        const char* key = std::getenv("PROBE_LISTENER_KEY");
        check(key && valid(key), "missing listener key");
        std::string header = std::string("Authorization: Bearer ") + key;
        std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(
            curl_slist_append(nullptr, header.c_str()), curl_slist_free_all);
        std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> request(curl_easy_init(), curl_easy_cleanup);
        check(request && headers, "curl init");
        std::string result;
        std::string url = std::string("http://127.0.0.1:8080/player/native/admission/") + path;
        auto handle = request.get();
        curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
        curl_easy_setopt(handle, CURLOPT_PROXY, "");
        curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers.get());
        curl_easy_setopt(handle, CURLOPT_POSTFIELDS, body.c_str());
        curl_easy_setopt(handle, CURLOPT_TIMEOUT_MS, 3000L);
        curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, collect);
        curl_easy_setopt(handle, CURLOPT_WRITEDATA, &result);
        long status = 0;
        check(curl_easy_perform(handle) == CURLE_OK, "admission API unavailable");
        curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
        check(status == expected, "unexpected admission API status");
        return result;
    }

    void exchange(HQUIC connection) {
        auto challenge = post("begin", "", 200);
        check(valid(challenge), "invalid API response");
        requireStatus(api->StreamOpen(connection, QUIC_STREAM_OPEN_FLAG_NONE, receive, this, &stream), "open control");
        send(first, challenge, QUIC_SEND_FLAG_START);
        auto ticket = read(64, true);
        check(valid(ticket), "invalid ticket");
        auto other = post("begin", "", 200);
        check(valid(other) && other != challenge, "challenge reuse");
        post("redeem", other + ticket, 403);
        auto identity = post("redeem", challenge + ticket, 200);
        check(identity == "1603943322 alice", "wrong test account");
        // Keep the authenticated fixture result on this connection alone.
        auto split = identity.find(' ');
        this->identity.stationId = unsigned(std::stoul(identity.substr(0, split)));
        auto login = identity.substr(split + 1);
        check(login.size() < sizeof(this->identity.name), "login too long");
        std::memcpy(this->identity.name, login.c_str(), login.size() + 1);
        post("redeem", challenge + ticket, 403);
        admitted = true;
        send(last, "Y", QUIC_SEND_FLAG_FIN);
        std::puts("PASS authenticated fixture, mismatch and replay denied");
    }
#endif
};
