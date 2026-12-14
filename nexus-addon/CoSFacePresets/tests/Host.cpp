#include "Client.h"
#include "Locator.h"
#include "Export.h"
#include "PhotoExport.h"
#include "../../AtlasPluginLogin/BrokerResource.h"
#include "../../ChatTranslator/DisplaySettings.h"

#include <Nexus.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <bit>
#include <cstdlib>
#include <cwchar>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string_view>

namespace face::profile {
// Historical addresses are test data only.
inline constexpr Layout naeu{
    0x28a6dc0, // registry
    0x402cb0, // dialogCallback
    0x408220, // previewCallback
    0x449c70, // previewSurfaceCallback
    0x1aea2e8, // dialogVtable
    0x1aeaff8, // previewVtable
    0x40b560, // controlsCallback
    0x1aeb8e8, // controlsVtable
    0x11cba30, // validateAppearance
    0x11cb3b0, // validateAppearanceField
    0x40acb0, // setPreviewField
    0x40abe0, // setPreviewAppearance
    0x40b050, // refreshControls
    0x404dc0, // refreshConfirmation
    0x28b1480, // creationContext
    0x2187468, // creationContextVtable
    0x41ac70, // creationCallback
    0x1aecbe0, // creationVtable
    0x1aecc10, // creationEditorInterface
    0x1934b10, // creationSceneInterface
    0x12a1780, // setCreationSex
    0x29cb70, // refreshCreationModel
    0x28a6ee8, // viewport
    0x1aea2f0, // dialogInterface1
    0x1aea360, // dialogInterface2
    0x1aea3d8, // dialogInterface3
    0x1aeb040, // previewInterface1
    0x1aeb4a0, // previewInterface2
};
inline constexpr Layout china{
    0x2bb0cb0, // registry
    0x402dd0, // dialogCallback
    0x408340, // previewCallback
    0x449d10, // previewSurfaceCallback
    0x1af0378, // dialogVtable
    0x1af1098, // previewVtable
    0x40b680, // controlsCallback
    0x1af1988, // controlsVtable
    0x11d0d20, // validateAppearance
    0x11d06a0, // validateAppearanceField
    0x40add0, // setPreviewField
    0x40ad00, // setPreviewAppearance
    0x40b170, // refreshControls
    0x404ee0, // refreshConfirmation
    0x2bb9d70, // creationContext
    0x218ea98, // creationContextVtable
    0x41ad90, // creationCallback
    0x1af2c80, // creationVtable
    0x1af2cb0, // creationEditorInterface
    0x193ab10, // creationSceneInterface
    0x12a7180, // setCreationSex
    0x29cb00, // refreshCreationModel
    0x2bb0dd8, // viewport
    0x1af0380, // dialogInterface1
    0x1af03f0, // dialogInterface2
    0x1af0468, // dialogInterface3
    0x1af10e0, // previewInterface1
    0x1af1540, // previewInterface2
};
}

namespace {
void Check(bool condition, const char* failure)
{
    if (!condition) throw std::runtime_error(failure);
}

struct Fixture {
    static constexpr face::Address image = 0x140000000;
    static constexpr face::Address storage = 0x100000000;
    static constexpr face::Address slots = storage + 0x100;
    static constexpr face::Address expandedSlots = storage + 0x100000;
    static constexpr face::Address dialogPanel = storage + 0x1000;
    static constexpr face::Address previewPanel = storage + 0x1400;
    static constexpr face::Address otherPanel = storage + 0x1800;
    static constexpr face::Address dialog = storage + 0x2000;
    static constexpr face::Address preview = storage + 0x2200;
    static constexpr face::Address oldPreview = storage + 0x2400;
    static constexpr face::Address controlsPanel = storage + 0x2800;
    static constexpr face::Address controls = storage + 0x2c00;
    static constexpr face::Address confirm = storage + 0x3000;
    static constexpr face::Address draft = storage + 0x3340;
    std::array<std::uint8_t, 24> registry{};
    std::array<std::uint8_t, 0x3400> bytes{};
    std::vector<face::Address> expandedPanels;
    face::Address creationContextType = 0;
    std::array<face::Address, 2> creationContextData{};
    face::Memory memory{image, this, Read};
    unsigned int previewReads = 0;
    bool changeDuringRead = false;
    unsigned tableReads = 0;
    std::size_t largestTableRead = 0;
    bool growDuringScan = false;
    bool failTableRead = false;
    std::stop_source* cancelDuringScan = nullptr;

    static bool Readable(void* context, face::Address address, std::size_t size, std::stop_token stop)
    {
        const auto& fixture = *static_cast<Fixture*>(context);
        const auto table = fixture.expandedPanels.empty() ? slots : expandedSlots;
        const auto bytes = fixture.expandedPanels.empty() ? 6 * sizeof(face::Address)
            : fixture.expandedPanels.size() * sizeof(face::Address);
        return !stop.stop_requested() && address == table && size <= bytes;
    }

    static bool Read(void* context, face::Address address, void* target, std::size_t size)
    {
        auto& fixture = *static_cast<Fixture*>(context);
        if (address == image + fixture.memory.layout.registry && size == fixture.registry.size()) {
            std::memcpy(target, fixture.registry.data(), size);
            return true;
        }
        if (address == image + fixture.memory.layout.viewport && size == 8) {
            constexpr std::array viewport{1332.0f, 768.0f};
            std::memcpy(target, viewport.data(), size);
            return true;
        }
        if (address == image + fixture.memory.layout.creationContext && size == sizeof(fixture.creationContextType)) {
            std::memcpy(target, &fixture.creationContextType, size);
            return true;
        }
        if (address == image + fixture.memory.layout.creationContext + 0x450
            && size == sizeof(fixture.creationContextData)) {
            std::memcpy(target, fixture.creationContextData.data(), size);
            return true;
        }
        if (address == image + fixture.memory.layout.creationContext + 0x458 && size == sizeof(face::Address)) {
            std::memcpy(target, &fixture.creationContextData[1], size);
            return true;
        }
        const auto panelBytes = fixture.expandedPanels.size() * sizeof(face::Address);
        if ((address >= expandedSlots && address - expandedSlots < panelBytes)
            || (address >= slots && address - slots < 6 * sizeof(face::Address))) {
            ++fixture.tableReads;
            fixture.largestTableRead = std::max(fixture.largestTableRead, size);
            if (fixture.failTableRead) return false;
            if (size > sizeof(face::Address) && fixture.growDuringScan) {
                const auto count = face::Field<std::uint32_t>(fixture.registry, 20) + 1;
                std::memcpy(fixture.registry.data() + 20, &count, sizeof(count));
            }
            if (size > sizeof(face::Address) && fixture.cancelDuringScan) fixture.cancelDuringScan->request_stop();
        }
        if (address >= expandedSlots && address - expandedSlots < panelBytes && size <= panelBytes - (address - expandedSlots)) {
            std::memcpy(target, reinterpret_cast<const std::uint8_t*>(fixture.expandedPanels.data()) + (address - expandedSlots), size);
            return true;
        }
        if (address < storage || address - storage > fixture.bytes.size()
            || size > fixture.bytes.size() - (address - storage)) return false;
        if (fixture.changeDuringRead && address == preview && fixture.previewReads++ == 1)
            fixture.Put(preview + 0x70, std::uint8_t{123});
        std::memcpy(target, fixture.bytes.data() + (address - storage), size);
        return true;
    }

    template<class T>
    void Put(face::Address address, T value)
    {
        std::memcpy(bytes.data() + (address - storage), &value, sizeof(value));
    }

