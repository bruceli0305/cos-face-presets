#include "Protocol.h"

#include <sddl.h>
#include <shlobj.h>
#include <vector>

namespace atlas::login {
std::wstring UserSid()
{
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) return {};
    const Handle token(raw);
    DWORD size = 0;
    GetTokenInformation(token.value, TokenUser, nullptr, 0, &size);
    if (!size) return {};
    std::vector<BYTE> bytes(size);
    if (!GetTokenInformation(token.value, TokenUser, bytes.data(), size, &size)) return {};
    LPWSTR value = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER*>(bytes.data())->User.Sid, &value)) return {};
    std::wstring sid(value);
    LocalFree(value);
    return sid;
}

std::wstring PipeName(const std::wstring& sid)
{
    auto name = std::wstring(L"\\\\.\\pipe\\CoS.AtlasPluginLogin.") + environment + L"." + sid;
    name += L".v2";
#ifdef ATLAS_LOGIN_TEST
    wchar_t suffix[33]{};
    if (GetEnvironmentVariableW(L"ATLAS_LOGIN_TEST_NAMESPACE", suffix, static_cast<DWORD>(std::size(suffix))) == 32) name += L"." + std::wstring(suffix);
#endif
    return name;
}

std::filesystem::path InstallDirectory()
{
#ifdef ATLAS_LOGIN_TEST
    wchar_t testRoot[1024]{};
    const auto testLength = GetEnvironmentVariableW(L"ATLAS_LOGIN_TEST_ROOT", testRoot, static_cast<DWORD>(std::size(testRoot)));
    if (testLength && testLength < std::size(testRoot) && std::filesystem::path(testRoot).is_absolute()) return testRoot;
#endif
    PWSTR data = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &data))) return {};
    const std::filesystem::path result = std::filesystem::path(data) / L"CoS" / L"AtlasPluginLogin";
    CoTaskMemFree(data);
    return result;
}

bool WaitIo(HANDLE file, OVERLAPPED& operation, BOOL immediate, DWORD wait, DWORD& transferred, HANDLE cancel)
{
    if (!immediate) {
        if (GetLastError() != ERROR_IO_PENDING) return false;
        const HANDLE signals[]{operation.hEvent, cancel};
        if (WaitForMultipleObjects(cancel ? 2 : 1, signals, FALSE, wait) != WAIT_OBJECT_0) {
            CancelIoEx(file, &operation);
            GetOverlappedResult(file, &operation, &transferred, TRUE);
            return false;
        }
    }
    return GetOverlappedResult(file, &operation, &transferred, FALSE) != FALSE;
}

bool ReadFrame(HANDLE pipe, std::string& text, DWORD wait, HANDLE cancel)
{
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event) return false;
    OVERLAPPED operation{};
    operation.hEvent = event.value;
    char buffer[maxFrame];
    DWORD read = 0;
    if (!WaitIo(pipe, operation, ReadFile(pipe, buffer, sizeof(buffer), nullptr, &operation), wait, read, cancel) || read == 0) return false;
    text.assign(buffer, read);
    return true;
}

bool WriteFrame(HANDLE pipe, std::string_view text, DWORD wait, HANDLE cancel)
{
    if (text.empty() || text.size() > maxFrame) return false;
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event) return false;
    OVERLAPPED operation{};
    operation.hEvent = event.value;
    DWORD written = 0;
    return WaitIo(pipe, operation, WriteFile(pipe, text.data(), static_cast<DWORD>(text.size()), nullptr, &operation),
        wait, written, cancel) && written == text.size();
}
}
