#include "OAuth.h"

#include <sddl.h>
#include <wincrypt.h>
#include <winrt/Windows.Data.Json.h>

#include <chrono>
#include <cmath>
#include <future>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace atlas::login {
namespace {
using namespace winrt::Windows::Data::Json;
using namespace std::chrono_literals;

JsonValue Text(const std::string& value) { return JsonValue::CreateStringValue(winrt::to_hstring(value)); }

struct StoredCredentials {
    std::string installation;
    std::string refresh;
    bool refreshing = false;
};

std::optional<StoredCredentials> ReadStore(const std::filesystem::path& path)
{
    const Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return StoredCredentials{ RandomInstallation(), {}, false };
        return std::nullopt;
    }
    const auto size = GetFileSize(file.value, nullptr);
    if (!size || size > maxFrame) return std::nullopt;
    std::vector<BYTE> data(size);
    DWORD read = 0;
    if (!ReadFile(file.value, data.data(), size, &read, nullptr) || read != size) return std::nullopt;
    DATA_BLOB encrypted{ size, data.data() }, decrypted{};
    if (!CryptUnprotectData(&encrypted, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &decrypted)) return std::nullopt;
    struct Clean { DATA_BLOB& blob; ~Clean() { SecureZeroMemory(blob.pbData, blob.cbData); LocalFree(blob.pbData); } } clean{ decrypted };
    try {
        const auto json = JsonObject::Parse(winrt::to_hstring(std::string_view(reinterpret_cast<char*>(decrypted.pbData), decrypted.cbData)));
        const auto id = winrt::to_string(json.GetNamedString(L"installation"));
        const auto refresh = winrt::to_string(json.GetNamedString(L"refresh", L""));
        if (id.size() != 36 || refresh.size() > 64) return std::nullopt;
        return StoredCredentials{ id, refresh, json.GetNamedBoolean(L"refreshing", false) };
    } catch (...) { return std::nullopt; }
}

bool WriteStore(const std::filesystem::path& path, const StoredCredentials& store)
{
    JsonObject json;
    json.SetNamedValue(L"installation", Text(store.installation));
    json.SetNamedValue(L"refresh", Text(store.refresh));
    json.SetNamedValue(L"refreshing", JsonValue::CreateBooleanValue(store.refreshing));
    auto text = winrt::to_string(json.Stringify());
    DATA_BLOB plain{ static_cast<DWORD>(text.size()), reinterpret_cast<BYTE*>(text.data()) }, encrypted{};
    const BOOL protectedData = CryptProtectData(&plain, L"CoS Atlas Plugin Login", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &encrypted);
    SecureZeroMemory(text.data(), text.size());
    if (!protectedData) return false;
    auto temporary = path;
    temporary += L".tmp";
    bool written = false;
    {
        const Handle file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        DWORD count = 0;
        written = file && WriteFile(file.value, encrypted.pbData, encrypted.cbData, &count, nullptr) && count == encrypted.cbData && FlushFileBuffers(file.value);
    }
    LocalFree(encrypted.pbData);
    if (written && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temporary.c_str());
    return false;
}

class Broker {
public:
    explicit Broker(std::filesystem::path path) : path_(std::move(path))
    {
        const auto store = ReadStore(path_);
        if (!store || store->installation.empty()) { visible_ = "storageError"; return; }
        store_ = *store;
        if (store_.refreshing) {
            store_.refresh.clear();
            store_.refreshing = false;
            visible_ = "required";
        } else if (!store_.refresh.empty()) {
            session_.refresh = store_.refresh;
            visible_ = "offline";
        }
        storageReady_ = WriteStore(path_, store_);
        if (!storageReady_) visible_ = "storageError";
    }

    bool Busy() const { return task_.valid(); }

    void Tick()
    {
        FinishTask();
        if (Busy()) return;
        const auto action = std::exchange(queued_, Operation::none);
        if (action == Operation::authorize || action == Operation::authorizeSharing) Begin(action == Operation::authorizeSharing);
        if (action == Operation::logout) Logout();
    }

