#pragma once

#include <windows.h>
#include <commctrl.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <string>
#include <vector>

class VaultTreeView {
public:
    struct Row {
        HTREEITEM item;
        std::wstring label;
        int depth;
        bool hasChildren;
        bool expanded;
    };

    bool initialize();
    void resize(HWND tree);
    void paint(HWND tree, int width, double offset, int rowHeight);

    std::vector<Row> rows;

private:
    bool createTarget(HWND tree);
    Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> text_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> ink_;
};
