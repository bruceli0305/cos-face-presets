#include "Client.h"
#include "Locator.h"
#include "Export.h"
#include "PhotoExport.h"
#include "../AtlasPluginLogin/LoginClient.h"
#include "../ChatTranslator/DisplaySettings.h"
#include "../ChatTranslator/PluginFonts.h"

#include <Nexus.h>
#include <dxgi.h>
#include <imgui.h>
#include <wincrypt.h>

#include <atomic>
#include <future>
#include <mutex>

namespace {
constexpr char name[] = "CoS Face Presets";
constexpr AddonVersion_t version{0, 6, 14, 0};
constexpr char updateLink[] = "https://github.com/bruceli0305/cos-face-presets";
struct Label {
    const char* id;
    const char* english;
    const char* chinese;
};

AddonAPI_t* api = nullptr;
auto client = face::ClientMemory(nullptr, 0);
chat::InterfaceLanguage interfaceLanguage = chat::InterfaceLanguage::English;
std::filesystem::path addonDirectory;
chat::PluginFonts chineseFonts;
bool chineseFontAttempted = false;
bool languageSaveFailed = false;
bool renderChinese = false;
std::array<char, 1024> importText{};
HWND gameWindow = nullptr;
UINT importMessage = 0;
std::mutex importMutex;
std::optional<face::FooterAnchor> footer;
double nextFooterSearch = 0;
std::future<std::optional<face::FooterAnchor>> footerWork;
std::stop_source footerCancel{std::nostopstate};
std::future<std::optional<face::PhotoArea>> photoAreaWork;
std::stop_source photoAreaCancel{std::nostopstate};
bool importPopupOpen = false;
std::uint64_t importRevision = 0;
bool keepCurrentSex = false;
bool exportPopupOpen = false;
bool exportPreview = true;
face::Capture exportCapture{};
face::PreviewTarget exportTarget{};
std::u8string savedPath;
atlas::login::LoginClient atlasLogin;

using InspectPlayer = void (*)(face::Address, face::Address);
InspectPlayer originalInspect = nullptr;
void* inspectionEntry = nullptr;
std::atomic_uint inspectionCalls{};
std::mutex inspectionMutex;
face::InspectionSnapshot inspectionSnapshot{};
std::uint64_t inspectionGeneration = 0;
std::uint64_t exportGeneration = 0;
const Label* inspectionFeedback = nullptr;
double inspectionFeedbackUntil = 0;

void OnInspectPlayer(face::Address dialog, face::Address player)
{
    ++inspectionCalls;
    struct ActiveCall {
        ~ActiveCall() { --inspectionCalls; }
    } active;
    // Never hold the lock across the game's handler. Another inspection can
    // start before the first one has finished building its model.
    std::uint64_t generation = 0;
    face::InspectionSnapshot incoming{};
    try {
        {
            std::lock_guard lock(inspectionMutex);
            generation = ++inspectionGeneration;
            inspectionSnapshot = {};
        }
        incoming = face::CaptureInspection(client, dialog, player);
    } catch (...) { incoming = {face::InspectionState::Dialog}; }
    originalInspect(dialog, player);
    try {
        std::lock_guard lock(inspectionMutex);
        if (inspectionGeneration == generation) inspectionSnapshot = incoming;
    } catch (...) {}
}

void ObserveInspections(AddonAPI_t* host)
{
    if (!client.layout.InspectionEvent() || !host->MinHook_Create || !host->MinHook_Enable
        || !host->MinHook_Disable || !host->MinHook_Remove) return;
    const auto address = client.image + client.layout.inspectionSetter;
    face::Address method = 0;
    std::array<std::uint8_t, face::locator::inspectionSetter.length> entry{};
    if (!client.Read(client.image + client.layout.inspectionVtable, method) || method != address
        || !client.Read(address, entry) || !face::locator::inspectionSetter.Matches(entry.data())
        || face::Field<std::uint32_t>(entry, 78) != client.layout.inspectionOffsets.character) return;
    auto* target = reinterpret_cast<void*>(address);
    void* original = nullptr;
    if (host->MinHook_Create(target, reinterpret_cast<void*>(OnInspectPlayer), &original) != MH_OK) return;
    originalInspect = reinterpret_cast<InspectPlayer>(original);
    if (!originalInspect || host->MinHook_Enable(target) != MH_OK) {
        host->MinHook_Remove(target);
        originalInspect = nullptr;
        return;
    }
    inspectionEntry = target;
}

void StopObservingInspections()
{
    if (inspectionEntry && api->MinHook_Disable(inspectionEntry) == MH_OK) {
        while (inspectionCalls.load()) std::this_thread::yield();
        api->MinHook_Remove(inspectionEntry);
        inspectionEntry = nullptr;
        originalInspect = nullptr;
    }
    std::lock_guard lock(inspectionMutex);
    ++inspectionGeneration;
    inspectionSnapshot = {};
    inspectionFeedback = nullptr;
    inspectionFeedbackUntil = 0;
}

struct ShareAttempt {
    face::Code code;
    std::string uid;
    std::string id;
};
std::optional<ShareAttempt> shareAttempt;
atlas::login::Publication shareResult;
const Label* shareFeedback = nullptr;

struct PhotoRequest {
    face::PreviewTarget target;
    face::Appearance appearance;
    ShareAttempt share;
    std::optional<face::PhotoArea> crop;
    ULONGLONG deadline = 0;
};
std::optional<PhotoRequest> photoRequest;
chat::ScreenshotFrame photoFrame;
std::future<atlas::login::Publication> shareWork;
std::stop_source shareCancel{std::nostopstate};

struct ImportRequest {
    face::Appearance appearance;
    face::PreviewTarget target;
    face::Capture before;
    bool keepSex;
    std::uint64_t revision;
    bool partial = false;
};
std::optional<ImportRequest> queuedImport;

struct PartialImportOffer {
    ImportRequest source;
    face::PartialImportPlan plan;
};

struct ImportFeedbackState {
    std::uint64_t revision = 0;
    const Label* message = nullptr;
    bool succeeded = false;
    std::optional<PartialImportOffer> offer;
};
ImportFeedbackState importFeedback;

constexpr Label importButton{"CoSFacePresets.Import", "Import", "导入"};
constexpr Label exportButton{"CoSFacePresets.Export", "Export", "导出"};
constexpr Label inspectButton{"CoSFacePresets.InspectExport", "Export preset", "导出捏脸码"};
constexpr Label inspectCopy{"CoSFacePresets.InspectCopy", "Copy inspected preset", "复制外观检查捏脸码"};
constexpr Label inspectWaiting{"CoSFacePresets.InspectWaiting", "Open Inspect Cosmetics again.", "请重新打开「外观检查」。"};
constexpr Label inspectBinding{"CoSFacePresets.InspectBinding", "Inspection event unavailable. Only live data can be read.",
    "未能监听外观检查，当前只能读取窗口仍保留的数据。"};
constexpr Label inspectDialog{"CoSFacePresets.InspectDialog", "Could not verify the inspection window.", "未能确认外观检查窗口。"};
constexpr Label inspectPlayer{"CoSFacePresets.InspectPlayer", "Could not identify the inspected player.", "未能识别被检查的玩家。"};
constexpr Label inspectCharacter{"CoSFacePresets.InspectCharacter", "Could not verify the character record.", "未能确认角色与外观记录的对应关系。"};
constexpr Label inspectData{"CoSFacePresets.InspectData", "Appearance data is unavailable or changing.", "捏脸数据尚未就绪或正在变化。"};
constexpr Label inspectReady{"CoSFacePresets.InspectReady", "Inspected preset ready.", "已读取外观检查捏脸码。"};
constexpr Label inspectedItem{"CoSFacePresets.Inspected", "Inspected character", "正在查看的角色"};
constexpr Label inspectHint{"CoSFacePresets.InspectHint",
    "Local copy only. This preset excludes equipment skins and dyes.",
    "仅复制或保存到本机。捏脸码不包含装备皮肤和染料。"};
constexpr Label currentItem{"CoSFacePresets.Current", "Current preview", "当前预览"};
constexpr Label originalItem{"CoSFacePresets.Original", "Original appearance", "角色原始"};
constexpr Label popupTitle{"CoSFacePresets.ImportTitle", "Import preset###CoSFaceImport", "导入捏脸码###CoSFaceImport"};
constexpr Label pasteHint{"CoSFacePresets.Paste", "Paste a CFP1 share code", "粘贴 CFP1 分享码"};
constexpr Label confirmButton{"CoSFacePresets.Confirm", "Confirm", "确定"};
constexpr Label cancelButton{"CoSFacePresets.Cancel", "Cancel", "取消"};
constexpr Label kitHint{"CoSFacePresets.Kit",
    "Exclusive faces, body types, and colors may require a Total Makeover Kit.",
    "特殊脸型、体型和颜色可能需要使用「百变易容包」。"};
constexpr Label raceHint{"CoSFacePresets.Race",
    "The preset race must match your character's race.", "分享码的种族与当前角色不一致。"};
constexpr Label invalidOptionsHint{"CoSFacePresets.InvalidOptions",
    "The game rejected one or more appearance options in this code.",
    "游戏校验未通过，分享码中的部分外观选项无效或不可用。"};
constexpr Label keepSexLabel{"CoSFacePresets.KeepSex", "Keep the current preview's sex", "保留当前预览的性别"};
constexpr Label keepSexHint{"CoSFacePresets.KeepSexHint",
    "When the sexes differ, only the first two eye sliders will be imported.",
    "如果分享码与当前预览的性别不同，只导入眼睛前两根滑杆。"};
constexpr Label appliedKitHint{"CoSFacePresets.AppliedWithKit",
    "Preview updated. Some of these options require a Total Makeover Kit.",
    "已更新预览。这套外观包含需要「百变易容包」的选项。"};
constexpr Label exportTitle{"CoSFacePresets.ExportTitle", "Export preset###CoSFaceExport", "导出捏脸码###CoSFaceExport"};
constexpr Label copyButton{"CoSFacePresets.Copy", "Copy code", "复制码"};
constexpr Label saveButton{"CoSFacePresets.SaveTxt", "Export TXT", "导出 TXT"};
constexpr Label copiedHint{"CoSFacePresets.Copied", "Share code copied.", "已复制分享码。"};
constexpr Label savedHint{"CoSFacePresets.Saved", "TXT saved to", "TXT 已保存到"};
constexpr Label shareButton{"CoSFacePresets.Share", "Share now", "一键分享"};
constexpr Label shareHint{"CoSFacePresets.ShareHint",
    "Publishes three images of the current preview to the public gallery.", "将当前外观的三张预览图公开发布到外观设计站。"};
constexpr Label sharePreviewHint{"CoSFacePresets.SharePreview",
    "Sharing is available for the current Aesthetician preview.", "可在化妆师处分享当前预览。"};
constexpr Label shareAuthorize{"CoSFacePresets.ShareAuthorize", "Authorize sharing", "授权分享"};
constexpr Label shareWorking{"CoSFacePresets.ShareWorking", "Capturing and publishing…", "正在截图并发布…"};
constexpr Label shareSaved{"CoSFacePresets.ShareSaved", "Published to the gallery", "已公开发布"};
constexpr Label shareLink{"CoSFacePresets.ShareLink", "Copy link", "复制作品链接"};
constexpr Label shareLinkCopied{"CoSFacePresets.ShareLinkCopied", "Gallery link copied.", "已复制作品链接。"};
constexpr Label shareRetry{"CoSFacePresets.ShareRetry", "Could not confirm publication. Click Share now to retry.", "暂时无法确认发布结果。可以再次点击「一键分享」重试。"};
constexpr Label shareLimited{"CoSFacePresets.ShareLimited", "Too many requests. Try again in a minute.", "操作频繁，请稍等一分钟再试。"};
constexpr Label shareInvalid{"CoSFacePresets.ShareInvalid", "The gallery rejected this preview.", "外观设计站未接受这套预览。"};
constexpr Label shareUnavailable{"CoSFacePresets.ShareUnavailable", "Gallery publishing is unavailable right now.", "外观设计站暂不可发布。"};
constexpr Label shareAccountChanged{"CoSFacePresets.ShareAccountChanged", "The account changed. Check it before sharing again.", "登录账号已变更，请核对后重试。"};
constexpr Label sharePreviewChanged{"CoSFacePresets.SharePreviewChanged", "The appearance changed. Reopen Export before sharing.", "当前外观已变更，请重新打开导出弹窗。"};
constexpr Label photoCaptureError{"CoSFacePresets.PhotoCaptureError",
    "Could not capture the current Aesthetician preview.", "无法截取当前易容预览。"};
constexpr Label saveError{"CoSFacePresets.SaveError", "Could not save the TXT file.", "无法保存 TXT 文件。"};
constexpr Label clipboardError{"CoSFacePresets.ClipboardError", "Clipboard is unavailable.", "剪贴板不可用。"};
constexpr Label exportError{"CoSFacePresets.ExportError",
    "Could not verify the appearance. Reopen the panel and try again.",
    "无法确认当前外观，请重新打开外观窗口后再试。"};
constexpr Label crossSexHint{"CoSFacePresets.CrossSex",
    "Eye sliders updated. The current preview's sex and other features were kept.",
    "已导入眼睛滑杆，保留当前预览的性别和其他外观。"};
constexpr Label invalidCodeHint{"CoSFacePresets.InvalidCode",
    "This share code is incomplete or invalid.", "分享码不完整或格式无效。"};
constexpr Label importBindingsHint{"CoSFacePresets.ImportBindings",
    "The game preview controls could not be verified for import.", "暂时无法核对游戏预览的导入控件。"};
constexpr Label noPreviewHint{"CoSFacePresets.NoPreview",
    "Open the appearance editor in character creation or at an Aesthetician first.",
    "请先在创建角色或化妆师处打开外观编辑界面。"};
constexpr Label alreadyMatchesHint{"CoSFacePresets.AlreadyMatches",
    "The current preview already matches.", "当前预览与分享码中的外观一致。"};
constexpr Label appliedHint{"CoSFacePresets.Applied",
    "Updated the preview. Review the appearance in the game before continuing.", "已更新预览。请在游戏内核对外观后继续。"};
constexpr Label unavailableHint{"CoSFacePresets.Unavailable",
    "Could not verify the preview. Check the game preview before applying.", "无法核对预览结果。请检查游戏预览后再应用。"};
constexpr Label applyingHint{"CoSFacePresets.Applying", "Updating preview…", "正在更新预览…"};
constexpr Label sendErrorHint{"CoSFacePresets.SendError",
    "Could not send the preset to the game preview.", "无法将分享码发送到游戏预览。"};
constexpr Label optionsHint{"CoSFacePresets.Options",
    "Import or export at an Aesthetician or in character creation. Inspect Cosmetics supports export only.",
    "创建角色和化妆师界面支持导入与导出。在「外观检查」窗口可导出当前角色的捏脸码。"};
constexpr Label creationOptionsHint{"CoSFacePresets.CreationOptions",
    "Character creation supports standard appearance options. Use an Aesthetician for Total Makeover Kit options.",
    "创建角色时可使用普通外观选项。「百变易容包」专属选项请在化妆师处应用。"};
constexpr Label creationRequiresKitHint{"CoSFacePresets.CreationRequiresKit",
    "This preset includes Total Makeover Kit options. You can import the available options now or use the original code later at an Aesthetician.",
    "这套外观含「百变易容包」专属选项。你可以先导入可用项，也可以创建角色后到化妆师处使用原分享码。"};
constexpr Label partialImportButton{"CoSFacePresets.PartialImport", "Import available options only", "仅导入可用项"};
constexpr Label partialOptionsHint{"CoSFacePresets.PartialOptions",
    "The full preset was rejected. Review the retained options, then import the compatible remainder.",
    "整套外观未通过游戏校验。请核对将保留的选项，再确认导入其余可用项。"};
constexpr Label partialReasonHint{"CoSFacePresets.PartialReason",
    "Possible causes include regional availability, makeover restrictions or incompatible preset combinations. Values below show preset -> retained current preview.",
    "可能涉及地区可用性、易容包限制或预设组合不兼容。下列为分享码值 → 保留的当前预览值，关联预设会整组保留。"};
constexpr Label partialSexHint{"CoSFacePresets.PartialSex",
    "For a partial import, select the preset's sex in the game first, then confirm again.",
    "部分导入需要先在游戏中选择分享码对应的性别，然后再次确认。"};
constexpr Label partialNoneHint{"CoSFacePresets.PartialNone",
    "No validated compatible changes remain. The preview was not changed.",
    "没有可通过完整校验的兼容变更，预览未修改。"};
constexpr Label presetOptionLabel{"CoSFacePresets.PresetOption", "Appearance preset", "外观预设"};
constexpr Label faceOptionLabel{"CoSFacePresets.FaceOption", "Face preset", "脸型预设"};
constexpr Label colorOptionLabel{"CoSFacePresets.ColorOption", "Color option", "颜色选项"};
constexpr Label otherOptionLabel{"CoSFacePresets.OtherOption", "Appearance option", "外观选项"};
constexpr Label partialKitAppliedHint{"CoSFacePresets.PartialKitApplied",
    "Compatible options applied. Some require a Total Makeover Kit.",
    "已应用可用项，其中部分选项需要「百变易容包」。"};
constexpr Label retainedColorsLabel{"CoSFacePresets.RetainedColors",
    "Color choices kept", "保留的颜色项"};
constexpr Label retainedPresetsLabel{"CoSFacePresets.RetainedPresets",
    "Appearance preset groups kept", "保留的外观预设组"};
constexpr Label partialAppliedHint{"CoSFacePresets.PartialApplied",
    "Available options were applied to the preview.", "已将可用项应用到当前预览。"};
constexpr Label selectPresetSexHint{"CoSFacePresets.SelectPresetSex",
    "This preset includes Total Makeover Kit options. Select the preset's sex in character creation to preview which options can be imported.",
    "这套外观含「百变易容包」专属选项。请先在创建流程中选择分享码对应的性别，再查看可导入项。"};
constexpr Label noApplicableOptionsHint{"CoSFacePresets.NoApplicableOptions",
    "No compatible changes could be applied. You can use the original code at an Aesthetician after creating the character.",
    "没有可应用的兼容变更。创建角色后，可以到化妆师处使用原分享码。"};
constexpr Label draftChangedHint{"CoSFacePresets.DraftChanged",
    "The appearance changed. Check the share code again before importing.", "当前外观已变更，请重新检查分享码后再导入。"};
constexpr Label windowUnavailableHint{"CoSFacePresets.WindowUnavailable",
    "Import is unavailable until the game window is ready.", "游戏窗口尚未就绪，暂时无法导入。"};
constexpr Label screenMissingHint{"CoSFacePresets.ScreenMissing",
    "Some appearance screens could not be identified. Check for addon updates.",
    "未能识别部分外观界面，请检查插件更新。"};
constexpr Label versionLabel{"CoSFacePresets.Version", "Version", "版本"};
constexpr Label languageLabel{"CoSFacePresets.Language", "Interface language###CoSFaceLanguage", "界面语言###CoSFaceLanguage"};
constexpr Label languageSaveError{"CoSFacePresets.LanguageSave", "Could not save the interface language.", "无法保存界面语言。"};
constexpr Label atlasSignIn{"CoSFacePresets.AtlasSignIn", "Sign in to CoS", "登录协同学院"};
constexpr Label atlasSignOut{"CoSFacePresets.AtlasSignOut", "Sign out", "退出插件登录"};
constexpr Label atlasSwitch{"CoSFacePresets.AtlasSwitch", "Switch account", "切换账号"};
constexpr Label atlasWaiting{"CoSFacePresets.AtlasWaiting", "Waiting for browser authorization", "等待浏览器授权"};
constexpr Label atlasOpenDevice{"CoSFacePresets.AtlasOpenDevice", "Open authorization page", "打开授权网页"};
constexpr Label atlasCopyDevice{"CoSFacePresets.AtlasCopyDevice", "Copy device code", "复制短码"};
constexpr Label atlasDeviceCopied{"CoSFacePresets.AtlasDeviceCopied", "Device code copied", "已复制短码"};
constexpr Label atlasDeviceHelp{"CoSFacePresets.AtlasDeviceHelp", "Confirm the displayed code on the authorization page.", "请在授权网页核对下方短码后确认。"};
constexpr Label atlasExpired{"CoSFacePresets.AtlasExpired", "The device code expired. Sign in again for a new code.", "短码已过期，请重新登录获取短码。"};
constexpr Label atlasDenied{"CoSFacePresets.AtlasDenied", "Authorization was declined.", "授权已拒绝。"};
constexpr Label atlasChecking{"CoSFacePresets.AtlasChecking", "Checking account…", "正在验证账号…"};
constexpr Label atlasCancel{"CoSFacePresets.AtlasCancel", "Cancel", "取消"};
constexpr Label atlasRevoked{"CoSFacePresets.AtlasRevoked", "Authorization revoked. Please sign in again.", "授权已取消，请重新登录。"};
constexpr Label atlasRequired{"CoSFacePresets.AtlasRequired", "Please sign in again.", "请重新登录。"};
constexpr Label atlasOffline{"CoSFacePresets.AtlasOffline", "Unable to verify the account right now.", "暂时无法验证账号。"};
constexpr Label atlasInstall{"CoSFacePresets.AtlasInstall", "Unable to start sign-in. Restart the game or update CoS Face Presets.", "暂时无法启动登录，请重启游戏或更新 CoS Face Presets。"};
constexpr Label atlasStorage{"CoSFacePresets.AtlasStorage", "Unable to access the Windows login session store.", "无法读取或保存 Windows 登录状态。"};
constexpr Label atlasLocalLogout{"CoSFacePresets.AtlasLocalLogout", "Signed out here. Revoke the device in account settings if needed.", "本机已退出，可在个人中心取消此设备的授权。"};
constexpr Label updateHint{"CoSFacePresets.Update",
    "Check for updates on the Nexus Addons page.", "可在 Nexus 插件页面检查更新。"};
constexpr std::array labels{importButton, exportButton, inspectButton, inspectedItem, inspectHint,
    inspectCopy, inspectWaiting, inspectBinding, inspectDialog, inspectPlayer, inspectCharacter, inspectData, inspectReady,
    currentItem, originalItem, popupTitle, pasteHint,
    confirmButton, cancelButton, kitHint, raceHint, invalidOptionsHint, keepSexLabel, keepSexHint,
    appliedKitHint, exportTitle, copyButton,
    saveButton, copiedHint, savedHint, shareButton, shareHint, sharePreviewHint, shareAuthorize, shareWorking, shareSaved,
    shareLink, shareLinkCopied, shareRetry, shareLimited, shareInvalid, shareUnavailable, shareAccountChanged,
    sharePreviewChanged, photoCaptureError, saveError, clipboardError, exportError, crossSexHint,
    invalidCodeHint, importBindingsHint, noPreviewHint, alreadyMatchesHint, appliedHint, unavailableHint,
    applyingHint, sendErrorHint, optionsHint, creationOptionsHint, creationRequiresKitHint, partialImportButton,
    partialOptionsHint, partialReasonHint, partialSexHint, partialNoneHint, presetOptionLabel,
    faceOptionLabel, colorOptionLabel, otherOptionLabel, partialKitAppliedHint, retainedColorsLabel, retainedPresetsLabel, partialAppliedHint, selectPresetSexHint, noApplicableOptionsHint,
    draftChangedHint, windowUnavailableHint,
    screenMissingHint, versionLabel, languageLabel, languageSaveError, updateHint, atlasSignIn, atlasSignOut, atlasSwitch, atlasWaiting,
    atlasChecking, atlasCancel, atlasRevoked, atlasRequired, atlasOffline, atlasInstall, atlasStorage, atlasLocalLogout,
    atlasOpenDevice, atlasCopyDevice, atlasDeviceCopied, atlasDeviceHelp, atlasExpired, atlasDenied};
const Label* exportFeedback = nullptr;

const char* Localized(const Label& text)
{
    return renderChinese ? text.chinese : text.english;
}

struct InterfaceFont {
    bool pushed = false;