    void Attach(std::uint32_t id, face::Address panel, face::Address object, face::Address callback)
    {
        Put(slots + id * 8, panel);
        Put(panel + 0x270, id);
        Put(panel + 0x268, std::uint32_t{1});
        Put(panel + 0x220, image + callback);
        Put(panel + 0x228, object);
        Put(panel + 0x230, std::uint32_t{0x80000000});
        Put(object + 0x18, id);
    }

    explicit Fixture(face::profile::Layout layout = face::profile::naeu)
    {
        memory.layout = layout;
        memory.readable = Readable;
        const std::uint32_t count = 6;
        std::memcpy(registry.data() + 8, &slots, sizeof(slots));
        std::memcpy(registry.data() + 20, &count, sizeof(count));
        Attach(1, dialogPanel, dialog, memory.layout.dialogCallback);
        Attach(2, previewPanel, preview, memory.layout.previewCallback);
        Attach(4, controlsPanel, controls, memory.layout.controlsCallback);
        Put(previewPanel + 0x60, dialogPanel + 0x60);
        Put(previewPanel + 0x68, std::uint32_t{2});
        Put(controlsPanel + 0x60, dialogPanel + 0x60);
        Put(controlsPanel + 0x68, std::uint32_t{1});
        Put(controls, image + memory.layout.controlsVtable);
        Put(slots + 5 * 8, confirm);
        Put(confirm + 0x270, std::uint32_t{5});
        Put(confirm + 0x60, dialogPanel + 0x60);
        Put(confirm + 0x68, std::uint32_t{8});
        Put(confirm + 0x30, std::array{964.0f, 25.0f, 1076.0f, 53.0f});
        Put(dialog, image + memory.layout.dialogVtable);
        Put(dialog + 0x68, image + memory.layout.dialogInterface1);
        Put(dialog + 0x70, image + memory.layout.dialogInterface2);
        Put(dialog + 0x78, image + memory.layout.dialogInterface3);
        Put(preview, image + memory.layout.previewVtable);
        Put(preview + 0x58, image + memory.layout.previewInterface1);
        Put(preview + 0x60, image + memory.layout.previewInterface2);
        Put(dialog + 0x8c + 8, std::uint8_t{140});
        Put(dialog + 0x8c + 7, std::uint8_t{79});
        Put(preview + 0x68 + 8, std::uint8_t{255});
        Put(preview + 0x68 + 7, std::uint8_t{0});
        std::copy_n(bytes.begin() + (preview - storage), 0x9d, bytes.begin() + (oldPreview - storage));
        Put(oldPreview + 0x68 + 8, std::uint8_t{1});
    }
};

void CheckReader(face::profile::Layout layout)
{
    Fixture fixture{layout};
    auto result = face::ReadAppearance(fixture.memory);
    Check(result.state == face::State::Ready && result.original[8] == 140 && result.original[7] == 79
        && result.preview[8] == 255 && result.preview[7] == 0, "Read original and current preview");
    fixture.Put(Fixture::previewPanel + 0x228, Fixture::oldPreview);
    result = face::ReadAppearance(fixture.memory);
    Check(result.state == face::State::Ready && result.preview[8] == 1,
        "Reused handle resolves only the currently attached object");
    fixture.Put(Fixture::previewPanel + 0x228, Fixture::preview);

    fixture.Put(Fixture::previewPanel + 0x60, Fixture::otherPanel + 0x60);
    Check(face::ReadAppearance(fixture.memory).state == face::State::Unavailable, "Reject unrelated preview");
    fixture.Put(Fixture::previewPanel + 0x60, Fixture::dialogPanel + 0x60);
    fixture.Attach(3, Fixture::otherPanel, Fixture::oldPreview, fixture.memory.layout.previewCallback);
    fixture.Put(Fixture::otherPanel + 0x60, Fixture::dialogPanel + 0x60);
    fixture.Put(Fixture::otherPanel + 0x68, std::uint32_t{2});
    Check(face::ReadAppearance(fixture.memory).state == face::State::Unavailable, "Reject ambiguous previews");
    fixture.Put(Fixture::slots + 3 * 8, face::Address{0});

    fixture.Put(Fixture::preview + 0x68 + face::profile::sex, std::uint8_t{1});
    fixture.Put(Fixture::preview + 0x68, std::uint8_t{10});
    fixture.Put(Fixture::preview + 0x95 + 4, std::uint8_t{20});
    Check(face::ReadAppearance(fixture.memory).preview[0] == 20, "Read alternate field bank");
    fixture.Put(Fixture::preview + 0x68 + face::profile::race, std::uint8_t{4});
    fixture.Put(Fixture::dialog + 0x8c + face::profile::race, std::uint8_t{4});
    Check(face::ReadAppearance(fixture.memory).preview[0] == 10, "Race 4 uses primary slot 0");

    fixture.Put(Fixture::preview + 0x68 + face::profile::sex, std::uint8_t{2});
    Check(face::ReadAppearance(fixture.memory).state == face::State::Unavailable,
        "Never export an invalid preview sex that CFP1 decoding would reject");
    fixture.Put(Fixture::preview + 0x68 + face::profile::sex, std::uint8_t{1});
    fixture.Put(Fixture::dialog + 0x8c + face::profile::sex, std::uint8_t{2});
    Check(face::ReadAppearance(fixture.memory).state == face::State::Unavailable,
        "Never export an invalid original sex");
    fixture.Put(Fixture::dialog + 0x8c + face::profile::sex, std::uint8_t{0});

    fixture.changeDuringRead = true;
    Check(face::ReadAppearance(fixture.memory).state == face::State::Unavailable, "Reject changing payload");
    fixture.changeDuringRead = false;
    fixture.Put(Fixture::slots + 8, face::Address{0});
    Check(face::ReadAppearance(fixture.memory).state == face::State::NoPreview,
        "Closed preview cannot export a leftover object");
}

void CheckLargeRegistry(face::profile::Layout layout)
{
    Fixture fixture{layout};
    constexpr std::uint32_t count = 300001;
    fixture.expandedPanels.resize(count);
    std::memcpy(fixture.registry.data() + 8, &Fixture::expandedSlots, sizeof(Fixture::expandedSlots));
    std::memcpy(fixture.expandedPanels.data(), fixture.bytes.data() + (Fixture::slots - Fixture::storage), 6 * sizeof(face::Address));
    fixture.expandedPanels[1] = 0;
    fixture.expandedPanels.back() = Fixture::dialogPanel;
    fixture.Put(Fixture::dialogPanel + 0x270, count - 1);
    fixture.Put(Fixture::dialog + 0x18, count - 1);
    std::memcpy(fixture.registry.data() + 20, &count, sizeof(count));
    face::PreviewTarget target{};
    Check(face::ReadAppearance(fixture.memory, &target).state == face::State::Ready
        && target.dialog.handle == count - 1 && face::FindFooter(fixture.memory).has_value(),
        "Read previews and buttons beyond 32768 registry slots after a game restart");
    fixture.expandedPanels.back() = 0;
    Check(face::ReadAppearance(fixture.memory).state == face::State::NoPreview,
        "A large registry still rejects a closed preview");
    for (const auto size : {0u, count + 1, std::numeric_limits<std::uint32_t>::max()}) {
        std::memcpy(fixture.registry.data() + 20, &size, sizeof(size));
        face::Registry registry{};
        Check(!face::ReadRegistry(fixture.memory, registry), "Reject empty registries or counts exceeding readable table memory");
    }
    std::memcpy(fixture.registry.data() + 20, &count, sizeof(count));
    const auto badTable = std::numeric_limits<face::Address>::max() - 7;
    std::memcpy(fixture.registry.data() + 8, &badTable, sizeof(badTable));
    face::Registry registry{};
    Check(!face::ReadRegistry(fixture.memory, registry), "Reject a registry address range that overflows");
    Check(fixture.largestTableRead <= 256 * sizeof(face::Address), "Never allocate or read the full table while scanning");

}

void CheckRegistryChanges(face::profile::Layout layout)
{
    Fixture fixture{layout};
    face::PreviewTarget target{};
    Check(face::ReadAppearance(fixture.memory, &target).state == face::State::Ready, "Discover a target for constant-work refreshes");
    fixture.tableReads = 0;
    Check(face::ReadAppearanceAt(fixture.memory, target).state == face::State::Ready && fixture.tableReads <= 6,
        "Refresh a known target by its handles without a full registry scan");
    const std::uint32_t beforeGrowth = 5;
    std::memcpy(fixture.registry.data() + 20, &beforeGrowth, sizeof(beforeGrowth));
    fixture.growDuringScan = true;
    Check(face::ReadAppearance(fixture.memory).state == face::State::Unavailable, "Reject registry growth during a scan");
    fixture.growDuringScan = false;
    constexpr std::uint32_t count = 6;
    std::memcpy(fixture.registry.data() + 20, &count, sizeof(count));
    face::Registry snapshot{};
    Check(face::ReadRegistry(fixture.memory, snapshot), "Read the stable registry before table replacement");
    Check(!face::ForEachPanel(fixture.memory, snapshot, [&](std::uint32_t, face::Address) {
        std::memcpy(fixture.registry.data() + 8, &Fixture::expandedSlots, sizeof(Fixture::expandedSlots));
        return true;
    }), "Discard a scan when the table address changes");
    std::memcpy(fixture.registry.data() + 8, &Fixture::slots, sizeof(Fixture::slots));
    fixture.failTableRead = true;
    Check(face::ReadAppearance(fixture.memory).state == face::State::Unavailable, "Reject a table released after range validation");
    fixture.failTableRead = false;
    std::stop_source cancel;
    fixture.memory.stop = cancel.get_token();
    fixture.cancelDuringScan = &cancel;
    Check(!face::FindFooter(fixture.memory), "Stop discovery cooperatively when the addon unloads");
    fixture.memory.stop = {};
    fixture.cancelDuringScan = nullptr;
    Check(face::ReadAppearance(fixture.memory).state == face::State::Ready, "A fresh scan recovers after expansion or cancellation");
}

void CheckReadableRanges()
{
    const auto memory = face::ClientMemory(GetCurrentProcess(), 0);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const auto page = static_cast<std::size_t>(info.dwPageSize);
    auto* bytes = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, page * 3, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    Check(bytes != nullptr, "Allocate pages for real Windows memory protection checks");
    struct Release { void* address; ~Release() { VirtualFree(address, 0, MEM_RELEASE); } } release{bytes};
    const auto address = reinterpret_cast<face::Address>(bytes);
    const auto readable = [&](std::size_t size) { return memory.readable(memory.context, address, size, {}); };
    Check(readable(page * 3), "Accept committed readable memory");
    DWORD previous = 0;
    Check(VirtualProtect(bytes + page, page, PAGE_READONLY, &previous) && readable(page * 3),
        "Validate a table spanning adjacent readable regions of the same allocation");
    Check(VirtualProtect(bytes + page, page, PAGE_NOACCESS, &previous) && !readable(page * 3), "Reject unreadable pages inside a table");
    Check(VirtualProtect(bytes + page, page, PAGE_READWRITE | PAGE_GUARD, &previous) && !readable(page * 3), "Do not touch guard pages");
    Check(VirtualProtect(bytes + page, page, PAGE_EXECUTE, &previous) && !readable(page * 3), "Reject execute-only memory");
    Check(VirtualProtect(bytes + page, page, PAGE_READWRITE, &previous), "Restore the readable test allocation");
    Check(!readable(page * 4), "Reject a table crossing its virtual allocation");
    Check(VirtualFree(bytes + page, page, MEM_DECOMMIT) && !readable(page * 3), "Reject uncommitted table pages");
    Check(!memory.readable(memory.context, std::numeric_limits<face::Address>::max() - 1, 8, {}), "Reject overflowing Windows memory ranges");
    std::stop_source cancel;
    cancel.request_stop();
    Check(!memory.readable(memory.context, address, page, cancel.get_token()), "Cancel memory validation before scanning");
}

void CheckImport()
{
    using face::ImportState;
    auto fixture = Fixture{};
    face::PreviewTarget target{};
    const auto current = face::ReadAppearance(fixture.memory, &target);
    Check(current.state == face::State::Ready && target.controls.object == Fixture::controls,
        "Locate the current preview's bound controls");
    fixture.Put(Fixture::controlsPanel + 0x228, Fixture::oldPreview);
    Check(face::ReadAppearance(fixture.memory, &target).state == face::State::Unavailable,
        "Import rejects a stale control attachment");
    Check(face::ReadAppearance(fixture.memory).state == face::State::Ready,
        "Export does not require import controls");

    auto code = face::Encode(current.preview);
    face::Appearance decoded{};
    const auto padded = std::string(" \r\n") + code.data() + "\t";
    Check(face::Decode(padded, decoded) == ImportState::Ready && decoded == current.preview,
        "Import a v0.1 export with surrounding whitespace");
    const auto wrapped = face::code::Wrap(padded, 27);
    Check(wrapped.find('\n') == 27 && face::Decode(wrapped, decoded) == ImportState::Ready
        && decoded == current.preview, "Import the automatically wrapped multiline code");
    code[6] = code[6] == 'X' ? 'Y' : 'X';
    Check(face::Decode(code.data(), decoded) == ImportState::InvalidCode && decoded == current.preview,
        "Fail closed on checksum mismatch");
    code[6] = '=';
    Check(face::Decode(code.data(), decoded) == ImportState::InvalidCode, "Invalid alphabet");
    Check(face::Decode(padded + "junk", decoded) == ImportState::InvalidCode, "Reject a valid prefix with extra content");
    Check(face::Decode(
        "CFP1-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAADM_DFb",
        decoded) == ImportState::Ready && decoded == face::Appearance{}, "Accept a valid CFP1 code with different legacy prefix bytes");
    Check(face::Decode(padded, decoded) == ImportState::Ready, "Restore the current appearance for import checks");
    Check(face::CheckImport(current, decoded) == ImportState::AlreadyMatches, "Matching look is a no-op");
    decoded[8] = 90;
    Check(face::CheckImport(current, decoded) == ImportState::Ready, "Allow a verified slider change");
    auto custom = decoded;
    custom[12] = 3;
    custom[14] = 10;
    custom[30] = 5;
    custom[44] = 2;
    face::Appearance planned{};
    Check(face::CheckImport(current, custom, false, &planned) == ImportState::Ready && planned == custom,
        "Full import preserves every field before the native game validator");
    custom[face::profile::race] = 1;
    Check(face::CheckImport(current, custom) == ImportState::OtherRace, "Reject another race before checking selections");
    custom = decoded;
    custom[face::profile::sex] = 1;
    custom[12] = 98;
    Check(face::CheckImport(current, custom, false, &planned) == ImportState::Ready
        && planned == custom, "Full cross-sex import includes the preset's sex and options");
    Check(face::CheckImport(current, custom, true, &planned) == ImportState::Ready
        && planned == decoded, "Cross-sex import maps the sliders and preserves current sex and preset options");
    custom[face::profile::race] = 5;
    const auto invalidRace = face::Encode(custom);
    Check(face::Decode(invalidRace.data(), decoded) == ImportState::InvalidCode, "Reject an invalid race id");
    Check(face::ImportPreview(fixture.memory, target, current, decoded, false) == ImportState::Unavailable,
        "Never invoke the game preview functions against a fixture or an external process");
}

void CheckChineseFaceVariant()
{
    constexpr std::string_view code = "CFP1-IlvJuhP6LxF6QLEnX3gWxxFeiCvQulX5TJ_8vqWC5PULEhkgJy41PENKUVhfUW10e4KJkJeepayzusEAzwHd5Ovy-QAHDhUcIyoxOD-f12XW";
    face::Appearance appearance{};
    Check(face::Decode(code, appearance) == face::ImportState::Ready && appearance[13] == 0x51,
        "Decode a synthetic CN preset and preserve its raw face variant byte");
    Check(std::string_view(face::Encode(appearance).data()) == code, "Keep existing CN exports byte-for-byte compatible");
    auto current = face::Capture{face::State::Ready};
    current.preview = appearance;
    current.preview[8] ^= 1;
    face::Appearance planned{};
    Check(face::CheckImport(current, appearance, false, &planned) == face::ImportState::Ready && planned == appearance,
        "Plan the full preset without changing face, colors or sliders");
    bool requiresKit = false;
    const auto unavailable = [](const std::uint8_t*, std::uint32_t) -> std::uint32_t { return 0; };
    Check(face::CheckImportOptions(face::Editor::Makeover, appearance, unavailable, requiresKit) == face::ImportState::InvalidOptions,
        "Actual unavailable options must still fail the native validation gate");
}

void CheckNativeVariantPlans(face::profile::Layout layout)
{
    constexpr std::array codes{
        "CFP1-IlvJuhP6LxF6QLEnX3gWxxFeiCvQulX5TJ_8vqWC5PULEhkgJy41PENKUVhfUW10e4KJkJeepayzusEAzwHd5Ovy-QAHDhUcIyoxOD-f12XW",
        "CFP1-IlvJuhP6LxF6QLEnX3gWxxFeiCvQulX5TJ_8vqWC5PUrMjlAR05VXGNqcXh_UY2Um6KpsLe-xczT2uEE7wH9BAsSGSAnLjU8Q0pRWF8fNvw-",
    };
    for (const auto* code : codes) {
        face::Appearance appearance{};
        Check(face::Decode(code, appearance) == face::ImportState::Ready, "Decode both synthetic presets");
        Fixture fixture{layout};
        fixture.Put(Fixture::dialog + 0x8c, appearance);
        auto primary = appearance;
        std::array<std::uint8_t, 8> alternate{};
        for (std::size_t index = 0; index < alternate.size(); ++index) {
            const auto slot = face::profile::alternateSlots[index];
            alternate[index] = appearance[slot];
            if (slot != 0 || appearance[face::profile::race] != 4) primary[slot] ^= 0x80;
        }
        fixture.Put(Fixture::preview + 0x68, primary);
        fixture.Put(Fixture::preview + 0x95, alternate);
        face::PreviewTarget target{};
        const auto capture = face::ReadAppearance(fixture.memory, &target);
        Check(capture.state == face::State::Ready && capture.preview == appearance
            && std::string_view(face::Encode(capture.preview).data()) == code,
            "Both regions reconstruct all eight alternate slots, including Sylvari's primary slot zero");
    }
    face::Appearance draft{};
    const auto allow = [](const std::uint8_t*, std::uint32_t) -> std::uint32_t { return 1; };
    const auto allowField = [](std::uint32_t, const std::uint8_t*, std::uint32_t) -> std::uint32_t { return 1; };
    for (const auto slot : {1u, 5u, 13u, 17u}) {
        for (unsigned value = 0; value <= 255; ++value) {
            auto preset = draft;
            preset[slot] = static_cast<std::uint8_t>(value);
            const auto candidate = face::PlanPartialImport(draft, preset, allow, allowField);
            Check(candidate && candidate->appearance == preset,
                "Defer all variant-byte availability decisions to native validation without dropping preset groups");
        }
    }
}

void CheckCreation(face::profile::Layout layout)
{
    namespace profile = face::profile;
    Fixture fixture{layout};
    constexpr auto composite = Fixture::storage + 0x3380;
    fixture.creationContextType = Fixture::image + fixture.memory.layout.creationContextVtable;
    fixture.creationContextData = {composite, Fixture::draft};
    fixture.Put(Fixture::dialogPanel + 0x268, std::uint32_t{0});
    fixture.Put(Fixture::dialog + 0x10, std::uint32_t{1});
    fixture.Put(Fixture::dialog + 0x58, Fixture::image + fixture.memory.layout.creationSceneInterface);
    fixture.Put(Fixture::dialog + 0x78, profile::creationAppearanceStep);
    fixture.Put(Fixture::dialog + 0x80, composite);
    fixture.Attach(2, Fixture::previewPanel, Fixture::preview, fixture.memory.layout.creationCallback);
    fixture.Put(Fixture::preview, Fixture::image + fixture.memory.layout.creationVtable);
    fixture.Put(Fixture::preview + 0x50, Fixture::dialog + 0x58);
    fixture.Put(Fixture::preview + 0x58, Fixture::image + fixture.memory.layout.creationEditorInterface);
    fixture.Put(Fixture::previewPanel + 0x68, profile::creationAppearanceStep);
    fixture.Put(Fixture::controls + 0x50, Fixture::preview + 0x58);
    fixture.Put(Fixture::controlsPanel + 0x60, Fixture::previewPanel + 0x60);
    fixture.Put(Fixture::controlsPanel + 0x68, std::uint32_t{0});
    fixture.Put(Fixture::confirm + 0x68, profile::creationContinueButton);

    face::Appearance draft{};
    draft[profile::race] = 3;
    draft[8] = 128;
    fixture.Put(Fixture::draft, draft);
    face::PreviewTarget target{};
    const auto current = face::ReadAppearance(fixture.memory, &target);
    Check(current.state == face::State::Ready && current.editor == face::Editor::Creation
        && current.preview == draft && target.editor == face::Editor::Creation && target.record == Fixture::draft,
        "Read the draft from the active character creation appearance step");
    const auto code = face::Encode(current.preview);
    face::Appearance decoded{};
    Check(face::Decode(code.data(), decoded) == face::ImportState::Ready && decoded == draft,
        "Creation uses the same share code format as makeover previews");
    Check(face::CheckImport(current, decoded) == face::ImportState::AlreadyMatches,
        "Race comparison uses the draft in character creation");
    decoded[profile::sex] = 1;
    face::Appearance planned{};
    Check(face::CheckImport(current, decoded, false, &planned) == face::ImportState::Ready && planned == decoded,
        "Character creation accepts same-race presets for either sex for native validation");
    decoded[profile::race] = 0;
    Check(face::CheckImport(current, decoded) == face::ImportState::OtherRace,
        "Reject a preset from another race before changing a draft");
    const auto validateOptions = [](const std::uint8_t* fields, std::uint32_t mode) -> std::uint32_t {
        return fields[8] == 128 || (fields[8] == 129 && mode == face::makeoverOptions);
    };
    bool requiresKit = false;
    Check(face::CheckImportOptions(face::Editor::Creation, draft, validateOptions, requiresKit) == face::ImportState::Ready
        && !requiresKit, "Standard appearance options are usable at creation");
    draft[8] = 129;
    Check(face::CheckImportOptions(face::Editor::Creation, draft, validateOptions, requiresKit)
        == face::ImportState::CreationRequiresKit, "Kit-only options are blocked before updating a creation draft");
    Check(face::CheckImportOptions(face::Editor::Makeover, draft, validateOptions, requiresKit) == face::ImportState::Ready
        && requiresKit, "The Aesthetician still allows and flags kit-only preview options");
    draft[8] = 130;
    Check(face::CheckImportOptions(face::Editor::Creation, draft, validateOptions, requiresKit)
        == face::ImportState::InvalidOptions, "Report invalid appearances separately from kit-only options");
    const auto footer = face::FindFooter(fixture.memory);
    const auto position = footer ? face::ReadFooter(fixture.memory, *footer) : std::nullopt;
    Check(position && position->editor == face::Editor::Creation,
        "Use the character creation navigation button as the overlay anchor");
    fixture.Put(Fixture::controls + 0x50, Fixture::oldPreview + 0x58);
    Check(face::ReadAppearance(fixture.memory).state == face::State::Unavailable
        && !face::ReadFooter(fixture.memory, *footer), "Ignore detached appearance controls");
    fixture.Put(Fixture::controls + 0x50, Fixture::preview + 0x58);
    fixture.Put(Fixture::dialog + 0x78, profile::creationAppearanceStep + 1);
    Check(face::ReadAppearance(fixture.memory).state == face::State::NoPreview
        && !face::ReadFooter(fixture.memory, *footer), "Hide overlay on another step even when the editor remains registered");
}

void CheckPartialImportPlan()
{
    const auto validate = [](const std::uint8_t* fields, std::uint32_t mode) -> std::uint32_t {
        return mode == face::makeoverOptions
            || (fields[14] != 9 && fields[44] != 7 && fields[12] != 4
                && fields[12] == fields[13] && fields[0] == fields[1] && fields[8] != 100);
    };
    const auto validateField = [](std::uint32_t slot, const std::uint8_t* fields, std::uint32_t mode) -> std::uint32_t {
        return mode == face::makeoverOptions || !((slot == 14 && fields[14] == 9) || (slot == 44 && fields[44] == 7));
    };
    face::Appearance draft{};
    draft[14] = 2;
    draft[44] = 3;
    draft[12] = draft[13] = 1;
    auto requested = draft;
    requested[14] = 9;
    requested[44] = 7;
    requested[12] = requested[13] = 4;
    requested[0] = requested[1] = 3;
    requested[8] = 91;
    const auto fallback = face::PlanPartialImport(draft, requested, validate, validateField);
    auto expected = draft;
    expected[0] = expected[1] = 3;
    expected[8] = 91;
    Check(fallback && fallback->appearance == expected && fallback->retainedColors == 2 && fallback->retainedPresets == 1,
        "Keep both blocked colors and the linked preset pair while importing allowed fields");
    Check(requested[14] == 9 && requested[12] == 4, "Plan without changing the original share code");
    requested[8] = 100;
    Check(!face::PlanPartialImport(draft, requested, validate, validateField),
        "Offer no partial import without a passing full creation validation");

    requested = draft;
    requested[14] = 9;
    const auto unchanged = face::PlanPartialImport(draft, requested, validate, validateField);
    Check(unchanged && unchanged->appearance == draft, "Detect when all changes would be discarded");
    requested[face::profile::sex] = 1;
    Check(!face::PlanPartialImport(draft, requested, validate, validateField),
        "Do not carry incompatible raw IDs between sexes when retaining draft options");
    requested[face::profile::race] = 1;
    requested[face::profile::sex] = 0;
    Check(!face::PlanPartialImport(draft, requested, validate, validateField),
        "Do not carry draft options from a different race");
}

void CheckMakeoverPartialImport()
{
    const auto validate = [](const std::uint8_t* fields, std::uint32_t mode) -> std::uint32_t {
        return fields[12] != 4 && fields[14] != 9 && fields[28] <= 15
            && (mode == face::makeoverOptions || fields[30] != 8);
    };
    const auto validateField = [](std::uint32_t slot, const std::uint8_t* fields, std::uint32_t mode) -> std::uint32_t {
        return !(slot == 14 && fields[14] == 9) && !(slot == 28 && fields[28] > 15)
            && !(slot == 30 && fields[30] == 8 && mode == face::standardOptions);
    };
    face::Appearance draft{};
    draft[12] = draft[13] = 1;
    draft[14] = 2;
    auto requested = draft;
    requested[12] = 4;
    requested[13] = 0x51;
    requested[14] = 9;
    requested[28] = 255;
    requested[30] = 8;
    requested[8] = 91;
    const auto planned = face::PlanPartialImport(draft, requested, validate, validateField, face::makeoverOptions);
    auto expected = requested;
    expected[12] = expected[13] = 1;
    expected[14] = 2;
    expected[28] = 0;
    Check(planned && planned->appearance == expected && planned->retainedPresets == 1 && planned->retainedColors == 1,
        "Retain unavailable face pair, color and independent option while importing the supported remainder");
    Check(planned->appearance[30] == 8 && planned->appearance[8] == 91 && requested[12] == 4 && requested[13] == 0x51,
        "Keep supported kit options and sliders without modifying the original share code");
    Check(validate(planned->appearance.data(), face::makeoverOptions), "The full partial-import combination passes the target editor validator");
    const auto creation = face::PlanPartialImport(draft, requested, validate, validateField, face::standardOptions);
    Check(creation && creation->appearance[30] == draft[30], "Creation and makeover use their own option availability");
    auto onlyRejected = draft;
    onlyRejected[12] = 4;
    onlyRejected[13] = 0x51;
    const auto noChanges = face::PlanPartialImport(draft, onlyRejected, validate, validateField, face::makeoverOptions);
    Check(noChanges && noChanges->appearance == draft, "Keep details available when every requested change must be retained");
    requested[face::profile::sex] = 1;
    Check(!face::PlanPartialImport(draft, requested, validate, validateField, face::makeoverOptions),
        "Require matching preview sex before mixing retained and imported options");
    requested[face::profile::sex] = 0;
    requested[face::profile::race] = 1;
    Check(!face::PlanPartialImport(draft, requested, validate, validateField, face::makeoverOptions), "Never mix races in a partial plan");
    auto invalidDraft = draft;
    invalidDraft[28] = 255;
    Check(!face::PlanPartialImport(invalidDraft, draft, validate, validateField, face::makeoverOptions),
        "Never use a current appearance that fails native validation as the fallback");
}

void CheckTextExport()
{
    const auto directory = std::filesystem::temp_directory_path() /
        (L"CoSFacePresets-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    Fixture fixture;
    const auto snapshot = face::ReadAppearance(fixture.memory);
    const auto currentCode = face::Encode(snapshot.preview);
    const auto originalCode = face::Encode(snapshot.original);
    const auto first = face::SaveCodeText(directory, currentCode, true);
    const auto second = face::SaveCodeText(directory, originalCode, true);
    Check(first && second && first != second && first->extension() == L".txt" && second->extension() == L".txt",
        "TXT writes use distinct names");
    const auto read = [](const std::filesystem::path& file) {
        std::ifstream stream(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };
    Check(read(*first) == std::string(currentCode.data()) + "\n"
        && read(*second) == std::string(originalCode.data()) + "\n",
        "TXT contains the exact selected share code without overwriting a previous file");
    Check(!face::SaveCodeText(*first, currentCode, false), "Report a non-directory destination");
    std::filesystem::remove(*first);
    std::filesystem::remove(*second);
    Check(std::filesystem::remove(directory), "No staging file remains after successful exports");
}

void CheckFooter(face::profile::Layout layout)
{
    Fixture fixture{layout};
    const auto anchor = face::FindFooter(fixture.memory);
    Check(anchor.has_value(), "Find the active preview's native confirmation button");
    const auto position = face::ReadFooter(fixture.memory, *anchor);
    Check(position && position->left == 964.0f / 1332.0f && position->top == 1 - 53.0f / 768.0f,
        "Project the bottom-up game rect into the top-down overlay viewport");
    fixture.Put(Fixture::confirm + 0x30, 900.0f);
    Check(face::ReadFooter(fixture.memory, *anchor)->left == 900.0f / 1332.0f,
        "Stay anchored while the preview changes position");
    fixture.Put(Fixture::slots + 8, face::Address{0});
    Check(!face::ReadFooter(fixture.memory, *anchor), "Hide buttons when the preview closes");
}

void CheckPhotoArea(face::profile::Layout layout)
{
    Fixture fixture{layout};
    fixture.Attach(3, Fixture::otherPanel, Fixture::oldPreview, fixture.memory.layout.previewSurfaceCallback);
    fixture.Put(Fixture::otherPanel + 0x60, Fixture::previewPanel + 0x60);
    fixture.Put(Fixture::otherPanel + 0x68, std::uint32_t{0});
    fixture.Put(Fixture::otherPanel + 0x30, std::array{200.0f, 100.0f, 640.0f, 700.0f});
    face::PreviewTarget target{};
    Check(face::ReadAppearance(fixture.memory, &target).state == face::State::Ready, "Find active makeover for photos");
    const auto area = face::ReadMakeoverPhotoArea(fixture.memory, target);
    Check(area && area->left == 200.0f / 1332.0f && area->right == 640.0f / 1332.0f
        && area->top == 1 - 700.0f / 768.0f && area->bottom == 1 - 100.0f / 768.0f,
        "Crop the live paper-doll panel using screen coordinates");
    fixture.Put(Fixture::otherPanel + 0x29c, std::uint32_t{0x200});
    Check(!face::ReadMakeoverPhotoArea(fixture.memory, target), "Never capture a hidden paper-doll surface");
    fixture.Put(Fixture::otherPanel + 0x29c, std::uint32_t{0});
    fixture.Put(Fixture::slots + 8, face::Address{0});
    Check(!face::ReadMakeoverPhotoArea(fixture.memory, target), "Reject a stale makeover window");
}

void CheckPreviewPhotos()
{
    struct HiddenWindow {
        HWND handle = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 800, 800,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ~HiddenWindow() { if (handle) DestroyWindow(handle); }
    } window;
    Check(window.handle != nullptr, "Could not create the screenshot test window");
    DXGI_SWAP_CHAIN_DESC swap{};
    swap.BufferDesc.Width = swap.BufferDesc.Height = 800;
    swap.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swap.SampleDesc.Count = 1;
    swap.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swap.BufferCount = 1;
    swap.OutputWindow = window.handle;
    swap.Windowed = TRUE;

    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGISwapChain> chain;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> buffer;
    ComPtr<ID3D11RenderTargetView> view;
    Check(SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &swap, chain.GetAddressOf(), device.GetAddressOf(), nullptr, context.GetAddressOf()))
        && SUCCEEDED(chain->GetBuffer(0, IID_PPV_ARGS(buffer.GetAddressOf())))
        && SUCCEEDED(device->CreateRenderTargetView(buffer.Get(), nullptr, view.GetAddressOf())),
        "Could not initialize a D3D11 screenshot test frame");
    constexpr float testColor[]{0.25f, 0.5f, 1.0f, 1.0f};
    context->ClearRenderTargetView(view.Get(), testColor);
    chat::ScreenshotFrame screenshot;
    Check(screenshot.Begin(chain.Get()), "Queue a screenshot from the test swap chain");
    context->Flush();
    const auto deadline = GetTickCount64() + 2000;
    auto state = screenshot.Poll();
    while (state == chat::SnapshotState::Pending && GetTickCount64() < deadline) {
        Sleep(1);
        state = screenshot.Poll();
    }
    Check(state == chat::SnapshotState::Ready && screenshot.Pixels(), "Read back the rendered screenshot");
    const auto& frame = *screenshot.Pixels();
    Check(frame.width == 800 && frame.height == 800 && frame.bgra[0] == 255
        && frame.bgra[1] == 128 && frame.bgra[2] == 64 && frame.bgra[3] == 255, "Read the expected pixel channels");
    const auto photos = face::MakePreviewPhotos(frame, {0.25f, 0.125f, 0.75f, 0.875f});
    Check(photos.has_value(), "Encode all three screenshot crops");
    Check(!face::MakePreviewPhotos(frame, {0.7f, 0, 0.2f, 1}), "Reject an invalid crop without saving pixels");
    constexpr std::array sizes{std::pair{400u, 600u}, std::pair{300u, 360u}, std::pair{200u, 240u}};
    constexpr std::array<std::uint8_t, 8> signature{137, 80, 78, 71, 13, 10, 26, 10};
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        const auto& png = (*photos)[i];
        Check(png.size() >= 24 && png.size() <= face::maxPhotoBytes
            && std::equal(signature.begin(), signature.end(), png.begin()), "Capture must be a bounded PNG");
        const auto dimension = [&](std::size_t offset) {
            unsigned value = 0;
            for (std::size_t j = offset; j < offset + 4; ++j) value = (value << 8) + png[j];
            return value;
        };
        Check(std::pair{dimension(16), dimension(20)} == sizes[i], "Preserve the three crop dimensions");
    }
    auto noisy = frame;
    std::uint32_t random = 7;
    for (auto& value : noisy.bgra) {
        random = random * 1664525u + 1013904223u;
        value = static_cast<std::uint8_t>(random >> 24);
    }
    const auto large = face::MakePreviewPhotos(noisy, {0, 0, 1, 1});
    Check(large && std::all_of(large->begin(), large->end(), [](const auto& png) {
        return !png.empty() && png.size() <= face::maxPhotoBytes;
    }), "Resize high-entropy crops to fit the publication size limit");
}

