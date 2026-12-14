#pragma once

#include <windows.h>
#include <atomic>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>

struct UpdateRelease {
    std::wstring version;
    std::string sha256;
    unsigned long size;
};

class Updater {
public:
    enum class State { idle, checking, current, available, checkFailed, downloading, ready, downloadFailed };
    ~Updater();
    void check(HWND window, UINT message);
    void download(HWND window, UINT message);
    void finish();
    bool launch(HWND owner);
    bool busy() const { return state == State::checking || state == State::downloading; }

    State state = State::idle;
    std::optional<UpdateRelease> release;
    std::atomic<int> progress{0};

private:
    void clearInstaller();
    std::optional<UpdateRelease> checked_;
    std::filesystem::path installer_;
    std::jthread worker_;
};
