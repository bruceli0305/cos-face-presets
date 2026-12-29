#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <chrono>
#include <limits>
#include <stop_token>
#include <thread>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace face {
using Address = std::uintptr_t;
static_assert(sizeof(Address) == 8);
using Appearance = std::array<std::uint8_t, 45>;
using Code = std::array<char, 114>;

namespace profile {
struct InspectionOffsets {
    std::uint32_t dialogInterface = 0;
    std::uint32_t character = 0;
    std::uint32_t coreStats = 0;
    std::uint32_t owner = 0;
    std::uint32_t appearance = 0;

    bool Valid() const
    {
        // The interface and appearance use positive signed byte displacements.
        return dialogInterface >= 0x20 && dialogInterface <= 0x78 && dialogInterface % 8 == 0
            && character >= dialogInterface + sizeof(Address) && character <= 0x1000 && character % 8 == 0
            && coreStats >= 0x10 && coreStats <= 0x4000 && coreStats % 8 == 0
            && appearance >= 3 * sizeof(Address) && appearance < 0x80
            && owner >= appearance + sizeof(Appearance) && owner <= 0x1000 && owner % 8 == 0;
    }
    bool operator==(const InspectionOffsets&) const = default;
};

// Relative image addresses and verified field offsets for this client.
struct Layout {
    Address registry = 0;
    Address dialogCallback = 0;
    Address previewCallback = 0;
    Address previewSurfaceCallback = 0;
    Address dialogVtable = 0;
    Address previewVtable = 0;
    Address controlsCallback = 0;
    Address controlsVtable = 0;
    Address validateAppearance = 0;
    Address validateAppearanceField = 0;
    Address setPreviewField = 0;
    Address setPreviewAppearance = 0;
    Address refreshControls = 0;
    Address refreshConfirmation = 0;
    Address creationContext = 0;
    Address creationContextVtable = 0;
    Address creationCallback = 0;
    Address creationVtable = 0;
    Address creationEditorInterface = 0;
    Address creationSceneInterface = 0;
    Address setCreationSex = 0;
    Address refreshCreationModel = 0;
    Address viewport = 0;
    Address dialogInterface1 = 0;
    Address dialogInterface2 = 0;
    Address dialogInterface3 = 0;
    Address previewInterface1 = 0;
    Address previewInterface2 = 0;
    Address inspectionCallback = 0;
    Address inspectionVtable = 0;
    Address inspectionInterface = 0;
    Address characterVtable = 0;
    Address characterInterface = 0;
    Address coreStatsVtable = 0;
    InspectionOffsets inspectionOffsets{};
    Address inspectionSetter = 0;
    Address playerVtable = 0;
    std::uint32_t playerCharacter = 0;

    bool Makeover() const
    {
        return registry && viewport && controlsCallback && controlsVtable && dialogCallback && previewCallback
            && dialogVtable && dialogInterface1 && dialogInterface2 && dialogInterface3
            && previewVtable && previewInterface1 && previewInterface2;
    }

    bool Creation() const
    {
        return registry && viewport && controlsCallback && controlsVtable && creationCallback && creationContext
            && creationContextVtable && creationVtable && creationEditorInterface && creationSceneInterface;
    }

    bool Inspection() const
    {
        return registry && viewport && inspectionCallback && inspectionVtable && inspectionInterface
            && characterVtable && characterInterface && coreStatsVtable && inspectionOffsets.Valid();
    }

    bool InspectionEvent() const
    {
        return Inspection() && inspectionSetter && playerVtable && playerCharacter;
    }

    bool operator==(const Layout&) const = default;
};
inline constexpr std::uint32_t creationAppearanceStep = 3;
inline constexpr std::uint32_t creationContinueButton = 15;
inline constexpr std::size_t race = 27;
inline constexpr std::size_t sex = 29;
inline constexpr std::array<std::size_t, 8> alternateSlots{12, 13, 16, 17, 0, 1, 2, 31};
}

struct Memory {
    using ReadFunction = bool (*)(void*, Address, void*, std::size_t);
    Address image;
    void* context;
    ReadFunction read;
    profile::Layout layout{};
    using RangeFunction = bool (*)(void*, Address, std::size_t, std::stop_token);
    RangeFunction readable = nullptr;
    std::stop_token stop{};
    // Exact entry checksums from this load, including relocated operands.
    std::array<std::uint32_t, 8> entryChecksums{};