    InterfaceFont()
    {
        if (interfaceLanguage != chat::InterfaceLanguage::SimplifiedChinese) return;
        const auto* font = ImGui::GetFont();
        if (font->FindGlyphNoFallback(L'导') && font->FindGlyphNoFallback(L'语')
            && font->FindGlyphNoFallback(L'览') && font->FindGlyphNoFallback(L'权')) {
            renderChinese = true;
            return;
        }
        if (!api->SwapChain) return;
        if (!chineseFontAttempted) {
            chineseFontAttempted = true;
            chineseFonts.Build();
        }
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        if (SUCCEEDED(static_cast<IDXGISwapChain*>(api->SwapChain)->GetDevice(IID_PPV_ARGS(device.GetAddressOf())))
            && chineseFonts.EnsureTexture(device.Get())) {
            ImGui::PushFont(chineseFonts.Font());
            renderChinese = pushed = true;
        }
    }

    ~InterfaceFont()
    {
        if (pushed) ImGui::PopFont();
        renderChinese = false;
    }
};

const Label* ImportFeedback(face::ImportState status)
{
    using face::ImportState;
    switch (status) {
    case ImportState::InvalidCode: return &invalidCodeHint;
    case ImportState::BindingsUnavailable: return &importBindingsHint;
    case ImportState::NoPreview: return &noPreviewHint;
    case ImportState::OtherRace: return &raceHint;
    case ImportState::InvalidOptions: return &invalidOptionsHint;
    case ImportState::PartialAvailable: return &partialOptionsHint;
    case ImportState::PartialSelectSex: return &partialSexHint;
    case ImportState::PartialNoApplicableOptions: return &partialNoneHint;
    case ImportState::CreationRequiresKit: return &creationRequiresKitHint;
    case ImportState::CreationSelectSex: return &selectPresetSexHint;
    case ImportState::CreationNoApplicableOptions: return &noApplicableOptionsHint;
    case ImportState::DraftChanged: return &draftChangedHint;
    case ImportState::AlreadyMatches: return &alreadyMatchesHint;
    case ImportState::Applied: return &appliedHint;
    case ImportState::AppliedAcrossSex: return &crossSexHint;
    case ImportState::AppliedWithKitOptions: return &appliedKitHint;
    default: return &unavailableHint;
    }
}

UINT HandleImport(HWND window, UINT message, WPARAM, LPARAM)
{
    if (!importMessage || message != importMessage || window != gameWindow) return message;
    if (GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId()) return 0;
    std::lock_guard lock(importMutex);
    if (!queuedImport) return 0;
    const auto request = *queuedImport;
    queuedImport.reset();
    try {
        std::optional<face::PartialImportPlan> fallback;
        const auto status = face::ImportPreview(client, request.target, request.before, request.appearance, request.keepSex,
            request.partial ? nullptr : &fallback);
        const auto succeeded = status == face::ImportState::Applied || status == face::ImportState::AppliedAcrossSex
            || status == face::ImportState::AppliedWithKitOptions || status == face::ImportState::AlreadyMatches;
        const auto appliedPartial = request.partial && succeeded;
        const auto* feedbackMessage = appliedPartial
            ? (status == face::ImportState::AppliedWithKitOptions ? &partialKitAppliedHint : &partialAppliedHint)
            : ImportFeedback(status);
        importFeedback = {request.revision, feedbackMessage, succeeded};
        if (fallback) importFeedback.offer = PartialImportOffer{request, *fallback};
    } catch (...) {
        importFeedback = {request.revision, &unavailableHint};
    }
    return 0;
}

// The caller holds importMutex while publishing work to the game thread.
void PostImport(const ImportRequest& request)
{
    queuedImport = request;
    importFeedback = {request.revision, &applyingHint};
    if (!PostMessageW(gameWindow, importMessage, 0, 0)) {
        queuedImport.reset();
        importFeedback = {request.revision, &sendErrorHint};
    }
}

void QueueImport(const face::PreviewTarget& expectedTarget)
{
    std::unique_lock lock(importMutex, std::try_to_lock);
    if (!lock || queuedImport) return;
    face::Appearance appearance{};
    const auto decoded = face::Decode(importText.data(), appearance);
    if (decoded != face::ImportState::Ready) {
        importFeedback = {importRevision, ImportFeedback(decoded)};
        return;
    }

    try {
        const auto& target = expectedTarget;
        const auto current = face::ReadAppearanceAt(client, target);
        const auto status = face::CheckImport(current, appearance, keepCurrentSex);
        if (status != face::ImportState::Ready) {
            importFeedback = {importRevision, ImportFeedback(status), status == face::ImportState::AlreadyMatches};
            return;
        }
        PostImport({appearance, target, current, keepCurrentSex, importRevision});
    } catch (...) {
        importFeedback = {importRevision, &unavailableHint};
    }
}

void QueuePartialImport(const face::PreviewTarget& expectedTarget)
{
    std::unique_lock lock(importMutex, std::try_to_lock);
    if (!lock || queuedImport || importFeedback.revision != importRevision || !importFeedback.offer) return;
    const auto& offer = *importFeedback.offer;
    if (offer.source.target != expectedTarget) {
        importFeedback = {importRevision, &draftChangedHint};
        return;
    }
    const auto& source = offer.source;
    PostImport({offer.plan.appearance, source.target, source.before, false, source.revision, true});
}

ImportFeedbackState ReadImportFeedback()
{
    std::unique_lock lock(importMutex, std::try_to_lock);
    if (!lock) return {importRevision, &applyingHint};
    return importFeedback.revision == importRevision ? importFeedback : ImportFeedbackState{};
}

const Label& InspectionMessage(face::InspectionState state)
{
    using face::InspectionState;
    switch (state) {
    case InspectionState::Ready: return inspectReady;
    case InspectionState::Dialog: return inspectDialog;
    case InspectionState::Player: return inspectPlayer;
    case InspectionState::Character: return inspectCharacter;
    case InspectionState::Data: return inspectData;
    default: return inspectionEntry ? inspectWaiting : inspectBinding;
    }
}

face::InspectionSnapshot CurrentInspection(std::uint64_t* generation = nullptr)
{
    using namespace face;
    std::lock_guard lock(inspectionMutex);
    if (generation) *generation = inspectionGeneration;
    if (inspectionCalls.load()) return {};
    if (inspectionSnapshot.target.dialog.handle && !InspectionStillOpen(client, inspectionSnapshot))
        inspectionSnapshot = {};
    const auto dialog = inspectionSnapshot.target.dialog.handle ? inspectionSnapshot.target.dialog
        : footer && footer->target.editor == Editor::Inspection ? footer->target.dialog : Window{};
    if (!dialog.handle) return inspectionSnapshot;
    Registry registry{};
    Address character = 0;
    if (!ReadRegistry(client, registry) || !ReadInspectionDialog(client, registry, dialog, character))
        return {InspectionState::Dialog};
    if (!character) return inspectionSnapshot;
    // As long as a live binding exists it takes priority. Do not substitute
    // an earlier snapshot for an invalid or changing live record.
    const auto target = ReadInspectedCharacter(client, dialog, character);
    if (!target) return {InspectionState::Character};
    const auto capture = ReadAppearanceAt(client, *target);
    if (capture.state != State::Ready) return {InspectionState::Data};
    return {InspectionState::Ready, *target, capture};
}

bool SameInspectedExport()
{
    std::uint64_t generation = 0;
    const auto current = CurrentInspection(&generation);
    return generation == exportGeneration && current.state == face::InspectionState::Ready
        && current.target == exportTarget && current.capture == exportCapture;
}

void OpenExport()
{
    try {
        if (!footer) return;
        if (footer->target.editor == face::Editor::Inspection) {
            const auto current = CurrentInspection(&exportGeneration);
            if (current.state != face::InspectionState::Ready || current.target.dialog != footer->target.dialog) {
                if (api->GUI_SendAlert) api->GUI_SendAlert(Localized(current.state == face::InspectionState::Ready
                    ? inspectWaiting : InspectionMessage(current.state)));
                return;
            }
            exportTarget = current.target;
            exportCapture = current.capture;
        } else {
            exportTarget = footer->target;
            exportCapture = face::ReadAppearanceAt(client, exportTarget);
        }
        if (exportCapture.state == face::State::Ready) {
            exportPreview = true;
            exportFeedback = nullptr;
            savedPath.clear();
            if (!photoRequest && !shareWork.valid() && (shareResult.state == "published"
                || !shareAttempt || shareAttempt->code != face::Encode(exportCapture.preview))) {
                shareAttempt.reset();
                shareResult = {};
                shareFeedback = nullptr;
            }
            exportPopupOpen = true;
            ImGui::OpenPopup(Localized(exportTitle));
            return;
        }
    } catch (...) {
        exportCapture = {};
    }
    if (api->GUI_SendAlert) api->GUI_SendAlert(Localized(exportError));
}

void CopyCode(const face::Code& code)
{
    savedPath.clear();
    exportFeedback = &clipboardError;
    if (ImGui::GetIO().SetClipboardTextFn) {
        ImGui::SetClipboardText(code.data());
        exportFeedback = &copiedHint;
    }
}

std::filesystem::path ExportDirectory()
{
    return addonDirectory.empty() ? std::filesystem::path{} : addonDirectory / "exports";
}

void SaveCode(const face::Code& code)
{
    savedPath.clear();
    exportFeedback = &saveError;
    try {
        if (const auto saved = face::SaveCodeText(ExportDirectory(), code, exportPreview, exportCapture.editor)) {
            savedPath = saved->u8string();
            exportFeedback = &savedHint;
        }
    } catch (...) {
        savedPath.clear();
    }
}

bool ShareBusy()
{
    return photoRequest.has_value() || shareWork.valid();
}

void QueueShare(const face::Code& code, const std::string& uid)
{
    if (ShareBusy() || !exportPreview || exportCapture.editor != face::Editor::Makeover || !api->SwapChain) return;
    if (uid.empty() || uid.find_first_not_of("0123456789") != std::string::npos) return;
    shareFeedback = &shareRetry;
    try {
        if (!shareAttempt || shareAttempt->code != code || shareAttempt->uid != uid) {
            GUID id{};
            if (FAILED(CoCreateGuid(&id))) return;
            wchar_t formatted[40]{};
            if (!StringFromGUID2(id, formatted, static_cast<int>(std::size(formatted)))) return;
            std::string key;
            for (std::size_t i = 1; i <= 36; ++i) {
                const auto c = formatted[i];
                key.push_back(static_cast<char>(c >= L'A' && c <= L'F' ? c - L'A' + L'a' : c));
            }
            shareAttempt = ShareAttempt{code, uid, std::move(key)};
        }
        shareResult = {};
        photoRequest = PhotoRequest{exportTarget, exportCapture.preview, *shareAttempt};
        photoAreaCancel = std::stop_source{};
        auto reader = client;
        reader.stop = photoAreaCancel.get_token();
        photoAreaWork = std::async(std::launch::async, [reader, target = exportTarget] {
            return face::ReadMakeoverPhotoArea(reader, target);
        });
        shareFeedback = &shareWorking;
    } catch (...) {
        photoRequest.reset();
    }
}

void ResetPhotoFrame()
{
    photoAreaCancel.request_stop();
    photoAreaWork = {};
    photoRequest.reset();
    photoFrame.Reset();
}

atlas::login::Publication SendShare(const PhotoRequest& request, const chat::ScreenshotPixels& pixels, std::stop_token stop)
{
    const auto photos = face::MakePreviewPhotos(pixels, *request.crop);
    if (!photos) return {"captureError", {}, {}};
    auto body = std::string(R"({"uid":")") + request.share.uid + R"(","requestId":")" + request.share.id
        + R"(","template":")" + request.share.code.data() + R"(","images":[)";
    constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    for (std::size_t i = 0; i < photos->size(); ++i) {
        const auto& png = (*photos)[i];
        const auto size = static_cast<DWORD>(png.size());
        DWORD encoded = 0;
        if (!CryptBinaryToStringA(png.data(), size, flags, nullptr, &encoded)) return {"captureError", {}, {}};
        std::string image(encoded, '\0');
        if (!CryptBinaryToStringA(png.data(), size, flags, image.data(), &encoded)) return {"captureError", {}, {}};
        if (i) body.push_back(',');
        body.push_back('"');
        body.append(image.data(), encoded);
        body.push_back('"');
    }
    body += "]}";
    return atlas::login::PublishAppearance(body, stop);
}

void CaptureExportPhoto()
{
    if (shareWork.valid()) {
        if (shareWork.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        try { shareResult = shareWork.get(); } catch (...) { shareResult = {}; }
        const auto& state = shareResult.state;
        shareFeedback = &shareRetry;
        if (state == "published") shareFeedback = &shareSaved;
        else if (state == "captureError") shareFeedback = &photoCaptureError;
        else if (state == "accountChanged") shareFeedback = &shareAccountChanged;
        else if (state == "invalid") shareFeedback = &shareInvalid;
        else if (state == "limited") shareFeedback = &shareLimited;
        else if (state == "signIn") shareFeedback = &atlasRequired;
        else if (state == "missing") shareFeedback = &atlasInstall;
        else if (state == "unavailable") shareFeedback = &shareUnavailable;
        else if (state == "forbidden") shareFeedback = &shareAuthorize;
        return;
    }
    if (!photoRequest) return;
    try {
        auto& request = *photoRequest;
        if (!request.crop) {
            const auto current = face::ReadAppearanceAt(client, request.target);
            if (current.state != face::State::Ready || current.preview != request.appearance) {
                ResetPhotoFrame();
                shareFeedback = &sharePreviewChanged;
                return;
            }
            if (photoAreaWork.valid() && photoAreaWork.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            if (photoAreaWork.valid()) request.crop = photoAreaWork.get();
            if (request.crop && photoFrame.Begin(static_cast<IDXGISwapChain*>(api->SwapChain))) {
                request.deadline = GetTickCount64() + 2000;
                return;
            }
        } else {
            const auto state = photoFrame.Poll();
            if (state == chat::SnapshotState::Pending && GetTickCount64() < request.deadline) return;
            if (state == chat::SnapshotState::Ready) {
                auto pixels = photoFrame.Pixels();
                shareCancel = std::stop_source{};
                shareWork = std::async(std::launch::async, [request = std::move(request), pixels = std::move(pixels), stop = shareCancel.get_token()] {
                    if (!pixels || !request.crop) return atlas::login::Publication{"captureError", {}, {}};
                    return SendShare(request, *pixels, stop);
                });
                ResetPhotoFrame();
                return;
            }
        }
    } catch (...) {}
    ResetPhotoFrame();
    shareFeedback = &photoCaptureError;
}

struct PopupSpacing {
    PopupSpacing()
    {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {18, 16});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {9, 10});
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {10, 7});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6);
    }
    ~PopupSpacing() { ImGui::PopStyleVar(5); }
};

