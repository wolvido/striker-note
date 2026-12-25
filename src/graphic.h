#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <vector>
#include <memory>
#include <string_view>

// Coordinates are device-independent. The editor scales the whole drawing
// uniformly so text, strokes and hit areas stay together on resize.
struct Graphic {
    struct Label {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        float x,y;
    };
    struct Stroke { float x,y,u,v; };
    struct Frame { float x,y,w,h,radius; };
    std::vector<Label> labels;
    std::vector<Stroke> strokes;
    std::vector<Frame> frames;
    float width=0, height=0;
    float scale(float available) const { return available<width ? available/width : 1.f; }
    void draw(ID2D1RenderTarget&,ID2D1SolidColorBrush&,float x,float y,float available) const;
};

std::shared_ptr<Graphic> makeGraphic(IDWriteFactory&,IDWriteTextFormat&,std::wstring_view source,bool math);
