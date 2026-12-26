#include "glass_panel.h"
#include "dialog.h"
#include "ui.h"
#include <algorithm>
#include <sstream>

void GlassPanel::load(const std::wstring& data) {
    glass::Settings settings;
    std::wistringstream stream(data);
    int mode=0;
    if(!(stream>>mode) || mode<0 || mode>2) return;
    settings.material=glass::Material(mode);
    for(int i=0;i<6;++i)
        if(!(stream>>settings.values[i]) || settings.values[i]<0 || settings.values[i]>(i==4?64:100)) return;
    glass::apply(root,settings);
}
std::wstring GlassPanel::save() const {
    const auto& s=glass::settings();
    auto text=std::to_wstring(int(s.material));
    for(auto v:s.values) text+=L" "+std::to_wstring(v);
    return text;
}

void GlassPanel::create(HWND window,HINSTANCE instance) {
    root=window;
    auto child=[&](const wchar_t* type,const wchar_t* label,DWORD style,UINT id=0){
        return CreateWindowExW(0,type,label,WS_CHILD|WS_CLIPSIBLINGS|style,0,0,0,0,root,
                              reinterpret_cast<HMENU>(UINT_PTR(id)),instance,nullptr);
    };
    const wchar_t* modes[]={L"Solid",L"Mica",L"Acrylic",L"Wallpaper only",L"Behind window",L"Restore defaults"};
    const wchar_t* names[]={L"Sidebar",L"Editor",L"Tab bar",L"Context menus",L"Blur radius",L"Tint strength"};
    const wchar_t* titles[]={L"Material",L"Background source",L"Transparency"};
    for(int i=0;i<3;++i) headings[i]=child(L"STATIC",titles[i],SS_CENTERIMAGE);
    for(int i=0;i<6;++i) buttons[i]=child(L"BUTTON",modes[i],BS_OWNERDRAW|WS_TABSTOP,first+i);
    for(int i=0;i<6;++i) {
        labels[i]=child(L"STATIC",names[i],SS_CENTERIMAGE);
        values[i]=child(L"STATIC",L"",SS_CENTERIMAGE|SS_RIGHT);
        sliders[i]=child(TRACKBAR_CLASSW,names[i],WS_TABSTOP|TBS_NOTICKS,slider+i);
        SendMessageW(sliders[i],TBM_SETRANGE,FALSE,MAKELONG(0,i==4?64:100));
        SetWindowSubclass(sliders[i],track,1,0);
    }
}
LRESULT CALLBACK GlassPanel::track(HWND win,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR) {
    if(msg==WM_ERASEBKGND) return 1;
    if(msg!=WM_PAINT && msg!=WM_PRINTCLIENT) return DefSubclassProc(win,msg,wp,lp);
    PAINTSTRUCT ps{};
    auto dc=msg==WM_PAINT?BeginPaint(win,&ps):reinterpret_cast<HDC>(wp);
    auto px=[&](int n){return MulDiv(n,GetDpiForWindow(win),96);};
    RECT box{},thumb{};
    GetClientRect(win,&box);
    SendMessageW(win,TBM_GETTHUMBRECT,0,reinterpret_cast<LPARAM>(&thumb));
    auto& p=ui::colors();
    int mid=box.bottom/2,pos=(thumb.left+thumb.right)/2;
    glass::paint(dc,box,glass::Area::editor,p.paper,win);
    RECT bar{px(6),mid-px(2),box.right-px(6),mid+px(2)};
    ui::rounded(dc,bar,p.rule,px(2));
    bar.right=pos;
    auto ink=IsWindowEnabled(win)?p.accent:p.muted;
    ui::rounded(dc,bar,ink,px(2));
    int r=px(GetFocus()==win?8:6);
    ui::rounded(dc,{pos-r,mid-r,pos+r,mid+r},ink,r);
    if(msg==WM_PAINT) EndPaint(win,&ps);
    return 0;
}

void GlassPanel::layout(int x,int y,int width,int height,bool show,HFONT font,HFONT bold) {
    auto px=[&](int n){return MulDiv(n,GetDpiForWindow(root),96);};
    auto place=[&](HWND child,int left,int top,int w,int h,bool heading=false){
        if(!show){ShowWindow(child,SW_HIDE);return;}
        SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(heading?bold:font),FALSE);
        SetWindowPos(child,nullptr,left,top,w,h,SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    };
    auto& s=glass::settings();
    bool compact=height<px(350);
    int row=std::min(px(43),height/(compact?9:12));
    int title=compact?0:row;
    int gap=px(6);
    for(int i=0;i<3;++i){
        if(compact) ShowWindow(headings[i],SW_HIDE);
        else place(headings[i],x,y,width,title,true);
        y+=title;
        if(i==2) break;
        int n=i?2:3,step=std::min(px(550),width)/n;
        for(int j=0;j<n;++j){
            int id=i*3+j;
            place(buttons[id],x+j*step,y,step-gap,row-px(3));
            EnableWindow(buttons[id],id<3 || s.material==glass::Material::acrylic);
        }
        y+=row;
    }
    int label=std::min(std::max(width/3,px(110)),px(152)),numeric=px(58);
    for(int i=0;i<6;++i) {
        place(labels[i],x,y,label,row);
        place(sliders[i],x+label,y,width-label-numeric,row);
        place(values[i],x+width-numeric,y,numeric,row);
        if(show) {
            SendMessageW(sliders[i],TBM_SETPOS,TRUE,s.values[i]);
            EnableWindow(sliders[i],glass::enabled());
            SetWindowTextW(values[i],(std::to_wstring(s.values[i])+(i==4?L" px":L"%")).c_str());
        }
        y+=row;
    }
    place(buttons[5],x,y,px(147),row-px(2));
}
bool GlassPanel::selected(UINT id) const {
    const auto& s=glass::settings();
    return id==first+UINT(s.material) || (glass::enabled() && id==first+3+UINT(s.behind));
}
void GlassPanel::click(UINT id) {
    auto s=glass::settings();
    switch(id-first) {
        case 0: case 1: case 2: s.material=glass::Material(id-first);if(s.material!=glass::Material::acrylic) s.behind=false;break;
        case 3:s.behind=false;break;
        case 4:
            if(s.behind || s.material!=glass::Material::acrylic) return;
            if(!ui::confirm(root,L"Show windows behind Striker?",
                L"Striker will sample the area behind this window locally while it has focus. Frames stay in memory. Striker will be hidden from screen captures and sharing. This resets on restart.",L"Enable")) return;
            s.behind=true; break;
        case 5:s={};break;
    }
    if(!glass::apply(root,s)) ui::notice(root,L"Windows could not exclude Striker from capture. Using wallpaper only.");
}
bool GlassPanel::scroll(HWND control) {
    for(int i=0;i<6;++i) if(control==sliders[i]) {
        auto s=glass::settings();
        s.values[i]=int(SendMessageW(control,TBM_GETPOS,0,0));
        glass::apply(root,s);
        auto label=std::to_wstring(s.values[i])+(i==4?L" px":L"%");
        SetWindowTextW(values[i],label.c_str());
        InvalidateRect(control,nullptr,FALSE);
        RedrawWindow(root,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
        return true;
    }
    return false;
}