struct CodeField {
    float width;
    float height;
    std::size_t columns;
};

CodeField PopupCodeField()
{
    const auto& style = ImGui::GetStyle();
    const auto width = std::clamp(ImGui::GetIO().DisplaySize.x - 2 * style.WindowPadding.x - 24.0f, 120.0f, 460.0f);
    const auto room = width - 2 * style.FramePadding.x - style.ScrollbarSize;
    const auto columns = static_cast<std::size_t>(std::clamp(room / ImGui::CalcTextSize("W").x, 6.0f, 64.0f));
    const auto maxCodeLength = face::Code{}.size() - 1;
    const auto rows = std::min((maxCodeLength + columns - 1) / columns, std::size_t{8});
    const auto height = ImGui::GetTextLineHeight() * static_cast<float>(rows) + 2 * style.FramePadding.y;
    return {width, height, columns};
}

int WrapImportText(ImGuiInputTextCallbackData* input)
{
    try {
        const auto columns = *static_cast<const std::size_t*>(input->UserData);
        const std::string_view raw(input->Buf, static_cast<std::size_t>(input->BufTextLen));
        if (std::any_of(raw.begin(), raw.end(), [](char c) { return static_cast<unsigned char>(c) > 127; }))
            return 0;
        const auto wrapped = face::code::Wrap(raw, columns);
        if (wrapped == raw || wrapped.size() >= static_cast<std::size_t>(input->BufSize)) return 0;
        const auto position = [&](int index) {
            const auto prefix = raw.substr(0, static_cast<std::size_t>(index));
            const auto count = static_cast<std::size_t>(std::count_if(prefix.begin(), prefix.end(),
                [](char c) { return !face::code::IsWhitespace(c); }));
            return static_cast<int>(count ? count + (count - 1) / columns : 0);
        };
        const auto cursor = position(input->CursorPos);
        const auto selectionStart = position(input->SelectionStart);
        const auto selectionEnd = position(input->SelectionEnd);
        input->DeleteChars(0, input->BufTextLen);
        input->InsertChars(0, wrapped.c_str());
        input->CursorPos = cursor;
        input->SelectionStart = selectionStart;
        input->SelectionEnd = selectionEnd;
    } catch (...) {
        // Keep the editable text available even if it cannot be reflowed.
    }
    return 0;
}

