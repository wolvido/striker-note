#include "appearance.h"
#include "glass.h"
#include "dialog.h"
#include "note_io.h"
#include <algorithm>
#include <filesystem>
#include <cmath>
#include <fstream>
#include <shobjidl.h>
#include <wrl/client.h>
#ifdef _MSC_VER
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#endif

namespace {
using ui::Palette;

struct Field {const wchar_t* key; const wchar_t* title; COLORREF Palette::*value;};
constexpr Field fields[]{
    {L"background",L"Background",&Palette::paper},{L"sidebar",L"Sidebar",&Palette::sidebar},
    {L"text",L"Text",&Palette::text},{L"secondary",L"Secondary",&Palette::secondary},
    {L"accent",L"Accent",&Palette::accent},{L"heading",L"Headings",&Palette::heading},
    {L"link",L"Links",&Palette::link},{L"code",L"Inline code",&Palette::code}
};
constexpr size_t builtins=6;
COLORREF rgb(unsigned n) {return RGB(n>>16,(n>>8)&255,n&255);}
Palette preset(bool dark,std::array<unsigned,8> values) {
    Palette p{};
    p.dark=dark;
    for(size_t i=0;i<values.size();++i) p.*fields[i].value=rgb(values[i]);
    return ui::resolve(p);
}
std::wstring hexColor(COLORREF c) {
    wchar_t out[8]{};
    swprintf_s(out,L"#%02X%02X%02X",GetRValue(c),GetGValue(c),GetBValue(c));
    return out;
}
bool validHex(std::wstring_view s) {
    return s.size()==7 && s[0]=='#' && s.find_first_not_of(L"0123456789abcdefABCDEF",1)==s.npos;
}
bool readable(const Palette& p) {
    auto luminance=[](COLORREF c){
        auto linear=[](double v){
            v/=255.;
            return v<=.04045?v/12.92:std::pow((v+.055)/1.055,2.4);
        };
        return .2126*linear(GetRValue(c))+.7152*linear(GetGValue(c))+.0722*linear(GetBValue(c));
    };
    for(auto bg:{p.paper,p.sidebar}) {
        auto a=luminance(p.text)+.05,b=luminance(bg)+.05;
        if((p.dark?a/b:b/a)<3.) return false;
    }
    return true;
}
#ifdef _MSC_VER
using namespace winrt::Windows::Data::Json;
JsonObject serialize(const std::wstring& name,const Palette& p) {
    JsonObject colors,obj;
    for(auto& f:fields) colors.SetNamedValue(f.key,JsonValue::CreateStringValue(hexColor(p.*f.value)));
    obj.SetNamedValue(L"name",JsonValue::CreateStringValue(name));
    obj.SetNamedValue(L"base",JsonValue::CreateStringValue(p.dark?L"dark":L"light"));
    obj.SetNamedValue(L"colors",colors);
    return obj;
}
Palette parse(JsonObject obj,const Palette& dark,const Palette& light) {
    auto base=obj.GetNamedString(L"base");
    if(base!=L"dark" && base!=L"light") throw std::invalid_argument("base");
    auto p=base==L"dark"?dark:light;
    auto colors=obj.GetNamedObject(L"colors");
    for(auto& f:fields) if(colors.HasKey(f.key)){
        auto value=colors.GetNamedString(f.key);
        if(!validHex(value)) throw std::invalid_argument("color");
        p.*f.value=rgb(wcstoul(value.c_str()+1,nullptr,16));
    }
    if(!readable(p)) throw std::invalid_argument("contrast");
    return ui::resolve(p);
}
std::filesystem::path choose(HWND owner,bool save) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileDialog> dialog;
    winrt::check_hresult(CoCreateInstance(save?CLSID_FileSaveDialog:CLSID_FileOpenDialog,nullptr,
        CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)));
    COMDLG_FILTERSPEC filter{L"Striker theme (*.json)",L"*.json"};
    dialog->SetFileTypes(1,&filter);
    dialog->SetDefaultExtension(L"json");
    if(save) dialog->SetFileName(L"Striker theme.json");
    FILEOPENDIALOGOPTIONS flags{};
    dialog->GetOptions(&flags);
    dialog->SetOptions(flags|FOS_FORCEFILESYSTEM|FOS_NOCHANGEDIR);
    auto hr=dialog->Show(owner);
    if(hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    winrt::check_hresult(hr);
    ComPtr<IShellItem> item;
    winrt::check_hresult(dialog->GetResult(&item));
    PWSTR raw{};
    winrt::check_hresult(item->GetDisplayName(SIGDN_FILESYSPATH,&raw));
    std::filesystem::path path(raw);
    CoTaskMemFree(raw);
    if(_wcsicmp(path.extension().c_str(),L".json")) throw std::invalid_argument("extension");
    return path;
}
#endif
}

