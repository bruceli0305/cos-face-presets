#include "OAuth.h"

#include <objbase.h>
#include <winhttp.h>
#include <winrt/Windows.Data.Json.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <mutex>


namespace atlas::login {
namespace {
using winrt::Windows::Data::Json::JsonObject;

struct HttpHandle {
    HINTERNET value = nullptr;
    ~HttpHandle() { if (value) WinHttpCloseHandle(value); }
};

struct HttpReply {
    DWORD status = 0;
    std::string text;
    bool possibleDelivery = false;
};

std::string Encode(std::string_view value)
{
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string encoded;
    for (const auto ch : value) {
        const auto byte = static_cast<unsigned char>(ch);
        if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9')
            || byte == '-' || byte == '_' || byte == '~' || byte == '.') encoded.push_back(ch);
        else {
            encoded.push_back('%');
            encoded.push_back(hex[byte >> 4]);
            encoded.push_back(hex[byte & 15]);
        }
    }
    return encoded;
}

bool ValidSecret(std::string_view value)
{
    return value.size() == 43 && value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == std::string_view::npos;
}

bool HasToken(std::string_view value, std::string_view prefix)
{
    return value.starts_with(prefix) && ValidSecret(value.substr(prefix.size()));
}

HttpReply Request(const wchar_t* method, const wchar_t* path, const std::string& body = {},
    const std::string& access = {}, bool json = false)
{
    const HttpHandle session{ WinHttpOpen(L"CoS Atlas Plugin Login/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0) };
    if (!session.value || !WinHttpSetTimeouts(session.value, 2500, 2500, json ? 5000 : 2500, json ? 8000 : 3500)) return {};
    const HttpHandle connection{ WinHttpConnect(session.value, siteHost, sitePort, 0) };
    if (!connection.value) return {};
    const HttpHandle request{ WinHttpOpenRequest(connection.value, method, path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, useTls ? WINHTTP_FLAG_SECURE : 0) };
    if (!request.value) return {};
    DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES;
    if (!WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled))) return {};
    std::wstring headers;
    if (!body.empty()) headers = json ? L"Content-Type: application/json\r\n" : L"Content-Type: application/x-www-form-urlencoded\r\n";
    if (!access.empty()) headers += L"Authorization: Bearer " + std::wstring(access.begin(), access.end()) + L"\r\n";
    const auto size = static_cast<DWORD>(body.size());
    if (!WinHttpSendRequest(request.value, headers.empty() ? nullptr : headers.c_str(), static_cast<DWORD>(headers.size()),
        body.empty() ? nullptr : const_cast<char*>(body.data()), size, size, 0)) {
        const auto error = GetLastError();
        return { 0, {}, error != ERROR_WINHTTP_CANNOT_CONNECT && error != ERROR_WINHTTP_NAME_NOT_RESOLVED };
    }
    if (!WinHttpReceiveResponse(request.value, nullptr)) return { 0, {}, true };
    HttpReply reply;
    reply.possibleDelivery = true;
    DWORD statusSize = sizeof(reply.status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &reply.status, &statusSize, WINHTTP_NO_HEADER_INDEX)) return { 0, {}, true };
    char part[2048];
    DWORD read = 0;
    do {
        if (!WinHttpReadData(request.value, part, sizeof(part), &read) || reply.text.size() + read > maxFrame * 2) return { 0, {}, true };
        reply.text.append(part, read);
    } while (read);
    return reply;
}

std::string Text(const JsonObject& message, const wchar_t* key)
{
    return winrt::to_string(message.GetNamedString(key, L""));
}

OAuthResult TokenResponse(const HttpReply& reply)
{
    if (reply.status == 0 || reply.status == 429 || reply.status >= 500) return {};
    try {
        const auto json = JsonObject::Parse(winrt::to_hstring(reply.text));
        if (reply.status == 400 && Text(json, L"error") == "invalid_grant") {
            return { Text(json, L"reason") == "grant_revoked" ? "revoked" : "required", {}, {}, {} };
        }
        if (reply.status != 200) return {};
        const auto expires = json.GetNamedNumber(L"expires_in", 0);
        auto access = Text(json, L"access_token");
        auto refresh = Text(json, L"refresh_token");
        const auto scope = Text(json, L"scope");
        if (expires <= 0 || expires > 600 || Text(json, L"token_type") != "Bearer" || (scope != "profile:read" && scope != publishScope)
            || !HasToken(access, "access_") || !HasToken(refresh, "refresh_")) return {};
        return { "verifying", { std::move(access), std::move(refresh), GetTickCount64() + static_cast<ULONGLONG>(expires * 1000),
            scope == publishScope }, {}, {} };
    } catch (...) { return {}; }
}


}

std::string RandomInstallation()
{
    GUID id{};
    wchar_t value[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, value, static_cast<int>(std::size(value)))) return {};
    auto text = winrt::to_string(std::wstring_view(value + 1, 36));
    for (auto& ch : text) if (ch >= 'A' && ch <= 'F') ch = static_cast<char>(ch - 'A' + 'a');
    return text;
}

