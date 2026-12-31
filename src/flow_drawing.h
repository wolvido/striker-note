#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <memory>
#include "../core/flowchart.h"

class FlowDrawing {
    struct Text {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        striker::flow::Point size;
    };
    striker::flow::Chart chart;
    std::vector<Text> labels;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> lines, dottedLines, arrows, diamonds;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> dots;
    bool prepare(ID2D1Factory& factory);
public:
    static std::shared_ptr<FlowDrawing> create(std::wstring_view source);
    UINT width() const;
    UINT height() const;
    void draw(ID2D1RenderTarget& target,D2D1_RECT_F area);
};
