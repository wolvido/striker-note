#pragma once

#include <windows.h>
#include "glass.h"
#include <chrono>
#include <functional>
#include <optional>
#include <utility>

struct ScrollMotion {
    double from;
    double to;
    double milliseconds;
    double initialSpeed;
    std::chrono::steady_clock::time_point begin;
};

class SidebarSplitter {
public:
    bool attach(HWND parent, HINSTANCE instance, std::function<void(int, bool)> resize);
    HWND window() const { return window_; }

private:
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    int pointerX(LPARAM position) const;
    HWND window_ = nullptr;
    int grab_ = 0;
    int width_ = 0;
    bool dragging_ = false;
    bool hover_ = false;
    std::function<void(int, bool)> resize_;
};

class ScrollRail {
public:
    glass::Area backdrop=glass::Area::editor;
    bool attach(HWND parent, HINSTANCE instance);
    void update(HWND target, std::optional<int> rightEdge = {});
private:
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void paint() const;
    void click(LPARAM position);
    void clipTarget(const RECT* bar);
    void position(const RECT& area, int top, int bottom, bool changedTarget = false);
    HWND window_ = nullptr;
    HWND target_ = nullptr;
    RECT area_{};
    RECT targetClip_{};
    bool targetClipped_ = false;
    int thumbTop_ = 0;
    int thumbBottom_ = 0;
    bool shown_ = false;
    bool hover_ = false;
};

class WheelScroll {
public:
    bool start(HWND view, int delta, int lineHeight, double viewOffset);
    bool start(int delta, int lineHeight, int page, int minimum, int maximum, double offset);
    void advanceView(double& offset, std::chrono::steady_clock::time_point now);
    void cancel() { active_ = false; }
    bool active() const { return active_; }

private:
    double progress(std::chrono::steady_clock::time_point now) const;
    double position(double fraction) const;
    ScrollMotion motion_{};
    bool active_ = false;
};
