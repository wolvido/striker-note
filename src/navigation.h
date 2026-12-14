#pragma once

#include <windows.h>
#include <functional>
#include <optional>

struct ScrollMotion {
    double from;
    double to;
    double milliseconds;
    double initialSpeed;
    LARGE_INTEGER begin;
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
    bool attach(HWND parent, HINSTANCE instance, bool sidebar);
    void update(HWND target, std::optional<int> rightEdge = {});

private:
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void paint() const;
    void click(LPARAM position);
    void clipTarget(const RECT* bar);
    HWND window_ = nullptr;
    HWND target_ = nullptr;
    RECT area_{};
    RECT targetClip_{};
    bool targetClipped_ = false;
    int thumbTop_ = 0;
    int thumbBottom_ = 0;
    bool sidebar_ = false;
    bool shown_ = false;
    bool hover_ = false;
};

class WheelScroll {
public:
    bool start(HWND view, int delta, int lineHeight, double viewOffset);
    const ScrollMotion& motion() const { return motion_; }
    bool advanceView(double& offset);
    void cancel() { active_ = false; }
    bool active() const { return active_; }

private:
    double progress(LARGE_INTEGER now) const;
    double position(double fraction) const;
    ScrollMotion motion_{};
    bool active_ = false;
};