void DrawDeviceAuthorization(const atlas::login::Status& status)
{
    ImGui::TextUnformatted(Localized(atlasWaiting));
    if (!status.userCode.empty()) {
        ImGui::TextUnformatted(Localized(atlasDeviceHelp));
        ImGui::TextUnformatted(status.userCode.c_str());
        ImGui::TextUnformatted("gw2.org.cn/oauth/consent");
        if (ImGui::Button(Localized(atlasOpenDevice))) atlasLogin.Command("openDevicePage");
        if (ImGui::GetIO().SetClipboardTextFn) {
            ImGui::SameLine();
            if (ImGui::Button(Localized(atlasCopyDevice))) {
                ImGui::SetClipboardText(status.userCode.c_str());
                if (api->GUI_SendAlert) api->GUI_SendAlert(Localized(atlasDeviceCopied));
            }
        }
        ImGui::SameLine();
    }
    if (ImGui::Button(Localized(atlasCancel))) atlasLogin.Command("cancelLogin");
}

void DrawExportPopup()
{
    if (!exportPopupOpen) return;
    const PopupSpacing spacing;
    if (ImGui::BeginPopupModal(Localized(exportTitle), &exportPopupOpen, ImGuiWindowFlags_AlwaysAutoResize)) {
        const auto field = PopupCodeField();
        const auto busy = ShareBusy();
        const bool inspecting = exportCapture.editor == face::Editor::Inspection;
        if (inspecting && !SameInspectedExport()) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            exportPopupOpen = false;
            exportCapture = {};
            exportTarget = {};
            return;
        }
        if (inspecting) {
            ImGui::TextUnformatted(Localized(inspectedItem));
        } else if (exportCapture.editor == face::Editor::Creation) {
            ImGui::TextUnformatted(Localized(currentItem));
        } else {
            ImGui::SetNextItemWidth(field.width);
            if (ImGui::BeginCombo("##FaceExportSource", Localized(exportPreview ? currentItem : originalItem))) {
                const auto current = ImGui::Selectable(Localized(currentItem), exportPreview);
                const auto original = ImGui::Selectable(Localized(originalItem), !exportPreview);
                if (!busy && (current || original)) {
                    exportPreview = current;
                    exportFeedback = nullptr;
                    savedPath.clear();
                }
                ImGui::EndCombo();
            }
        }
        const auto code = face::Encode(exportPreview ? exportCapture.preview : exportCapture.original);
        auto formatted = face::code::Wrap(code.data(), field.columns);
        ImGui::InputTextMultiline("##FaceExportCode", formatted.data(), formatted.size() + 1,
            {field.width, field.height}, ImGuiInputTextFlags_ReadOnly);
        ImGui::Separator();
        if (ImGui::Button(Localized(copyButton))) CopyCode(code);
        ImGui::SameLine();
        if (ImGui::Button(Localized(saveButton))) SaveCode(code);
        if (exportFeedback) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + field.width);
            ImGui::TextUnformatted(Localized(*exportFeedback));
            if (!savedPath.empty()) ImGui::TextUnformatted(reinterpret_cast<const char*>(savedPath.c_str()));
            ImGui::PopTextWrapPos();
        }
        ImGui::Spacing();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + field.width);
        if (exportPreview && exportCapture.editor == face::Editor::Makeover && api->SwapChain) {
            if (!busy && shareResult.state != "published") {
                atlasLogin.Poll();
                const auto& status = atlasLogin.Current();
                if ((status.state == "signedIn" || status.state == "signedOut") && !status.supportsSharing)
                    ImGui::TextUnformatted(Localized(atlasInstall));
                else if (status.state == "signedIn" && status.canPublish && shareResult.state != "forbidden") {
                    if (ImGui::Button(Localized(shareButton))) QueueShare(code, status.uid);
                } else if (status.state == "signedIn") {
                    if (ImGui::Button(Localized(shareAuthorize))) {
                        shareResult = {};
                        shareFeedback = nullptr;
                        atlasLogin.Command("authorizeSharing");
                    }
                } else if (status.state == "authorizing") DrawDeviceAuthorization(status);
                else if (status.state == "verifying") ImGui::TextUnformatted(Localized(atlasChecking));
                else if (status.state == "missing") ImGui::TextUnformatted(Localized(atlasInstall));
                else {
                    if (status.state == "deviceExpired") ImGui::TextUnformatted(Localized(atlasExpired));
                    if (status.state == "deviceDenied") ImGui::TextUnformatted(Localized(atlasDenied));
                    if (ImGui::Button(Localized(atlasSignIn))) atlasLogin.Command("authorizeSharing");
                }
                ImGui::TextUnformatted(Localized(shareHint));
            }
            if (shareFeedback) ImGui::TextUnformatted(Localized(*shareFeedback));
            if (shareResult.state == "published") {
                ImGui::TextUnformatted(shareResult.title.c_str());
                if (ImGui::Button(Localized(shareLink))) {
                    if (ImGui::GetIO().SetClipboardTextFn) {
                        ImGui::SetClipboardText(shareResult.url.c_str());
                        shareFeedback = &shareLinkCopied;
                    } else shareFeedback = &clipboardError;
                }
            }
        } else {
            ImGui::TextUnformatted(Localized(inspecting ? inspectHint : sharePreviewHint));
        }
        ImGui::PopTextWrapPos();
        ImGui::EndPopup();
    }
    if (!exportPopupOpen && exportCapture.editor == face::Editor::Inspection) {
        exportCapture = {};
        exportTarget = {};
    }
}