void Appearance::load(const std::wstring& custom,const std::wstring& light,const std::wstring& dark,bool night) {
    prefs[0]=1; prefs[1]=0;
    themes={
        {L"Striker Dark",preset(true,{0x1e2020,0x242727,0xe0e4e3,0xa6afad,0x76c7b7,0x76c7b7,0x76c7b7,0xeaab8d})},
        {L"Striker Light",ui::defaultLight()},
        {L"Midnight",preset(true,{0x0d1020,0x090d19,0xd4d8e5,0xa2acc8,0x80deea,0x80deea,0xbfaaff,0xffaed1})},
        {L"Graphite",preset(true,{0x171717,0x212121,0xe6e6e6,0xadadb4,0xa78bfa,0xece9fa,0xbba5ff,0xf3b681})},
        {L"Parchment",preset(false,{0xf5f0e6,0xebe4d6,0x392f27,0x716152,0x89562e,0x724323,0x386861,0x973e32})},
        {L"Forest",preset(true,{0x141e1b,0x1c2b25,0xdeebe3,0xa1b8ac,0x86cfa5,0x9cddaf,0xa7d8cd,0xf1c998})}
    };
#ifdef _MSC_VER
    JsonArray list{nullptr};
    if(JsonArray::TryParse(custom,list)) for(auto value:list) try {
        auto obj=value.GetObject();
        std::wstring name=obj.GetNamedString(L"name").c_str();
        if(validate(name).empty()) themes.push_back({name,parse(obj,themes[0].colors,themes[1].colors)});
    } catch(const winrt::hresult_error&) {} catch(const std::invalid_argument&) {}
#endif
    for(size_t i=0;i<themes.size();++i) {
        bool d=themes[i].colors.dark;
        if(themes[i].name==(d?dark:light)) prefs[d]=i;
    }
    select(prefs[night]);
}
std::wstring Appearance::saved() const {
#ifdef _MSC_VER
    JsonArray list;
    for(size_t i=builtins;i<themes.size();++i) list.Append(serialize(themes[i].name,themes[i].colors));
    return list.Stringify().c_str();
#else
    return {};
#endif
}
void Appearance::select(size_t index) {
    editing=false;
    active=index;
    page=index/builtins;
    auto& p=themes[index].colors;
    prefs[p.dark]=index;
    ui::setPalette(p);
}
void Appearance::toggle(){select(prefs[!themes[active].colors.dark]);}
void Appearance::cancel(){if(editing) select(active);}
void Appearance::focus() const {SetFocus(controls[editing?0:active%builtins]);}

