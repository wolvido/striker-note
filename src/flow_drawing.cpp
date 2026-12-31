#include "flow_drawing.h"
#include "ui.h"
#include <cmath>

using namespace striker::flow;
using Microsoft::WRL::ComPtr;

UINT FlowDrawing::width() const { return UINT(std::ceil(chart.size.x)); }
UINT FlowDrawing::height() const { return UINT(std::ceil(chart.size.y)); }

std::shared_ptr<FlowDrawing> FlowDrawing::create(std::wstring_view source) {
    auto scene=std::make_shared<FlowDrawing>();
    ComPtr<IDWriteFactory> factory;
    ComPtr<IDWriteTextFormat> formats[2];
    constexpr float wrapWidth=200.f;
    auto measure=[&](std::u16string_view str,bool edge)->Point {
        if (!factory && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(factory.GetAddressOf())))) return {};
        auto& format=formats[edge];
        if (!format && FAILED(factory->CreateTextFormat(L"Segoe UI",nullptr,DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,edge?14.f:16.f,L"", &format))) return {};
        std::wstring text(str.begin(),str.end());
        auto& label=scene->labels.emplace_back();
        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(factory->CreateTextLayout(text.data(),UINT32(text.size()),format.Get(),wrapWidth,32768,&label.layout)) ||
            FAILED(label.layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER)) ||
            FAILED(label.layout->GetMetrics(&metrics)) || metrics.height>2048) return {};
        label.size={metrics.layoutWidth,metrics.height};
        return {metrics.width,metrics.height};
    };
    auto result=layout(std::u16string(source.begin(),source.end()),measure);
    if (!result) return {};
    scene->chart=std::move(*result);
    return scene;
}

namespace {
D2D1_POINT_2F point(Point p) { return {float(p.x),float(p.y)}; }
D2D1_RECT_F rect(Point p,Point s) {
    return {float(p.x-s.x/2),float(p.y-s.y/2),float(p.x+s.x/2),float(p.y+s.y/2)};
}
}

bool FlowDrawing::prepare(ID2D1Factory& factory) {
    ComPtr<ID2D1GeometrySink> solid,dotted,arrow,diamond;
    auto style=D2D1::StrokeStyleProperties();
    style.dashStyle=D2D1_DASH_STYLE_DASH;
    style.dashCap=D2D1_CAP_STYLE_ROUND;
    if (FAILED(factory.CreatePathGeometry(&lines)) || FAILED(lines->Open(&solid)) ||
        FAILED(factory.CreatePathGeometry(&dottedLines)) || FAILED(dottedLines->Open(&dotted)) ||
        FAILED(factory.CreateStrokeStyle(style,nullptr,0,&dots)) ||
        FAILED(factory.CreatePathGeometry(&arrows)) || FAILED(arrows->Open(&arrow)) ||
        FAILED(factory.CreatePathGeometry(&diamonds)) || FAILED(diamonds->Open(&diamond))) return false;
    for (auto& e:chart.edges) {
        auto& line=e.dotted?dotted:solid;
        line->BeginFigure(point(e.start),D2D1_FIGURE_BEGIN_HOLLOW);
        for (auto& c:e.path) line->AddBezier(D2D1::BezierSegment(point(c.first),point(c.second),point(c.end)));
        line->EndFigure(D2D1_FIGURE_END_OPEN);
        if (!e.arrow) continue;
        auto [x,y]=e.tip;
        auto base=e.path.back().end;
        double dx=(base.x-x)/7,dy=(base.y-y)/7;
        arrow->BeginFigure(point(e.tip),D2D1_FIGURE_BEGIN_FILLED);
        arrow->AddLine(point({x+8*dx+3.36*dy,y+8*dy-3.36*dx}));
        arrow->AddLine(point({x+8*dx-3.36*dy,y+8*dy+3.36*dx}));
        arrow->EndFigure(D2D1_FIGURE_END_CLOSED);
    }
    for (auto& n:chart.nodes) if (n.shape==Shape::diamond) {
        auto [x,y]=n.center;
        auto [w,h]=n.size;
        diamond->BeginFigure(point({x,y-h/2}),D2D1_FIGURE_BEGIN_FILLED);
        diamond->AddLine(point({x+w/2,y}));
        diamond->AddLine(point({x,y+h/2}));
        diamond->AddLine(point({x-w/2,y}));
        diamond->EndFigure(D2D1_FIGURE_END_CLOSED);
    }
    return SUCCEEDED(solid->Close()) && SUCCEEDED(dotted->Close()) && SUCCEEDED(arrow->Close()) && SUCCEEDED(diamond->Close());
}

void FlowDrawing::draw(ID2D1RenderTarget& target,D2D1_RECT_F area) {
    ComPtr<ID2D1Factory> factory,owner;
    target.GetFactory(&factory);
    if (lines) lines->GetFactory(&owner);
    if (owner.Get()!=factory.Get() && !prepare(*factory.Get())) { lines.Reset(); return; }
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(target.CreateSolidColorBrush(D2D1::ColorF(0u),&brush))) return;
    auto ink=[&](COLORREF c) {
        brush->SetColor(D2D1::ColorF(GetRValue(c)/255.f,GetGValue(c)/255.f,GetBValue(c)/255.f));
        return brush.Get();
    };
    D2D1_MATRIX_3X2_F old;
    target.GetTransform(&old);
    float scale=(area.right-area.left)/width();
    target.SetTransform(D2D1::Matrix3x2F::Scale(scale,scale)*D2D1::Matrix3x2F::Translation(area.left,area.top)*old);
    const auto& theme=ui::colors();
    target.DrawGeometry(lines.Get(),ink(theme.secondary),1.5f);
    target.DrawGeometry(dottedLines.Get(),ink(theme.secondary),1.5f,dots.Get());
    target.FillGeometry(arrows.Get(),ink(theme.secondary));
    target.FillGeometry(diamonds.Get(),ink(theme.sidebar));
    target.DrawGeometry(diamonds.Get(),ink(theme.accent),1.4f);
    auto label=labels.begin();
    auto text=[&](Point center) {
        auto r=rect(center,label->size);
        target.DrawTextLayout({r.left,r.top},label->layout.Get(),ink(theme.text),D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
        ++label;
    };
    for (auto& n:chart.nodes) {
        if (n.shape!=Shape::diamond) {
            float radius=n.shape==Shape::box?2.f:n.shape==Shape::rounded?8.f:float(n.size.y/2);
            auto box=D2D1::RoundedRect(rect(n.center,n.size),radius,radius);
            target.FillRoundedRectangle(box,ink(theme.sidebar));
            target.DrawRoundedRectangle(box,ink(theme.accent),1.4f);
        }
        text(n.center);
    }
    for (auto& e:chart.edges) if (!e.label.empty()) {
        target.FillRoundedRectangle(D2D1::RoundedRect(rect(e.labelCenter,e.labelSize),4,4),ink(theme.paper));
        text(e.labelCenter);
    }
    target.SetTransform(old);
}