void DrawAtlasLogin()
{
    atlasLogin.Poll();
    const auto& status = atlasLogin.Current();
    ImGui::Separator();
    if (status.state == "authorizing") {
        DrawDeviceAuthorization(status);
        return;
    }
    if (status.state == "verifying") {
        ImGui::TextUnformatted(Localized(atlasChecking));
        return;
    }
    if (status.state == "missing" || status.state == "storageError") {
        ImGui::TextWrapped("%s", Localized(status.state == "missing" ? atlasInstall : atlasStorage));
        return;
    }
    if (status.state == "revoked") ImGui::TextWrapped("%s", Localized(atlasRevoked));
    if (status.state == "required") ImGui::TextWrapped("%s", Localized(atlasRequired));
    if (status.state == "deviceExpired") ImGui::TextWrapped("%s", Localized(atlasExpired));
    if (status.state == "deviceDenied") ImGui::TextWrapped("%s", Localized(atlasDenied));
    if (status.state == "offline") ImGui::TextWrapped("%s", Localized(atlasOffline));
    if (status.state == "localLogout") ImGui::TextWrapped("%s", Localized(atlasLocalLogout));
    if (!status.nickname.empty()) {
        ImGui::TextWrapped("%s · UID %s", status.nickname.c_str(), status.uid.c_str());
        if (status.state == "signedIn" && !status.canPublish && ImGui::Button(Localized(shareAuthorize)))
            atlasLogin.Command("authorizeSharing");
        if (ImGui::Button(Localized(atlasSwitch))) atlasLogin.Command("authorizeSharing");
        ImGui::SameLine();
        if (ImGui::Button(Localized(atlasSignOut))) atlasLogin.Command("logout");
    } else if (ImGui::Button(Localized(atlasSignIn))) atlasLogin.Command("authorizeSharing");
}

