#pragma once

#include <windows.h>

#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <vector>

class TabStrip {
public:
    struct Item {
        std::wstring title;
        bool modified = false;
        bool failed = false;
        std::optional<bool> pinned = std::nullopt;
        bool operator==(const Item&) const = default;
    };

    static constexpr auto noTab = std::numeric_limits<std::size_t>::max();
    bool attach(HWND parent, HINSTANCE instance, std::function<void(std::size_t, bool)> click,
                std::function<void()> newTab, std::function<void(std::size_t)> togglePin);
    HWND window() const { return window_; }
    void update(std::vector<Item> tabs, std::size_t selected);
    void setFont(HFONT font);

private:
    struct Hit {
        std::size_t index = noTab;
        bool close = false;
        bool add = false;
        bool pin = false;
        bool operator==(const Hit&) const = default;
    };
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void paint() const;
    void layout(bool revealActive);
    Hit hitTest(int x, int y) const;
    RECT tabRect(std::size_t index) const;
    RECT closeRect(RECT tab) const;
    RECT pinRect(RECT tab) const;
    RECT addRect() const;
    int px(int dip) const { return MulDiv(dip, dpi_, 96); }

    HWND window_ = nullptr;
    HFONT font_ = nullptr;
    UINT dpi_ = 96;
    int width_ = 0;
    int height_ = 0;
    int tabWidth_ = 0;
    int offset_ = 0;
    int maxOffset_ = 0;
    std::size_t selected_ = noTab;
    Hit over_;
    bool tracking_ = false;
    std::vector<Item> tabs_;
    std::function<void(std::size_t, bool)> click_;
    std::function<void()> newTab_;
    std::function<void(std::size_t)> togglePin_;
};
