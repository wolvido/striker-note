#include "menu.h"
#include "ui.h"
#include "glass.h"
#include <oleacc.h>
#include <algorithm>
#include <deque>

namespace ui {
void Menu::add(UINT id,std::wstring label,Symbol icon,bool enabled,bool checked,bool danger) {
    items.push_back({id,std::move(label),icon,enabled,checked,danger,{}});
}
void Menu::divider() {
    if (!items.empty() && !items.back().label.empty()) items.push_back({});
}
void Menu::group(std::wstring label,Symbol icon,Menu children) {
    if (!children.items.empty()) items.push_back({0,std::move(label),icon,true,false,false,std::move(children.items)});
}

namespace {
// Windows retains focus, navigation, dismissal and submenu placement. Only
// the item painting and sizing are replaced for the duration of TrackPopupMenu.
struct Popup {
    struct Row {
        MSAAMENUINFO accessible;
        Menu::Item* item;
        UINT width;
        int top,bottom;
    };
    std::deque<Row> rows;
    UINT dpi;
    HFONT text,icons;
    Palette theme=colors();
    HBRUSH background;
    bool custom;

    int px(int n) const { return MulDiv(n,dpi,96); }
    HFONT font(int size,const wchar_t* face) const {
        return CreateFontW(-px(size),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,face);
    }
    explicit Popup(HWND owner):dpi(GetDpiForWindow(owner)),text(font(13,L"Segoe UI")),
        icons(font(14,L"Segoe MDL2 Assets")),background(CreateSolidBrush(glass::enabled()?theme.rule:theme.paper)) {
        HIGHCONTRASTW hc{sizeof(hc)};
        custom=text && icons && background &&
            !(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0) && (hc.dwFlags&HCF_HIGHCONTRASTON));
    }
    ~Popup() { DeleteObject(text); DeleteObject(icons); DeleteObject(background); }

    HMENU build(std::vector<Menu::Item>& items,HDC dc) {
        HMENU handle=CreatePopupMenu();
        if (!handle) return nullptr;
        if (custom) {
            MENUINFO info{sizeof(info)};
            info.fMask=MIM_BACKGROUND|MIM_STYLE;
            info.dwStyle=MNS_NOCHECK;
            info.hbrBack=background;
            SetMenuInfo(handle,&info);
        }
        if (!items.empty() && items.back().label.empty()) items.pop_back();
        for (auto& item:items) {
            MENUITEMINFOW m{sizeof(m)};
            m.fMask=MIIM_ID|MIIM_FTYPE|MIIM_STATE;
            m.wID=item.id;
            if (item.label.empty()) m.fType=MFT_SEPARATOR;
            else {
                m.fMask|=MIIM_STRING;
                m.dwTypeData=item.label.data();
                if (!item.enabled) m.fState|=MFS_DISABLED;
                if (item.checked) m.fState|=MFS_CHECKED;
                if (!item.children.empty()) {
                    m.fMask|=MIIM_SUBMENU;
                    m.hSubMenu=build(item.children,dc);
                    if (!m.hSubMenu) { DestroyMenu(handle); return nullptr; }
                }
            }
            if (custom) {
                const auto count=static_cast<int>(item.label.size());
                const auto split=item.label.find(L'\t');
                auto measure=[&](int start,int length) {
                    SIZE extent{};
                    GetTextExtentPoint32W(dc,item.label.data()+start,length,&extent);
                    return extent.cx;
                };
                // Measure the two painted columns independently. A tab is not a glyph.
                int labelLength=split==std::wstring::npos?count:static_cast<int>(split);
                LONG width=px(34)+measure(0,labelLength)+px(12);
                if (labelLength<count) width+=px(12)+measure(labelLength+1,count-labelLength-1);
                if (m.hSubMenu) width+=px(12);
                rows.push_back({{MSAA_MENU_SIG,static_cast<DWORD>(count),item.label.data()},&item,
                    static_cast<UINT>(std::max<LONG>(px(138),width)),
                    &item==&items.front()?px(5):0,&item==&items.back()?px(5):0});
                m.fMask|=MIIM_DATA;
                m.fType|=MFT_OWNERDRAW;
                m.dwItemData=reinterpret_cast<ULONG_PTR>(&rows.back());
            }
            if (!InsertMenuItemW(handle,GetMenuItemCount(handle),TRUE,&m)) {
                if (m.hSubMenu) DestroyMenu(m.hSubMenu);
                DestroyMenu(handle);
                return nullptr;
            }
        }
        return handle;
    }