void DrawOptions()
{
    if (!api) return;
    ImGui::SetCurrentContext(static_cast<ImGuiContext*>(api->ImguiContext));
    const InterfaceFont font;
    const char* languages[]{"English", renderChinese ? "简体中文" : "Simplified Chinese"};
    auto selected = interfaceLanguage == chat::InterfaceLanguage::English ? 0 : 1;
    ImGui::SetNextItemWidth(170);
    if (ImGui::Combo(Localized(languageLabel), &selected, languages, IM_ARRAYSIZE(languages))) {
        interfaceLanguage = selected == 0 ? chat::InterfaceLanguage::English : chat::InterfaceLanguage::SimplifiedChinese;
        languageSaveFailed = !chat::SaveInterfaceLanguage(addonDirectory, interfaceLanguage);
    }
    if (languageSaveFailed) ImGui::TextWrapped("%s", Localized(languageSaveError));
    if (!renderChinese && interfaceLanguage == chat::InterfaceLanguage::SimplifiedChinese)
        ImGui::TextWrapped("%s", "Simplified Chinese requires a Chinese font in Windows or Nexus.");
    ImGui::Text("%s %u.%u.%u", Localized(versionLabel), static_cast<unsigned>(version.Major),
        static_cast<unsigned>(version.Minor), static_cast<unsigned>(version.Build));
    if (!client.layout.Makeover() || !client.layout.Creation() || !client.layout.Inspection())
        ImGui::TextWrapped("%s", Localized(screenMissingHint));
    ImGui::TextWrapped("%s", Localized(optionsHint));
    if (ImGui::Button(Localized(inspectCopy))) {
        const auto current = CurrentInspection();
        if (current.state == face::InspectionState::Ready) {
            inspectionFeedback = &clipboardError;
            if (ImGui::GetIO().SetClipboardTextFn) {
                ImGui::SetClipboardText(face::Encode(current.capture.preview).data());
                inspectionFeedback = &copiedHint;
            }
        } else {
            inspectionFeedback = &InspectionMessage(current.state);
            nextFooterSearch = 0;
        }
        inspectionFeedbackUntil = ImGui::GetTime() + 3;
    }
    const auto& message = inspectionFeedback && ImGui::GetTime() < inspectionFeedbackUntil
        ? *inspectionFeedback : InspectionMessage(CurrentInspection().state);
    ImGui::TextWrapped("%s", Localized(message));
    ImGui::TextWrapped("%s", Localized(updateHint));
    DrawAtlasLogin();
}

