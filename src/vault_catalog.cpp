#include "vault_catalog.h"
#include "vault_access.h"
#include "vault_paths.h"

#include <algorithm>
#include <utility>

namespace fs = std::filesystem;

VaultSnapshot::Listing VaultSnapshot::listing(const fs::path& folder) const {
    const auto found = folders.find(folder);
    return found == folders.end() ? nullptr : found->second;
}

VaultRevision VaultCatalog::scan(const fs::path& root, const VaultRevision& previous,
                                 const std::function<bool()>& cancelled,
                                 const std::function<void(VaultRevision)>& firstRoot) {
    auto result = std::make_shared<VaultSnapshot>();
    result->root = root;
    std::vector<std::pair<fs::path, bool>> pending{{root, false}};
    while (!pending.empty()) {
        if (cancelled()) return {};
        auto [folder, retain] = std::move(pending.back());
        pending.pop_back();
        auto next = std::make_shared<VaultSnapshot::Entries>();
        bool failed = retain;
        if (!retain) {
            std::shared_lock reading(vaultHandles);
            WIN32_FIND_DATAW info{};
            const auto handle = FindFirstFileExW((folder / L"*").c_str(), FindExInfoBasic,
                &info, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
            if (handle == INVALID_HANDLE_VALUE) {
                failed = GetLastError() != ERROR_FILE_NOT_FOUND;
            } else {
                do {
                    if (cancelled()) { FindClose(handle); return {}; }
                    if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
                    const bool directory = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                    if (directory ? info.cFileName[0] == L'.' : !isMarkdown(info.cFileName)) continue;
                    next->push_back({folder / info.cFileName, directory});
                    if (!directory) result->notes.emplace(next->back().path, FileStamp::from(info));
                } while (FindNextFileW(handle, &info));
                failed = GetLastError() != ERROR_NO_MORE_FILES;
                FindClose(handle);
            }
        }
        const auto old = previous ? previous->listing(folder) : nullptr;
        VaultSnapshot::Listing listing;
        if (failed) {
            // A failed listing is not evidence of deletion. Retain the last
            // known subtree without traversing a now inaccessible directory.
            result->partial = true;
            for (const auto& entry : *next)
                if (!entry.folder) result->notes.erase(entry.path);
            if (!old) continue;
            listing = old;
            for (const auto& entry : *old)
                if (!entry.folder) result->notes.emplace(entry.path, previous->notes.at(entry.path));
        } else {
            std::ranges::sort(*next, VaultSnapshot::less);
            listing = old && *old == *next ? old : std::move(next);
        }
        result->folders.emplace(folder, listing);
        for (const auto& entry : *listing) {
            if (entry.folder) pending.emplace_back(entry.path, failed);
        }
        if (folder == root && !previous && firstRoot && !pending.empty()) {
            auto initial = std::make_shared<VaultSnapshot>();
            initial->root = root;
            initial->rootOnly = true;
            initial->folders.emplace(root, listing);
            firstRoot(initial);
        }
    }
    if (previous && result->partial == previous->partial && result->folders == previous->folders &&
        result->notes == previous->notes)
        return previous;
    return result;
}

VaultCatalog::~VaultCatalog() {
    if (changes_ != INVALID_HANDLE_VALUE) FindCloseChangeNotification(changes_);
}

void VaultCatalog::open(HWND window, UINT message, const fs::path& root) {
    if (changes_ != INVALID_HANDLE_VALUE) FindCloseChangeNotification(changes_);
    changes_ = FindFirstChangeNotificationW(root.c_str(), TRUE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
    {
        std::lock_guard lock(mutex_);
        window_ = window;
        message_ = message;
        root_ = root;
        ++generation_;
        ready_.reset();
        waiting_ = requested_ = true;
        if (!worker_.joinable()) worker_ = std::jthread([this](std::stop_token stop) { run(stop); });
    }
    wake_.notify_one();
}

void VaultCatalog::refresh() {
    std::lock_guard lock(mutex_);
    if (root_.empty()) return;
    if (ready_ && !ready_->rootOnly) ready_.reset();
    waiting_ = requested_ = true;
    wake_.notify_one();
}

void VaultCatalog::poll(bool opening) {
    // Keep the notification signalled until this scan is consumed. Continuous
    // file activity must not starve the UI of completed revisions.
    if (waiting_) return;
    if (changes_ == INVALID_HANDLE_VALUE) {
        if (opening) refresh();
        return;
    }
    if (WaitForSingleObject(changes_, 0) != WAIT_OBJECT_0) return;
    if (!FindNextChangeNotification(changes_)) {
        FindCloseChangeNotification(changes_);
        changes_ = INVALID_HANDLE_VALUE;
    }
    refresh();
}

VaultRevision VaultCatalog::take() {
    std::lock_guard lock(mutex_);
    auto snapshot = std::exchange(ready_, {});
    if (snapshot && !snapshot->rootOnly && !requested_) waiting_ = false;
    return snapshot;
}

void VaultCatalog::run(std::stop_token stop) {
    VaultRevision previous;
    unsigned last = 0;
    while (!stop.stop_requested()) {
        std::unique_lock lock(mutex_);
        if (!wake_.wait(lock, stop, [this] { return requested_; })) break;
        requested_ = false;
        const auto epoch = generation_.load();
        const auto root = root_;
        lock.unlock();
        if (epoch != last) previous.reset();
        last = epoch;
        const auto cancelled = [&] { return stop.stop_requested() || epoch != generation_; };
        const auto publish = [&](VaultRevision snapshot) {
            std::lock_guard guard(mutex_);
            if (cancelled() || !snapshot || (requested_ && !snapshot->rootOnly)) return;
            ready_ = std::move(snapshot);
            PostMessageW(window_, message_, 0, 0);
        };
        previous = scan(root, previous, cancelled, publish);
        publish(previous);
    }
}
