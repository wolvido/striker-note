#pragma once
#include <windows.h>
#include <d2d1.h>
#include <wrl/client.h>
#include <array>

namespace glass {
enum class Material {solid,mica,acrylic};
enum class Area {sidebar,editor,tabs,menu,panel};
struct Settings {
    Material material=Material::solid;
    bool behind=false;
    // Sidebar, editor, tabs, menus, blur radius in pixels, tint.
    std::array<int,6> values{70,30,60,40,32,40};
};
constexpr UINT ready=WM_APP+74;
const Settings& settings();
bool enabled();
bool apply(HWND owner,Settings next);
void changed(HWND window,bool wallpaper=false);
void receive(HWND window);
void stop(HWND window);
void paint(HDC dc,RECT rect,Area area,COLORREF tint,HWND window=nullptr);
void paintListGap(HWND list,HDC dc);
void paintAt(HDC dc,RECT rect,Area area,COLORREF tint,POINT origin);
void overlay(HDC dc,RECT rect,COLORREF color,int percent,int radius=0);
class Layer {
    Microsoft::WRL::ComPtr<ID2D1Bitmap> image;
    unsigned revision{};
public:
    void reset(){image.Reset();}
    void paint(HWND window,ID2D1RenderTarget& target,COLORREF tint,Area area);
};
}
