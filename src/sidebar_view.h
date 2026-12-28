#pragma once
#include "glass.h"

#include <windows.h>
#include <functional>
#include <string_view>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include "sidebar_layout.h"

class SidebarView {
public:
    bool initialize();
    void resize(HWND tree);
    struct Style {
        glass::Area area;
        COLORREF background, text;
        float inset, indent;
        std::wstring_view emptyLabel;
        bool hover=true;
    };
    struct RowState {
        bool selected=false, outlined=false;
        float opacity=1.f, tint=0.f;
        std::wstring_view detail{}, term{}, detailTerm{};
        std::wstring trailing{};
        bool twoLines=false, badge=false, recording=false, muted=false;
    };
    using Describe = std::function<RowState(std::size_t)>;
    void paint(HWND window, int width, int rail, const SidebarLayout& layout,
               const Style& style, const Describe& describe);

private:
    void drawLabel(std::wstring_view label, const RowState& state, D2D1_RECT_F bounds, COLORREF foreground);
    bool createTarget(HWND tree);
    Microsoft::WRL::ComPtr<IDWriteFactory> write_;
    Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> text_;
    glass::Layer background_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> ink_;
};