GUI_RENDER options = nullptr, render = nullptr, preRender = nullptr;

void Register(ERenderType type, GUI_RENDER callback)
{
    if (type == RT_OptionsRender && !options) options = callback;
    else if (type == RT_Render && !render) render = callback;
    else if (type == RT_PreRender && !preRender) preRender = callback;
    else Check(false, "Unexpected render registration");
}

void Deregister(GUI_RENDER callback)
{
    if (callback == options && options) options = nullptr;
    else if (callback == render && render) render = nullptr;
    else if (callback == preRender && preRender) preRender = nullptr;
    else Check(false, "Render teardown mismatch");
}

void* Alloc(std::size_t size, void*) { return std::malloc(size); }
void Free(void* memory, void*) { std::free(memory); }

std::map<std::string, std::array<std::string, 2>, std::less<>> translations;
std::size_t displayLanguage = 0;
std::string settingsDirectory;

void SetTranslation(const char* key, const char* language, const char* text)
{
    const std::string_view locale(language);
    Check(locale == "en" || locale == "cn", "Unsupported localization identifier");
    translations[key][locale == "cn" ? 1 : 0] = text;
}

const char* Translate(const char* key)
{
    const auto item = translations.find(key);
    Check(item != translations.end(), "UI requested an unregistered label");
    return item->second[displayLanguage].c_str();
}

