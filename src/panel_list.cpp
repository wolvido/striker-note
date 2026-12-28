#include "panel_list.h"
#include "ui.h"
#include <algorithm>
#include <windowsx.h>

HWND PanelList::create(HWND parent,HINSTANCE instance,UINT id,const wchar_t* name,int height,Wheel wheel) {
    WNDCLASSW wc{};
    wc.hInstance=instance;
    wc.style=CS_DBLCLKS;
    wc.lpfnWndProc=proc;
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.lpszClassName=L"StrikerNote.PanelList";
    if(!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    if(!view_.initialize()) return nullptr;
    wheel_=std::move(wheel);
    dip_=height;
    name_=name;
    return CreateWindowExW(0,wc.lpszClassName,name,WS_CHILD|WS_TABSTOP|WS_CLIPSIBLINGS,
        0,0,0,0,parent,reinterpret_cast<HMENU>(UINT_PTR(id)),instance,this);
}

void PanelList::resize() {
    RECT r{};
    GetClientRect(hwnd_,&r);
    auto dpi=GetDpiForWindow(hwnd_);
    rail_=GetSystemMetricsForDpi(SM_CXVSCROLL,dpi)+1;
    rows_.resize(MulDiv(dip_,dpi,96),r.bottom);
    view_.resize(hwnd_);
    InvalidateRect(hwnd_,nullptr,FALSE);
}

void PanelList::rowHeight(int dip) {
    if(dip_!=dip) {dip_=dip;resize();}
}

void PanelList::reset(std::vector<SidebarLayout::Row> rows,size_t index,bool preserveOffset) {
    if(!preserveOffset) rows_.jump(0);
    rows_.reset(std::move(rows));
    selected_=index<rows_.size()?index:SidebarLayout::none;
    if(selected_!=SidebarLayout::none) select(selected_);
    SetWindowTextW(hwnd_,(name_+L" ("+std::to_wstring(rows_.size())+L")").c_str());
    InvalidateRect(hwnd_,nullptr,FALSE);
}

void PanelList::advance(SidebarLayout::Time now) {
    if(!active()) return;
    rows_.advance(now);
    InvalidateRect(hwnd_,nullptr,FALSE);
    UpdateWindow(hwnd_);
}

void PanelList::select(size_t index) {
    if(index>=rows_.size()) return;
    const bool notify=index!=selected_;
    selected_=index;
    const double page=double(rows_.pagePixels())/rows_.rowPixels();
    rows_.jump(std::clamp(rows_.offset(),index+1-std::max(1.,page),double(index)));
    InvalidateRect(hwnd_,nullptr,FALSE);
    if(notify && changed) changed();
}

bool PanelList::navigate(WPARAM key) {
    if(!rows_.size()) return false;
    const auto last=rows_.size()-1;
    const auto page=size_t(std::max(1,rows_.pagePixels()/rows_.rowPixels()));
    const auto i=selected_==SidebarLayout::none?0:selected_;
    switch(key) {
    case VK_HOME: select(0);break;
    case VK_END: select(last);break;
    case VK_UP: select(i?i-1:0);break;
    case VK_DOWN: select(selected_==SidebarLayout::none?0:std::min(last,i+1));break;
    case VK_PRIOR: select(i>page?i-page:0);break;
    case VK_NEXT: select(std::min(last,i+page));break;
    default: return false;
    }
    return true;
}

LRESULT CALLBACK PanelList::proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if(msg==WM_NCCREATE) {
        auto self=static_cast<PanelList*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->hwnd_=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    auto self=reinterpret_cast<PanelList*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    return self?self->message(msg,w,l):DefWindowProcW(hwnd,msg,w,l);
}

LRESULT PanelList::message(UINT msg,WPARAM w,LPARAM l) {
    const int y=GET_Y_LPARAM(l);
    switch(msg) {
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: case WM_DPICHANGED_AFTERPARENT: resize(); return 0;
    case WM_SHOWWINDOW: if(!w) rows_.jump(rows_.offset()); break;
    case WM_PAINT: {
        RECT r{};
        GetClientRect(hwnd_,&r);
        const auto& t=ui::colors();
        view_.paint(hwnd_,r.right,rail_,rows_,{glass::Area::panel,t.paper,t.text,10,12,empty},
            [&](size_t i){
                SidebarView::RowState state{i==selected_};
                if(describe) describe(i,state);
                return state;
            });
        return 0;
    }
    case WM_MOUSEWHEEL: if(wheel_(rows_,hwnd_,w)) return 0; break;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        RECT r{};
        GetClientRect(hwnd_,&r);
        auto thumb=rows_.thumb();
        if(thumb.size && GET_X_LPARAM(l)>=r.right-rail_) {
            rows_.jump(rows_.offset());
            if(y>=thumb.top && y<thumb.top+thumb.size) {
                grip_=y-thumb.top;
                SetCapture(hwnd_);
            } else rows_.jump(rows_.offset()+(y<thumb.top?-1:1)*double(r.bottom)/rows_.rowPixels());
            InvalidateRect(hwnd_,nullptr,FALSE);
        } else if(auto i=rows_.indexAt(y); i!=SidebarLayout::none) {
            SetFocus(hwnd_);
            select(i);
            if(activate && (singleClick || msg==WM_LBUTTONDBLCLK)) activate();
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if(grip_) {
            auto travel=rows_.pagePixels()-rows_.thumb().size;
            if(travel>0) rows_.jump((y-*grip_)*rows_.maximum()/travel);
        }
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd_,0};
        TrackMouseEvent(&track);
        InvalidateRect(hwnd_,nullptr,FALSE);
        return 0;
    }
    case WM_MOUSELEAVE: InvalidateRect(hwnd_,nullptr,FALSE);return 0;
    case WM_LBUTTONUP: if(GetCapture()==hwnd_) ReleaseCapture();return 0;
    case WM_CAPTURECHANGED: grip_.reset();return 0;
    case WM_KILLFOCUS: if(blur) blur();break;
    case WM_GETDLGCODE: return DLGC_WANTARROWS;
    case WM_KEYDOWN:
        if(w==VK_RETURN && activate) {activate();return 0;}
        if(navigate(w)) return 0;
        break;
    }
    return DefWindowProcW(hwnd_,msg,w,l);
}
