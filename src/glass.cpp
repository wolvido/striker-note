#include "glass.h"
#include <dwmapi.h>
#include <wincodec.h>
#include <array>
#include <algorithm>

namespace glass {
namespace {
using Microsoft::WRL::ComPtr;
Mode current=Mode::solid;
int intensity=2;
constexpr UINT columns=40,rows=24,stride=columns*4;
std::array<BYTE,rows*stride> pixels{};
unsigned version{};
bool available=false;

bool sampleWallpaper() {
    wchar_t path[32768]{};
    if(!SystemParametersInfoW(SPI_GETDESKWALLPAPER,ARRAYSIZE(path),path,0) || !*path) return false;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
       FAILED(factory->CreateDecoderFromFilename(path,nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder)) ||
       FAILED(decoder->GetFrame(0,&frame)) || FAILED(factory->CreateBitmapScaler(&scaler)) ||
       FAILED(scaler->Initialize(frame.Get(),columns,rows,WICBitmapInterpolationModeFant)) ||
       FAILED(factory->CreateFormatConverter(&converter)) ||
       FAILED(converter->Initialize(scaler.Get(),GUID_WICPixelFormat32bppBGR,WICBitmapDitherTypeNone,
                                   nullptr,0,WICBitmapPaletteTypeCustom)) ||
       FAILED(converter->CopyPixels(nullptr,stride,static_cast<UINT>(pixels.size()),pixels.data()))) return false;
    // Two small separable blur passes once per wallpaper change.
    for(int step:{1,int(columns),1,int(columns)}) {
        auto src=pixels;
        for(int i=0;i<int(columns*rows);++i) {
            int col=step==1?i%int(columns):i/int(columns);
            int end=step==1?int(columns):int(rows);
            for(int c=0;c<3;++c) {
                int sum=0;
                for(int k=-2;k<=2;++k) sum+=src[(i+step*std::clamp(k,-col,end-1-col))*4+c];
                pixels[i*4+c]=static_cast<BYTE>(sum/5);
            }
        }
    }
    return true;
}

bool transparencyEnabled() {
    DWORD value=1, size=sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"EnableTransparency",RRF_RT_REG_DWORD,nullptr,&value,&size)!=ERROR_SUCCESS || value!=0;
}
enum class Backend {none,system,legacy,clear};
Backend backend=Backend::none;

// Windows 10 has no DWMWA_SYSTEMBACKDROP_TYPE. Keep its optional,
// undocumented accent API isolated and fail closed if it isn't available.
bool legacyBlur(HWND window,bool on,bool clear=false) {
    struct Accent {int state,flags; DWORD color; int animation;};
    struct Data {int attribute; void* data; SIZE_T size;};
    using Set=BOOL(WINAPI*)(HWND,Data*);
    auto set=reinterpret_cast<Set>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"SetWindowCompositionAttribute"));
    Accent accent{on?(clear?2:3):0,clear?2:0,clear?0x01000000u:0u,0};
    Data data{19,&accent,sizeof(accent)};
    return set && set(window,&data);
}
bool compositor(HWND owner,bool enable) {
    if(enable==(backend!=Backend::none)) return true;
    if(!enable) {
        auto off=DWMSBT_NONE;
        bool ok=backend!=Backend::system?legacyBlur(owner,false):
            SUCCEEDED(DwmSetWindowAttribute(owner,DWMWA_SYSTEMBACKDROP_TYPE,&off,sizeof(off)));
        if(ok) backend=Backend::none;
        return ok;
    }
    if(!transparencyEnabled()) {
        if(!legacyBlur(owner,true,true)) return false;
        backend=Backend::clear;
        return true;
    }
    auto acrylic=DWMSBT_TRANSIENTWINDOW;
    if(SUCCEEDED(DwmSetWindowAttribute(owner,DWMWA_SYSTEMBACKDROP_TYPE,&acrylic,sizeof(acrylic))))
        backend=Backend::system;
    else if(legacyBlur(owner,true)) backend=Backend::legacy;
    return backend!=Backend::none;
}
}
Mode mode(){return current;}
bool unblurred(){return backend==Backend::clear;}
bool live(){return current==Mode::behind;}
int strength(){return intensity;}
void refreshWallpaper() {
    available=sampleWallpaper();
    ++version;
}
bool apply(HWND owner,Mode requested,int level) {
    if(!compositor(owner,requested==Mode::behind)) return false;
    if(requested==Mode::wallpaper && (current!=requested || !available)) refreshWallpaper();
    current=requested==Mode::wallpaper && !available?Mode::solid:requested;
    intensity=std::clamp(level,1,3);
    return current==requested;
}

void Layer::paint(HWND window,ID2D1RenderTarget& target,COLORREF tint,bool sidebar) {
    float amount=(sidebar?.14f:.105f)*intensity;
    target.Clear(D2D1::ColorF(GetRValue(tint)/255.f,GetGValue(tint)/255.f,GetBValue(tint)/255.f,
                             live()?1.f-amount:1.f));
    if(current!=Mode::wallpaper || !available) return;
    if(!image || revision!=version) {
        auto props=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE));
        if(FAILED(target.CreateBitmap(D2D1::SizeU(columns,rows),pixels.data(),stride,props,
                                     image.ReleaseAndGetAddressOf()))) return;
        revision=version;
    }
    MONITORINFO mi{sizeof(mi)};
    auto owner=GetAncestor(window,GA_ROOT);
    if(!GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&mi)) return;
    auto r=mi.rcMonitor;
    MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&r),2);
    float s=96.f/GetDpiForWindow(window);
    target.DrawBitmap(image.Get(),D2D1::RectF(r.left*s,r.top*s,r.right*s,r.bottom*s),amount);
}
}
