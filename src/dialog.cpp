#include "dialog.h"
#include "ui.h"
#include <algorithm>
#include <windowsx.h>

namespace ui {
namespace {
constexpr int field=301,description=302,results=303,heading=304;
enum class Kind { notice,confirm,name,folder };

struct Dialog {
    Kind kind;
    std::wstring title,body,action;
    bool destructive=false;
    std::function<std::wstring(const std::wstring&)> validate;
    std::vector<std::wstring> folders;
    int choice=-1;
    HWND hwnd{},edit{},list{};
    int dpi=96;
    HFONT bold{};
    RECT input{};
    bool editing() const {return kind==Kind::name || kind==Kind::folder;}
    int px(int n) const {return MulDiv(n,dpi,96);}
    int show(HWND owner);
    void filter() {
        wchar_t query[256]{};
        GetWindowTextW(edit,query,256);
        SendMessageW(list,WM_SETREDRAW,FALSE,0);
        SendMessageW(list,LB_RESETCONTENT,0,0);
        for (size_t i=0;i<folders.size();++i) {
            auto name=folders[i].c_str();
            if (*query && FindStringOrdinal(FIND_FROMSTART,name,-1,query,-1,TRUE)<0) continue;
            auto index=SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(name));
            if (index>=0) SendMessageW(list,LB_SETITEMDATA,index,i);
        }
        bool any=SendMessageW(list,LB_GETCOUNT,0,0)>0;
        if (any) SendMessageW(list,LB_SETCURSEL,0,0);
        SendMessageW(list,WM_SETREDRAW,TRUE,0);
        InvalidateRect(list,nullptr,TRUE);
        EnableWindow(GetDlgItem(hwnd,IDOK),any);
        SetDlgItemTextW(hwnd,description,any?L"Type to filter folders. Use ↑ and ↓ to select.":L"No matching folders");
    }
    void accept() {
        if (kind==Kind::name) {
            wchar_t value[256]{};
            GetWindowTextW(edit,value,256);
            auto error=validate(value);
            if (!error.empty()) {
                SetDlgItemTextW(hwnd,description,error.c_str());
                SetFocus(edit);
                return;
            }
            body=value;
        } else if (kind==Kind::folder) {
            auto index=SendMessageW(list,LB_GETCURSEL,0,0);
            if (index<0) return;
            choice=static_cast<int>(SendMessageW(list,LB_GETITEMDATA,index,0));
        }
        EndDialog(hwnd,IDOK);
    }

    static LRESULT CALLBACK inputProc(HWND control,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR ref) {
        auto& dlg=*reinterpret_cast<Dialog*>(ref);
        if (msg==WM_KEYDOWN && (w==VK_DOWN || w==VK_UP || w==VK_NEXT || w==VK_PRIOR))
            return SendMessageW(dlg.list,msg,w,l);
        if (msg==WM_NCDESTROY) RemoveWindowSubclass(control,inputProc,1);
        return DefSubclassProc(control,msg,w,l);
    }

    void layout(HWND owner) {
        dpi=GetDpiForWindow(owner);
        edit=GetDlgItem(hwnd,field);
        list=GetDlgItem(hwnd,results);
        const int pad=px(21),width=px(kind==Kind::folder?460:410),inner=width-pad*2;
        auto place=[&](int id,int x,int y,int w,int h,bool visible=true) {
            SetWindowPos(GetDlgItem(hwnd,id),nullptr,x,y,w,h,SWP_NOZORDER|SWP_NOACTIVATE|
                         (visible?SWP_SHOWWINDOW:SWP_HIDEWINDOW));
        };
        SetWindowTextW(hwnd,title.c_str());
        SetDlgItemTextW(hwnd,heading,title.c_str());
        SetDlgItemTextW(hwnd,IDOK,action.c_str());
        bold=CreateFontW(-px(18),0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        SendDlgItemMessageW(hwnd,heading,WM_SETFONT,reinterpret_cast<WPARAM>(bold),0);
        place(heading,pad,px(17),inner,px(27));
        int y=px(56);
        input={pad,y,pad+inner,y+px(36)};
        place(field,pad+px(10),y+px(8),inner-px(20),px(21),editing());
        if (editing()) y+=px(43);
        const bool picker=kind==Kind::folder;
        place(results,pad,y,inner,px(210),picker);
        if (picker) y+=px(218);
        int lines=picker?px(19):px(40);
        if (!editing()) {
            RECT bounds{0,0,inner,0};
            auto dc=GetDC(hwnd);
            auto old=SelectObject(dc,GetWindowFont(GetDlgItem(hwnd,description)));
            DrawTextW(dc,body.c_str(),-1,&bounds,DT_CALCRECT|DT_WORDBREAK|DT_NOPREFIX);
            SelectObject(dc,old);
            ReleaseDC(hwnd,dc);
            lines=std::max<int>(lines,bounds.bottom+px(5));
            SetDlgItemTextW(hwnd,description,body.c_str());
        }
        place(description,pad,y,inner,lines);
        y+=lines+px(10);
        place(IDCANCEL,width-pad-px(198),y,px(92),px(33),kind!=Kind::notice);
        place(IDOK,width-pad-px(98),y,px(98),px(33));
        int height=y+px(53);
        RECT parent{};
        GetWindowRect(owner,&parent);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&mi);
        auto center=[](long a,long b,long size,long low,long high) {
            return std::max(low,std::min((a+b-size)/2,high-size));
        };
        SetWindowPos(hwnd,nullptr,center(parent.left,parent.right,width,mi.rcWork.left,mi.rcWork.right),
            center(parent.top,parent.bottom,height,mi.rcWork.top,mi.rcWork.bottom),width,height,SWP_NOZORDER);
        SetWindowRgn(hwnd,CreateRoundRectRgn(0,0,width+1,height+1,px(20),px(20)),TRUE);
        SendMessageW(edit,EM_SETLIMITTEXT,255,0);
        if (picker) {
            SendMessageW(list,LB_SETITEMHEIGHT,0,px(30));
            SetWindowSubclass(edit,inputProc,1,reinterpret_cast<DWORD_PTR>(this));
            filter();
        } else if (editing()) {
            SetWindowTextW(edit,body.c_str());
            SendMessageW(edit,EM_SETSEL,0,-1);
        }
        if (kind==Kind::confirm) SendMessageW(hwnd,DM_SETDEFID,IDCANCEL,0);
        SetFocus(editing()?edit:GetDlgItem(hwnd,kind==Kind::notice?IDOK:IDCANCEL));
    }

