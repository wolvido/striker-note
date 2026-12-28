#include "menu.h"
#include "tabs.h"

#include <windowsx.h>
#include <algorithm>

#include "ui.h"
#include "glass.h"

namespace {
constexpr wchar_t className[] = L"StrikerNote.Tabs";
}

bool TabStrip::attach(HWND parent, HINSTANCE instance, std::function<void(std::size_t, bool)> click,
                      std::function<void()> newTab, std::function<void(std::size_t)> togglePin) {
    WNDCLASSW type{};
    type.lpfnWndProc = windowProc;
    type.hInstance = instance;
    type.lpszClassName = className;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    click_ = std::move(click);
    newTab_ = std::move(newTab);
    togglePin_ = std::move(togglePin);
    window_ = CreateWindowExW(0, className, L"Open notes", WS_CHILD | WS_VISIBLE,
                              0, 0, 0, 0, parent, nullptr, instance, this);
    return window_ != nullptr;
}

void TabStrip::setFont(HFONT font) {
    font_ = font;
    layout(true);
}

void TabStrip::update(std::vector<Item> tabs, std::size_t selected) {
    if (tabs_ == tabs && selected_ == selected) return;
    const bool revealActive = selected != selected_ || tabs.size() != tabs_.size();
    tabs_ = std::move(tabs);
    selected_ = selected;
    layout(revealActive);
}

void TabStrip::layout(bool revealActive) {
    RECT area{};
    GetClientRect(window_, &area);
    dpi_ = GetDpiForWindow(window_);
    width_ = area.right;
    height_ = area.bottom;
    const int available = std::max(0, width_ - px(42));
    const auto count = static_cast<int>(tabs_.size());
    tabWidth_ = count ? std::clamp(available / count, px(106), px(208)) : 0;
    maxOffset_ = std::max(0, count * tabWidth_ - available);
    offset_ = std::clamp(offset_, 0, maxOffset_);
    if (revealActive && selected_ < tabs_.size()) {
        const auto start = static_cast<int>(selected_) * tabWidth_;
        if (start < offset_) offset_ = start;
        if (start + tabWidth_ > offset_ + available)
            offset_ = std::min(start, start + tabWidth_ - available);
    }
    InvalidateRect(window_, nullptr, FALSE);
}

RECT TabStrip::tabRect(std::size_t index) const {
    const auto left = px(6) + static_cast<int>(index) * tabWidth_ - offset_;
    return {left, px(8), left + tabWidth_ - px(3), height_};
}

RECT TabStrip::closeRect(RECT tab) const {
    const auto y = (tab.top + tab.bottom) / 2;
    return {tab.right - px(28), y - px(10), tab.right - px(7), y + px(10)};
}

RECT TabStrip::pinRect(RECT tab) const {
    auto pin=closeRect(tab);
    OffsetRect(&pin,-px(23),0);
    return pin;
}

RECT TabStrip::addRect() const {
    const int left = std::max(0, std::min(px(6) + static_cast<int>(tabs_.size()) * tabWidth_ - offset_,
                                         width_ - px(31)));
    return {left, px(8), left + px(28), height_ - px(4)};
}

TabStrip::Hit TabStrip::hitTest(int x, int y) const {
    const POINT point{x, y};
    const auto add = addRect();
    if (PtInRect(&add, point)) return {noTab, false, true};
    // The add-button column clips every tab, including its blank margins.
    if (!tabWidth_ || x < 0 || x >= add.left) return {};
    const auto offset = x + offset_ - px(6);
    if (offset < 0) return {};
    const auto index = static_cast<std::size_t>(offset / tabWidth_);
    if (index >= tabs_.size()) return {};
    const auto tab = tabRect(index);
    if (!PtInRect(&tab, point)) return {};
    const auto close = closeRect(tab);
    const auto pin=pinRect(tab);
    return {index, PtInRect(&close, point) != FALSE, false,
            tabs_[index].pinned.has_value() && PtInRect(&pin,point)!=FALSE};
}