    template<class T>
    bool Read(Address address, T& value) const
    {
        return !stop.stop_requested() && address >= 0x10000 && read(context, address, &value, sizeof(value));
    }
};

enum class State { Ready, NoPreview, Unavailable };
enum class Editor { Makeover, Creation, Inspection };

struct Capture {
    State state = State::Unavailable;
    Appearance original{};
    Appearance preview{};
    Editor editor = Editor::Makeover;
    bool operator==(const Capture&) const = default;
};

template<class T, std::size_t N>
T Field(const std::array<std::uint8_t, N>& block, std::size_t offset)
{
    T result{};
    std::memcpy(&result, block.data() + offset, sizeof(result));
    return result;
}

struct Registry {
    Address table = 0;
    std::uint32_t size = 0;
    bool operator==(const Registry&) const = default;
};

inline bool ReadRegistry(const Memory& memory, Registry& registry)
{
    std::array<std::uint8_t, 24> block{};
    if (!memory.layout.registry || !memory.Read(memory.image + memory.layout.registry, block)) return false;
    registry = {Field<Address>(block, 8), Field<std::uint32_t>(block, 20)};
    const auto bytes = static_cast<std::size_t>(registry.size) * sizeof(Address);
    return registry.table >= 0x10000 && registry.table % alignof(Address) == 0 && registry.size > 0
        && bytes <= std::numeric_limits<Address>::max() - registry.table
        && memory.readable && memory.readable(memory.context, registry.table, bytes, memory.stop);
}

// A fixed buffer bounds allocation; the registry's actual readable extent bounds traversal.
template<class Visitor>
bool ForEachPanel(const Memory& memory, const Registry& registry, Visitor visit)
{
    std::array<Address, 256> panels{};
    auto slice = std::chrono::steady_clock::now();
    for (std::uint32_t first = 1; first < registry.size;) {
        Registry current{};
        if (memory.stop.stop_requested() || !ReadRegistry(memory, current) || current != registry) return false;
        const auto count = std::min<std::uint32_t>(static_cast<std::uint32_t>(panels.size()), registry.size - first);
        if (!memory.read(memory.context, registry.table + first * sizeof(Address), panels.data(), count * sizeof(Address)))
            return false;
        for (std::uint32_t index = 0; index < count; ++index) {
            if (memory.stop.stop_requested()) return false;
            if (panels[index] && !visit(first + index, panels[index])) return false;
        }
        first += count;
        // Background discovery yields after each 2 ms slice and remains cancellable on unload.
        if (memory.stop.stop_possible() && std::chrono::steady_clock::now() - slice >= std::chrono::milliseconds(2)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            slice = std::chrono::steady_clock::now();
        }
    }
    Registry current{};
    return ReadRegistry(memory, current) && current == registry;
}

struct Window {
    Address panel;
    Address object;
    std::uint32_t handle;
    bool operator==(const Window&) const = default;
};

struct PreviewTarget {
    Window dialog{};
    Window model{};
    Window controls{};
    Editor editor = Editor::Makeover;
    Address record = 0;
    Address character = 0;
    bool operator==(const PreviewTarget&) const = default;
};

using PanelBindings = std::array<std::uint8_t, 0x54>;

inline std::optional<Window> FindAttachment(const Memory& memory, Address panel, std::uint32_t handle,
    Address callback, const PanelBindings& bindings)
{
    if (!callback || Field<std::uint32_t>(bindings, 0x50) != handle)
        return {};

    const auto count = Field<std::uint32_t>(bindings, 0x48);
    if (count > 3) return {};
    std::optional<Window> found;
    for (std::size_t index = 0; index < count; ++index) {
        const auto offset = index * 24;
        if (Field<Address>(bindings, offset) != memory.image + callback
            || (Field<std::uint32_t>(bindings, offset + 16) & 0x80000000u) == 0)
            continue;
        if (found) return {};
        found = Window{panel, Field<Address>(bindings, offset + 8), handle};
    }
    return found;
}

inline std::optional<Window> FindAttachment(const Memory& memory, Address panel, std::uint32_t handle,
    Address callback)
{
    PanelBindings bindings{};
    if (!memory.Read(panel + 0x220, bindings)) return {};
    return FindAttachment(memory, panel, handle, callback, bindings);
}

