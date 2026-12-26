#include "sidebar_drag.h"
#include "vault_paths.h"
#include "ui.h"
#include <algorithm>
#include <cmath>

SidebarDrag::~SidebarDrag() {
    if (preview) DestroyWindow(preview);
    InvalidateRect(footer,nullptr,FALSE);
}

void SidebarDrag::move(POINT pt,const SidebarLayout& layout,const VaultTree::Node* row,Clock::time_point now) {
    if (!active) {
        if (abs(pt.x-start.x)<GetSystemMetrics(SM_CXDRAG) &&
            abs(pt.y-start.y)<GetSystemMetrics(SM_CYDRAG)) return;
        active=true;
        last=now;
    }
    if (!preview || pointer.x!=pt.x || pointer.y!=pt.y) {
        pointer=pt;
        showPreview();
    }
    RECT box{};
    GetClientRect(surface,&box);
    box.right-=rail;
    Path next;
    if (PtInRect(&box,pt)) {
        if (!row) {
            // A partially revealed row is not empty space below the tree.
            if (layout.visible().empty() || pt.y>=layout.visible().back().bottom) next=root;
        }
        else if (row->path!=source) next=row->folder?row->path:row->path.parent_path();
    } else {
        ClientToScreen(surface,&pt);
        GetWindowRect(footer,&box);
        if (PtInRect(&box,pt)) next=root;
    }
    if (!next.empty() && (withinPath(next,source) || samePath(source.parent_path(),next))) next.clear();
    if (target!=next) {
        target=std::move(next);
        expandAt=now+std::chrono::milliseconds(500);
        InvalidateRect(footer,nullptr,FALSE);
    }
    SetCursor(LoadCursorW(nullptr,target.empty()?IDC_NO:IDC_ARROW));
}

bool SidebarDrag::scroll(SidebarLayout& layout,Clock::time_point now) {
    const double seconds=std::clamp(std::chrono::duration<double>(now-last).count(),0.,.05);
    last=now;
    RECT box{};
    GetClientRect(surface,&box);
    if (!PtInRect(&box,pointer)) return false;
    const double zone=std::max(1.,std::min(layout.rowPixels()*1.3,box.bottom*.5));
    const double edge=std::max(0.,1-(box.bottom-pointer.y)/zone)-std::max(0.,1-pointer.y/zone);
    double before=layout.offset();
    if (edge) layout.jump(before+seconds*20*edge*std::abs(edge));
    return before!=layout.offset();
}

bool SidebarDrag::shouldExpand(const VaultTree::Node* row,Clock::time_point now) {
    if (!row || !row->folder || row->requested || row->path!=target || now<expandAt) return false;
    expandAt=Clock::time_point::max();
    return true;
}

void SidebarDrag::showPreview() {
    auto px=[&](int n){return MulDiv(n,GetDpiForWindow(surface),96);};
    POINT at=pointer;
    ClientToScreen(surface,&at);
    if (!preview) {
        static const auto previewClass=[] {
            WNDCLASSW wc{};
            wc.hInstance=GetModuleHandleW(nullptr);
            wc.lpszClassName=L"StrikerNote.DragPreview";
            wc.lpfnWndProc=paint;
            wc.style=CS_DROPSHADOW;
            return RegisterClassW(&wc);
        }();
        if (!previewClass) return;
        auto owner=GetAncestor(surface,GA_ROOT);
        preview=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TRANSPARENT,
            MAKEINTATOM(previewClass),label.c_str(),WS_POPUP,at.x,at.y,0,0,owner,nullptr,GetModuleHandleW(nullptr),this);
        if (!preview) return;
        auto dc=GetDC(surface);
        auto old=SelectObject(dc,reinterpret_cast<HFONT>(SendMessageW(footer,WM_GETFONT,0,0)));
        SIZE size{};
        GetTextExtentPoint32W(dc,label.c_str(),static_cast<int>(label.size()),&size);
        SelectObject(dc,old);
        ReleaseDC(surface,dc);
        int width=std::clamp<int>(size.cx+px(49),px(90),px(238));
        SetWindowPos(preview,nullptr,0,0,width,px(36),SWP_NOMOVE|SWP_NOACTIVATE);
        SetWindowRgn(preview,CreateRoundRectRgn(0,0,width+1,px(36)+1,px(15),px(15)),FALSE);
        SetLayeredWindowAttributes(preview,0,241,LWA_ALPHA);
    }
    RECT bounds{};
    GetWindowRect(preview,&bounds);
    MONITORINFO screen{sizeof(screen)};
    GetMonitorInfoW(MonitorFromPoint(at,MONITOR_DEFAULTTONEAREST),&screen);
    int x=at.x+px(16),y=at.y+px(18);
    if (x+bounds.right-bounds.left>screen.rcWork.right) x=at.x-px(12)-(bounds.right-bounds.left);
    if (y+px(36)>screen.rcWork.bottom) y=at.y-px(48);
    SetWindowPos(preview,HWND_TOP,x,y,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
}

LRESULT CALLBACK SidebarDrag::paint(HWND win,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_NCCREATE)
        SetWindowLongPtrW(win,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    if (msg==WM_ERASEBKGND) return 1;
    if (msg!=WM_PAINT) return DefWindowProcW(win,msg,w,l);
    auto& drag=*reinterpret_cast<SidebarDrag*>(GetWindowLongPtrW(win,GWLP_USERDATA));
    PAINTSTRUCT ps{};
    auto dc=BeginPaint(win,&ps);
    auto px=[&](int n){return MulDiv(n,GetDpiForWindow(win),96);};
    auto& t=ui::colors();
    RECT r{};
    GetClientRect(win,&r);
    ui::fill(dc,r,t.rule);
    InflateRect(&r,-1,-1);
    ui::rounded(dc,r,t.paper,px(7));
    SelectObject(dc,reinterpret_cast<HFONT>(SendMessageW(drag.footer,WM_GETFONT,0,0)));
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,t.text);
    r.left=px(35); r.right-=px(10);
    DrawTextW(dc,drag.label.c_str(),-1,&r,DT_NOPREFIX|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);
    SelectObject(dc,GetStockObject(DC_PEN));
    SelectObject(dc,GetStockObject(NULL_BRUSH));
    SetDCPenColor(dc,t.accent);
    if (drag.folder) {
        POINT outline[]={{11,24},{11,12},{17,12},{19,14},{26,14},{26,24},{11,24}};
        for (auto& p:outline) {p.x=px(p.x);p.y=px(p.y);}
        Polyline(dc,outline,7);
    } else {
        RoundRect(dc,px(12),px(10),px(25),px(26),px(3),px(3));
        for (int i:{15,19}) {MoveToEx(dc,px(15),px(i),nullptr);LineTo(dc,px(22),px(i));}
    }
    EndPaint(win,&ps);
    return 0;
}