void TabStrip::paint() const {
    PAINTSTRUCT state{};
    const auto dc = BeginPaint(window_, &state);
    const auto& theme = ui::colors();
    glass::paint(dc,state.rcPaint,glass::Area::tabs,theme.toolbar,window_);
    const auto saved = SaveDC(dc);
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, font_);
    const auto add = addRect();
    const auto content = SaveDC(dc);
    IntersectClipRect(dc, 0, 0, add.left, height_);
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        const auto tab = tabRect(i);
        if (tab.right <= 0) continue;
        if (tab.left >= width_) break;
        const bool active = i == selected_;
        const bool hover = i == over_.index;
        if(glass::enabled() && (active || hover))
            glass::overlay(dc,tab,theme.accent,active?24:12,px(6));
        else if (active || hover)
            ui::rounded(dc, tab, active ? theme.paper : theme.hover, px(6));
        if (active && !glass::enabled())
            ui::fill(dc, {tab.left, tab.bottom - px(6), tab.right, tab.bottom}, theme.paper);
        const auto close = closeRect(tab);
        auto title = tab;
        title.left += px(11);
        const auto pin=pinRect(tab);
        title.right = (tabs_[i].pinned.has_value()?pin.left:close.left) - px(4);
        if (tabs_[i].modified) {
            const auto y = (tab.top + tab.bottom) / 2;
            ui::rounded(dc, {title.left, y - px(3), title.left + px(6), y + px(3)},
                        tabs_[i].failed ? theme.error : theme.accent, px(3));
            title.left += px(12);
        }
        SetTextColor(dc, active || hover ? theme.text : theme.secondary);
        DrawTextW(dc, tabs_[i].title.c_str(), -1, &title,
                  DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (tabs_[i].pinned.has_value()) {
            const bool pinned=*tabs_[i].pinned;
            const bool hot=hover && over_.pin;
            if(hot) ui::rounded(dc,pin,theme.selection,px(5));
            ui::drawIcon(dc,pin,dpi_,pinned?ui::Icon::pinned:ui::Icon::pin,
                         pinned?theme.accent:hot?theme.text:theme.secondary);
        }
        if (active || hover) {
            if (hover && over_.close) ui::rounded(dc, close, theme.selection, px(5));
            const auto x = (close.left + close.right) / 2;
            const auto y = (close.top + close.bottom) / 2;
            SelectObject(dc, GetStockObject(DC_PEN));
            SetDCPenColor(dc, hover && over_.close ? theme.text : theme.secondary);
            const int r = px(4);
            MoveToEx(dc, x - r, y - r, nullptr);
            LineTo(dc, x + r + 1, y + r + 1);
            MoveToEx(dc, x + r, y - r, nullptr);
            LineTo(dc, x - r - 1, y + r + 1);
        }
    }
    RestoreDC(dc, content);
    if (over_.add) ui::rounded(dc, add, theme.hover, px(5));
    ui::drawIcon(dc, add, dpi_, ui::Icon::add, over_.add ? theme.text : theme.secondary);
    RestoreDC(dc, saved);
    EndPaint(window_, &state);
}

LRESULT CALLBACK TabStrip::windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto* creation = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* strip = static_cast<TabStrip*>(creation->lpCreateParams);
        strip->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(strip));
    }
    auto* strip = reinterpret_cast<TabStrip*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!strip) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
        case WM_NCHITTEST: {
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(window, &point);
            const auto hit = strip->hitTest(point.x, point.y);
            return hit.index == noTab && !hit.add ? HTTRANSPARENT : HTCLIENT;
        }
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: strip->layout(true); return 0;
        case WM_PAINT: strip->paint(); return 0;
        case WM_MOUSEMOVE: {
            if (!strip->tracking_) {
                TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window, 0};
                strip->tracking_ = TrackMouseEvent(&tracking) != FALSE;
            }
            const auto hit = strip->hitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            if (hit != strip->over_) {
                strip->over_ = hit;
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            strip->over_ = {};
            strip->tracking_ = false;
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        case WM_CONTEXTMENU: {
            POINT point{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)};
            auto client=point;
            ScreenToClient(window,&client);
            auto index=strip->hitTest(client.x,client.y).index;
            if (lParam==-1) {
                index=strip->selected_;
                point={strip->px(20),strip->height_};
                ClientToScreen(window,&point);
            }
            ui::Menu menu;
            menu.add(1,L"New tab",ui::Symbol::insert);
            if (index!=noTab) menu.add(2,L"Close tab",ui::Symbol::close);
            if(index<strip->tabs_.size() && strip->tabs_[index].pinned.has_value()) {
                menu.divider();
                const bool pinned=*strip->tabs_[index].pinned;
                menu.add(3,pinned?L"Unpin":L"Pin",pinned?ui::Symbol::unpin:ui::Symbol::pin);
            }
            auto action=menu.show(window,point);
            if (action==3) strip->togglePin_(index);
            if (action==1) strip->newTab_();
            if (action==2 && index<strip->tabs_.size()) strip->click_(index,true);
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_MBUTTONUP: {
            const auto hit = strip->hitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            if (hit.add && message == WM_LBUTTONUP) strip->newTab_();
            else if (hit.pin && message==WM_LBUTTONUP)
                strip->togglePin_(hit.index);
            else if (hit.index != noTab)
                strip->click_(hit.index, hit.close || message == WM_MBUTTONUP);
            return 0;
        }
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL: {
            const auto delta = GET_WHEEL_DELTA_WPARAM(wParam);
            const auto direction = message == WM_MOUSEHWHEEL ? 1 : -1;
            strip->offset_ = std::clamp(strip->offset_ + direction * MulDiv(delta, strip->px(128), WHEEL_DELTA),
                                        0, strip->maxOffset_);
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}