void DrawRetainedOptions(const PartialImportOffer& offer, float width)
{
    const auto& preset = offer.source.appearance;
    const auto& kept = offer.plan.appearance;
    std::array<bool, 45> grouped{};
    constexpr std::array<std::array<std::size_t, 2>, 4> pairs{{{0, 1}, {4, 5}, {12, 13}, {16, 17}}};
    constexpr std::array<std::size_t, 6> colors{14, 15, 30, 32, 37, 44};
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::TextUnformatted(Localized(partialReasonHint));
    ImGui::PopTextWrapPos();
    unsigned rows = 0;
    for (std::size_t slot = 0; slot < preset.size(); ++slot) rows += preset[slot] != kept[slot];
    const auto height = std::min(160.0f, ImGui::GetTextLineHeightWithSpacing() * static_cast<float>(rows + 1));
    if (ImGui::BeginChild("##RetainedAppearanceOptions", {width, height}, true)) {
        for (std::size_t index = 0; index < pairs.size(); ++index) {
            const auto [first, second] = pairs[index];
            grouped[first] = grouped[second] = true;
            if (preset[first] == kept[first] && preset[second] == kept[second]) continue;
            auto title = std::string(Localized(first == 12 ? faceOptionLabel : presetOptionLabel));
            if (first != 12) title += " " + std::to_string(index + 1);
            ImGui::BulletText("%s: %u/%u -> %u/%u", title.c_str(),
                static_cast<unsigned>(preset[first]), static_cast<unsigned>(preset[second]),
                static_cast<unsigned>(kept[first]), static_cast<unsigned>(kept[second]));
        }
        for (std::size_t slot = 0; slot < preset.size(); ++slot) {
            if (grouped[slot] || preset[slot] == kept[slot]) continue;
            const auto color = std::find(colors.begin(), colors.end(), slot);
            const auto number = color == colors.end() ? slot + 1 : static_cast<std::size_t>(color - colors.begin()) + 1;
            ImGui::BulletText("%s %u: %u -> %u", Localized(color == colors.end() ? otherOptionLabel : colorOptionLabel),
                static_cast<unsigned>(number), static_cast<unsigned>(preset[slot]), static_cast<unsigned>(kept[slot]));
        }
    }
    ImGui::EndChild();
}

void DrawImportPopup(const std::optional<face::FooterPosition>& position)
{
    if (!importPopupOpen) return;
    const PopupSpacing spacing;
    const auto* title = Localized(popupTitle);
    if (ImGui::BeginPopupModal(title, &importPopupOpen, ImGuiWindowFlags_AlwaysAutoResize)) {
        auto field = PopupCodeField();
        auto feedback = ReadImportFeedback();
        if (!position || position->editor == face::Editor::Inspection || feedback.succeeded) {
            if (position && api->GUI_SendAlert && feedback.message) api->GUI_SendAlert(Localized(*feedback.message));
            ImGui::CloseCurrentPopup();
            importPopupOpen = false;
        } else {
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::TextUnformatted(Localized(pasteHint));
            const auto textChanged = ImGui::InputTextMultiline("##PresetCode", importText.data(), importText.size(),
                {field.width, field.height}, ImGuiInputTextFlags_CallbackAlways, WrapImportText, &field.columns);
            if (ImGui::Checkbox(Localized(keepSexLabel), &keepCurrentSex) || textChanged) {
                ++importRevision;
                feedback = {};
            }
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + field.width);
            if (keepCurrentSex) ImGui::TextUnformatted(Localized(keepSexHint));
            ImGui::TextUnformatted(Localized(position->editor == face::Editor::Creation ? creationOptionsHint : kitHint));
            if (feedback.message) ImGui::TextUnformatted(Localized(*feedback.message));
            ImGui::PopTextWrapPos();
            const bool partialDetails = feedback.offer && footer && feedback.offer->source.target == footer->target;
            const bool partialAvailable = partialDetails && feedback.offer->plan.appearance != feedback.offer->source.before.preview;
            if (partialDetails) {
                const auto& plan = feedback.offer->plan;
                if (plan.retainedColors) ImGui::BulletText("%s %u", Localized(retainedColorsLabel), plan.retainedColors);
                if (plan.retainedPresets) ImGui::BulletText("%s %u", Localized(retainedPresetsLabel), plan.retainedPresets);
                DrawRetainedOptions(*feedback.offer, field.width);
            }
            ImGui::Separator();
            if (!partialDetails || partialAvailable) {
                if (ImGui::Button(Localized(partialAvailable ? partialImportButton : confirmButton)) && footer) {
                    if (partialAvailable) QueuePartialImport(footer->target);
                    else QueueImport(footer->target);
                }
                ImGui::SameLine();
            }
            if (ImGui::Button(Localized(cancelButton))) {
                ImGui::CloseCurrentPopup();
                importPopupOpen = false;
            }
        }
        ImGui::EndPopup();
    }
}