    void FinishTask()
    {
        if (!task_.valid() || task_.wait_for(0ms) != std::future_status::ready) return;
        OAuthResult result;
        try { result = task_.get(); } catch (...) {}
        const auto operation = operation_;
        operation_ = Operation::none;
        {
            std::lock_guard lock(deviceMutex_);
            userCode_.clear();
        }
        if (operation == Operation::logout) {
            if (result.state == "offline") visible_ = "localLogout";
            return;
        }
        if (operation == Operation::authorize && result.state == "canceled") {
            visible_ = beforeAuthorization_;
            checkAt_ = GetTickCount64();
            return;
        }
        if (operation == Operation::authorize && (result.state == "deviceDenied" || result.state == "deviceExpired")) {
            visible_ = result.state;
            checkAt_ = GetTickCount64() + 30'000;
            return;
        }
        if (result.state == "verifying") {
            const auto previous = operation == Operation::authorize ? session_.refresh : std::string{};
            store_.refresh = result.session.refresh;
            store_.refreshing = false;
            if (!WriteStore(path_, store_)) {
                Discard();
                visible_ = "storageError";
                return;
            }
            session_ = std::move(result.session);
            uid_.clear();
            nickname_.clear();
            VerifyAsync(previous);
            return;
        }
        if (operation == Operation::refresh) {
            if (result.state == "retryOffline") {
                store_.refreshing = false;
                if (!WriteStore(path_, store_)) { visible_ = "storageError"; return; }
                visible_ = "offline";
            } else {
                Discard();
                visible_ = result.state == "revoked" ? "revoked" : "required";
            }
        } else if (operation == Operation::verify && result.state == "invalidAccess") {
            session_.access.clear();
            RefreshAsync();
            return;
        } else if (result.state == "signedIn") {
            uid_ = std::move(result.uid);
            nickname_ = std::move(result.nickname);
            visible_ = "signedIn";
        } else if (operation == Operation::authorize && !session_.refresh.empty()) {
            visible_ = beforeAuthorization_;
        } else {
            visible_ = result.state;
        }
#ifdef ATLAS_LOGIN_TEST
        checkAt_ = GetTickCount64() + 500;
#else
        checkAt_ = GetTickCount64() + 30'000;
#endif
    }

    std::string Reply(const std::string& text, HANDLE pipe)
    {
        const auto request = JsonObject::Parse(winrt::to_hstring(text));
        const auto requestId = request.GetNamedNumber(L"id", 0);
        if (requestId <= 0) return {};
        JsonObject response;
        response.SetNamedValue(L"v", JsonValue::CreateNumberValue(version));
        response.SetNamedValue(L"id", JsonValue::CreateNumberValue(requestId));
        if (request.GetNamedNumber(L"v", 0) != version) {
            response.SetNamedValue(L"state", Text("missing"));
            return winrt::to_string(response.Stringify());
        }
        const auto action = request.GetNamedString(L"action", L"");
        if (action == L"publish") {
            const auto result = Publish(request.GetNamedNumber(L"size", 0), pipe);
            response.SetNamedValue(L"state", Text(result.state));
            if (!result.url.empty()) {
                response.SetNamedValue(L"url", Text(result.url));
                response.SetNamedValue(L"title", Text(result.title));
            }
            return winrt::to_string(response.Stringify());
        }
        if (action == L"getStatus") Check();
        else if (action == L"startLogin" || action == L"switchAccount") Begin();
        else if (action == L"authorizeSharing") Begin(true);
        else if (action == L"cancelLogin" && operation_ == Operation::authorize) cancel_.request_stop();
        else if (action == L"logout") Logout();
        else if (action != L"cancelLogin") return {};
        response.SetNamedValue(L"state", Text(visible_));
        if (operation_ == Operation::authorize) {
            std::lock_guard lock(deviceMutex_);
            if (!userCode_.empty()) response.SetNamedValue(L"userCode", Text(userCode_));
        }
        response.SetNamedValue(L"canPublish", JsonValue::CreateBooleanValue(session_.canPublish));
        if (!uid_.empty()) response.SetNamedValue(L"uid", Text(uid_));
        if (!nickname_.empty()) response.SetNamedValue(L"nickname", Text(nickname_));
        return winrt::to_string(response.Stringify());
    }

private:
    enum class Operation { none, authorize, authorizeSharing, refresh, verify, logout };

    Publication Publish(double size, HANDLE pipe)
    {
        if (!(size > 0 && size <= maxPublishBody) || std::floor(size) != size) return {"invalid", {}, {}};
        std::string body, frame;
        const auto length = static_cast<std::size_t>(size);
        body.reserve(length);
        const auto deadline = GetTickCount64() + 3000;
        while (body.size() < length) {
            if (GetTickCount64() >= deadline || !ReadFrame(pipe, frame, 300)
                || frame.size() > length - body.size()) return {};
            body.append(frame);
        }
        if (visible_ != "signedIn" || queued_ != Operation::none) return {"signIn", {}, {}};
        if (!session_.canPublish) return {"forbidden", {}, {}};
        if (session_.accessUntil <= GetTickCount64() + 5000 || session_.access.empty()) {
            if (!Busy()) RefreshAsync();
            return {};
        }
        auto result = SubmitAppearance(body, session_.access);
        if (result.state == "invalidAccess") {
            session_.access.clear();
            if (!Busy()) RefreshAsync();
            return {};
        }
        return result;
    }

    template<class Work>
    void Start(Operation operation, Work work)
    {
        operation_ = operation;
        task_ = std::async(std::launch::async, [work = std::move(work)]() mutable {
            winrt::init_apartment();
            struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
            return work();
        });
    }

