#pragma once

#include "Client.h"

namespace face::locator {
using profile::Layout;
using Member = Address Layout::*;
enum class Kind { Entry, Callback, Table, Data, Context };

struct Reference {
    Member field;
    unsigned offset;
};

struct Signature {
    Kind kind;
    unsigned offset;
    unsigned length;
    std::uint32_t prefix;
    std::uint64_t fingerprint;
    unsigned ignored[14]{};
    Reference references[4]{};

    bool Matches(const std::uint8_t* bytes) const
    {
        std::uint32_t first{};
        std::memcpy(&first, bytes, sizeof(first));
        if (first != prefix) return false;
        std::array<std::uint8_t, 128> normalized{};
        std::memcpy(normalized.data(), bytes, length);
        for (const auto at : ignored) {
            if (!at) break;
            std::memset(normalized.data() + at, 0, 4);
        }
        std::uint64_t hash = 14695981039346656037ULL;
        for (unsigned i = 0; i < length; ++i) hash = (hash ^ normalized[i]) * 1099511628211ULL;
        return hash == fingerprint;
    }
};

// Windows start at an x64 unwind entry plus offset. Ignore only the listed
// four-byte displacements and assertion line numbers. References point at
// signed RIP-relative operands within that window, never at an image RVA.
inline constexpr Signature signatures[]{
    {Kind::Entry, 0, 96, 0x41535540, 0x1df44caa4fc9202fULL,
        {24, 73, 81}, {{&Layout::validateAppearance, 0}}},
    {Kind::Entry, 0, 96, 0x24448944, 0x2098f0092e2094ccULL,
        {}, {{&Layout::validateAppearanceField, 0}}},
    {Kind::Entry, 0, 96, 0x245c8948, 0xbee229d2ef8da78aULL,
        {37, 44, 51, 56, 66, 82}, {{&Layout::setPreviewField, 0}}},
    {Kind::Entry, 0, 96, 0x245c8948, 0xe2ba8fa31832f1fcULL,
        {28, 35, 42, 47, 74}, {{&Layout::setPreviewAppearance, 0}}},
    {Kind::Entry, 0, 96, 0x244c8948, 0xef66c370fd60d075ULL,
        {58, 65, 91}, {{&Layout::refreshControls, 0}}},
    {Kind::Entry, 0, 96, 0x245c8948, 0xce4ce051d8c78bc6ULL,
        {18, 42, 59, 73, 80, 87, 92}, {{&Layout::refreshConfirmation, 0}}},
    {Kind::Entry, 0, 96, 0x245c8948, 0xe75b20b53fce25cbULL,
        {28, 44, 51, 58, 63, 81}, {{&Layout::setCreationSex, 0}}},
    {Kind::Entry, 0, 96, 0x83485640, 0x9888096fddf0e8f5ULL,
        {27}, {{&Layout::refreshCreationModel, 0}}},
    {Kind::Data, 19, 84, 0x118bf08b, 0x7cf1cece963e4f74ULL,
        {11, 17, 23, 30, 41, 48, 53, 63, 80}, {{&Layout::registry, 48}}},
    {Kind::Data, 0, 62, 0x83485340, 0x20bf7963d03a3945ULL,
        {15, 23, 31}, {{&Layout::viewport, 23}}},
    {Kind::Callback, 291, 128, 0x8b28598b, 0x7848e8d5bfb8b1b9ULL,
        {12, 26, 33, 40, 71, 92, 99, 110}, {{&Layout::dialogCallback, 40}}},
    {Kind::Callback, 74, 128, 0x00000001, 0xaf775817029bde30ULL,
        {7, 14, 21, 40, 73, 85, 95, 116}, {{&Layout::previewCallback, 40}}},
    {Kind::Callback, 996, 128, 0x10ba2024, 0x77372b65caecd26fULL,
        {22, 34, 48, 77, 89, 99, 107, 117}, {{&Layout::previewSurfaceCallback, 48}}},
    {Kind::Callback, 12, 126, 0x5518247c, 0xc4af0c6826de636dULL,
        {48, 70, 79, 89, 105, 119}, {{&Layout::controlsCallback, 48}}},
    {Kind::Callback, 141, 128, 0x8d4cf045, 0xfca158b2cd49528cULL,
        {5, 34, 48, 77, 91, 120}, {{&Layout::creationCallback, 48}}},
    {Kind::Table, 0, 128, 0x246c8948, 0xad702d0317a6c3c6ULL,
        {17, 29, 54, 65, 76, 87, 98, 108}, {{&Layout::dialogVtable, 29}, {&Layout::dialogInterface1, 87}, {&Layout::dialogInterface2, 98}, {&Layout::dialogInterface3, 108}}},
    {Kind::Table, 0, 128, 0x247c894c, 0x37b42ce865b2a2caULL,
        {6, 18, 43, 54, 65, 75}, {{&Layout::previewVtable, 18}, {&Layout::previewInterface1, 65}, {&Layout::previewInterface2, 75}}},
    {Kind::Table, 667, 126, 0x00000010, 0xdd48b9d884c462f2ULL,
        {9, 16, 33, 40, 54, 65, 76, 87, 98}, {{&Layout::controlsVtable, 40}}},
    {Kind::Table, 176, 127, 0xd08b4867, 0xcbbcdfbc27397af3ULL,
        {10, 25, 41, 48, 62, 73, 84}, {{&Layout::creationVtable, 48}, {&Layout::creationEditorInterface, 84}}},
    {Kind::Table, 24, 128, 0x8d48ff33, 0x0d92a2a62fb2b2dcULL,
        {5, 26, 37, 48, 59, 69, 81}, {{&Layout::creationSceneInterface, 48}}},
    {Kind::Context, 0, 128, 0x83485340, 0xcd9d5c55240cf346ULL,
        {9, 16, 23, 28, 35, 50, 57, 66, 73, 88, 95, 102, 109, 124}, {{&Layout::creationContextVtable, 9}, {&Layout::creationContext, 16}}},
};

struct Range {
    Address start{}, size{};
    bool Contains(Address rva, Address length) const
    {
        return rva >= start && length <= size && rva - start <= size - length;
    }
};

static_assert([] {
    std::size_t entries = 0;
    for (const auto& sig : signatures) {
        if (sig.length < 4 || sig.length > 128) return false;
        if (sig.kind == Kind::Entry) {
            if (sig.length != 96 || sig.offset != 0) return false;
            ++entries;
        }
        for (const auto at : sig.ignored)
            if (at && (at < 4 || at + 4 > sig.length)) return false;
        for (const auto& ref : sig.references)
            if (ref.field && ref.offset + 4 > sig.length) return false;
    }
    return entries == std::tuple_size_v<decltype(Memory::entryChecksums)>;
}());

inline Layout Resolve(Memory& memory)
{
    memory.entryChecksums.fill(0);
    using namespace std::string_view_literals;
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if (!memory.image || !memory.Read(memory.image, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE
        || dos.e_lfanew <= 0 || dos.e_lfanew > 0x100000
        || !memory.Read(memory.image + dos.e_lfanew, nt) || nt.Signature != IMAGE_NT_SIGNATURE
        || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 || nt.FileHeader.NumberOfSections > 96
        || nt.FileHeader.SizeOfOptionalHeader != sizeof(nt.OptionalHeader)
        || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC
        || nt.OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXCEPTION) return {};

    const Range image{0, nt.OptionalHeader.SizeOfImage};
    const auto directory = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (!directory.Size || directory.Size > 8 * 1024 * 1024 || directory.Size % sizeof(RUNTIME_FUNCTION)
        || !image.Contains(directory.VirtualAddress, directory.Size)) return {};
    Range code, tables, data;
    for (unsigned i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
        IMAGE_SECTION_HEADER section{};
        const auto offset = dos.e_lfanew + sizeof(nt) + i * sizeof(section);
        if (!image.Contains(offset, sizeof(section)) || !memory.Read(memory.image + offset, section)) return {};
        const Range range{section.VirtualAddress, section.Misc.VirtualSize};
        if (!image.Contains(range.start, range.size)) return {};
        const std::string_view name(reinterpret_cast<const char*>(section.Name), IMAGE_SIZEOF_SHORT_NAME);
        const auto flags = section.Characteristics;
        if (name.starts_with(".text\0"sv) && (flags & IMAGE_SCN_MEM_EXECUTE)) code = range;
        if (name.starts_with(".rdata\0"sv) && !(flags & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_WRITE))) tables = range;
        if (name.starts_with(".data\0"sv) && (flags & IMAGE_SCN_MEM_WRITE)) data = range;
    }
    if (!code.size || code.size > 128 * 1024 * 1024 || !tables.size || !data.size) return {};

    std::vector<RUNTIME_FUNCTION> functions(directory.Size / sizeof(RUNTIME_FUNCTION));
    std::vector<std::uint8_t> bytes(code.size);
    if (!memory.read(memory.context, memory.image + directory.VirtualAddress, functions.data(), directory.Size)
        || !memory.read(memory.context, memory.image + code.start, bytes.data(), bytes.size())) return {};

    Layout layout{};
    std::size_t entryIndex = 0;
    for (const auto& sig : signatures) {
        const auto index = sig.kind == Kind::Entry ? entryIndex++ : 0;
        Address match = 0;
        for (const auto& fn : functions) {
            const Address start = Address(fn.BeginAddress) + sig.offset;
            // Unwind metadata may split one function into multiple ranges.
            if (!code.Contains(start, sig.length) || !sig.Matches(bytes.data() + (start - code.start))) continue;
            if (match) {
                match = 0;
                break;
            }
            match = start;
        }
        if (!match) continue;
        if (sig.kind == Kind::Entry)
            memory.entryChecksums[index] = code::Crc32(std::span{bytes}.subspan(match - code.start, sig.length));
        for (const auto& ref : sig.references) {
            if (!ref.field) break;
            Address target = match;
            if (sig.kind != Kind::Entry) {
                std::int32_t displacement{};
                std::memcpy(&displacement, bytes.data() + (match - code.start) + ref.offset, 4);
                target = static_cast<Address>(static_cast<std::int64_t>(match) + ref.offset + 4 + displacement);
            }
            if (sig.kind == Kind::Data || ref.field == &Layout::creationContext) {
                const auto size = ref.field == &Layout::creationContext ? 0x460u : ref.field == &Layout::registry ? 24u : 8u;
                if (!data.Contains(target, size) || target % 8) continue;
            } else if (sig.kind == Kind::Table || sig.kind == Kind::Context) {
                if (!tables.Contains(target, sizeof(Address)) || target % 8) continue;
            } else if (!code.Contains(target, 1)) continue;
            layout.*ref.field = target;
        }
    }
    return layout;
}

inline bool Verified(const Memory& memory, Member field)
{
    const auto rva = memory.layout.*field;
    if (!rva || !memory.image) return false;
    std::size_t index = 0;
    for (const auto& sig : signatures) {
        if (sig.kind != Kind::Entry) continue;
        if (sig.references[0].field != field) {
            ++index;
            continue;
        }
        std::array<std::uint8_t, 96> entry{};
        return memory.Read(memory.image + rva, entry) && sig.Matches(entry.data())
            && code::Crc32(entry) == memory.entryChecksums[index];
    }
    return false;
}
}
