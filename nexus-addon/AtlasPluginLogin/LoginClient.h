#pragma once

#include <chrono>
#include <future>
#include <stop_token>
#include <string>
#include <string_view>

namespace atlas::login {
struct Status {
    std::string state = "offline";
    std::string nickname;
    std::string uid;
    bool canPublish = false;
    bool supportsSharing = false;
    std::string userCode;
};

struct Publication {
    std::string state = "retry";
    std::string title;
    std::string url;
};

Publication PublishAppearance(std::string_view body, std::stop_token stop);

class LoginClient {
public:
    void Poll();
    void Command(const char* action);
    void Stop();
    const Status& Current() const { return status_; }

private:
    Status status_;
    std::string queued_;
    std::future<Status> work_;
    std::chrono::steady_clock::time_point next_{};
};
}