OAuthResult Authorize(const std::string& installation, std::stop_token stop, bool sharing,
    const std::function<void(std::string)>& displayCode)
{
    if (stop.stop_requested() || installation.empty()) return { "canceled", {}, {}, {} };
    const auto form = std::string("client_id=") + clientId + "&scope=" + Encode(sharing ? publishScope : "profile:read")
        + "&installation_id=" + Encode(installation) + "&device_name=" + Encode("Windows · CoS Face Presets");
    const auto reply = Request(L"POST", L"/oauth/device/code", form);
    if (reply.status != 200) return {};
    try {
        const auto json = JsonObject::Parse(winrt::to_hstring(reply.text));
        const auto deviceCode = Text(json, L"device_code");
        const auto userCode = Text(json, L"user_code");
        const auto interval = json.GetNamedNumber(L"interval", 0);
        const auto expires = json.GetNamedNumber(L"expires_in", 0);
        if (!HasToken(deviceCode, "device_") || !ValidUserCode(userCode) || !(interval >= 5 && interval <= 60)
            || !(expires > 0 && expires <= 600) || std::floor(interval) != interval || std::floor(expires) != expires) return {};
        displayCode(userCode);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(static_cast<int>(expires));
        auto delay = static_cast<int>(interval);
        const auto deviceForm = std::string("client_id=") + clientId + "&device_code=" + deviceCode;
        const auto pollForm = "grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code&" + deviceForm;
        std::mutex mutex;
        std::condition_variable_any wake;
        while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
            std::unique_lock lock(mutex);
            wake.wait_until(lock, stop, (std::min)(deadline, std::chrono::steady_clock::now() + std::chrono::seconds(delay)), [] { return false; });
            lock.unlock();
            if (stop.stop_requested() || std::chrono::steady_clock::now() >= deadline) break;
            const auto response = Request(L"POST", L"/oauth/token", pollForm);
            if (response.status == 200) {
                auto result = TokenResponse(response);
                if (!stop.stop_requested()) return result;
                Revoke(result.session.refresh);
                return { "canceled", {}, {}, {} };
            }
            if (response.status == 0 || response.status == 429 || response.status >= 500) { delay = (std::min)(60, delay * 2); continue; }
            const auto error = Text(JsonObject::Parse(winrt::to_hstring(response.text)), L"error");
            if (error == "authorization_pending") continue;
            if (error == "slow_down") { delay = (std::min)(60, delay + 5); continue; }
            if (error == "access_denied") return { "deviceDenied", {}, {}, {} };
            if (error == "expired_token") return { "deviceExpired", {}, {}, {} };
            return {};
        }
        if (stop.stop_requested()) {
            Request(L"POST", L"/oauth/device/cancel", deviceForm);
            return { "canceled", {}, {}, {} };
        }
        return { "deviceExpired", {}, {}, {} };
    } catch (...) { return {}; }
}

OAuthResult Refresh(const std::string& refresh)
{
    const auto body = std::string("grant_type=refresh_token&client_id=") + clientId + "&refresh_token=" + Encode(refresh);
    const auto reply = Request(L"POST", L"/oauth/token", body);
    if (!reply.possibleDelivery || reply.status == 429) return { "retryOffline", {}, {}, {} };
    return TokenResponse(reply);
}

OAuthResult Verify(Session session)
{
    const auto reply = Request(L"GET", L"/api/client/v1/plugins/me", {}, session.access);
    if (reply.status == 401) return { "invalidAccess", std::move(session), {}, {} };
    if (reply.status != 200) return { "offline", std::move(session), {}, {} };
    try {
        const auto json = JsonObject::Parse(winrt::to_hstring(reply.text)).GetNamedObject(L"data");
        auto uid = Text(json, L"uid");
        auto nickname = Text(json, L"nickname");
        if (!uid.empty() && !nickname.empty()) return { "signedIn", std::move(session), std::move(uid), std::move(nickname) };
    } catch (...) {}
    return { "offline", std::move(session), {}, {} };
}

bool Revoke(const std::string& refresh)
{
    if (refresh.empty()) return true;
    const auto body = std::string("client_id=") + clientId + "&token_type_hint=refresh_token&token=" + Encode(refresh);
    return Request(L"POST", L"/oauth/revoke", body).status == 200;
}

Publication SubmitAppearance(const std::string& body, const std::string& access)
{
    const auto reply = Request(L"POST", L"/api/client/v1/plugins/appearance/works", body, access, true);
    if (reply.status == 401) return {"invalidAccess", {}, {}};
    if (reply.status == 403) return {"forbidden", {}, {}};
    if (reply.status == 409) return {"accountChanged", {}, {}};
    if (reply.status == 429) return {"limited", {}, {}};
    if (reply.status == 400 || reply.status == 413 || reply.status == 422) return {"invalid", {}, {}};
    if (reply.status == 404) return {"unavailable", {}, {}};
    if (reply.status != 200) return {};
    try {
        const auto data = JsonObject::Parse(winrt::to_hstring(reply.text)).GetNamedObject(L"data");
        const auto id = Text(data, L"id");
        auto title = Text(data, L"title");
        GUID guid{};
        const auto wrapped = winrt::to_hstring("{" + id + "}");
        if (id.size() != 36 || FAILED(CLSIDFromString(wrapped.c_str(), &guid)) || title.empty()) return {};
        return {"published", std::move(title), winrt::to_string(origin) + "/tools/appearance/" + id};
    } catch (...) { return {}; }
}
}
