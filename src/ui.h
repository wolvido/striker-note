#pragma once

#include <windows.h>
#include <commctrl.h>

namespace ui {
struct Palette {
    COLORREF paper, sidebar, toolbar, rule, text, secondary, accent;
    COLORREF hover, selection, action, actionText, code;
    bool dark;
};

enum class Icon { collapseSidebar, expandSidebar, search, add, sun, moon, settings, switchVault, minimize, maximize, restore, close, up, down };

const Palette& colors();
void setDark(bool dark);
void fill(HDC dc, const RECT& rect, COLORREF color);
void rounded(HDC dc, const RECT& rect, COLORREF color, int radius);
void paintButton(const DRAWITEMSTRUCT& item, HFONT font, UINT dpi, bool primary,
                 COLORREF background);
void drawIcon(HDC dc, RECT rect, UINT dpi, Icon icon, COLORREF color);
void paintIconButton(const DRAWITEMSTRUCT& item, UINT dpi, Icon icon, COLORREF background,
                     int iconWidth = 0, bool danger = false);
} // namespace ui