inline bool IsChild(const Memory& memory, Address root, Address child, std::uint32_t key)
{
    std::array<std::uint8_t, 12> link{};
    return memory.Read(child + 0x60, link)
        && Field<Address>(link, 0) == root + 0x60
        && Field<std::uint32_t>(link, 8) == key;
}

inline bool StillRegistered(const Memory& memory, const Registry& registry, const Window& window,
    Address callback)
{
    Address panel = 0;
    return window.handle > 0 && window.handle < registry.size
        && memory.Read(registry.table + window.handle * sizeof(Address), panel)
        && panel == window.panel
        && FindAttachment(memory, panel, window.handle, callback) == window;
}

inline Address ReadCreationRecord(const Memory& memory, const Registry& registry, const PreviewTarget& target)
{
    std::array<std::uint8_t, 0x60> editor{};
    std::array<std::uint8_t, 0x88> scene{};
    std::array<std::uint8_t, 0x84> controls{};
    Address panel = 0;
    const auto context = memory.image + memory.layout.creationContext;
    Address contextType = 0;
    std::array<Address, 2> contextData{};
    constexpr std::uint32_t hidden = 0x200;
    std::uint32_t flags = 0;
    if (target.dialog.handle == 0 || target.dialog.handle >= registry.size
        || !memory.Read(registry.table + target.dialog.handle * sizeof(Address), panel) || panel != target.dialog.panel
        || !memory.Read(target.dialog.object, scene)
        || Field<std::uint32_t>(scene, 0x10) != target.dialog.handle
        || Field<Address>(scene, 0x58) != memory.image + memory.layout.creationSceneInterface
        || Field<std::uint32_t>(scene, 0x78) != profile::creationAppearanceStep
        || !StillRegistered(memory, registry, target.model, memory.layout.creationCallback)
        || !IsChild(memory, panel, target.model.panel, profile::creationAppearanceStep)
        || !memory.Read(target.model.panel + 0x29c, flags) || (flags & hidden)
        || !memory.Read(target.model.object, editor)
        || Field<Address>(editor, 0) != memory.image + memory.layout.creationVtable
        || Field<std::uint32_t>(editor, 0x18) != target.model.handle
        || Field<Address>(editor, 0x50) != target.dialog.object + 0x58
        || Field<Address>(editor, 0x58) != memory.image + memory.layout.creationEditorInterface
        || !StillRegistered(memory, registry, target.controls, memory.layout.controlsCallback)
        || !IsChild(memory, target.model.panel, target.controls.panel, 0)
        || !memory.Read(target.controls.object, controls)
        || Field<Address>(controls, 0) != memory.image + memory.layout.controlsVtable
        || Field<std::uint32_t>(controls, 0x18) != target.controls.handle
        || Field<Address>(controls, 0x50) != target.model.object + 0x58
        || Field<std::uint32_t>(controls, 0x80) != 0
        || !memory.Read(context, contextType) || contextType != memory.image + memory.layout.creationContextVtable
        || !memory.Read(context + 0x450, contextData) || !contextData[0]
        || contextData[0] != Field<Address>(scene, 0x80))
        return 0;
    return contextData[1];
}

// Inspect Cosmetics keeps the displayed character even if the player selects
// someone else in the world. Follow only this dialog, never the current target.
inline bool ReadInspectionDialog(const Memory& memory, const Registry& registry,
    const Window& dialog, Address& character, bool requireVisible = true)
{
    const auto& layout = memory.layout;
    const auto& offsets = layout.inspectionOffsets;
    std::uint32_t flags = 0;
    std::array<std::uint8_t, 0x80> object{};
    if (!layout.Inspection() || !StillRegistered(memory, registry, dialog, layout.inspectionCallback)
        || (requireVisible && (!memory.Read(dialog.panel + 0x29c, flags) || (flags & 0x200)))
        || !memory.Read(dialog.object, object)
        || Field<Address>(object, 0) != memory.image + layout.inspectionVtable
        || Field<Address>(object, offsets.dialogInterface) != memory.image + layout.inspectionInterface
        || Field<std::uint32_t>(object, 0x18) != dialog.handle
        || !memory.Read(dialog.object + offsets.character, character)) return false;
    return true;
}