std::wstring Appearance::validate(const std::wstring& name) const {
    if(name.empty() || name.size()>40 || name.front()==' ' || name.back()==' ' ||
       name.find_first_of(L"\r\n\t")!=name.npos) return L"Enter a name of 1 to 40 characters without surrounding spaces.";
    for(auto& t:themes) if(!_wcsicmp(name.c_str(),t.name.c_str())) return L"That theme already exists. Choose a new name.";
    return {};
}
void Appearance::saveCopy(Palette p,std::wstring name) {
    if(!readable(p)) return ui::notice(owner,L"Increase the contrast between the text and both backgrounds. Use light text for a dark base or dark text for a light base.");
    auto next=ui::askName(owner,L"Save theme",name,L"Save",[&](auto& value){return validate(value);});
    if(!next) return;
    themes.push_back({*next,p});
    select(themes.size()-1);
}
void Appearance::click(UINT id) try {
    unsigned i=id-first;
    if(editing) {
        if(i<std::size(fields)) {
            auto& f=fields[i];
            auto value=ui::askName(owner,f.title,hexColor(draft.*f.value),L"Apply",[](auto& s)->std::wstring {
                return validHex(s)?L"":L"Use a six-digit hex color, for example #80DEEA.";
            });
            if(value) draft.*f.value=rgb(wcstoul(value->c_str()+1,nullptr,16));
        } else if(i==9) saveCopy(ui::resolve(draft),themes[active].name+L" copy");
        else if(i==10) cancel();
        return;
    }
    if(i<builtins) {
        auto index=page*builtins+i;
        if(index<themes.size()) select(index);
    } else if(i==9) {draft=themes[active].colors;editing=true;}
    else if(i==10 || i==11) {
#ifdef _MSC_VER
        bool save=i==11;
        auto path=choose(owner,save);
        if(path.empty()) return;
        if(save) {
            auto data=encode(serialize(themes[active].name,themes[active].colors).Stringify(),false);
            std::ofstream out(path,std::ios::binary);
            out<<data;
            out.close();
            if(!out) throw std::runtime_error("write");
        } else {
            if(std::filesystem::file_size(path)>65536) throw std::invalid_argument("size");
            auto obj=JsonObject::Parse(decode(readBytes(path)));
            saveCopy(parse(obj,themes[0].colors,themes[1].colors),obj.GetNamedString(L"name").c_str());
        }
#endif
    } else if(i==12 && active>=builtins && ui::confirm(owner,L"Delete theme",L"Delete “"+themes[active].name+L"”?",L"Delete",true)){
        bool dark=themes[active].colors.dark;
        themes.erase(themes.begin()+active);
        for(auto& index:prefs) if(index>active) --index;
        select(dark?0:1);
    } else if(i==13 && page) --page;
    else if(i==14 && (page+1)*builtins<themes.size()) ++page;
} catch(...) {
    ui::notice(owner,id==first+11?L"Could not save the theme. Choose a writable .json file.":
        L"Could not read this theme. Choose a JSON file under 64 KB with a name, light or dark base, and #RRGGBB colors.");
}

void Appearance::create(HWND window) {
    owner=window;
    for(UINT i=0;i<buttons;++i)
        controls[i]=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|WS_TABSTOP|BS_OWNERDRAW|WS_CLIPSIBLINGS,
            0,0,0,0,owner,reinterpret_cast<HMENU>(UINT_PTR(first+i)),GetModuleHandleW(nullptr),nullptr);
}

void Appearance::layout(int x,int y,int width,int height,bool visible,UINT dpi) {
    auto px=[&](int v){return MulDiv(v,dpi,96);};
    if(!visible) {
        for(auto c:controls) ShowWindow(c,SW_HIDE);
        return;
    }
    int gap=px(width<px(450)?6:12);
    bool narrow=width<px(500);
    const wchar_t* material[]={L"Solid",narrow?L"Wallpaper":L"Wallpaper only",glass::unblurred()?(narrow?L"Clear":L"Behind · clear"):(narrow?L"Behind":L"Behind window")};
    const wchar_t* levels[]={L"Subtle",L"Medium",L"Strong"};
    int unit=std::min(px(136),width/4);
    for(int i=0;i<4;++i) {
        auto button=controls[15+i];
        SetWindowTextW(button,i==3?levels[glass::strength()-1]:material[i]);
        EnableWindow(button,i!=3 || glass::mode()!=glass::Mode::solid);
        SetWindowPos(button,nullptr,x+i*unit,y,unit-px(4),px(32),
                     SWP_NOACTIVATE|SWP_NOZORDER|(editing?SWP_HIDEWINDOW:SWP_SHOWWINDOW));
    }
    if(!editing) {y+=px(32)+gap; height-=px(32)+gap;}
    int rows=editing?3:2;
    int h=std::min(px(editing?104:156),(height-px(40)-rows*gap)/rows);
    int w=(width-2*gap)/3;
    auto place=[&](int i,const wchar_t* title,int left,int top,int cx,int cy){
        if(!title) {ShowWindow(controls[i],SW_HIDE);return;}
        SetWindowTextW(controls[i],title);
        SetWindowPos(controls[i],nullptr,left,top,cx,cy,SWP_SHOWWINDOW|SWP_NOACTIVATE|SWP_NOZORDER);
    };
    for(int i=0;i<9;++i) {
        auto index=page*builtins+i;
        const wchar_t* title=editing?(i<8?fields[i].title:L"Preview"):
            (i<6 && index<themes.size()?themes[index].name.c_str():nullptr);
        place(i,title,x+(i%3)*(w+gap),y+(i/3)*(h+gap),w,h);
        EnableWindow(controls[i],i!=8);
    }
    y+=rows*(h+gap);
    bool compact=width<px(440);
    const wchar_t* labels[]={editing?L"Save as…":compact?L"Edit":L"Customize",editing?L"Cancel":L"Import",L"Export",L"Delete",L"‹",L"›"};
    int n=editing?2:(active>=builtins?4:3);
#ifndef _MSC_VER
    n=0;
#endif
    bool pages=!editing && themes.size()>builtins;
    int available=width-(pages?px(66):0);
    int step=std::min(px(102),available/std::max(n,1));
    for(int i=0;i<4;++i) place(i+9,i<n?labels[i]:nullptr,x+i*step,y,step-px(4),px(33));
    for(int i=0;i<2;++i) {
        place(13+i,pages?labels[4+i]:nullptr,x+width-px(64)+i*px(34),y,px(30),px(33));
        EnableWindow(controls[13+i],i?(page+1)*builtins<themes.size():page>0);
    }
}

