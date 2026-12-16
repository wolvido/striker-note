#pragma once

#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

class DirectoryLoader {
public:
    struct Entry {
        std::filesystem::path path;
        bool folder;
    };
    struct Listing {
        std::size_t parent; // One-based index in the current vault, zero for its root.
        std::vector<Entry> entries;
        std::error_code error;
    };

    void reset();
    void request(HWND window, UINT message, std::size_t parent, const std::filesystem::path& path);
    std::optional<Listing> take();

private:
    struct Job {
        HWND window;
        UINT message;
        std::size_t parent;
        std::filesystem::path path;
        unsigned generation;
    };
    void run(std::stop_token stop);
    std::atomic<unsigned> generation_{};
    std::mutex mutex_;
    std::condition_variable_any available_;
    std::deque<Job> jobs_;
    std::deque<Listing> results_;
    std::jthread worker_;
};
