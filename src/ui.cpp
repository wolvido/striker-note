#include "ui.h"
#include "glass.h"

#include <initializer_list>

namespace ui {
namespace {
COLORREF blend(COLORREF a,COLORREF b,int percent) {
    auto mix=[&](int x,int y){return (x*(100-percent)+y*percent)/100;};
    return RGB(mix(GetRValue(a),GetRValue(b)),mix(GetGValue(a),GetGValue(b)),mix(GetBValue(a),GetBValue(b)));
}
}

Palette resolve(Palette p) {
    p.hover=blend(p.sidebar,p.accent,10);
    p.selection=blend(p.paper,p.accent,p.dark?24:18);
    p.toolbar=p.sidebar;
    p.rule=blend(p.sidebar,p.text,13);
    p.action=p.accent;
    int brightness=GetRValue(p.accent)*299+GetGValue(p.accent)*587+GetBValue(p.accent)*114;
    p.actionText=brightness>148000?RGB(12,17,20):RGB(255,255,255);
    p.codeBlock=blend(p.paper,p.dark?RGB(0,0,0):p.secondary,p.dark?48:8);
    p.inlineCode=blend(p.paper,p.secondary,15);
    p.highlight=p.dark?RGB(99,81,19):RGB(255,235,141);
    p.error=p.dark?RGB(255,124,133):RGB(170,29,43);
    p.scroll=blend(p.sidebar,p.secondary,47);
    p.scrollHot=blend(p.sidebar,p.secondary,82);
    p.muted=blend(p.paper,p.text,52);
    constexpr std::array<COLORREF,7> dark{RGB(245,148,200),RGB(78,220,146),RGB(248,186,134),
        RGB(149,155,171),RGB(77,219,229),RGB(232,221,112),RGB(249,112,125)};
    constexpr std::array<COLORREF,7> light{RGB(104,48,159),RGB(42,107,54),RGB(155,71,27),
        RGB(82,105,105),RGB(17,95,119),RGB(117,88,14),RGB(177,38,59)};
    p.syntax=p.dark?dark:light;
    auto callout=[&](COLORREF ink){return Callout{blend(p.paper,ink,p.dark?13:8),ink};};
    p.warning=callout(p.dark?RGB(236,186,118):RGB(150,92,30));
    p.success=callout(p.dark?RGB(141,212,170):RGB(47,111,78));
    p.danger=callout(p.error);
    p.info=callout(p.link);
    return p;
}

Palette defaultLight() {
    Palette p{};
    p.paper=RGB(255,255,255); p.sidebar=RGB(245,246,247);
    p.text=RGB(31,43,48); p.secondary=RGB(77,97,103);
    p.heading=p.link=p.accent=RGB(33,122,112); p.code=RGB(130,57,32);
    return resolve(p);
}
namespace {
Palette current=defaultLight();
}
const Palette& colors() {return current;}
void setPalette(const Palette& palette) {current=palette;}

namespace {
LRESULT CALLBACK hintProc(HWND edit,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR) {
    if(msg==WM_NCDESTROY) RemoveWindowSubclass(edit,hintProc,1);
    if(msg==WM_PAINT && !GetWindowTextLengthW(edit)) {
        wchar_t hint[256]{};
        if(SendMessageW(edit,EM_GETCUEBANNER,reinterpret_cast<WPARAM>(hint),256) && *hint) {
            PAINTSTRUCT ps{};
            auto dc=BeginPaint(edit,&ps);
            auto saved=SaveDC(dc);
            SendMessageW(GetParent(edit),WM_CTLCOLOREDIT,reinterpret_cast<WPARAM>(dc),reinterpret_cast<LPARAM>(edit));
            RECT r{}; GetClientRect(edit,&r);
            fill(dc,r,GetBkColor(dc));
            r.left=LOWORD(SendMessageW(edit,EM_GETMARGINS,0,0))+3;
            SetTextColor(dc,colors().secondary);
            SetBkMode(dc,TRANSPARENT);
            SelectObject(dc,reinterpret_cast<HFONT>(SendMessageW(edit,WM_GETFONT,0,0)));
            DrawTextW(dc,hint,-1,&r,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
            RestoreDC(dc,saved);
            EndPaint(edit,&ps);
            return 0;
        }
    }
    return DefSubclassProc(edit,msg,w,l);
}
}
void themeHint(HWND edit){SetWindowSubclass(edit,hintProc,1,0);}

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
    glass::paint(dc,rect,glass::Area::panel,background,item.hwndItem);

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
        case Icon::search: {
            const auto a = point(-6, -6);
            const auto b = point(3, 3);
            Ellipse(dc, a.x, a.y, b.x + 1, b.y + 1);
            stroke({point(2, 2), point(7, 7)});
            break;
        }
        case Icon::pin:
        case Icon::pinned: {
            const POINT head[]{point(-4,-6),point(4,-6),point(3,-5),point(3,0),
                               point(6,3),point(-6,3),point(-3,0),point(-3,-5)};
            if(icon==Icon::pinned) {
                SelectObject(dc,GetStockObject(DC_BRUSH));
                SetDCBrushColor(dc,tint);
            }
            Polygon(dc,head,8);
            stroke({point(0,3),point(0,8)});
            break;
        }
        case Icon::outline:
            for(int y:{-5,0,5}) {
                stroke({point(-7,y),point(-5,y)});
                stroke({point(-3,y),point(7,y)});
            }
            break;
        case Icon::collapseSidebar:
        case Icon::expandSidebar: {
            square(-8,-6,8,6);
            stroke({point(-3,-6),point(-3,6)});
            const int direction=icon==Icon::collapseSidebar?-1:1;
            stroke({point(2-2*direction,-3),point(2+direction,0),point(2-2*direction,3)});
            break;
        }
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
        case Icon::up: stroke({point(-4, 2), point(0, -2), point(4, 2)}); break;
        case Icon::down: stroke({point(-4, -2), point(0, 2), point(4, -2)}); break;
    }
    RestoreDC(dc, saved);
}

void paintIconButton(const DRAWITEMSTRUCT& item, UINT dpi, Icon icon, COLORREF background,
                     int iconWidth, bool danger) {
    const auto& theme = colors();
    if(background!=CLR_NONE) fill(item.hDC, item.rcItem, background);
    POINT cursor{};
    GetCursorPos(&cursor);
    ScreenToClient(item.hwndItem, &cursor);
    const bool hover = PtInRect(&item.rcItem, cursor) != FALSE;
    const bool focused = (item.itemState & ODS_FOCUS) != 0;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    auto ink = disabled ? theme.rule : theme.secondary;
    if (!disabled && (hover || focused || pressed)) {
        auto inset = item.rcItem;
        const int pad = MulDiv(3, dpi, 96);
        InflateRect(&inset, -pad, -pad);
        rounded(item.hDC, inset, danger && hover ? RGB(154, 61, 59) :
                pressed ? theme.selection : theme.hover, MulDiv(4, dpi, 96));
        ink = danger && hover ? RGB(255, 255, 255) : theme.text;
    }
    auto iconArea = item.rcItem;
    if (iconWidth) iconArea.right = iconArea.left + iconWidth;
    drawIcon(item.hDC, iconArea, dpi, icon, ink);
}

} // namespace ui
