#pragma once

#include "Protocol.h"
#include "LoginClient.h"

#include <stop_token>
#include <functional>

namespace atlas::login {
struct Session {
    std::string access;
    std::string refresh;
    ULONGLONG accessUntil = 0;
    bool canPublish = false;
};

struct OAuthResult {
    std::string state = "offline";
    Session session;
    std::string uid;
    std::string nickname;
};

std::string RandomInstallation();
OAuthResult Authorize(const std::string& installation, std::stop_token stop, bool sharing,
    const std::function<void(std::string)>& displayCode);
OAuthResult Refresh(const std::string& refresh);
OAuthResult Verify(Session session);
bool Revoke(const std::string& refresh);
Publication SubmitAppearance(const std::string& body, const std::string& access);
}
