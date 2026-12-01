#include "Client.h"

#include <cmath>

namespace face {
namespace {
bool ReadProcess(void* process, Address source, void* target, std::size_t size)
{
    SIZE_T actual = 0;
    return ReadProcessMemory(process, reinterpret_cast<const void*>(source), target, size, &actual)
        && actual == size;
}

bool ReadableRange(void* process, Address source, std::size_t size, std::stop_token stop)
{
    if (!size || source < 0x10000 || size > std::numeric_limits<Address>::max() - source) return false;
    const auto end = source + size;
    void* allocation = nullptr;
    while (source < end) {
        if (stop.stop_requested()) return false;
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQueryEx(process, reinterpret_cast<const void*>(source), &region, sizeof(region))
            || region.State != MEM_COMMIT || (region.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        constexpr DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY
            | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (!(region.Protect & readable)) return false;
        if (!allocation) allocation = region.AllocationBase;
        if (allocation != region.AllocationBase) return false;
        const auto base = reinterpret_cast<Address>(region.BaseAddress);
        if (region.RegionSize > std::numeric_limits<Address>::max() - base) return false;
        const auto next = base + region.RegionSize;
        if (next <= source) return false;
        source = next;
    }
    return true;
}

struct ImportBinding {
    Address address;
    std::uint32_t entryChecksum;
};

bool MatchesImportBindings(const Memory& memory, std::span<const ImportBinding> bindings)
{
    // These checks guard the individual fixed-address calls made by an import.
    // A change elsewhere in the loaded image does not affect them.
    for (const auto& binding : bindings) {
        std::array<std::uint8_t, 24> entry{};
        if (!memory.Read(memory.image + binding.address, entry)
            || code::Crc32(entry) != binding.entryChecksum) return false;
    }
    return true;
}

bool ApplyAppearance(const Memory& memory, const PreviewTarget& target,
    const Appearance& existing, const Appearance& replacement)
{
    using SetField = void (*)(Address, std::uint32_t, std::uint8_t);
    using SetAppearance = void (*)(Address, const std::uint8_t*);
    using Refresh = void (*)(Address);
    if (target.editor == Editor::Creation) {
        const auto context = memory.image + memory.layout.creationContext;
        Registry registry{};
        if (!ReadRegistry(memory, registry) || ReadCreationRecord(memory, registry, target) != target.record)
            return false;
        using SetSex = void (*)(Address, std::uint32_t);
        if (existing[profile::sex] != replacement[profile::sex]) {
            reinterpret_cast<SetSex>(memory.image + memory.layout.setCreationSex)(context, replacement[profile::sex]);
            if (!ReadRegistry(memory, registry) || ReadCreationRecord(memory, registry, target) != target.record)
                return false;
        }

        // Group the draft fields before the scene rebuild reads the whole record.
        // The selected sex above also initializes the game's sex-specific creation defaults.
        std::memcpy(reinterpret_cast<void*>(target.record), replacement.data(), replacement.size());
        reinterpret_cast<Refresh>(memory.image + memory.layout.refreshControls)(target.controls.object);
        using RefreshModel = void (*)(Address, std::uint32_t);
        reinterpret_cast<RefreshModel>(memory.image + memory.layout.refreshCreationModel)(
            target.dialog.object + 0x58, static_cast<std::uint32_t>(replacement.size()));
        return true;
    }
    // The setter uses the currently selected sex to choose an alternate bank.
    // Select it before the bulk setter visits the earlier appearance slots.
    if (existing[profile::sex] != replacement[profile::sex])
        reinterpret_cast<SetField>(memory.image + memory.layout.setPreviewField)(
            target.model.object, static_cast<std::uint32_t>(profile::sex), replacement[profile::sex]);
    reinterpret_cast<SetAppearance>(memory.image + memory.layout.setPreviewAppearance)(
        target.model.object, replacement.data());
    reinterpret_cast<Refresh>(memory.image + memory.layout.refreshControls)(target.controls.object);
    reinterpret_cast<Refresh>(memory.image + memory.layout.refreshConfirmation)(target.dialog.object);
    return true;
}
}

Memory ClientMemory(HANDLE process, Address image)
{
    Memory memory{image, process, ReadProcess};
    memory.readable = ReadableRange;
    // Select by the functions we use, independent of the executable fingerprint.
    memory.layout = profile::china;
    if (!HasAppearanceImportBindings(memory, Editor::Makeover)) memory.layout = profile::naeu;
    return memory;
}

bool HasAppearanceImportBindings(const Memory& memory, Editor editor)
{
    const ImportBinding common[]{
        {memory.layout.validateAppearance, 0xe3099d3a},
        {memory.layout.refreshControls, 0x1039f4e4},
    };
    const ImportBinding creation[]{
        {memory.layout.validateAppearanceField, 0x1e471888},
        {memory.layout.setCreationSex, 0x6390a148},
        {memory.layout.refreshCreationModel, 0x969f4544},
    };
    const ImportBinding makeover[]{
        {memory.layout.setPreviewField, 0x548be9d0},
        {memory.layout.setPreviewAppearance, 0xebdf78d7},
        {memory.layout.refreshConfirmation, memory.layout.confirmationChecksum},
    };
    return memory.image && MatchesImportBindings(memory, common)
        && MatchesImportBindings(memory, editor == Editor::Creation ? std::span{creation} : std::span{makeover});
}

ImportState ImportPreview(const Memory& memory, const PreviewTarget& expectedTarget,
    const Capture& expected, const Appearance& appearance, bool keepCurrentSex,
    std::optional<PartialImportPlan>* fallback)
{
    if (fallback) fallback->reset();
    if (memory.context != GetCurrentProcess()
        || memory.image != reinterpret_cast<Address>(GetModuleHandleW(nullptr)))
        return ImportState::Unavailable;

    const auto& target = expectedTarget;
    const auto current = ReadAppearanceAt(memory, target);
    if (current.state == State::Ready && current != expected)
        return ImportState::DraftChanged;
    Appearance planned{};
    const auto status = CheckImport(current, appearance, keepCurrentSex, &planned);
    if (status != ImportState::Ready) return status;
    if (!HasAppearanceImportBindings(memory, target.editor)) return ImportState::BindingsUnavailable;

    if (target.editor == Editor::Makeover) {
        Address composite = 0;
        if (!memory.Read(target.model.object + 0xa8, composite) || !composite)
            return ImportState::Unavailable;
    }

    // This is the boolean validator, which checks all 45 slots and their
    // combinations. The separate assert-on-failure routine is for game data.
    const auto validate = reinterpret_cast<ValidateAppearance>(memory.image + memory.layout.validateAppearance);
    const auto optionSet = target.editor == Editor::Creation ? standardOptions : makeoverOptions;
    if (!validate(current.preview.data(), optionSet)) return ImportState::Unavailable;
    bool requiresKit = false;
    const auto selectedOptions = CheckImportOptions(target.editor, planned, validate, requiresKit);
    if (fallback && (selectedOptions == ImportState::CreationRequiresKit || selectedOptions == ImportState::InvalidOptions)) {
        const bool creationKit = selectedOptions == ImportState::CreationRequiresKit;
        if (planned[profile::sex] != current.preview[profile::sex])
            return creationKit ? ImportState::CreationSelectSex : ImportState::PartialSelectSex;
        const ImportBinding field[]{{memory.layout.validateAppearanceField, 0x1e471888}};
        if (!MatchesImportBindings(memory, field)) return ImportState::BindingsUnavailable;
        const auto validateField = reinterpret_cast<ValidateAppearanceField>(memory.image + memory.layout.validateAppearanceField);
        auto candidate = PlanPartialImport(current.preview, planned, validate, validateField, optionSet);
        if (!candidate) return creationKit ? ImportState::CreationNoApplicableOptions : ImportState::PartialNoApplicableOptions;
        *fallback = candidate;
        if (candidate->appearance == current.preview)
            return creationKit ? ImportState::CreationNoApplicableOptions : ImportState::PartialNoApplicableOptions;
        return creationKit ? ImportState::CreationRequiresKit : ImportState::PartialAvailable;
    }
    if (selectedOptions != ImportState::Ready) return selectedOptions;

    if (!ApplyAppearance(memory, target, current.preview, planned)) return ImportState::Unavailable;

    const auto updated = ReadAppearanceAt(memory, target);
    if (updated.state != State::Ready || updated.original != current.original)
        return ImportState::Unavailable;
    if (updated.preview != planned) {
        ApplyAppearance(memory, target, updated.preview, current.preview);
        return ImportState::Unavailable;
    }
    if (requiresKit) return ImportState::AppliedWithKitOptions;
    return planned[profile::sex] == appearance[profile::sex] ? ImportState::Applied : ImportState::AppliedAcrossSex;
}

std::optional<FooterAnchor> FindFooter(const Memory& memory)
{
    PreviewTarget target{};
    if (ReadAppearance(memory, &target).state != State::Ready) return {};
    Registry registry{};
    if (!ReadRegistry(memory, registry)) return {};
    const auto confirmButton = target.editor == Editor::Creation ? profile::creationContinueButton : 8u;
    std::optional<FooterAnchor> result;
    const auto complete = ForEachPanel(memory, registry, [&](std::uint32_t handle, Address panel) {
        if (IsChild(memory, target.dialog.panel, panel, confirmButton)) {
            const FooterAnchor anchor{target, panel, handle};
            if (ReadFooter(memory, anchor)) {
                if (result) return false;
                result = anchor;
            }
        }
        return true;
    });
    return complete ? result : std::nullopt;
}

std::optional<FooterPosition> ReadFooter(const Memory& memory, const FooterAnchor& anchor)
{
    Registry registry{};
    Address panel = 0;
    std::uint32_t handle = 0;
    std::array<float, 4> rect{};
    std::array<float, 2> viewport{};
    const auto& target = anchor.target;
    const auto confirmButton = target.editor == Editor::Creation ? profile::creationContinueButton : 8u;
    if (ReadAppearanceAt(memory, target).state != State::Ready
        || !ReadRegistry(memory, registry) || anchor.buttonHandle >= registry.size
        || !memory.Read(registry.table + anchor.buttonHandle * sizeof(Address), panel) || panel != anchor.buttonPanel
        || !memory.Read(panel + 0x270, handle) || handle != anchor.buttonHandle
        || !IsChild(memory, target.dialog.panel, panel, confirmButton)
        || !memory.Read(panel + 0x30, rect) || !memory.Read(memory.image + memory.layout.viewport, viewport))
        return {};
    if (target.editor == Editor::Creation) {
        std::uint32_t flags = 0;
        if (ReadCreationRecord(memory, registry, target) != target.record
            || !memory.Read(panel + 0x29c, flags) || (flags & 0x200))
            return {};
    } else if (!StillRegistered(memory, registry, target.dialog, memory.layout.dialogCallback)) {
        return {};
    }
    for (const auto value : rect) if (!std::isfinite(value)) return {};
    for (const auto size : viewport) if (!std::isfinite(size) || size < 100 || size > 16384) return {};
    if (rect[0] < 0 || rect[2] <= rect[0] || rect[0] >= viewport[0]
        || rect[1] < 0 || rect[3] <= rect[1] || rect[3] > viewport[1])
        return {};
    return FooterPosition{rect[0] / viewport[0],
        1 - (rect[1] + rect[3]) / (2 * viewport[1]), 1 - rect[3] / viewport[1], target.editor};
}

std::optional<PhotoArea> ReadMakeoverPhotoArea(const Memory& memory, const PreviewTarget& target)
{
    Registry registry{};
    std::array<float, 2> viewport{};
    if (target.editor != Editor::Makeover || !ReadRegistry(memory, registry)
        || !StillRegistered(memory, registry, target.dialog, memory.layout.dialogCallback)
        || !StillRegistered(memory, registry, target.model, memory.layout.previewCallback)
        || !IsChild(memory, target.dialog.panel, target.model.panel, 2)
        || !memory.Read(memory.image + memory.layout.viewport, viewport)) return {};
    for (const auto size : viewport) if (!std::isfinite(size) || size < 100 || size > 16384) return {};

    // The native paper doll creates its render surface as child 0 of the model panel.
    std::optional<PhotoArea> area;
    const auto complete = ForEachPanel(memory, registry, [&](std::uint32_t handle, Address panel) {
        if (!IsChild(memory, target.model.panel, panel, 0)) return true;
        std::array<float, 4> rect{};
        std::uint32_t flags = 0;
        if (area || !FindAttachment(memory, panel, handle, memory.layout.previewSurfaceCallback)
            || !memory.Read(panel + 0x29c, flags) || (flags & 0x200)
            || !memory.Read(panel + 0x30, rect)) return false;
        for (const auto value : rect) if (!std::isfinite(value)) return false;
        if (rect[0] < 0 || rect[1] < 0 || rect[2] > viewport[0] || rect[3] > viewport[1]
            || rect[2] - rect[0] < 48 || rect[3] - rect[1] < 48) return false;
        area = PhotoArea{rect[0] / viewport[0], 1 - rect[3] / viewport[1],
            rect[2] / viewport[0], 1 - rect[1] / viewport[1]};
        return true;
    });
    return complete && ReadAppearanceAt(memory, target).state == State::Ready ? area : std::nullopt;
}
}
