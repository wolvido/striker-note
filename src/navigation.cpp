#include "navigation.h"

#include <richedit.h>
#include <windowsx.h>
#include <oleacc.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include "ui.h"

namespace {
constexpr wchar_t splitterClass[] = L"StrikerNote.SidebarSplitter";
constexpr wchar_t railClass[] = L"StrikerNote.ScrollRail";

HWND createChild(HWND parent, HINSTANCE instance, const wchar_t* name, HCURSOR cursor,
                 WNDPROC procedure, void* state, bool shown) {
    WNDCLASSW type{};
    type.lpfnWndProc = procedure;
    type.hInstance = instance;
    type.lpszClassName = name;
    type.hCursor = cursor;
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    return CreateWindowExW(0, name, L"", WS_CHILD | WS_CLIPSIBLINGS | (shown ? WS_VISIBLE : 0),
                           0, 0, 0, 0, parent, nullptr, instance, state);
}

template <typename T>
T* childState(HWND window, UINT message, LPARAM data) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(data);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    return reinterpret_cast<T*>(GetWindowLongPtrW(window, GWLP_USERDATA));
}

void trackLeave(HWND window) {
    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
    TrackMouseEvent(&track);
}
} // namespace

bool SidebarSplitter::attach(HWND parent, HINSTANCE instance, std::function<void(int, bool)> resize) {
    resize_ = std::move(resize);
    window_ = createChild(parent, instance, splitterClass, LoadCursorW(nullptr, IDC_SIZEWE),
                          windowProc, this, true);
    return window_ != nullptr;
}

int SidebarSplitter::pointerX(LPARAM position) const {
    POINT point{GET_X_LPARAM(position), 0};
    MapWindowPoints(window_, GetParent(window_), &point, 1);
    return point.x;
}

