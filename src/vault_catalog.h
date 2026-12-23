#pragma once

#include "file_stamp.h"

#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

// Immutable directory listings. Identical branches retain pointer identity so
// a refresh does not rebuild a loaded tree or interrupt a fold.
struct VaultSnapshot {
    struct Entry {
        std::filesystem::path path;
        bool folder;
        bool operator==(const Entry&) const = default;
    };
    static bool less(const Entry& a, const Entry& b) {
        if (a.folder != b.folder) return a.folder;
        const auto order = _wcsicmp(a.path.c_str(), b.path.c_str());
        return order ? order < 0 : a.path < b.path;
    }
    using Entries = std::vector<Entry>;
    using Listing = std::shared_ptr<const Entries>;
    std::filesystem::path root;
    std::map<std::filesystem::path, Listing> folders;
    struct PathLess {
        bool operator()(const std::filesystem::path& a, const std::filesystem::path& b) const {
            return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        }
    };
    std::map<std::filesystem::path, FileStamp, PathLess> notes;
    bool partial = false;
    bool rootOnly = false;
    Listing listing(const std::filesystem::path& folder) const;
};
using VaultRevision = std::shared_ptr<const VaultSnapshot>;

class VaultCatalog {
public:
    ~VaultCatalog();
    void open(HWND window, UINT message, const std::filesystem::path& root);
    void refresh();
    void poll(bool opening = false);
    VaultRevision take();
    bool waiting() const { return waiting_; }

    static VaultRevision scan(const std::filesystem::path& root, const VaultRevision& previous,
                              const std::function<bool()>& cancelled,
                              const std::function<void(VaultRevision)>& firstRoot = {});
private:
    void run(std::stop_token stop);
    HWND window_{};
    UINT message_{};
    HANDLE changes_{INVALID_HANDLE_VALUE};
    std::filesystem::path root_;
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::atomic<unsigned> generation_{0};
    bool requested_ = false, waiting_ = false;
    VaultRevision ready_;
    std::jthread worker_;
};