inline std::optional<PreviewTarget> ReadInspectedCharacter(const Memory& memory, const Window& dialog, Address character)
{
    const auto& layout = memory.layout;
    const auto& offsets = layout.inspectionOffsets;
    std::array<Address, 2> types{};
    Address stats = 0, statsType = 0, owner = 0;
    // Same contiguous appearance as the Aesthetician's original, without the
    // editable model's alternate bank. Check the back-reference before use.
    if (!memory.Read(character, types) || types[0] != memory.image + layout.characterVtable
        || types[1] != memory.image + layout.characterInterface
        || !memory.Read(character + offsets.coreStats, stats) || !memory.Read(stats, statsType)
        || statsType != memory.image + layout.coreStatsVtable
        || !memory.Read(stats + offsets.owner, owner) || owner != character) return {};
    return PreviewTarget{dialog, {}, {}, Editor::Inspection, stats + offsets.appearance, character};
}

inline std::optional<PreviewTarget> ReadInspectionTarget(const Memory& memory, const Registry& registry,
    const Window& dialog)
{
    Address character = 0;
    if (!ReadInspectionDialog(memory, registry, dialog, character)) return {};
    return ReadInspectedCharacter(memory, dialog, character);
}

enum class InspectionState { Closed, Dialog, Player, Character, Data, Ready };

struct InspectionSnapshot {
    InspectionState state = InspectionState::Closed;
    PreviewTarget target{};
    Capture capture{};
};

// The native inspection dialog can release the character as soon as its model
// finishes loading. Capture the incoming selection while it is still valid.
inline InspectionSnapshot CaptureInspection(const Memory& memory, Address object, Address player)
{
    Registry registry{};
    Window dialog{0, object, 0};
    Address current = 0;
    if (!memory.layout.InspectionEvent() || !ReadRegistry(memory, registry)
        || !memory.Read(object + 0x18, dialog.handle) || !dialog.handle || dialog.handle >= registry.size
        || !memory.Read(registry.table + dialog.handle * sizeof(Address), dialog.panel)
        || !ReadInspectionDialog(memory, registry, dialog, current, false)) return {InspectionState::Dialog};

    InspectionSnapshot result{InspectionState::Player, {dialog, {}, {}, Editor::Inspection}};
    const auto incoming = [&]() -> Address {
        Address type = 0, value = 0;
        if (!memory.Read(player, type) || type != memory.image + memory.layout.playerVtable
            || !memory.Read(player + memory.layout.playerCharacter, value)) return 0;
        return value;
    };
    const auto character = incoming();
    if (!character) return result;
    result.state = InspectionState::Character;
    const auto target = ReadInspectedCharacter(memory, dialog, character);
    if (!target) return result;
    result.state = InspectionState::Data;
    Appearance bytes{}, repeated{};
    Registry after{};
    if (!memory.Read(target->record, bytes) || bytes == Appearance{} || bytes[profile::race] >= 5
        || bytes[profile::sex] > 1 || !memory.Read(target->record, repeated) || bytes != repeated
        || incoming() != character || ReadInspectedCharacter(memory, dialog, character) != target
        || !ReadRegistry(memory, after) || after != registry
        || !ReadInspectionDialog(memory, after, dialog, current, false)) return result;
    return {InspectionState::Ready, *target, {State::Ready, {}, bytes, Editor::Inspection}};
}

// A released character pointer is allowed only for this same, still registered
// dialog. Never follow the saved character or record addresses after release.
inline bool InspectionStillOpen(const Memory& memory, const InspectionSnapshot& snapshot)
{
    Registry registry{};
    Address character = 0;
    return snapshot.target.dialog.handle && ReadRegistry(memory, registry)
        && ReadInspectionDialog(memory, registry, snapshot.target.dialog, character)
        && (!character || !snapshot.target.character || character == snapshot.target.character);
}

