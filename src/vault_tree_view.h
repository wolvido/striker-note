#pragma once

#include <windows.h>
#include <commctrl.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <chrono>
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
    void paint(HWND tree, int width, double offset, int rowHeight, HTREEITEM selection);
    void setExpanded(HTREEITEM item, bool expanded, std::vector<Row> children, double pageRows);
    bool animating() const { return fold_.end != 0; }
    bool folding(HTREEITEM item) const { return animating() && rows[fold_.first - 1].item == item; }
    void advance();
    void finish();
    double rowTop(std::size_t index) const;
    HTREEITEM itemAt(double position) const;

    std::vector<Row> rows;

private:
    using Clock = std::chrono::steady_clock;
    struct Fold {
        std::size_t first{}, end{};
        double visible{}, from{}, to{}, extent{};
        Clock::time_point start{};
    } fold_;

    std::size_t indexAt(double position) const;
    bool createTarget(HWND tree);
    Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> text_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> ink_;
};