int CheckImage(const wchar_t* path, bool baseline)
{
    const auto file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "Cannot open client image");
    const auto mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY | SEC_IMAGE_NO_EXECUTE, 0, 0, nullptr);
    CloseHandle(file);
    Check(mapping != nullptr, "Cannot map client image");
    const auto view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(mapping);
    Check(view != nullptr, "Cannot read mapped image");
    const auto start = GetTickCount64();
    const auto memory = face::ClientMemory(GetCurrentProcess(), reinterpret_cast<face::Address>(view));
    const auto& layout = memory.layout;
    const auto makeover = face::HasAppearanceImportBindings(memory, face::Editor::Makeover);
    const auto creation = face::HasAppearanceImportBindings(memory, face::Editor::Creation);
    std::cout << "scanMs=" << GetTickCount64() - start << " makeover=" << layout.Makeover()
        << " creation=" << layout.Creation() << " photos=" << bool(layout.previewSurfaceCallback)
        << " makeoverImport=" << makeover << " creationImport=" << creation << '\n';
    Check(layout.Makeover() && layout.Creation() && layout.previewSurfaceCallback && makeover && creation,
        "Incomplete dynamic bindings");
    if (baseline) Check(layout == face::profile::naeu || layout == face::profile::china,
        "Dynamic bindings differ from the historical fixture");
    CheckReader(layout);
    CheckCreation(layout);
    CheckFooter(layout);
    CheckPhotoArea(layout);

    // Perturb only the reader's private copies. Never execute or edit client code.
    struct Sample {
        face::Address entry;
        face::Address second;
        bool duplicate;
    } sample{memory.image + layout.setPreviewField, memory.image + layout.refreshControls, false};
    auto changed = memory;
    changed.context = &sample;
    changed.read = [](void* context, face::Address source, void* output, std::size_t size) {
        const auto& test = *static_cast<Sample*>(context);
        SIZE_T actual{};
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(source), output, size, &actual)
            || actual != size) return false;
        if (test.entry >= source && test.entry - source < size) {
            auto* bytes = static_cast<std::uint8_t*>(output);
            if (test.duplicate) {
                if (test.second < source || test.second - source + 96 > size || test.entry - source + 96 > size) return false;
                // Use a second real unwind entry as the duplicate candidate.
                std::memcpy(bytes + (test.second - source), bytes + (test.entry - source), 96);
            } else bytes[test.entry - source] ^= 1;
        }
        return true;
    };
    Check(!face::HasAppearanceImportBindings(changed, face::Editor::Makeover),
        "Changed entry must disable import before a call");
    sample.entry += 44; // Relocation is ignored during discovery, but must stay fixed after load.
    Check(!face::HasAppearanceImportBindings(changed, face::Editor::Makeover),
        "Changed operand must disable import even when the normalized signature still matches");
    sample.entry -= 44;
    changed.layout = face::locator::Resolve(changed);
    Check(changed.layout.Makeover() && !changed.layout.setPreviewField
        && face::HasAppearanceImportBindings(changed, face::Editor::Creation),
        "Missing makeover import must preserve export and creation");
    sample.duplicate = true;
    Check(!face::locator::Resolve(changed).setPreviewField, "Ambiguous entry must be rejected");
    UnmapViewOfFile(view);
    return 0;
}