inline Capture ReadPair(const Memory& memory, const Window& dialog, const Window& preview)
{
    std::array<std::uint8_t, 0xb9> dialogData{};
    std::array<std::uint8_t, 0x9d> previewData{};
    if (!memory.Read(dialog.object, dialogData) || !memory.Read(preview.object, previewData)
        || Field<Address>(dialogData, 0) != memory.image + memory.layout.dialogVtable
        || Field<Address>(dialogData, 0x68) != memory.image + memory.layout.dialogInterface1
        || Field<Address>(dialogData, 0x70) != memory.image + memory.layout.dialogInterface2
        || Field<Address>(dialogData, 0x78) != memory.image + memory.layout.dialogInterface3
        || Field<std::uint32_t>(dialogData, 0x18) != dialog.handle
        || Field<Address>(previewData, 0) != memory.image + memory.layout.previewVtable
        || Field<Address>(previewData, 0x58) != memory.image + memory.layout.previewInterface1
        || Field<Address>(previewData, 0x60) != memory.image + memory.layout.previewInterface2
        || Field<std::uint32_t>(previewData, 0x18) != preview.handle)
        return {};

    Capture result{State::Ready};
    std::copy_n(dialogData.begin() + 0x8c, result.original.size(), result.original.begin());
    std::copy_n(previewData.begin() + 0x68, result.preview.size(), result.preview.begin());
    if (result.original[profile::race] >= 5 || result.preview[profile::race] != result.original[profile::race]
        || result.original[profile::sex] > 1 || result.preview[profile::sex] > 1)
        return {};

    // The preview getter uses a separate bank for eight fields when sex is 1.
    // Race 4 always takes slot 0 from the primary bank.
    if (result.preview[profile::sex] == 1) {
        for (std::size_t index = 0; index < profile::alternateSlots.size(); ++index) {
            const auto slot = profile::alternateSlots[index];
            if (slot != 0 || result.original[profile::race] != 4)
                result.preview[slot] = previewData[0x95 + index];
        }
    }
    return result;
}

inline Capture ReadAppearanceAt(const Memory& memory, const PreviewTarget& target, bool needControls = true)
{
    Registry first{};
    if (!ReadRegistry(memory, first)) return {};
    Capture result{};
    if (target.editor == Editor::Inspection || target.editor == Editor::Creation) {
        const auto stillBound = [&] {
            return target.editor == Editor::Inspection
                ? ReadInspectionTarget(memory, first, target.dialog) == target
                : ReadCreationRecord(memory, first, target) == target.record;
        };
        Appearance repeated{};
        if (!target.record || !stillBound() || !memory.Read(target.record, result.preview)
            || (target.editor == Editor::Inspection && result.preview == Appearance{})
            || result.preview[profile::race] >= 5 || result.preview[profile::sex] > 1
            || !memory.Read(target.record, repeated) || repeated != result.preview || !stillBound()) return {};
        result.state = State::Ready;
        result.editor = target.editor;
    } else {
        if (!StillRegistered(memory, first, target.dialog, memory.layout.dialogCallback)
            || !StillRegistered(memory, first, target.model, memory.layout.previewCallback)
            || !IsChild(memory, target.dialog.panel, target.model.panel, 2)) return {};
        result = ReadPair(memory, target.dialog, target.model);
        if (result.state != State::Ready || ReadPair(memory, target.dialog, target.model) != result) return {};
        if (needControls) {
            std::array<std::uint8_t, 0x20> object{};
            if (!memory.Read(target.controls.object, object)
                || Field<Address>(object, 0) != memory.image + memory.layout.controlsVtable
                || Field<std::uint32_t>(object, 0x18) != target.controls.handle
                || !StillRegistered(memory, first, target.controls, memory.layout.controlsCallback)
                || !IsChild(memory, target.dialog.panel, target.controls.panel, 1)) return {};
        }
        if (!StillRegistered(memory, first, target.dialog, memory.layout.dialogCallback)
            || !StillRegistered(memory, first, target.model, memory.layout.previewCallback)) return {};
    }
    Registry second{};
    if (!ReadRegistry(memory, second) || first != second) return {};
    return result;
}

