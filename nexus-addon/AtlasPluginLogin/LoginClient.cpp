#include "LoginClient.h"
#include "Protocol.h"
#include "BrokerResource.h"

#include <bcrypt.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <utility>

namespace atlas::login {
namespace {
std::filesystem::path EmbeddedBroker(bool provision)
{
    static const char moduleAnchor = 0;
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&moduleAnchor), &module)) return {};
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(ATLAS_BROKER_RESOURCE), RT_RCDATA);
    if (!resource) return {};
    const auto size = SizeofResource(module, resource);
    const auto loaded = LoadResource(module, resource);
    const auto* bytes = loaded ? static_cast<const char*>(LockResource(loaded)) : nullptr;
    if (!bytes || size < 2 || size > 8 * 1024 * 1024 || bytes[0] != 'M' || bytes[1] != 'Z') return {};

    const auto root = InstallDirectory();
    if (root.empty()) return {};
    const auto folder = root / environment;
    if (!provision && !std::filesystem::is_regular_file(folder / L"session.dat")) return {};
    std::array<UCHAR, 32> digest{};
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
    const auto hashed = BCryptHash(algorithm, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes)), size, digest.data(), static_cast<ULONG>(digest.size()));
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (hashed < 0) return {};
    std::wstring name = L"AtlasPluginLogin-";
    static constexpr wchar_t hex[] = L"0123456789abcdef";
    for (const auto byte : digest) { name += hex[byte >> 4]; name += hex[byte & 15]; }
    const auto directory = folder / L"bin";
    std::filesystem::create_directories(directory);
    const auto executable = directory / (name + L".exe");
    const auto matches = [&] {
        std::ifstream existing(executable, std::ios::binary | std::ios::ate);
        if (!existing || existing.tellg() != std::streamoff(size)) return false;
        std::string data(size, '\0');
        return existing.seekg(0) && existing.read(data.data(), size) && data.compare(0, data.size(), bytes, size) == 0;
    };
    if (matches()) return executable;
    wchar_t temporary[MAX_PATH]{};
    if (!GetTempFileNameW(directory.c_str(), L"atl", 0, temporary)) return {};
    bool written = false;
    {
        const Handle file(CreateFileW(temporary, GENERIC_WRITE, 0, nullptr, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        DWORD count = 0;
        written = file && WriteFile(file.value, bytes, size, &count, nullptr) && count == size && FlushFileBuffers(file.value);
    }
    if (written && MoveFileExW(temporary, executable.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return executable;
    DeleteFileW(temporary);
    return matches() ? executable : std::filesystem::path{};
}

bool StartBroker(bool provision)
{
    const auto executable = EmbeddedBroker(provision);
    if (executable.empty()) return false;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), nullptr, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
        executable.parent_path().c_str(), &startup, &process)) return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

HANDLE Connect(bool& missing, bool provision = true)
{
    const auto sid = UserSid();
    if (sid.empty()) return INVALID_HANDLE_VALUE;
    const auto name = PipeName(sid);
    if (!WaitNamedPipeW(name.c_str(), 150) && GetLastError() == ERROR_FILE_NOT_FOUND) {
        if (!StartBroker(provision)) { missing = true; return INVALID_HANDLE_VALUE; }
        for (int attempt = 0; attempt < 10 && !WaitNamedPipeW(name.c_str(), 80); ++attempt) Sleep(40);
    }
    const auto pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (pipe != INVALID_HANDLE_VALUE && !SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr)) {
        CloseHandle(pipe);
        return INVALID_HANDLE_VALUE;
    }
    return pipe;
}