    void draw(const DRAWITEMSTRUCT& d) const {
        auto& theme=colors();
        if (d.CtlID==results) {
            auto area=d.rcItem;
            fill(d.hDC,area,theme.paper);
            if (d.itemID==UINT(-1) || d.itemData>=folders.size()) return;
            bool selected=(d.itemState&ODS_SELECTED)!=0;
            if (selected) rounded(d.hDC,area,theme.selection,px(5));
            SetBkMode(d.hDC,TRANSPARENT);
            SetTextColor(d.hDC,selected?theme.text:theme.secondary);
            area.left+=px(10); area.right-=px(8);
            DrawTextW(d.hDC,folders[d.itemData].c_str(),-1,&area,DT_NOPREFIX|DT_VCENTER|DT_SINGLELINE|DT_PATH_ELLIPSIS);
        } else {
            paintButton(d,GetWindowFont(d.hwndItem),dpi,d.CtlID==IDOK,theme.paper);
        }
    }
};

INT_PTR CALLBACK proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    auto* p=reinterpret_cast<Dialog*>(GetWindowLongPtrW(hwnd,DWLP_USER));
    if (msg==WM_INITDIALOG) {
        p=reinterpret_cast<Dialog*>(l);
        SetWindowLongPtrW(hwnd,DWLP_USER,l);
        p->hwnd=hwnd;
        p->layout(GetParent(hwnd));
        return FALSE;
    }
    if (!p) return FALSE;
    auto& theme=colors();
    switch(msg) {
        case WM_ERASEBKGND: return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            auto dc=BeginPaint(hwnd,&ps);
            RECT area{};
            GetClientRect(hwnd,&area);
            fill(dc,area,theme.rule);
            InflateRect(&area,-1,-1);
            rounded(dc,area,theme.paper,p->px(10));
            if (p->editing()) {
                auto r=p->input;
                rounded(dc,r,theme.accent,p->px(6));
                InflateRect(&r,-1,-1);
                rounded(dc,r,theme.sidebar,p->px(6));
            }
            EndPaint(hwnd,&ps);
            return TRUE;
        }
        case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: {
            auto dc=reinterpret_cast<HDC>(w);
            const bool detail=GetDlgCtrlID(reinterpret_cast<HWND>(l))==description;
            auto bg=msg==WM_CTLCOLOREDIT?theme.sidebar:theme.paper;
            auto red=theme.dark?RGB(255,111,111):RGB(182,28,35);
            SetTextColor(dc,detail?(p->kind==Kind::name || p->destructive || (p->list && !IsWindowEnabled(GetDlgItem(hwnd,IDOK)))?red:theme.secondary):theme.text);
            SetBkColor(dc,bg);
            SetDCBrushColor(dc,bg);
            return reinterpret_cast<INT_PTR>(GetStockObject(DC_BRUSH));
        }
        case WM_DRAWITEM: p->draw(*reinterpret_cast<DRAWITEMSTRUCT*>(l)); return TRUE;
        case WM_CLOSE: EndDialog(hwnd,IDCANCEL); return TRUE;
        case WM_COMMAND:
            if (LOWORD(w)==IDCANCEL || LOWORD(w)==IDNO) { EndDialog(hwnd,IDCANCEL); return TRUE; }
            if (LOWORD(w)==IDOK || LOWORD(w)==IDYES || (LOWORD(w)==results && HIWORD(w)==LBN_DBLCLK)) {
                p->accept(); return TRUE;
            }
            if (LOWORD(w)==field && HIWORD(w)==EN_CHANGE && p->kind==Kind::folder) p->filter();
            break;
    }
    return FALSE;
}

int Dialog::show(HWND owner) {
    auto result=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(300),owner,proc,reinterpret_cast<LPARAM>(this));
    if (bold) DeleteObject(bold);
    return static_cast<int>(result);
}
}

void notice(HWND owner,std::wstring message) {
    Dialog d{Kind::notice,L"Striker Note",std::move(message),L"OK"};
    d.show(owner);
}
bool confirm(HWND owner,std::wstring title,std::wstring message,std::wstring action,bool destructive) {
    Dialog d{Kind::confirm,std::move(title),std::move(message),std::move(action),destructive};
    return d.show(owner)==IDOK;
}
std::optional<std::wstring> askName(HWND owner,std::wstring title,std::wstring value,std::wstring action,
    std::function<std::wstring(const std::wstring&)> validate) {
    Dialog d{Kind::name,std::move(title),std::move(value),std::move(action)};
    d.validate=std::move(validate);
    if (d.show(owner)!=IDOK) return {};
    return d.body;
}
int chooseFolder(HWND owner,std::wstring title,std::vector<std::wstring> folders) {
    Dialog d{Kind::folder,std::move(title),{},L"Move"};
    d.folders=std::move(folders);
    return d.show(owner)==IDOK?d.choice:-1;
}
}