inline Capture ReadAppearance(const Memory& memory, PreviewTarget* target = nullptr, Window* inspectionPanel = nullptr)
{
    Registry registry{};
    if (!ReadRegistry(memory, registry)) return {};
    const auto& layout = memory.layout;
    std::optional<Window> dialog;
    std::optional<Window> creation;
    std::optional<Window> inspection;
    const auto makeoverCallback = layout.Makeover() ? layout.dialogCallback : 0;
    const auto creationCallback = layout.Creation() ? layout.creationCallback : 0;
    const auto inspectionCallback = layout.Inspection() ? layout.inspectionCallback : 0;
    // One registry pass for all three screens, including when none is open.
    if (!ForEachPanel(memory, registry, [&](std::uint32_t handle, Address panel) {
        PanelBindings bindings{};
        if (!memory.Read(panel + 0x220, bindings)) return true;
        if (const auto found = FindAttachment(memory, panel, handle, makeoverCallback, bindings)) {
            if (dialog) return false;
            dialog = found;
        }
        if (const auto found = FindAttachment(memory, panel, handle, inspectionCallback, bindings)) {
            std::uint32_t flags = 0;
            if (!memory.Read(panel + 0x29c, flags) || (flags & 0x200)) return true;
            if (inspection) return false;
            inspection = found;
        }
        if (const auto found = FindAttachment(memory, panel, handle, creationCallback, bindings)) {
            if (creation) return false;
            creation = found;
        }
        return true;
    })) return {};

    PreviewTarget candidate{};
    if (inspection && !dialog) {
        if (inspectionPanel) *inspectionPanel = *inspection;
        const auto inspected = ReadInspectionTarget(memory, registry, *inspection);
        if (!inspected) return {};
        const auto result = ReadAppearanceAt(memory, *inspected);
        if (result.state == State::Ready && target) *target = *inspected;
        return result;
    }
    if (dialog) {
        candidate.dialog = *dialog;
    } else {
        if (!layout.Creation()) return {};
        if (!creation) return {State::NoPreview};
        candidate.editor = Editor::Creation;
        candidate.model = *creation;
        Address sceneInterface = 0;
        if (!memory.Read(creation->object + 0x50, sceneInterface) || sceneInterface < 0x10058) return {};
        const auto scene = sceneInterface - 0x58;
        std::uint32_t handle = 0, step = 0;
        Address panel = 0;
        if (!memory.Read(scene + 0x10, handle) || !handle || handle >= registry.size
            || !memory.Read(registry.table + handle * sizeof(Address), panel) || !panel
            || !memory.Read(scene + 0x78, step)) return {};
        if (step != profile::creationAppearanceStep) return {State::NoPreview};
        candidate.dialog = {panel, scene, handle};
        if (!memory.Read(memory.image + memory.layout.creationContext + 0x458, candidate.record)) return {};
    }

    if (!ForEachPanel(memory, registry, [&](std::uint32_t handle, Address panel) {
        if (dialog && IsChild(memory, dialog->panel, panel, 2)) {
            if (const auto found = FindAttachment(memory, panel, handle, memory.layout.previewCallback)) {
                if (candidate.model.panel) return false;
                candidate.model = *found;
            }
        }
        const auto parent = dialog ? dialog->panel : candidate.model.panel;
        const auto key = dialog ? 1u : 0u;
        if ((target || !dialog) && IsChild(memory, parent, panel, key)) {
            if (const auto found = FindAttachment(memory, panel, handle, memory.layout.controlsCallback)) {
                if (candidate.controls.panel) return false;
                candidate.controls = *found;
            }
        }
        return true;
    })) return {};
    if (!candidate.model.panel) return {};
    const auto result = ReadAppearanceAt(memory, candidate, target != nullptr);
    if (result.state == State::Ready && target) *target = candidate;
    return result;
}

namespace code {
inline constexpr std::string_view alphabet =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
inline constexpr std::string_view prefix = "CFP1-";
inline constexpr std::string_view whitespace = " \r\n\t";
using Payload = std::array<std::uint8_t, 81>;

inline bool IsWhitespace(char character)
{
    return whitespace.find(character) != std::string_view::npos;
}

inline std::string Wrap(std::string_view text, std::size_t columns)
{
    std::string formatted;
    std::size_t index = 0;
    for (const char character : text) {
        if (IsWhitespace(character)) continue;
        if (index && index % columns == 0) formatted.push_back('\n');
        formatted.push_back(character);
        ++index;
    }
    return formatted;
}

inline std::uint32_t Crc32(std::span<const std::uint8_t> bytes)
{
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> result{};
        for (std::uint32_t index = 0; index < result.size(); ++index) {
            auto crc = index;
            for (int bit = 0; bit < 8; ++bit)
                crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
            result[index] = crc;
        }
        return result;
    }();
    std::uint32_t crc = 0xffffffffu;
    for (const auto byte : bytes) crc = (crc >> 8) ^ table[(crc ^ byte) & 0xff];
    return ~crc;
}

