#include "ui.h"

#include <initializer_list>

namespace ui {
namespace {
constexpr Palette light{
    RGB(255, 255, 255), RGB(245, 246, 247), RGB(244, 246, 247), RGB(221, 226, 229),
    RGB(31, 43, 48), RGB(77, 97, 103), RGB(29, 112, 109), RGB(230, 239, 239),
    RGB(217, 235, 232), RGB(31, 104, 101), RGB(255, 255, 255), RGB(130, 57, 32), false
};
constexpr Palette dark{
    RGB(29, 31, 31), RGB(36, 39, 39), RGB(37, 40, 40), RGB(52, 57, 57),
    RGB(224, 228, 227), RGB(166, 175, 173), RGB(124, 201, 182), RGB(46, 53, 51),
    RGB(49, 63, 59), RGB(100, 170, 159), RGB(19, 31, 32), RGB(234, 171, 141), true
};
bool darkTheme = false;
} // namespace

const Palette& colors() { return darkTheme ? dark : light; }
void setDark(bool value) { darkTheme = value; }

void fill(HDC dc, const RECT& rect, COLORREF color) {
    const auto brush = GetStockObject(DC_BRUSH);
    const auto previous = SetDCBrushColor(dc, color);
    FillRect(dc, &rect, reinterpret_cast<HBRUSH>(brush));
    SetDCBrushColor(dc, previous);
}

void rounded(HDC dc, const RECT& rect, COLORREF color, int radius) {
    const auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    const auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
    const auto before = SetDCBrushColor(dc, color);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, 2 * radius, 2 * radius);
    SetDCBrushColor(dc, before);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}

void paintButton(const DRAWITEMSTRUCT& item, HFONT font, UINT dpi, bool primary,
                 COLORREF background) {
    const auto dc = item.hDC;
    const auto state = SaveDC(dc);
    RECT rect = item.rcItem;
    fill(dc, rect, background);

    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const bool focused = (item.itemState & ODS_FOCUS) != 0;
    const auto& theme = colors();
    const auto surface = primary && !disabled ? theme.action : pressed ? theme.selection : theme.hover;
    const auto outline = focused ? theme.accent : primary && !disabled ? surface : theme.rule;
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, surface);
    SetDCPenColor(dc, outline);
    const int radius = MulDiv(12, dpi, 96);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);

    SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, disabled ? theme.secondary : primary ? theme.actionText : theme.text);
    wchar_t caption[64]{};
    GetWindowTextW(item.hwndItem, caption, static_cast<int>(sizeof(caption) / sizeof(*caption)));
    DrawTextW(dc, caption, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (focused && !(item.itemState & ODS_NOFOCUSRECT)) {
        const int inset = MulDiv(4, dpi, 96);
        InflateRect(&rect, -inset, -inset);
        DrawFocusRect(dc, &rect);
    }
    RestoreDC(dc, state);
}

void drawIcon(HDC dc, RECT rect, UINT dpi, Icon icon, COLORREF tint) {
    const int cx = (rect.left + rect.right) / 2;
    const int cy = (rect.top + rect.bottom) / 2;
    const auto point = [&](int x, int y) {
        return POINT{cx + MulDiv(x, dpi, 96), cy + MulDiv(y, dpi, 96)};
    };
    const auto saved = SaveDC(dc);
    SelectObject(dc, GetStockObject(DC_PEN));
    SelectObject(dc, GetStockObject(NULL_BRUSH));
    SetDCPenColor(dc, tint);
    const auto stroke = [&](std::initializer_list<POINT> points) {
        Polyline(dc, points.begin(), static_cast<int>(points.size()));
    };
    const auto square = [&](int left, int top, int right, int bottom) {
        const auto a = point(left, top);
        const auto b = point(right, bottom);
        Rectangle(dc, a.x, a.y, b.x + 1, b.y + 1);
    };
    const auto circle = [&](int radius) {
        const auto a = point(-radius, -radius);
        const auto b = point(radius, radius);
        Ellipse(dc, a.x, a.y, b.x + 1, b.y + 1);
    };
    switch (icon) {
        case Icon::folder:
            stroke({point(-7, 5), point(-7, -5), point(-2, -5), point(0, -3),
                    point(7, -3), point(7, 5), point(-7, 5)});
            stroke({point(-7, -1), point(7, -1)});
            break;
        case Icon::search: {
            const auto a = point(-6, -6);
            const auto b = point(3, 3);
            Ellipse(dc, a.x, a.y, b.x + 1, b.y + 1);
            stroke({point(2, 2), point(7, 7)});
            break;
        }
        case Icon::sidebar:
            square(-7, -5, 7, 5);
            stroke({point(-2, -5), point(-2, 6)});
            break;
        case Icon::add:
            fill(dc, {point(-5, 0).x, cy, point(6, 0).x, cy + 2}, tint);
            fill(dc, {cx, point(0, -5).y, cx + 2, point(0, 6).y}, tint);
            break;
        case Icon::sun:
            circle(3);
            stroke({point(0, -7), point(0, -5)});
            stroke({point(0, 5), point(0, 8)});
            stroke({point(-7, 0), point(-5, 0)});
            stroke({point(5, 0), point(8, 0)});
            stroke({point(-5, -5), point(-3, -3)});
            stroke({point(4, 4), point(6, 6)});
            stroke({point(5, -5), point(3, -3)});
            stroke({point(-4, 4), point(-6, 6)});
            break;
        case Icon::moon:
            stroke({point(5, 3), point(2, 6), point(-2, 6), point(-5, 3), point(-6, -1),
                    point(-4, -5), point(0, -6), point(-1, -3), point(0, 0), point(2, 2),
                    point(5, 3)});
            break;
        case Icon::settings:
            stroke({point(-2, -7), point(2, -7), point(3, -5), point(5, -5), point(7, -3),
                    point(6, -1), point(6, 1), point(7, 3), point(5, 5), point(3, 5),
                    point(2, 7), point(-2, 7), point(-3, 5), point(-5, 5), point(-7, 3),
                    point(-6, 1), point(-6, -1), point(-7, -3), point(-5, -5), point(-3, -5),
                    point(-2, -7)});
            circle(2);
            break;
        case Icon::switchVault:
            stroke({point(-3, -2), point(0, -5), point(3, -2)});
            stroke({point(-3, 2), point(0, 5), point(3, 2)});
            break;
        case Icon::minimize: stroke({point(-5, 1), point(6, 1)}); break;
        case Icon::maximize: square(-5, -5, 5, 5); break;
        case Icon::restore:
            stroke({point(-3, -3), point(-3, -6), point(6, -6), point(6, 3), point(3, 3)});
            square(-6, -3, 3, 6);
            break;
        case Icon::close:
            stroke({point(-4, -4), point(5, 5)});
            stroke({point(4, -4), point(-5, 5)});
            break;
    }
    RestoreDC(dc, saved);
}

