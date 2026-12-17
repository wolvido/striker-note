#pragma once

#include "note_io.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <windows.h>

struct FileStamp {
    FILETIME time{};
    DWORD sizeHigh{};
    DWORD sizeLow{};

    bool operator==(const FileStamp& rhs) const {
        return CompareFileTime(&time, &rhs.time) == 0 &&
               sizeHigh == rhs.sizeHigh && sizeLow == rhs.sizeLow;
    }
};

std::optional<FileStamp> fileStamp(const std::filesystem::path& path);

// Owns the persisted baseline and save state of exactly one editable buffer.
// All transitions run on the UI thread. Only the buffer adapter needs an HWND.
class DocumentSession {
public:
    using Tick = std::uint64_t;
    enum class Outcome { unchanged, written, retry, failed };
    void loaded(std::string bytes, std::wstring text, FileStamp stamp);
    void edited(Tick now);
    Outcome flush(const std::filesystem::path& path, Tick now,
                  const std::function<std::wstring()>& readBuffer);
    bool matchesDisk(const std::filesystem::path& path) const;
    bool dirty() const { return revision_ != savedRevision_; }
    const std::wstring& error() const { return error_; }
    const std::optional<FileStamp>& stamp() const { return stamp_; }
    std::optional<Tick> due() const { return due_; }
    void deferForGesture(Tick now);

private:
    std::string bytes_;
    std::wstring text_;
    std::wstring error_;
    std::optional<FileStamp> stamp_;
    std::uint64_t revision_{}, savedRevision_{};
    unsigned retries_{};
    std::optional<Tick> due_;
    Tick deadline_{};
};