inline std::uint32_t Checksum(const Payload& payload)
{
    return Crc32(std::span{payload}.first(payload.size() - 4));
}
}

// Keep the original CFP1 prefix bytes so older readers can still import new exports.
inline constexpr std::array<std::uint8_t, 32> legacyCodePrefix{
    0x22, 0x5b, 0xc9, 0xba, 0x13, 0xfa, 0x2f, 0x11, 0x7a, 0x40, 0xb1, 0x27, 0x5f, 0x78, 0x16, 0xc7,
    0x11, 0x5e, 0x88, 0x2b, 0xd0, 0xba, 0x55, 0xf9, 0x4c, 0x9f, 0xfc, 0xbe, 0xa5, 0x82, 0xe4, 0xf5,
};

inline Code Encode(const Appearance& appearance)
{
    code::Payload payload{};
    std::copy(legacyCodePrefix.begin(), legacyCodePrefix.end(), payload.begin());
    std::copy(appearance.begin(), appearance.end(), payload.begin() + legacyCodePrefix.size());
    const auto crc = code::Checksum(payload);
    for (std::size_t index = 0; index < 4; ++index)
        payload[payload.size() - 4 + index] = static_cast<std::uint8_t>(crc >> (index * 8));
    Code code{};
    std::copy(code::prefix.begin(), code::prefix.end(), code.begin());
    for (std::size_t src = 0, dst = 5; src < payload.size(); src += 3, dst += 4) {
        const auto value = (static_cast<std::uint32_t>(payload[src]) << 16)
            | (static_cast<std::uint32_t>(payload[src + 1]) << 8) | payload[src + 2];
        code[dst] = code::alphabet[(value >> 18) & 63];
        code[dst + 1] = code::alphabet[(value >> 12) & 63];
        code[dst + 2] = code::alphabet[(value >> 6) & 63];
        code[dst + 3] = code::alphabet[value & 63];
    }
    return code;
}

enum class ImportState {
    Ready, InvalidCode, NoPreview, Unavailable, BindingsUnavailable, OtherRace,
    InvalidOptions, CreationRequiresKit, CreationSelectSex, CreationNoApplicableOptions, DraftChanged,
    PartialAvailable, PartialSelectSex, PartialNoApplicableOptions,
    AlreadyMatches, Applied, AppliedAcrossSex, AppliedWithKitOptions
};

using ValidateAppearance = std::uint32_t (*)(const std::uint8_t*, std::uint32_t);
inline constexpr std::uint32_t standardOptions = 0;
inline constexpr std::uint32_t makeoverOptions = 1;

inline ImportState CheckImportOptions(Editor editor, const Appearance& appearance, ValidateAppearance validate,
    bool& requiresKit)
{
    requiresKit = false;
    if (editor == Editor::Inspection) return ImportState::Unavailable;
    if (!validate(appearance.data(), makeoverOptions)) return ImportState::InvalidOptions;
    requiresKit = !validate(appearance.data(), standardOptions);
    return requiresKit && editor == Editor::Creation ? ImportState::CreationRequiresKit : ImportState::Ready;
}

inline ImportState Decode(std::string_view text, Appearance& appearance)
{
    Code compact{};
    std::size_t length = 0;
    for (const char character : text) {
        if (code::IsWhitespace(character)) continue;
        if (length == compact.size() - 1) return ImportState::InvalidCode;
        compact[length++] = character;
    }
    text = std::string_view(compact.data(), length);
    if (length != compact.size() - 1 || !text.starts_with(code::prefix)) return ImportState::InvalidCode;
    text.remove_prefix(code::prefix.size());
    code::Payload payload{};
    for (std::size_t src = 0, dst = 0; src < text.size(); src += 4, dst += 3) {
        std::uint32_t value = 0;
        for (std::size_t index = 0; index < 4; ++index) {
            const auto digit = code::alphabet.find(text[src + index]);
            if (digit == std::string_view::npos) return ImportState::InvalidCode;
            value = (value << 6) | static_cast<std::uint32_t>(digit);
        }
        payload[dst] = static_cast<std::uint8_t>(value >> 16);
        payload[dst + 1] = static_cast<std::uint8_t>(value >> 8);
        payload[dst + 2] = static_cast<std::uint8_t>(value);
    }
    if (Field<std::uint32_t>(payload, payload.size() - 4) != code::Checksum(payload))
        return ImportState::InvalidCode;
    Appearance decoded{};
    std::copy_n(payload.begin() + legacyCodePrefix.size(), decoded.size(), decoded.begin());
    if (decoded[profile::race] >= 5 || decoded[profile::sex] > 1) return ImportState::InvalidCode;
    appearance = decoded;
    return ImportState::Ready;
}