void Appearance::draw(const DRAWITEMSTRUCT& item,HFONT font,UINT dpi) const {
    unsigned i=item.CtlID-first;
    const auto& t=ui::colors();
    if(i>=9) {ui::paintButton(item,font,dpi,(editing && i==9) || i==15+static_cast<unsigned>(glass::mode()),t.paper);return;}
    auto dc=item.hDC;
    auto savedDC=SaveDC(dc);
    auto r=item.rcItem;
    auto px=[&](int v){return MulDiv(v,dpi,96);};
    int w=r.right,h=r.bottom;
    bool selected=!editing && active==page*builtins+i;
    bool focus=(item.itemState&(ODS_FOCUS|ODS_SELECTED|ODS_HOTLIGHT))!=0;
    ui::fill(dc,r,t.paper);
    ui::rounded(dc,r,selected?t.accent:focus?t.secondary:t.rule,px(9));
    int border=selected?px(2):1;
    InflateRect(&r,-border,-border);
    ui::rounded(dc,r,t.sidebar,px(8));
    SelectObject(dc,font);
    SetBkMode(dc,TRANSPARENT);
    auto text=[&](std::wstring name,RECT rect,COLORREF ink) {
        SetTextColor(dc,ink);
        DrawTextW(dc,name.c_str(),-1,&rect,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
    };
    if(editing && i<8) {
        auto color=draft.*fields[i].value;
        int side=std::max(0,std::min({px(30),h-px(12),w/5}));
        if(w>=px(128)) {
            ui::rounded(dc,{px(10),(h-side)/2,px(10)+side,(h+side)/2},color,px(6));
            text(fields[i].title,{side+px(19),0,w-px(4),h<px(48)?h:h/2+px(4)},t.text);
            if(h>=px(48)) text(hexColor(color),{side+px(19),h/2-px(4),w,h},t.secondary);
        } else {
            ui::rounded(dc,{px(7),px(5),w-px(7),px(10)},color,px(2));
            text(fields[i].title,{px(5),px(9),w-px(3),h},t.text);
        }
    } else if(editing || page*builtins+i<themes.size()) {
        const auto& p=editing?draft:themes[page*builtins+i].colors;
        int pad=px(6),top=pad,bottom=h-std::min(px(34),h/3),height=bottom-top;
        int split=w/4,left=split+w/14;
        ui::rounded(dc,{pad,top,w-pad,bottom},p.paper,px(5));
        ui::fill(dc,{split-1,top,split,bottom},p.rule);
        ui::fill(dc,{pad,top,split-1,bottom},p.sidebar);
        auto line=[&](int a,int b,int percent,int size,COLORREF ink){
            int mid=top+height*percent/100;
            ui::rounded(dc,{a,mid,b,mid+std::max(1,std::min(px(size),height/10))},ink,px(2));
        };
        for(int j=0;j<4;++j) line(pad+px(4),split-px(4),18+j*17,2,j==1?p.accent:p.secondary);
        line(left,w*7/10,18,7,p.heading);
        line(left,w*9/10,39,3,p.text);
        line(left,w*8/10,51,3,p.text);
        line(left,w*6/10,71,3,p.link);
        line(w*64/100,w*83/100,71,3,p.code);
        text(editing?L"Preview":themes[page*builtins+i].name,{px(9),bottom,w-px(selected?24:8),h},t.text);
        if(selected) text(L"✓",{w-px(22),bottom,w,h},t.accent);
    }
    RestoreDC(dc,savedDC);
}