    void Check()
    {
        if (Busy() || !storageReady_ || session_.refresh.empty() || GetTickCount64() < checkAt_) return;
        if (session_.access.empty() || session_.accessUntil <= GetTickCount64() + 5000) RefreshAsync();
        else VerifyAsync();
    }

    void Begin(bool sharing = false)
    {
        if (!storageReady_) return;
        if (Busy()) {
            if (operation_ != Operation::authorize) queued_ = sharing ? Operation::authorizeSharing : Operation::authorize;
            return;
        }
        beforeAuthorization_ = visible_;
        visible_ = "authorizing";
        cancel_ = std::stop_source{};
        Start(Operation::authorize, [this, id = store_.installation, stop = cancel_.get_token(), sharing] {
            return Authorize(id, stop, sharing, [this](std::string code) {
                std::lock_guard lock(deviceMutex_);
                userCode_ = std::move(code);
            });
        });
    }

    void RefreshAsync()
    {
        if (session_.refresh.empty()) { visible_ = "required"; return; }
        store_.refreshing = true;
        if (!WriteStore(path_, store_)) { visible_ = "storageError"; return; }
        Start(Operation::refresh, [token = session_.refresh] { return Refresh(token); });
    }

    void VerifyAsync(std::string previous = {})
    {
        if (uid_.empty()) visible_ = "verifying";
        Start(Operation::verify, [session = session_, previous = std::move(previous)]() mutable {
            if (!previous.empty()) Revoke(previous);
            return Verify(std::move(session));
        });
    }

    void Discard()
    {
        session_ = {};
        uid_.clear();
        nickname_.clear();
        store_.refresh.clear();
        store_.refreshing = false;
        if (!WriteStore(path_, store_)) {
            std::error_code error;
            std::filesystem::remove(path_, error);
            storageReady_ = !error;
        }
    }

    void Logout()
    {
        if (!storageReady_) return;
        if (Busy()) {
            if (operation_ == Operation::authorize) cancel_.request_stop();
            if (operation_ != Operation::logout) queued_ = Operation::logout;
            return;
        }
        const auto token = session_.refresh;
        Discard();
        visible_ = storageReady_ ? "signedOut" : "storageError";
        if (!token.empty()) Start(Operation::logout, [token] { return OAuthResult{ Revoke(token) ? "signedOut" : "offline", {}, {}, {} }; });
    }

    std::filesystem::path path_;
    StoredCredentials store_;
    bool storageReady_ = false;
    Session session_;
    std::string visible_ = "signedOut";
    std::string beforeAuthorization_;
    std::string uid_;
    std::string nickname_;
    Operation operation_ = Operation::none;
    Operation queued_ = Operation::none;
    std::mutex deviceMutex_;
    std::string userCode_;
    std::future<OAuthResult> task_;
    std::stop_source cancel_;
    ULONGLONG checkAt_ = 0;
};

int Run()
{
    const auto sid = UserSid();
    const auto root = InstallDirectory();
    if (sid.empty() || root.empty()) return 1;
    const auto folder = root / environment;
    std::filesystem::create_directories(folder);
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const auto dacl = L"D:P(A;;GA;;;" + sid + L")";
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(dacl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) return 1;
    struct Descriptor { PSECURITY_DESCRIPTOR value; ~Descriptor() { LocalFree(value); } } cleanup{ descriptor };
    SECURITY_ATTRIBUTES attributes{ sizeof(attributes), descriptor, FALSE };
    const auto channel = PipeName(sid);
    auto singletonChannel = channel.substr(9);
    singletonChannel.erase(singletonChannel.find(L".v2"), 3);
    const auto lockName = std::wstring(L"Global\\") + singletonChannel;
    const Handle singleton(CreateMutexW(&attributes, FALSE, lockName.c_str()));
    if (!singleton) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    Broker broker(folder / L"session.dat");
    auto lastActivity = GetTickCount64();
    while (broker.Busy() || GetTickCount64() - lastActivity < 120'000) {
        broker.Tick();
        const Handle pipe(CreateNamedPipeW(channel.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, maxFrame, maxFrame, 0, &attributes));
        const Handle ready(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!pipe || !ready) return 1;
        OVERLAPPED pending{};
        pending.hEvent = ready.value;
        DWORD transferred = 0;
        const BOOL connected = ConnectNamedPipe(pipe.value, &pending);
        if (!connected && GetLastError() != ERROR_PIPE_CONNECTED && !WaitIo(pipe.value, pending, FALSE, 300, transferred)) continue;
        std::string request;
        if (!ReadFrame(pipe.value, request, 300)) continue;
        lastActivity = GetTickCount64();
        try {
            const auto response = broker.Reply(request, pipe.value);
            if (WriteFrame(pipe.value, response, 300)) ReadFrame(pipe.value, request, 150);
        } catch (...) {}
    }
    return 0;
}
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    try {
        winrt::init_apartment();
        return atlas::login::Run();
    } catch (...) { return 1; }
}
