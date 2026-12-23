#pragma once

#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <optional>

struct FileStamp {
    std::int64_t modified{}, size{};
    bool operator==(const FileStamp&) const = default;

    // Both directory enumeration and individual file queries supply these fields.
    static FileStamp from(const auto& data) {
        const auto time = data.ftLastWriteTime;
        return {static_cast<std::int64_t>((std::uint64_t(time.dwHighDateTime) << 32) | time.dwLowDateTime),
                static_cast<std::int64_t>((std::uint64_t(data.nFileSizeHigh) << 32) | data.nFileSizeLow)};
    }
};

inline std::optional<FileStamp> fileStamp(const std::filesystem::path& path, bool regularOnly = false) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return std::nullopt;
    if (regularOnly && (data.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
        return std::nullopt;
    return FileStamp::from(data);
}