void paintIconButton(const DRAWITEMSTRUCT& item, UINT dpi, Icon icon, COLORREF background,
                     int iconWidth) {
    const auto& theme = colors();
    fill(item.hDC, item.rcItem, background);
    POINT cursor{};
    GetCursorPos(&cursor);
    ScreenToClient(item.hwndItem, &cursor);
    const bool hover = PtInRect(&item.rcItem, cursor) != FALSE;
    const bool focused = (item.itemState & ODS_FOCUS) != 0;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    auto ink = theme.secondary;
    if (hover || focused || pressed) {
        auto inset = item.rcItem;
        const int pad = MulDiv(3, dpi, 96);
        InflateRect(&inset, -pad, -pad);
        rounded(item.hDC, inset, icon == Icon::close && hover ? RGB(154, 61, 59) :
                pressed ? theme.selection : theme.hover, MulDiv(4, dpi, 96));
        ink = icon == Icon::close && hover ? RGB(255, 255, 255) : theme.text;
    }
    auto iconArea = item.rcItem;
    if (iconWidth) iconArea.right = iconArea.left + iconWidth;
    drawIcon(item.hDC, iconArea, dpi, icon, ink);
}

HIMAGELIST createVaultIcons(UINT dpi) {
    const int size = MulDiv(18, dpi, 96);
    const auto scale = [dpi](int value) { return MulDiv(value, dpi, 96); };
    HIMAGELIST images = ImageList_Create(size, size, ILC_COLOR32, 2, 0);
    if (!images) return nullptr;
    const HDC screen = GetDC(nullptr);
    const HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* buffer = nullptr;
    const HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &buffer, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (dc && bitmap && buffer) {
        const auto previous = SelectObject(dc, bitmap);
        SelectObject(dc, GetStockObject(NULL_BRUSH));
        SelectObject(dc, GetStockObject(DC_PEN));
        constexpr auto mask = RGB(255, 0, 255);
        const auto stroke = colors().secondary;
        const RECT background{0, 0, size, size};
        // Folder and file, aligned to the same 16-DIP outline.
        POINT folder[] = {{2, 14}, {2, 5}, {7, 5}, {9, 7}, {15, 7}, {15, 14}, {2, 14}};
        POINT file[] = {{4, 15}, {4, 3}, {10, 3}, {14, 7}, {14, 15}, {4, 15}};
        POINT fold[] = {{10, 3}, {10, 7}, {14, 7}};
        const auto draw = [&](POINT* points, int count) {
            for (int i = 0; i < count; ++i) points[i] = {scale(points[i].x), scale(points[i].y)};
            Polyline(dc, points, count);
        };
        const auto add = [&]() {
            GdiFlush();
            auto* pixels = static_cast<DWORD*>(buffer);
            for (int i = 0; i < size * size; ++i) {
                const auto rgb = pixels[i] & 0x00ffffff;
                pixels[i] = rgb == 0x00ff00ff ? 0 : rgb | 0xff000000;
            }
            SelectObject(dc, previous);
            ImageList_Add(images, bitmap, nullptr);
            SelectObject(dc, bitmap);
        };
        fill(dc, background, mask);
        SetDCPenColor(dc, stroke);
        draw(folder, 7);
        add();
        fill(dc, background, mask);
        draw(file, 6);
        draw(fold, 3);
        add();
        SelectObject(dc, previous);
    }
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    return images;
}
} // namespace ui
