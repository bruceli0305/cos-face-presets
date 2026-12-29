#pragma once

#include "Client.h"

#include <cwchar>
#include <filesystem>

namespace face {
inline std::wstring ExportStem(bool preview, Editor editor)
{
    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t stem[96]{};
    const auto* source = editor == Editor::Inspection ? L"inspection" : (preview ? L"preview" : L"original");
    if (swprintf_s(stem, L"CoSFacePresets-%ls-%04u%02u%02u-%02u%02u%02u",
        source, static_cast<unsigned>(time.wYear),
        static_cast<unsigned>(time.wMonth), static_cast<unsigned>(time.wDay),
        static_cast<unsigned>(time.wHour), static_cast<unsigned>(time.wMinute),
        static_cast<unsigned>(time.wSecond)) < 0)
        return {};
    return stem;
}

inline bool WriteBytes(HANDLE file, const void* data, DWORD size)
{
    DWORD written = 0;
    return WriteFile(file, data, size, &written, nullptr) && written == size;
}

template<class Writer>
std::optional<std::filesystem::path> SaveExportFile(const std::filesystem::path& directory,
    const std::wstring& stem, std::wstring_view extension, Writer write)
{
    if (directory.empty() || stem.empty()) return {};
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) return {};

    for (unsigned suffix = 0; suffix < 100; ++suffix) {
        auto filename = stem;
        if (suffix) filename += L"-" + std::to_wstring(suffix);
        auto finalName = filename;
        finalName += extension;
        const auto destination = directory / finalName;
        const auto pending = directory / (filename + L".tmp");
        const auto file = CreateFileW(pending.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_EXISTS) continue;
            return {};
        }

        const auto complete = write(file);
        CloseHandle(file);
        if (complete && MoveFileExW(pending.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH))
            return destination;

        const auto failure = GetLastError();
        DeleteFileW(pending.c_str());
        if (!complete || (failure != ERROR_ALREADY_EXISTS && failure != ERROR_FILE_EXISTS))
            return {};
    }
    return {};
}

inline std::optional<std::filesystem::path> SaveCodeText(const std::filesystem::path& directory,
    const Code& code, bool preview, Editor editor = Editor::Makeover)
{
    return SaveExportFile(directory, ExportStem(preview, editor), L".txt", [&](HANDLE file) {
        auto text = code;
        text.back() = '\n';
        return WriteBytes(file, text.data(), static_cast<DWORD>(text.size()));
    });
}
}
