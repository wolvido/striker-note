#pragma once

#include "note_io.h"
#include "file_stamp.h"

#include <cstdint>
#include <future>
#include <optional>
#include <memory>
#include <windows.h>

// Owns the persisted baseline and save state of exactly one editable buffer.
// UI-owned state. A worker receives only immutable snapshots and a copied path.
class DocumentSession {
public:
    using Tick = std::uint64_t;
    enum class Outcome { unchanged, written, retry, failed };
    void loaded(std::string bytes, std::wstring text, FileStamp stamp);
    void edited(Tick now);
    void startSave(const std::filesystem::path& path, std::shared_ptr<const std::wstring> text,
                   HWND notify = nullptr, UINT message = 0);
    bool saving() const { return pending_.valid(); }
    std::optional<Outcome> finishSave(Tick now, bool wait = false);
    bool matchesDisk(const std::filesystem::path& path) const;
    bool dirty() const { return revision_ != savedRevision_; }
    const std::wstring& error() const { return error_; }
    const std::optional<FileStamp>& stamp() const { return stamp_; }
    std::optional<Tick> due() const { return saving() ? std::nullopt : due_; }

private:
    struct Baseline { std::string bytes; std::wstring text; };
    struct Result {
        std::shared_ptr<const Baseline> baseline;
        std::optional<FileStamp> stamp;
        SaveResult write;
    };
    struct Work;
    std::shared_ptr<const Baseline> baseline_;
    std::future<Result> pending_;
    std::uint64_t writingRevision_{};
    std::wstring error_;
    std::optional<FileStamp> stamp_;
    std::uint64_t revision_{}, savedRevision_{};
    unsigned retries_{};
    std::optional<Tick> due_;
    Tick deadline_{};
};