    void draw(const DRAWITEMSTRUCT& d,const Row& row) const {
        auto dc=d.hDC;
        auto rect=d.rcItem;
        auto& item=*row.item;
        glass::paint(dc,rect,glass::Area::menu,theme.paper);
        if(glass::enabled()) {
            fill(dc,{rect.left,rect.top,rect.left+1,rect.bottom},theme.rule);
            fill(dc,{rect.right-1,rect.top,rect.right,rect.bottom},theme.rule);
        }
        if (item.label.empty()) {
            rect.top=(rect.top+rect.bottom)/2;
            rect.bottom=rect.top+1;
            fill(dc,rect,theme.rule);
            return;
        }
        rect.top+=row.top;
        rect.bottom-=row.bottom;
        const bool active=item.enabled && (d.itemState&ODS_SELECTED);
        if (active) {
            RECT hover=rect;
            InflateRect(&hover,-px(6),-px(1));
            if(glass::enabled()) glass::overlay(dc,hover,theme.accent,22,px(5));
            else rounded(dc,hover,theme.hover,px(5));
        }
        auto state=SaveDC(dc);
        SetBkMode(dc,TRANSPARENT);
        const auto muted=theme.muted;
        const auto danger=theme.error;
        auto ink=!item.enabled?muted:item.danger?danger:theme.text;
        auto secondary=!item.enabled || item.danger?ink:theme.secondary;
        constexpr UINT flags=DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX;
        RECT glyph=rect;
        glyph.left+=px(8);
        glyph.right=glyph.left+px(20);
        SelectObject(dc,icons);
        SetTextColor(dc,secondary);
        wchar_t ch=static_cast<wchar_t>(item.checked?Symbol::check:item.icon);
        if (ch) DrawTextW(dc,&ch,1,&glyph,flags|DT_CENTER);
        SelectObject(dc,text);
        rect.left+=px(34);
        rect.right-=px(12);
        auto split=item.label.find(L'\t');
        if (split!=item.label.npos)
            DrawTextW(dc,item.label.c_str()+split+1,-1,&rect,flags|DT_RIGHT);
        SetTextColor(dc,ink);
        DrawTextW(dc,item.label.c_str(),split==item.label.npos?-1:static_cast<int>(split),&rect,flags);
        RestoreDC(dc,state);
    }

    static LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR ref) {
        auto& popup=*reinterpret_cast<Popup*>(ref);
        if (msg==WM_MEASUREITEM || msg==WM_DRAWITEM) {
            auto* m=msg==WM_MEASUREITEM?reinterpret_cast<MEASUREITEMSTRUCT*>(l):nullptr;
            auto* d=msg==WM_DRAWITEM?reinterpret_cast<DRAWITEMSTRUCT*>(l):nullptr;
            if ((m?m->CtlType:d->CtlType)==ODT_MENU) {
                auto* ptr=reinterpret_cast<Row*>(m?m->itemData:d->itemData);
                for (auto& row:popup.rows) if (&row==ptr) {
                    if (m) {
                        m->itemWidth=row.width;
                        m->itemHeight=popup.px(row.item->label.empty()?9:25)+row.top+row.bottom;
                    } else popup.draw(*d,row);
                    return TRUE;
                }
            }
        }
        return DefSubclassProc(hwnd,msg,w,l);
    }
};
}

UINT Menu::show(HWND owner,POINT screen) {
    if (items.empty()) return 0;
    Popup popup(owner);
    auto id=reinterpret_cast<UINT_PTR>(&popup);
    if (popup.custom) popup.custom=SetWindowSubclass(owner,Popup::proc,id,id)!=FALSE;
    auto dc=GetDC(owner);
    auto old=SelectObject(dc,popup.text);
    auto menu=popup.build(items,dc);
    SelectObject(dc,old);
    ReleaseDC(owner,dc);
    UINT action=0;
    if (menu) {
        action=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,screen.x,screen.y,0,owner,nullptr);
        DestroyMenu(menu);
    }
    if (popup.custom) RemoveWindowSubclass(owner,Popup::proc,id);
    return action;
}
}