LRESULT CALLBACK SidebarSplitter::windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* splitter = childState<SidebarSplitter>(window, message, lParam);
    if (!splitter) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT state{};
            const auto dc = BeginPaint(window, &state);
            RECT area{};
            GetClientRect(window, &area);
            const int middle = (area.right - area.left) / 2;
            const auto& theme = ui::colors();
            ui::fill(dc, {0, 0, middle, area.bottom}, theme.sidebar);
            ui::fill(dc, {middle, 0, area.right, area.bottom}, theme.paper);
            const bool highlighted = splitter->dragging_ || splitter->hover_;
            ui::fill(dc, {middle, 0, middle + (highlighted ? 2 : 1), area.bottom},
                     highlighted ? theme.accent : theme.rule);
            EndPaint(window, &state);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            RECT rect{};
            GetClientRect(window, &rect);
            const int middle = rect.right / 2;
            splitter->grab_ = GET_X_LPARAM(lParam) - middle;
            splitter->width_ = splitter->pointerX(lParam) - splitter->grab_;
            splitter->dragging_ = true;
            SetCapture(window);
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEMOVE:
            if (!splitter->hover_) {
                splitter->hover_ = true;
                trackLeave(window);
                InvalidateRect(window, nullptr, FALSE);
            }
            if (splitter->dragging_) {
                splitter->width_ = splitter->pointerX(lParam) - splitter->grab_;
                splitter->resize_(splitter->width_, false);
            }
            return 0;
        case WM_MOUSELEAVE:
            splitter->hover_ = false;
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        case WM_LBUTTONUP:
            if (splitter->dragging_) {
                splitter->width_ = splitter->pointerX(lParam) - splitter->grab_;
                ReleaseCapture();
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (splitter->dragging_) {
                splitter->dragging_ = false;
                splitter->resize_(splitter->width_, true);
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool ScrollRail::attach(HWND parent, HINSTANCE instance, bool sidebar) {
    sidebar_ = sidebar;
    window_ = createChild(parent, instance, railClass, LoadCursorW(nullptr, IDC_ARROW),
                          windowProc, this, false);
    return window_ != nullptr;
}

void ScrollRail::update(HWND target, std::optional<int> rightEdge) {
    const bool changedTarget = target != target_;
    if (changedTarget) clipTarget(nullptr);
    target_ = target;
    SCROLLBARINFO info{};
    info.cbSize = sizeof(info);
    if (!target || !(GetWindowLongPtrW(target, GWL_STYLE) & WS_VSCROLL) ||
        !GetScrollBarInfo(target, OBJID_VSCROLL, &info) || IsRectEmpty(&info.rcScrollBar)) {
        clipTarget(nullptr);
        if (shown_) ShowWindow(window_, SW_HIDE);
        shown_ = false;
        return;
    }
    clipTarget(&info.rcScrollBar);
    auto area = info.rcScrollBar;
    MapWindowPoints(nullptr, GetParent(window_), reinterpret_cast<POINT*>(&area), 2);
    if (rightEdge) OffsetRect(&area, *rightEdge - area.right, 0);
    const int top = info.xyThumbTop;
    position(area, top, info.rgstate[3] & STATE_SYSTEM_UNAVAILABLE ? top : info.xyThumbBottom, changedTarget);
}

void ScrollRail::updatePixels(HWND target, RECT area, int page, int maximum, int offset) {
    target_ = target;
    page_ = page;
    maximum_ = maximum;
    offset_ = offset;
    if (!target || maximum <= 0 || page <= 0) {
        if (shown_) ShowWindow(window_, SW_HIDE);
        shown_ = false;
        return;
    }
    const int size = std::clamp(MulDiv(page, page, page + maximum), std::min(page, 24), page);
    const int top = MulDiv(offset, page - size, maximum);
    position(area, top, top + size);
}

void ScrollRail::position(const RECT& area, int top, int bottom, bool changedTarget) {
    if (!shown_ || !EqualRect(&area_, &area) || changedTarget) {
        area_ = area;
        SetWindowPos(window_, HWND_TOP, area.left, area.top,
                     area.right - area.left, area.bottom - area.top,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS);
        shown_ = true;
        InvalidateRect(window_, nullptr, FALSE);
    }
    if (top != thumbTop_ || bottom != thumbBottom_) {
        RECT changed{0, std::min(top, thumbTop_), area.right - area.left,
                     std::max(bottom, thumbBottom_)};
        thumbTop_ = top;
        thumbBottom_ = bottom;
        InvalidateRect(window_, &changed, FALSE);
    }
}

void ScrollRail::drag(int y) {
    const int track = page_ - (thumbBottom_ - thumbTop_);
    if (track > 0) pixelScroll_(MulDiv(std::clamp(y - grab_, 0, track), maximum_, track));
}

void ScrollRail::clipTarget(const RECT* bar) {
    if (sidebar_ || !target_) return;
    if (!bar) {
        if (targetClipped_ && SetWindowRgn(target_, nullptr, FALSE)) targetClipped_ = false;
        return;
    }
    RECT window{};
    GetWindowRect(target_, &window);
    // Keep the system's scroll range and hit tracking, while physically clipping
    // its nonclient pixels out of the window the styled rail borders.
    const RECT bounds{0, 0, std::max(0L, bar->left - window.left), window.bottom - window.top};
    if (targetClipped_ && EqualRect(&bounds, &targetClip_)) return;
    const auto region = CreateRectRgnIndirect(&bounds);
    if (!region) return;
    if (SetWindowRgn(target_, region, FALSE)) {
        targetClipped_ = true;
        targetClip_ = bounds;
    } else {
        DeleteObject(region);
    }
}

void ScrollRail::paint() const {
    PAINTSTRUCT state{};
    const auto dc = BeginPaint(window_, &state);
    const auto& theme = ui::colors();
    ui::fill(dc, state.rcPaint, sidebar_ ? theme.sidebar : theme.paper);
    if (thumbBottom_ > thumbTop_) {
        const auto dpi = GetDpiForWindow(window_);
        const int half = std::max(1, MulDiv(hover_ ? 3 : 2, dpi, 96));
        const int center = (area_.right - area_.left) / 2;
        const auto tint = theme.dark ? (hover_ ? RGB(135, 152, 147) : RGB(90, 103, 99)) :
                                       (hover_ ? RGB(118, 141, 139) : RGB(177, 190, 188));
        ui::rounded(dc, {center - half, thumbTop_, center + half, thumbBottom_}, tint, half);
    }
    EndPaint(window_, &state);
}

void ScrollRail::click(LPARAM position) {
    if (!target_ || thumbBottom_ <= thumbTop_) return;
    POINT screen{GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    if (pixelScroll_) {
        if (screen.y < thumbTop_ || screen.y >= thumbBottom_)
            pixelScroll_(offset_ + (screen.y < thumbTop_ ? -page_ : page_));
        else {
            grab_ = screen.y - thumbTop_;
            SetCapture(window_);
        }
        return;
    }
    if (screen.y < thumbTop_ || screen.y >= thumbBottom_) {
        SendMessageW(target_, WM_VSCROLL, screen.y < thumbTop_ ? SB_PAGEUP : SB_PAGEDOWN, 0);
        return;
    }
    ClientToScreen(window_, &screen);
    // Let the control track its real thumb, including long documents and
    // native mouse capture. The sibling rail covers the native drawing.
    SendMessageW(target_, WM_NCLBUTTONDOWN, HTVSCROLL, MAKELPARAM(screen.x, screen.y));
}

LRESULT CALLBACK ScrollRail::windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* rail = childState<ScrollRail>(window, message, lParam);
    if (!rail) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: rail->paint(); return 0;
        case WM_MOUSEMOVE:
            if (rail->pixelScroll_ && GetCapture() == window)
                rail->drag(GET_Y_LPARAM(lParam));
            if (!rail->hover_) {
                rail->hover_ = true;
                trackLeave(window);
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSELEAVE:
            rail->hover_ = false;
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN: rail->click(lParam); return 0;
        case WM_LBUTTONUP:
            if (GetCapture() == window) ReleaseCapture();
            return 0;
        case WM_MOUSEWHEEL:
            return rail->target_ ? SendMessageW(rail->target_, message, wParam, lParam) : 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

namespace {
LARGE_INTEGER wheelTime() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return now;
}

} // namespace

bool WheelScroll::start(HWND view, int delta, int lineHeight, double viewOffset) {
    SCROLLINFO scroll{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE, 0, 0, 0, 0, 0};
    if (!GetScrollInfo(view, SB_VERT, &scroll)) return false;
    const auto maximum = std::max(scroll.nMin, scroll.nMax - static_cast<int>(scroll.nPage) + 1);
    return start(delta, lineHeight, static_cast<int>(scroll.nPage), scroll.nMin, maximum, viewOffset);
}

bool WheelScroll::start(int delta, int lineHeight, int page, int minimum, int maximum, double viewOffset) {
    UINT lines = 3;
    BOOL animation = TRUE;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animation, 0);
    if (!animation) return false;
    if (!lines || !delta) return true;

    if (maximum <= minimum) return false;
    const double step = lines == WHEEL_PAGESCROLL ? std::max(lineHeight, page - lineHeight)
                                                 : lines * static_cast<double>(lineHeight);
    const auto now = wheelTime();
    const auto t = active_ ? progress(now) : 1.0;
    const double from = viewOffset;
    const double speed = active_ ?
        (motion_.to - motion_.from) * 6 * t * (1 - t) / motion_.milliseconds +
        motion_.initialSpeed * (1 - t) * (1 - 3 * t) : 0;
    const auto to = std::clamp((active_ ? motion_.to : from) - delta * step / WHEEL_DELTA,
                               static_cast<double>(minimum), static_cast<double>(maximum));
    const auto distance = to - from;
    // Give a fresh gesture more time. Rapid input carries speed into a
    // shorter transition so queued wheel ticks don't feel sluggish.
    const double duration = speed * distance > 0 ? 165.0 : 205.0;
    const auto limit = 3 * distance / duration;
    motion_ = {from, to, duration, std::clamp(speed, std::min(0.0, limit), std::max(0.0, limit)),
               now};
    active_ = distance != 0;
    return true;
}

double WheelScroll::progress(LARGE_INTEGER now) const {
    static const auto frequency = [] {
        LARGE_INTEGER counter{};
        QueryPerformanceFrequency(&counter);
        return static_cast<double>(counter.QuadPart);
    }();
    const auto elapsed = (now.QuadPart - motion_.begin.QuadPart) * 1000.0 / frequency;
    return std::clamp(elapsed / motion_.milliseconds, 0.0, 1.0);
}

double WheelScroll::position(double fraction) const {
    const auto remainder = 1.0 - fraction;
    const auto eased = fraction * fraction * (3 - 2 * fraction);
    const auto carry = motion_.initialSpeed * motion_.milliseconds * fraction * remainder * remainder;
    return motion_.from + (motion_.to - motion_.from) * eased + carry;
}

bool WheelScroll::advanceView(double& offset) {
    const auto fraction = progress(wheelTime());
    offset = position(fraction);
    active_ = fraction < 1.0;
    return active_;
}
