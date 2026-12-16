#include "directory_loader.h"

#include <algorithm>

namespace fs = std::filesystem;

void DirectoryLoader::reset() {
    std::lock_guard lock(mutex_);
    ++generation_;
    jobs_.clear();
    results_.clear();
}

void DirectoryLoader::request(HWND window, UINT message, std::size_t parent, const fs::path& path) {
    std::lock_guard lock(mutex_);
    jobs_.push_back({window, message, parent, path, generation_.load()});
    if (!worker_.joinable()) worker_ = std::jthread([this](std::stop_token stop) { run(stop); });
    available_.notify_one();
}

std::optional<DirectoryLoader::Listing> DirectoryLoader::take() {
    std::lock_guard lock(mutex_);
    if (results_.empty()) return {};
    auto listing = std::move(results_.front());
    results_.pop_front();
    return listing;
}

void DirectoryLoader::run(std::stop_token stop) {
    while (!stop.stop_requested()) {
        std::unique_lock lock(mutex_);
        if (!available_.wait(lock, stop, [this] { return !jobs_.empty(); })) break;
        auto job = std::move(jobs_.front());
        jobs_.pop_front();
        lock.unlock();

        Listing result{job.parent, {}, {}};
        const auto stale = [&] { return stop.stop_requested() || generation_ != job.generation; };
        fs::directory_iterator it(job.path, result.error);
        for (; !stale() && !result.error && it != fs::directory_iterator(); it.increment(result.error)) {
            const auto& path = it->path();
            const auto attributes = GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES) continue;
            const bool directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (directory && (path.filename().native().starts_with(L".") ||
                              (attributes & FILE_ATTRIBUTE_REPARSE_POINT))) continue;
            if (directory || _wcsicmp(path.extension().c_str(), L".md") == 0)
                result.entries.push_back({path, directory});
        }
        if (stale()) continue;
        std::ranges::sort(result.entries, [](const Entry& left, const Entry& right) {
            if (left.folder != right.folder) return left.folder;
            return _wcsicmp(left.path.filename().c_str(), right.path.filename().c_str()) < 0;
        });
        lock.lock();
        if (stale()) continue;
        results_.push_back(std::move(result));
        PostMessageW(job.window, job.message, 0, 0);
    }
}
