#pragma once

#include <Windows.h>
#include <filesystem>
#include <string>
#include <string_view>

namespace atlas::login {
inline constexpr int version = 2;
inline constexpr DWORD maxFrame = 4096;
inline constexpr DWORD maxPublishBody = 4 * 1024 * 1024 + 8192;
inline constexpr std::string_view publishScope = "profile:read appearance:publish";
inline bool ValidUserCode(std::string_view value)
{
    constexpr std::string_view alphabet = "BCDFGHJKLMNPQRSTVWXYZ23456789";
    return value.size() == 9 && value[4] == '-' && value.substr(0, 4).find_first_not_of(alphabet) == std::string_view::npos
        && value.substr(5).find_first_not_of(alphabet) == std::string_view::npos;
}
#if defined(ATLAS_LOGIN_TEST)
inline constexpr wchar_t environment[] = L"test";
inline constexpr wchar_t origin[] = L"http://127.0.0.1:4390";
inline constexpr wchar_t siteHost[] = L"127.0.0.1";
inline constexpr unsigned short sitePort = 4390;
inline constexpr bool useTls = false;
inline constexpr char clientId[] = "atlas-nexus-dev";
#elif defined(ATLAS_LOGIN_DEVELOPMENT)
inline constexpr wchar_t environment[] = L"development";
inline constexpr wchar_t origin[] = L"https://dev.gw2.org.cn";
inline constexpr wchar_t siteHost[] = L"dev.gw2.org.cn";
inline constexpr unsigned short sitePort = 443;
inline constexpr bool useTls = true;
inline constexpr char clientId[] = "atlas-nexus-dev";
#else
inline constexpr wchar_t environment[] = L"production";
inline constexpr wchar_t origin[] = L"https://gw2.org.cn";
inline constexpr wchar_t siteHost[] = L"gw2.org.cn";
inline constexpr unsigned short sitePort = 443;
inline constexpr bool useTls = true;
inline constexpr char clientId[] = "atlas-nexus";
#endif

struct Handle {
    HANDLE value = nullptr;
    explicit Handle(HANDLE handle = nullptr) : value(handle) {}
    ~Handle() { if (*this) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
};

std::wstring UserSid();
std::wstring PipeName(const std::wstring& sid);
std::filesystem::path InstallDirectory();
bool WaitIo(HANDLE file, OVERLAPPED& operation, BOOL immediate, DWORD wait, DWORD& transferred, HANDLE cancel = nullptr);
bool ReadFrame(HANDLE pipe, std::string& text, DWORD wait, HANDLE cancel = nullptr);
bool WriteFrame(HANDLE pipe, std::string_view text, DWORD wait, HANDLE cancel = nullptr);
}
