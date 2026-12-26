#pragma once
#include "glass.h"

#include <windows.h>
#include <commctrl.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include "sidebar_layout.h"

class VaultTreeView {
public:
    bool initialize();
    void resize(HWND tree);
    void paint(HWND tree, int width, int rail, const SidebarLayout& layout, HTREEITEM selection, HTREEITEM context, HWND model, HTREEITEM source, HTREEITEM destination);

private:
    bool createTarget(HWND tree);
    Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> text_;
    glass::Layer background_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> ink_;
};
