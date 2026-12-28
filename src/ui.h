#pragma once

#include <windows.h>
#include <commctrl.h>
#include <array>

namespace ui {
struct Callout { COLORREF fill,accent; };
struct Palette {
    COLORREF paper, sidebar, toolbar, rule, text, secondary, accent;
    COLORREF hover, selection, action, actionText, code;
    bool dark;
    COLORREF heading,link,codeBlock,inlineCode,highlight,error,scroll,scrollHot,muted;
    std::array<COLORREF,7> syntax;
    Callout warning,success,danger,info;
};

enum class Icon { pin, pinned, outline, collapseSidebar, expandSidebar, search, add, sun, moon, settings, switchVault, minimize, maximize, restore, close, up, down };

const Palette& colors();
void setPalette(const Palette& palette);
Palette resolve(Palette base);
Palette defaultLight();
void themeHint(HWND edit);
void fill(HDC dc, const RECT& rect, COLORREF color);
void rounded(HDC dc, const RECT& rect, COLORREF color, int radius);
void paintButton(const DRAWITEMSTRUCT& item, HFONT font, UINT dpi, bool primary,
                 COLORREF background);
void drawIcon(HDC dc, RECT rect, UINT dpi, Icon icon, COLORREF color);
void paintIconButton(const DRAWITEMSTRUCT& item, UINT dpi, Icon icon, COLORREF background,
                     int iconWidth = 0, bool danger = false);
} // namespace ui