void DrawPreviewButtons()
{
    if (!api || (!client.layout.Makeover() && !client.layout.Creation() && !client.layout.Inspection())) return;
    ImGui::SetCurrentContext(static_cast<ImGuiContext*>(api->ImguiContext));
    auto position = footer ? face::ReadFooter(client, *footer) : std::nullopt;
    if (!position) footer.reset();
    const auto now = ImGui::GetTime();
    if (footerWork.valid() && footerWork.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            const auto found = footerWork.get();
            if (found) {
                position = face::ReadFooter(client, *found);
                if (position) footer = found;
            }
        } catch (...) {}
        nextFooterSearch = now + 0.4;
    }
    if (inspectionEntry) {
        // The event gives us the exact window, independently of background
        // registry scans. The settings action also works without screen bounds.
        std::lock_guard lock(inspectionMutex);
        if (inspectionSnapshot.target.dialog.handle && !face::InspectionStillOpen(client, inspectionSnapshot))
            inspectionSnapshot = {};
        const auto& target = inspectionSnapshot.target;
        if (target.dialog.handle && (!footer || footer->target.dialog != target.dialog)) {
            const face::FooterAnchor observed{target, target.dialog.panel, target.dialog.handle};
            if (const auto attached = face::ReadFooter(client, observed)) {
                position = attached;
                footer = observed;
            }
        }
    }
    if (!position && !footerWork.valid() && now >= nextFooterSearch) {
        try {
            footerCancel = std::stop_source{};
            auto reader = client;
            reader.stop = footerCancel.get_token();
            footerWork = std::async(std::launch::async, [reader] { return face::FindFooter(reader); });
        } catch (...) {}
        nextFooterSearch = now + 0.4;
    }
    if (!position && !importPopupOpen && !exportPopupOpen) return;

    const InterfaceFont font;
    const bool inspecting = position && position->editor == face::Editor::Inspection;
    const auto* importLabel = Localized(importButton);
    const auto* exportLabel = Localized(inspecting ? inspectButton : exportButton);
    const auto display = ImGui::GetIO().DisplaySize;
    const auto& style = ImGui::GetStyle();
    const auto width = ImGui::CalcTextSize(exportLabel).x + style.FramePadding.x * 2
        + (inspecting ? 0.0f : ImGui::CalcTextSize(importLabel).x + style.FramePadding.x * 2 + style.ItemSpacing.x);
    const auto height = ImGui::GetFrameHeight();
    ImVec2 point{};
    if (position) {
        constexpr float gap = 8;
        const auto left = position->left * display.x;
        if (inspecting) {
            const auto [x, y] = position->InspectionButton(display.x, display.y, width, height);
            point = {x, y};
        } else if (position->editor == face::Editor::Creation) {
            point.x = std::clamp(left, 0.0f, std::max(display.x - width - gap, 0.0f));
            point.y = position->top * display.y - height - gap;
        } else {
            const auto sameRow = left >= width + gap * 2;
            point.x = sameRow ? left - width - gap : gap;
            point.y = sameRow ? position->middle * display.y - height / 2
                : position->top * display.y - height - gap;
        }
        point.y = std::clamp(point.y, 0.0f, std::max(display.y - height, 0.0f));
    }
    ImGui::SetNextWindowPos(point);
    ImGui::SetNextWindowSize(position ? ImVec2(width, height) : ImVec2(1, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, {1, 1});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground
        | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoMove;
    const auto drawn = ImGui::Begin("##CoSFacePresetFooter", nullptr, flags);
    ImGui::PopStyleVar(3);
    if (drawn && position) {
        if (!inspecting) {
            if (ImGui::Button(importLabel) && gameWindow && importMessage) {
                importText = {};
                keepCurrentSex = false;
                ++importRevision;
                importPopupOpen = true;
                ImGui::OpenPopup(Localized(popupTitle));
            }
            if (ImGui::IsItemHovered() && (!gameWindow || !importMessage))
                ImGui::SetTooltip("%s", Localized(windowUnavailableHint));
            ImGui::SameLine();
        }
        if (ImGui::Button(exportLabel)) OpenExport();
    }
    DrawImportPopup(position);
    DrawExportPopup();
    ImGui::End();
}

void Load(AddonAPI_t* host)
{
    if (api || !host || !host->ImguiContext || !host->ImguiMalloc || !host->ImguiFree
        || !host->GUI_Register || !host->GUI_Deregister)
        return;
    client = face::ClientMemory(GetCurrentProcess(), reinterpret_cast<face::Address>(GetModuleHandleW(nullptr)));
    api = host;
    ImGui::SetAllocatorFunctions(reinterpret_cast<void* (*)(std::size_t, void*)>(host->ImguiMalloc),
        reinterpret_cast<void (*)(void*, void*)>(host->ImguiFree));
    ImGui::SetCurrentContext(static_cast<ImGuiContext*>(host->ImguiContext));
    if (host->Paths_GetAddonDirectory) {
        if (const auto* path = host->Paths_GetAddonDirectory("CoSFacePresets"); path && *path)
            addonDirectory = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(path)));
    }
    interfaceLanguage = chat::LoadInterfaceLanguage(addonDirectory);
    if (host->Localization_Set) {
        for (const auto& label : labels) {
            host->Localization_Set(label.id, "en", label.english);
            host->Localization_Set(label.id, "cn", label.chinese);
        }
    }
    if (host->SwapChain && host->WndProc_Register && host->WndProc_Deregister) {
        DXGI_SWAP_CHAIN_DESC description{};
        if (SUCCEEDED(static_cast<IDXGISwapChain*>(host->SwapChain)->GetDesc(&description))
            && description.OutputWindow) {
            DWORD owner = 0;
            GetWindowThreadProcessId(description.OutputWindow, &owner);
            if (owner == GetCurrentProcessId()) {
                gameWindow = description.OutputWindow;
                importMessage = RegisterWindowMessageW(L"CoSFacePresets.ImportPreview.V1");
                if (importMessage) host->WndProc_Register(HandleImport);
            }
        }
    }
    ObserveInspections(host);
    host->GUI_Register(RT_Render, DrawPreviewButtons);
    host->GUI_Register(RT_OptionsRender, DrawOptions);
    host->GUI_Register(RT_PreRender, CaptureExportPhoto);
}

void Unload()
{
    if (!api) return;
    api->GUI_Deregister(DrawOptions);
    api->GUI_Deregister(DrawPreviewButtons);
    api->GUI_Deregister(CaptureExportPhoto);
    StopObservingInspections();
    footerCancel.request_stop();
    footerWork = {};
    chineseFonts.Reset();
    chineseFontAttempted = false;
    languageSaveFailed = false;
    interfaceLanguage = chat::InterfaceLanguage::English;
    addonDirectory.clear();
    atlasLogin.Stop();
    ResetPhotoFrame();
    shareCancel.request_stop();
    shareWork = {};
    shareAttempt.reset();
    shareResult = {};
    shareFeedback = nullptr;
    if (gameWindow && importMessage) api->WndProc_Deregister(HandleImport);
    {
        std::lock_guard lock(importMutex);
        queuedImport.reset();
        importFeedback = {};
    }
    gameWindow = nullptr;
    importMessage = 0;
    importText = {};
    keepCurrentSex = false;
    importRevision = 0;
    footer.reset();
    nextFooterSearch = 0;
    importPopupOpen = false;
    exportPopupOpen = false;
    exportPreview = true;
    exportCapture = {};
    exportTarget = {};
    exportFeedback = nullptr;
    savedPath.clear();
    ImGui::SetCurrentContext(nullptr);
    api = nullptr;
}
}

extern "C" __declspec(dllexport) AddonDefinition_t* GetAddonDef()
{
    static AddonDefinition_t definition{
        0x903c01a2u, NEXUS_API_VERSION, name, version, "gw2.org.cn",
        "Import and export character presets, or export the character shown in Inspect Cosmetics.",
        Load, Unload, AF_DisableHotloading, UP_GitHub, updateLink,
    };
    return &definition;
}
