#include "glass.h"
#include "ui.h"
#include <wincodec.h>
#include <algorithm>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <vector>
#include <memory>


namespace glass {
namespace {
using Microsoft::WRL::ComPtr;
using Pixels=std::vector<DWORD>;
struct Frame {
    RECT bounds{};
    int w{},h{};
    Pixels pixels;
    HBITMAP bitmap{};
    ~Frame(){if(bitmap) DeleteObject(bitmap);}
};
struct Request {
    RECT bounds{};
    int radius{};
    bool live{};
    unsigned epoch{},wallpaperVersion{};
};
Settings config;
std::shared_ptr<Frame> frame,pending;
unsigned revision{};
std::mutex lock;
std::condition_variable wake;
Request request;
std::jthread worker;
bool excluded=false;

BITMAPINFO format(int w,int h) {
    BITMAPINFO b{};
    b.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
    return b;
}

// Three separable box filters approximate a Gaussian. Sliding sums keep
// the cost per pixel independent of the requested radius.
void blur(Frame& f,int radius) {
    if(!radius) return;
    Pixels scratch(f.pixels.size());
    auto pass=[&](int length,int count,int step,int stride,int r){
        for(int line=0;line<count;++line) {
            auto src=f.pixels.data()+line*stride;
            auto dst=scratch.data()+line*stride;
            int red=0,green=0,blue=0;
            auto add=[&](int x,int sign){
                DWORD v=src[std::clamp(x,0,length-1)*step];
                red+=sign*int((v>>16)&255); green+=sign*int((v>>8)&255); blue+=sign*int(v&255);
            };
            for(int x=-r;x<=r;++x) add(x,1);
            int n=2*r+1;
            for(int x=0;x<length;++x) {
                dst[x*step]=0xff000000u|((red/n)<<16)|((green/n)<<8)|(blue/n);
                add(x-r,-1); add(x+r+1,1);
            }
        }
        f.pixels.swap(scratch);
    };
    for(int i=0;i<3;++i) {
        int r=(radius+i)/3;
        if(!r) continue;
        pass(f.w,f.h,1,f.w,r);
        pass(f.h,f.w,f.w,1,r);
    }
}

bool wallpaper(Frame& f) {
    wchar_t path[32768]{};
    if(!SystemParametersInfoW(SPI_GETDESKWALLPAPER,ARRAYSIZE(path),path,0) || !*path) return false;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> source;
    ComPtr<IWICBitmapClipper> clip;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    UINT w=0,h=0;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
       FAILED(factory->CreateDecoderFromFilename(path,nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder)) ||
       FAILED(decoder->GetFrame(0,&source)) || FAILED(source->GetSize(&w,&h)) || !w || !h) return false;
    double scale=std::min(double(w)/f.w,double(h)/f.h);
    int cw=std::max(1,int(f.w*scale)),ch=std::max(1,int(f.h*scale));
    WICRect crop{(int(w)-cw)/2,(int(h)-ch)/2,cw,ch};
    return SUCCEEDED(factory->CreateBitmapClipper(&clip)) && SUCCEEDED(clip->Initialize(source.Get(),&crop)) &&
        SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
        SUCCEEDED(scaler->Initialize(clip.Get(),f.w,f.h,WICBitmapInterpolationModeFant)) &&
        SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
        SUCCEEDED(converter->Initialize(scaler.Get(),GUID_WICPixelFormat32bppBGR,WICBitmapDitherTypeNone,
                                      nullptr,0,WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(converter->CopyPixels(nullptr,f.w*4,UINT(f.pixels.size()*4),reinterpret_cast<BYTE*>(f.pixels.data())));
}

bool sample(HWND owner,Frame& f) {
    DWORD affinity=0;
    if(!GetWindowDisplayAffinity(owner,&affinity) || affinity!=WDA_EXCLUDEFROMCAPTURE ||
       IsIconic(owner) || !IsWindowVisible(owner) || GetForegroundWindow()!=owner) return false;
    GUITHREADINFO state{sizeof(state)};
    if(GetGUIThreadInfo(GetWindowThreadProcessId(owner,nullptr),&state) &&
       (state.flags & (GUI_INMENUMODE|GUI_INMOVESIZE))) return false;
    HDC screen=GetDC(nullptr);
    if(!screen) return false;
    auto dc=CreateCompatibleDC(screen);
    auto info=format(f.w,f.h);
    void* bits=nullptr;
    auto bitmap=CreateDIBSection(screen,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    bool ok=false;
    if(dc && bitmap) {
        auto old=SelectObject(dc,bitmap);
        SetStretchBltMode(dc,HALFTONE);
        SetBrushOrgEx(dc,0,0,nullptr);
        auto r=f.bounds;
        ok=StretchBlt(dc,0,0,f.w,f.h,screen,r.left,r.top,r.right-r.left,r.bottom-r.top,SRCCOPY)!=FALSE;
        GdiFlush();
        if(ok) memcpy(f.pixels.data(),bits,f.pixels.size()*4);
        SelectObject(dc,old);
    }
    if(bitmap) DeleteObject(bitmap);
    if(dc) DeleteDC(dc);
    ReleaseDC(nullptr,screen);
    return ok;
}

void produce(std::stop_token token,HWND owner) {
    auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    unsigned seen=0;
    Pixels previous,wall;
    int width=0,height=0;
    unsigned cachedVersion=0;
    std::unique_lock guard(lock);
    while(!token.stop_requested()) {
        auto changed=[&]{return token.stop_requested() || seen!=request.epoch;};
        if(request.live) wake.wait_for(guard,std::chrono::milliseconds(42),changed);
        else wake.wait(guard,changed);
        if(token.stop_requested()) break;
        auto job=request;
        if(job.epoch!=seen) previous.clear();
        seen=job.epoch;
        guard.unlock();
        auto f=std::make_shared<Frame>();
        f->bounds=job.bounds;
        int scale=std::clamp(job.radius/6,1,4);
        f->w=std::max(1,int(job.bounds.right-job.bounds.left)/scale);
        f->h=std::max(1,int(job.bounds.bottom-job.bounds.top)/scale);
        bool ok=false;
        if(size_t(f->w)*f->h<=33554432) {
            f->pixels.resize(size_t(f->w)*f->h);
            if(job.live) ok=sample(owner,*f);
            else if(width==f->w && height==f->h && cachedVersion==job.wallpaperVersion) {
                f->pixels=wall;
                ok=true;
            } else if(wallpaper(*f)) {
                wall=f->pixels;
                width=f->w; height=f->h;
                cachedVersion=job.wallpaperVersion;
                ok=true;
            }
            if(ok && previous==f->pixels) {guard.lock();continue;}
            if(ok) {
                if(job.live) previous=f->pixels;
                blur(*f,(job.radius+scale/2)/scale);
            }
        }
        guard.lock();
        if(changed() || (!ok && job.live)) continue;
        bool notify=!pending;
        pending=std::move(f);
        if(!ok) pending->pixels.clear();
        if(notify) PostMessageW(owner,ready,0,0);
    }
    guard.unlock();
    if(SUCCEEDED(com)) CoUninitialize();
}

float amount(Area a) {
    if(a==Area::panel) return std::min(.16f,amount(Area::editor));
    return (config.values[int(a)]*.01f)*(config.material==Material::mica?.48f:1.f);
}
COLORREF color(Area area,COLORREF base) {
    auto accent=ui::colors().accent;
    int tint=config.values[5];
    int shade=area==Area::tabs?88:100;
    auto mix=[&](int a,int b){return ((500-tint)*a+tint*b)*shade/50000;};
    return RGB(mix(GetRValue(base),GetRValue(accent)),mix(GetGValue(base),GetGValue(accent)),mix(GetBValue(base),GetBValue(accent)));
}
}
const Settings& settings(){return config;}
bool enabled(){return config.material!=Material::solid;}
void stop(HWND owner) {
    if(worker.joinable()) {
        {std::lock_guard guard(lock);worker.request_stop();}
        wake.notify_all();
        worker.join();
    }
    if(excluded) SetWindowDisplayAffinity(owner,WDA_NONE);
    excluded=false;
    frame.reset();pending.reset();request={};
    ++revision;
}

void changed(HWND owner,bool force) {
    if(!enabled()) return;
    if(IsIconic(owner)) {stop(owner);return;}
    bool live=config.material==Material::acrylic && config.behind;
    if(live && !excluded) {
        DWORD affinity=0;
        if(!SetWindowDisplayAffinity(owner,WDA_EXCLUDEFROMCAPTURE) ||
           !GetWindowDisplayAffinity(owner,&affinity) || affinity!=WDA_EXCLUDEFROMCAPTURE) {
            SetWindowDisplayAffinity(owner,WDA_NONE);
            return;
        }
        excluded=true;
    }
    RECT r{};
    if(live) {
        GetClientRect(owner,&r);
        MapWindowPoints(owner,nullptr,reinterpret_cast<POINT*>(&r),2);
        RECT desk{GetSystemMetrics(SM_XVIRTUALSCREEN),GetSystemMetrics(SM_YVIRTUALSCREEN)};
        desk.right=desk.left+GetSystemMetrics(SM_CXVIRTUALSCREEN);
        desk.bottom=desk.top+GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if(!IntersectRect(&r,&r,&desk)) return;
    } else {
        MONITORINFO mi{sizeof(mi)};
        if(!GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&mi)) return;
        r=mi.rcMonitor;
    }
    if(!worker.joinable()) worker=std::jthread(produce,owner);
    int radius=config.values[4];
    std::lock_guard guard(lock);
    if(!force && EqualRect(&r,&request.bounds) && request.radius==radius && request.live==live) return;
    request={r,radius,live,request.epoch+1,request.wallpaperVersion+unsigned(force)};
    pending.reset();
    wake.notify_one();
}

bool apply(HWND owner,Settings next) {
    bool live=next.material==Material::acrylic && next.behind;
    if(live!=excluded || next.material==Material::solid) stop(owner);
    config=next;
    changed(owner);
    if(live && !excluded && !IsIconic(owner)) {
        config.behind=false;
        changed(owner);
        return false;
    }
    return true;
}
void receive(HWND owner) {
    std::shared_ptr<Frame> next;
    {std::lock_guard guard(lock);next=std::move(pending);}
    if(!next) return;
    if(next->pixels.empty()) {
        frame.reset();
        ++revision;
    } else {
        auto info=format(next->w,next->h);
        void* data=nullptr;
        next->bitmap=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&data,nullptr,0);
        if(!next->bitmap) return;
        memcpy(data,next->pixels.data(),next->pixels.size()*4);
        frame=std::move(next);
        ++revision;
    }
    RedrawWindow(owner,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
void overlay(HDC dc,RECT rect,COLORREF ink,int percent,int radius) {
    auto tmp=CreateCompatibleDC(dc);
    auto pixel=CreateCompatibleBitmap(dc,1,1);
    auto old=SelectObject(tmp,pixel);
    SetPixelV(tmp,0,0,ink);
    int saved=SaveDC(dc);
    if(radius) {
        // Clip regions use device coordinates even for a translated row buffer.
        POINT corners[]={{rect.left,rect.top},{rect.right,rect.bottom}};
        LPtoDP(dc,corners,2);
        auto region=CreateRoundRectRgn(corners[0].x,corners[0].y,corners[1].x,corners[1].y,2*radius,2*radius);
        ExtSelectClipRgn(dc,region,RGN_AND);
        DeleteObject(region);
    }
    AlphaBlend(dc,rect.left,rect.top,rect.right-rect.left,rect.bottom-rect.top,tmp,0,0,1,1,
               {AC_SRC_OVER,0,BYTE(255*percent/100),0});
    RestoreDC(dc,saved);
    SelectObject(tmp,old);DeleteObject(pixel);DeleteDC(tmp);
}
void paint(HDC dc,RECT rect,Area area,COLORREF tint,HWND window) {
    POINT pt{};
    if(enabled() && frame) {
        if(window) ClientToScreen(window,&pt);
        else GetDCOrgEx(dc,&pt);
    }
    paintAt(dc,rect,area,tint,pt);
}
// Windows requests a list brush during selection changes as well as
// erasure. Only the space below the owner-drawn rows belongs to the brush.
void paintListGap(HWND list,HDC dc) {
    RECT box{},last{};
    GetClientRect(list,&box);
    auto count=SendMessageW(list,LB_GETCOUNT,0,0);
    if(count>0) {
        if(SendMessageW(list,LB_GETITEMRECT,count-1,reinterpret_cast<LPARAM>(&last))==LB_ERR) return;
        box.top=std::max(0L,last.bottom);
    }
    if(box.top<box.bottom) paint(dc,box,Area::panel,ui::colors().paper,list);
}
void paintAt(HDC dc,RECT rect,Area area,COLORREF tint,POINT pt) {
    ui::fill(dc,rect,enabled()?color(area,tint):tint);
    if(!enabled() || !frame || !amount(area)) return;
    RECT r=frame->bounds;
    OffsetRect(&r,-pt.x,-pt.y);
    int saved=SaveDC(dc);
    IntersectClipRect(dc,rect.left,rect.top,rect.right,rect.bottom);
    auto mem=CreateCompatibleDC(dc);
    auto old=SelectObject(mem,frame->bitmap);
    AlphaBlend(dc,r.left,r.top,r.right-r.left,r.bottom-r.top,mem,0,0,frame->w,frame->h,
               {AC_SRC_OVER,0,BYTE(amount(area)*255),0});
    SelectObject(mem,old); DeleteDC(mem);
    RestoreDC(dc,saved);
}

void Layer::paint(HWND window,ID2D1RenderTarget& target,COLORREF tint,Area area) {
    auto c=enabled()?color(area,tint):tint;
    target.Clear(D2D1::ColorF(GetRValue(c)/255.f,GetGValue(c)/255.f,GetBValue(c)/255.f));
    if(!enabled() || !frame || !amount(area)) {reset();return;}
    auto size=D2D1::SizeU(frame->w,frame->h);
    if(!image || revision!=glass::revision) {
        auto props=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE));
        if(image && image->GetPixelSize().width==size.width && image->GetPixelSize().height==size.height) {
            if(FAILED(image->CopyFromMemory(nullptr,frame->pixels.data(),frame->w*4))) {reset();return;}
        } else if(FAILED(target.CreateBitmap(size,frame->pixels.data(),frame->w*4,props,
                                            image.ReleaseAndGetAddressOf()))) return;
        revision=glass::revision;
    }
    RECT r=frame->bounds;
    MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&r),2);
    float s=96.f/GetDpiForWindow(window);
    target.DrawBitmap(image.Get(),D2D1::RectF(r.left*s,r.top*s,r.right*s,r.bottom*s),amount(area));
}
}