Status SendCommand(const std::string& action)
{
    try {
        bool missing = false;
        const auto explicitLogin = action == "startLogin" || action == "switchAccount" || action == "authorizeSharing";
        const Handle pipe(Connect(missing, explicitLogin));
        if (!pipe) return { missing ? (explicitLogin ? "missing" : "signedOut") : "offline", {}, {}, false, !explicitLogin, {} };
        const auto request = R"({"v":)" + std::to_string(version) + R"(,"id":1,"action":")" + action + "\"}";
        std::string reply;
        if (!WriteFrame(pipe.value, request, 300) || !ReadFrame(pipe.value, reply, 500)) return {};
        WriteFrame(pipe.value, "ack", 100);
        winrt::init_apartment();
        struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
        using namespace winrt::Windows::Data::Json;
        // This worker may own the last COM apartment in the host. Do not cache its factory across calls.
        const auto factory = winrt::try_get_activation_factory<JsonObject, IJsonObjectStatics>();
        if (!factory) return {};
        const auto value = factory.Parse(winrt::to_hstring(reply));
        if (value.GetNamedNumber(L"v", 0) != version || value.GetNamedNumber(L"id", 0) != 1) return { "missing", {}, {}, false, false, {} };
        auto code = winrt::to_string(value.GetNamedString(L"userCode", L""));
        if (!ValidUserCode(code)) code.clear();
        return { winrt::to_string(value.GetNamedString(L"state", L"offline")), winrt::to_string(value.GetNamedString(L"nickname", L"")),
            winrt::to_string(value.GetNamedString(L"uid", L"")), value.GetNamedBoolean(L"canPublish", false), value.HasKey(L"canPublish"), std::move(code) };
    } catch (...) { return {}; }
}
void OpenDevicePage(std::string_view code)
{
    if (!ValidUserCode(code)) return;
    const auto url = std::wstring(origin) + L"/oauth/consent#code=" + std::wstring(code.begin(), code.end());
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
}

Publication PublishAppearance(std::string_view body, std::stop_token stop)
{
    if (body.empty() || body.size() > maxPublishBody) return {"invalid", {}, {}};
    try {
        if (stop.stop_requested()) return {};
        const Handle cancel(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!cancel) return {};
        const std::stop_callback onStop(stop, [event = cancel.value] { SetEvent(event); });
        bool missing = false;
        const Handle pipe(Connect(missing));
        if (!pipe) return {missing ? "missing" : "retry", {}, {}};
        const auto header = R"({"v":)" + std::to_string(version) + R"(,"id":1,"action":"publish","size":)" + std::to_string(body.size()) + "}";
        if (stop.stop_requested() || !WriteFrame(pipe.value, header, 300, cancel.value)) return {};
        const auto deadline = GetTickCount64() + 3000;
        while (!body.empty()) {
            const auto length = std::min<std::size_t>(body.size(), maxFrame);
            if (stop.stop_requested() || GetTickCount64() >= deadline
                || !WriteFrame(pipe.value, body.substr(0, length), 300, cancel.value)) return {};
            body.remove_prefix(length);
        }
        std::string reply;
        if (!ReadFrame(pipe.value, reply, 18'000, cancel.value)) return {};
        WriteFrame(pipe.value, "ack", 100, cancel.value);
        winrt::init_apartment();
        struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
        using namespace winrt::Windows::Data::Json;
        const auto factory = winrt::try_get_activation_factory<JsonObject, IJsonObjectStatics>();
        if (!factory) return {};
        const auto value = factory.Parse(winrt::to_hstring(reply));
        if (value.GetNamedNumber(L"v", 0) != version || value.GetNamedNumber(L"id", 0) != 1) return {};
        return {winrt::to_string(value.GetNamedString(L"state", L"retry")),
            winrt::to_string(value.GetNamedString(L"title", L"")), winrt::to_string(value.GetNamedString(L"url", L""))};
    } catch (...) { return {}; }
}

void LoginClient::Poll()
{
    const auto now = std::chrono::steady_clock::now();
    if (work_.valid() && work_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) status_ = work_.get();
    if (!work_.valid() && !queued_.empty()) Command(std::exchange(queued_, {}).c_str());
    else if (!work_.valid() && now >= next_) Command("getStatus");
}

void LoginClient::Command(const char* action)
{
    if (work_.valid()) { queued_ = action; return; }
    next_ = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    try {
        if (std::string_view(action) == "openDevicePage") {
            work_ = std::async(std::launch::async, [snapshot = status_] { OpenDevicePage(snapshot.userCode); return snapshot; });
        } else work_ = std::async(std::launch::async, SendCommand, std::string(action));
    }
    catch (...) { status_ = {}; }
}

void LoginClient::Stop()
{
    work_ = {};
    status_ = {};
    queued_.clear();
    next_ = {};
}
}