void CheckDll(const wchar_t* path)
{
    const auto module = LoadLibraryW(path);
    Check(module != nullptr, "Could not load built addon DLL");
    using GetDefinition = AddonDefinition_t* (*)();
    const auto address = GetProcAddress(module, "GetAddonDef");
    const auto get = std::bit_cast<GetDefinition>(address);
    const auto* addon = get ? get() : nullptr;
    Check(addon && std::string_view(addon->Name) == "CoS Face Presets"
        && addon->Signature == 0x903c01a2u && addon->APIVersion == NEXUS_API_VERSION, "Nexus identity mismatch");
    Check(addon->Version.Major == 0 && addon->Version.Minor == 6
        && addon->Version.Build == 10 && addon->Version.Revision == 0, "Release tag must match DLL version");
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(ATLAS_BROKER_RESOURCE), RT_RCDATA);
    Check(resource && SizeofResource(module, resource) > 1024, "Single DLL must contain the Windows login program");
    const auto payload = LoadResource(module, resource);
    const auto* bytes = payload ? static_cast<const char*>(LockResource(payload)) : nullptr;
    Check(bytes && bytes[0] == 'M' && bytes[1] == 'Z', "Embedded login program must be a Windows executable");
    Check(addon->Provider == UP_GitHub && addon->UpdateLink
        && std::string_view(addon->UpdateLink) == "https://github.com/bruceli0305/cos-face-presets",
        "Nexus GitHub update source mismatch");
    auto* context = ImGui::CreateContext();
    AddonAPI_t api{};
    api.ImguiContext = context;
    api.ImguiMalloc = reinterpret_cast<void*>(&Alloc);
    api.ImguiFree = reinterpret_cast<void*>(&Free);
    api.GUI_Register = Register;
    api.GUI_Deregister = Deregister;
    api.Localization_Set = SetTranslation;
    api.Localization_Translate = Translate;
    api.Paths_GetAddonDirectory = [](const char*) { return settingsDirectory.c_str(); };
    const auto folder = std::filesystem::temp_directory_path() /
        (L"CoSFacePresets-language-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    const auto folderUtf8 = folder.u8string();
    settingsDirectory.assign(reinterpret_cast<const char*>(folderUtf8.data()), folderUtf8.size());
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {800, 600};
    auto* testFont = io.Fonts->AddFontDefault();
    Check(io.Fonts->Build(), "Could not build host font atlas");
    for (const ImWchar glyph : {L'导', L'语', L'览', L'权'}) testFont->AddRemapChar(glyph, 'A');
    ImVec2 control{};
    const auto frame = [&] {
        ImGui::NewFrame();
        preRender();
        render();
        ImGui::SetNextWindowPos({20, 20}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({440, 250}, ImGuiCond_Always);
        ImGui::Begin("Nexus options");
        control = ImGui::GetCursorScreenPos();
        ImGui::LogToBuffer();
        options();
        const std::string contents = context->LogBuffer.c_str();
        ImGui::LogFinish();
        ImGui::End();
        ImGui::Render();
        return contents;
    };
    const auto click = [&](ImVec2 point) {
        io.MousePos = point;
        frame();
        io.MouseDown[0] = true;
        frame();
        io.MouseDown[0] = false;
        frame();
    };
    const auto choose = [&](int index) {
        click({control.x + 24, control.y + 8});
        frame();
        const auto& popups = context->OpenPopupStack;
        Check(popups.Size == 1 && popups.back().Window, "Open the interface language dropdown");
        const auto& menu = popups.back().Window->DC;
        const auto row = index == 0 ? menu.CursorStartPos.y : menu.CursorPosPrevLine.y;
        click({menu.CursorStartPos.x + 18, row + testFont->FontSize / 2});
        Check(popups.Size == 0, "Choose an option from the interface language dropdown");
    };
    for (displayLanguage = 0; displayLanguage < 2; ++displayLanguage) {
        translations.clear();
        addon->Load(&api);
        struct LoadedAddon {
            const AddonDefinition_t* addon;
            ~LoadedAddon() { if (addon) addon->Unload(); }
        } loaded{addon};
        Check(options && render && preRender, "Missing Nexus callback");
        for (const auto& [key, text] : translations)
            Check(!text[0].empty() && !text[1].empty() && text[0] != text[1], "Missing bilingual UI label");
        for (const auto* key : {"CoSFacePresets.Update", "CoSFacePresets.InvalidCode", "CoSFacePresets.CreationRequiresKit",
            "CoSFacePresets.PartialImport", "CoSFacePresets.RetainedColors", "CoSFacePresets.RetainedPresets",
            "CoSFacePresets.PartialOptions", "CoSFacePresets.PartialReason", "CoSFacePresets.PartialSex",
            "CoSFacePresets.PartialNone", "CoSFacePresets.FaceOption", "CoSFacePresets.PartialKitApplied",
            "CoSFacePresets.Share", "CoSFacePresets.ShareHint", "CoSFacePresets.ShareLink", "CoSFacePresets.SaveTxt", "CoSFacePresets.Language"})
            Check(translations.contains(key), "Missing update or import feedback translation");
        Check(!translations.contains("CoSFacePresets.SavePhotos"), "Screenshot archive export must be removed");
        if (displayLanguage == 0) {
            Check(frame().find("Interface language") != std::string::npos, "Default to English and show the language setting");
            choose(1);
            Check(chat::LoadInterfaceLanguage(folder) == chat::InterfaceLanguage::SimplifiedChinese,
                "Save Simplified Chinese from the settings page");
            Check(frame().find("界面语言") != std::string::npos, "Apply the selected language without a reload");
        } else {
            Check(frame().find("界面语言") != std::string::npos, "Restore the saved language on reload");
            choose(0);
            Check(chat::LoadInterfaceLanguage(folder) == chat::InterfaceLanguage::English
                && frame().find("Interface language") != std::string::npos, "Select English independently of Nexus");
        }
        addon->Unload();
        loaded.addon = nullptr;
        Check(!options && !render && !preRender, "Callback survives unload");
    }
    translations.clear();
    std::filesystem::remove(folder / chat::kInterfaceLanguageFile);
    std::filesystem::remove(folder);
    ImGui::DestroyContext(context);
    Check(FreeLibrary(module), "Could not unload addon DLL");
}

int CheckLive(const wchar_t* processId, const wchar_t* imageBase, std::wstring_view expectedCode)
{
    const auto pid = std::wcstoul(processId, nullptr, 10);
    const auto image = std::wcstoull(imageBase, nullptr, 10);
    const auto process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    Check(process != nullptr, "Could not open client for read-only verification");
    auto memory = face::ClientMemory(process, image);
    std::stop_source lifetime;
    memory.stop = lifetime.get_token();
    const auto started = std::chrono::steady_clock::now();
    std::cout << "CLIENT=" << (memory.layout.Makeover() && memory.layout.Creation() ? "bound" : "incomplete")
        << " makeoverImport=" << (face::HasAppearanceImportBindings(memory, face::Editor::Makeover) ? "bound" : "missing")
        << " creationImport=" << (face::HasAppearanceImportBindings(memory, face::Editor::Creation) ? "bound" : "missing") << '\n';
    face::PreviewTarget preview{};
    const auto capture = face::ReadAppearance(memory, &preview);
    const auto importBound = capture.state == face::State::Ready && face::HasAppearanceImportBindings(memory, capture.editor);
    const auto footer = capture.state == face::State::Ready ? face::FindFooter(memory) : std::nullopt;
    const auto position = footer ? face::ReadFooter(memory, *footer) : std::nullopt;
    const auto photoArea = capture.state == face::State::Ready ? face::ReadMakeoverPhotoArea(memory, preview) : std::nullopt;
    CloseHandle(process);
    std::cout << "scanMs=" << std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count() << '\n';
    if (capture.state == face::State::NoPreview) {
        std::cout << "NO_PREVIEW\n";
        return 0;
    }
    Check(capture.state == face::State::Ready, "Live preview could not be read");
    if (!expectedCode.empty()) {
        std::string code;
        code.reserve(expectedCode.size());
        for (const auto character : expectedCode) {
            Check(character <= 0x7f, "Expected an ASCII preview code");
            code.push_back(static_cast<char>(character));
        }
        face::Appearance expected{};
        Check(face::Decode(code, expected) == face::ImportState::Ready, "Invalid expected preview code");
        std::cout << "Appearance " << (capture.preview == expected ? "matches" : "differs")
            << ", sex " << (capture.preview[face::profile::sex] == expected[face::profile::sex]
                ? "matches" : "differs") << '\n';
    }
    std::size_t changes = 0;
    for (std::size_t i = 0; i < capture.original.size(); ++i)
        if (capture.original[i] != capture.preview[i]) ++changes;
    face::code::Payload previewPayload{};
    std::copy(capture.preview.begin(), capture.preview.end(), previewPayload.begin());
    std::cout << "READY editor=" << (capture.editor == face::Editor::Creation ? "creation" : "makeover")
        << " bytes=" << capture.preview.size() << " differingFields=" << changes
        << " originalEye=" << static_cast<unsigned>(capture.original[8])
        << " previewEye=" << static_cast<unsigned>(capture.preview[8])
        << " previewChecksum=" << face::code::Checksum(previewPayload)
        << " controls=" << (preview.controls.object ? "bound" : "missing")
        << " import=" << (importBound ? "bound" : "missing")
        << " footer=" << (position ? "bound" : "missing")
        << " photoArea=" << (photoArea ? "bound" : "missing") << '\n';
    return 0;
}
}