inline ImportState CheckImport(const Capture& current, const Appearance& imported,
    bool keepCurrentSex = false, Appearance* planned = nullptr)
{
    if (current.state == State::NoPreview) return ImportState::NoPreview;
    if (current.state != State::Ready || current.editor == Editor::Inspection) return ImportState::Unavailable;
    if (imported[profile::race] >= 5 || imported[profile::sex] > 1) return ImportState::InvalidCode;
    if (current.preview[profile::race] != imported[profile::race]) return ImportState::OtherRace;

    auto candidate = imported;
    if (keepCurrentSex && imported[profile::sex] != current.preview[profile::sex]) {
        candidate = current.preview;
        // These two sliders have passed live cross-sex import with the current appearance.
        std::copy_n(imported.begin() + 7, 2, candidate.begin() + 7);
    }
    if (planned) *planned = candidate;
    return candidate == current.preview ? ImportState::AlreadyMatches : ImportState::Ready;
}

struct PartialImportPlan {
    Appearance appearance{};
    unsigned retainedColors = 0;
    unsigned retainedPresets = 0;
};

using ValidateAppearanceField = std::uint32_t (*)(std::uint32_t, const std::uint8_t*, std::uint32_t);

inline std::optional<PartialImportPlan> PlanPartialImport(const Appearance& draft, const Appearance& preset,
    ValidateAppearance validate, ValidateAppearanceField validateField, std::uint32_t optionSet = standardOptions)
{
    if (!validate(draft.data(), optionSet) || draft[profile::race] != preset[profile::race] || draft[profile::sex] != preset[profile::sex]) return {};

    // Keep linked preset/variant pairs together; validate independent fields in the target editor.
    constexpr std::array<std::uint32_t, 6> palettes{14, 15, 30, 32, 37, 44};
    constexpr std::array<std::array<std::size_t, 2>, 4> presets{{{0, 1}, {4, 5}, {12, 13}, {16, 17}}};
    PartialImportPlan base{preset};
    for (std::uint32_t slot = 0; slot < preset.size(); ++slot) {
        if (slot == profile::race || slot == profile::sex
            || std::any_of(presets.begin(), presets.end(), [slot](const auto& pair) { return pair[0] == slot || pair[1] == slot; }))
            continue;
        if (draft[slot] != preset[slot] && !validateField(slot, preset.data(), optionSet)) {
            base.appearance[slot] = draft[slot];
            if (std::find(palettes.begin(), palettes.end(), slot) != palettes.end()) ++base.retainedColors;
        }
    }

    // Evaluate all combinations of the four pairs rather than guessing which
    // preset is exclusive or discarding the whole appearance after one failure.
    std::optional<PartialImportPlan> best;
    unsigned fewestRetainedFields = static_cast<unsigned>(preset.size());
    for (unsigned mask = 0; mask < (1u << presets.size()); ++mask) {
        auto candidate = base;
        unsigned retainedFields = 0;
        for (std::size_t index = 0; index < presets.size(); ++index) {
            if (!(mask & (1u << index))) continue;
            const auto [first, second] = presets[index];
            const auto differences = static_cast<unsigned>(draft[first] != preset[first])
                + static_cast<unsigned>(draft[second] != preset[second]);
            if (!differences) continue;
            candidate.appearance[first] = draft[first];
            candidate.appearance[second] = draft[second];
            retainedFields += differences;
            ++candidate.retainedPresets;
        }
        if (retainedFields < fewestRetainedFields && validate(candidate.appearance.data(), optionSet)) {
            best = candidate;
            fewestRetainedFields = retainedFields;
            if (!retainedFields) break;
        }
    }
    return best;
}
}