int wmain(int argc, wchar_t** argv)
{
    try {
        if (argc == 3 && (std::wstring_view(argv[1]) == L"--image" || std::wstring_view(argv[1]) == L"--baseline"))
            return CheckImage(argv[2], std::wstring_view(argv[1]) == L"--baseline");
        if ((argc == 4 || argc == 5) && std::wstring_view(argv[1]) == L"--live")
            return CheckLive(argv[2], argv[3], argc == 5 ? argv[4] : L"");
        Check(argc == 2, "Expected the addon DLL path");
        for (const auto layout : {face::profile::naeu, face::profile::china}) {
            CheckReader(layout);
            CheckLargeRegistry(layout);
            CheckRegistryChanges(layout);
            CheckCreation(layout);
            CheckNativeVariantPlans(layout);
            CheckFooter(layout);
            CheckPhotoArea(layout);
        }
        CheckReadableRanges();
        CheckImport();
        CheckChineseFaceVariant();
        CheckPartialImportPlan();
        CheckMakeoverPartialImport();
        CheckTextExport();
        CheckPreviewPhotos();
        face::Appearance input{};
        for (std::size_t i = 0; i < input.size(); ++i) input[i] = static_cast<std::uint8_t>(i);
        Check(std::string_view(face::Encode(input).data()) ==
            "CFP1-IlvJuhP6LxF6QLEnX3gWxxFeiCvQulX5TJ_8vqWC5PUAAQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyAhIiMkJSYnKCkqKyzb-1qP",
            "Share code differs from independent Base64url and CRC32 reference");
        const auto hostMemory = face::ClientMemory(GetCurrentProcess(),
            reinterpret_cast<face::Address>(GetModuleHandleW(nullptr)));
        Check(!face::HasAppearanceImportBindings(hostMemory, face::Editor::Makeover)
            && !face::HasAppearanceImportBindings(hostMemory, face::Editor::Creation),
            "Reject both kinds of native import when the game functions cannot be verified");
        CheckDll(argv[1]);
        std::cout << "PASS: makeover and creation registry, share codes, import gates, TXT exports, publication PNG crops and Nexus callbacks\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
