#include "graphic.h"
#include "blocks.h"
#include "ui.h"
#include <algorithm>
#include <cmath>
#include <cwctype>

namespace {
using View=std::wstring_view;
struct Unsupported {};
// Math coordinates are relative to the horizontal axis of a formula.
struct Box {
    Graphic g;
    float w=0,up=0,down=0;
    void place(Box&& child,float x,float y) {
        for(auto& label:child.g.labels) {
            label.x+=x; label.y+=y;
            g.labels.push_back(std::move(label));
        }
        for(auto s:child.g.strokes)
            g.strokes.push_back({s.x+x,s.y+y,s.u+x,s.v+y});
        w=std::max(w,x+child.w);
        up=std::max(up,child.up-y);
        down=std::max(down,child.down+y);
    }
};
struct Builder {
    IDWriteFactory& factory;
    IDWriteTextFormat& format;
    View src;
    Box label(View text,float size,bool math=true) {
        Box b;
        Graphic::Label item{};
        DWRITE_TEXT_RANGE range{0,static_cast<UINT32>(text.size())};
        if(FAILED(factory.CreateTextLayout(text.data(),range.length,&format,50000,5000,&item.layout)))
            throw Unsupported{};
        auto& layout=*item.layout.Get();
        layout.SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        layout.SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        layout.SetLineSpacing(DWRITE_LINE_SPACING_METHOD_DEFAULT,0,0);
        layout.SetFontSize(size,range);
        if(math) layout.SetFontFamilyName(L"Cambria Math",range);
        DWRITE_TEXT_METRICS metrics{};
        if(FAILED(layout.GetMetrics(&metrics))) throw Unsupported{};
        b.w=metrics.widthIncludingTrailingWhitespace;
        b.up=b.down=metrics.height/2;
        item.y=-b.up;
        b.g.labels.push_back(std::move(item));
        return b;
    }
    void spaces() { while(!src.empty() && iswspace(src.front())) src.remove_prefix(1); }
    bool take(View s) {
        if(!src.starts_with(s)) return false;
        src.remove_prefix(s.size());
        return true;
    }
    Box atom(float size,int depth) {
        spaces();
        if(depth>24 || src.empty() || src.front()==L'}') throw Unsupported{};
        if(take(L"{")) {
            auto group=expression(size,depth+1);
            if(!take(L"}")) throw Unsupported{};
            return group;
        }
        if(!take(L"\\")) {
            auto c=src.substr(0,1);
            src.remove_prefix(1);
            return label(c,size);
        }
        size_t n=0;
        while(n<src.size() && iswalpha(src[n])) ++n;
        auto name=src.substr(0,n);
        src.remove_prefix(n);
        Box result;
        if(name==L"frac" || name==L"dfrac") {
            auto a=atom(size*.91f,depth+1);
            auto b=atom(size*.91f,depth+1);
            const float width=std::max(a.w,b.w)+10;
            result.g.strokes.push_back({0,0,width,0});
            result.place(std::move(a),(width-a.w)/2,-a.down-3);
            result.place(std::move(b),(width-b.w)/2,b.up+3);
            result.w=width;
            return result;
        }
        if(name==L"sqrt") {
            auto rad=atom(size,depth+1);
            const float top=-rad.up-2, bottom=rad.down-2, x=size*.7f;
            result.g.strokes={{0,0,x*.23f,-2},{x*.23f,-2,x*.48f,bottom},
                {x*.48f,bottom,x,top},{x,top,x+rad.w+3,top}};
            result.place(std::move(rad),x+2,0);
            result.up+=4; result.w+=3;
            return result;
        }
        if(name==L"text" || name==L"mathrm") {
            if(!take(L"{")) throw Unsupported{};
            auto end=src.find_first_of(L"{}");
            if(end==src.npos || src[end]!=L'}') throw Unsupported{};
            auto b=label(src.substr(0,end),size,false);
            src.remove_prefix(end+1);
            return b;
        }
        if(name==L"sin" || name==L"cos" || name==L"log" || name==L"tan" || name==L"lim")
            return label(name,size);
        if(auto c=mathSymbol(name)) return label(View(&c,1),size);
        throw Unsupported{};
    }
    Box expression(float size,int depth) {
        Box result;
        spaces();
        while(!src.empty() && src.front()!=L'}') {
            if(src.front()==L'^' || src.front()==L'_') throw Unsupported{};
            auto term=atom(size,depth);
            spaces();
            const float x=term.w;
            bool upper=false,lower=false;
            while(src.starts_with(L"^") || src.starts_with(L"_")) {
                bool up=take(L"^");
                if(!up) src.remove_prefix(1);
                bool& seen=up?upper:lower;
                if(seen) throw Unsupported{};
                seen=true;
                auto script=atom(size*.72f,depth+1);
                term.place(std::move(script),x,up ? -script.down : script.up);
                spaces();
            }
            result.place(std::move(term),result.w,0);
            result.w+=size*.075f;
        }
        if(!result.w) throw Unsupported{};
        return result;
    }
    Graphic formula() {
        Box out;
        auto body=expression(22,0);
        if(!src.empty()) throw Unsupported{};
        out.place(std::move(body),0,body.up);
        out.g.width=out.w;
        out.g.height=out.down;
        return std::move(out.g);
    }
};
}

std::shared_ptr<Graphic> makeFormula(IDWriteFactory& factory,IDWriteTextFormat& format,View source) {
    if(source.size()>1024) return {};
    try {
        Builder parser{factory,format,source};
        return std::make_shared<Graphic>(parser.formula());
    } catch(const Unsupported&) { return {}; }
}

void Graphic::draw(ID2D1RenderTarget& target,ID2D1SolidColorBrush& brush,float x,float y,float available) const {
    D2D1_MATRIX_3X2_F old;
    target.GetTransform(&old);
    const auto factor=scale(available);
    target.SetTransform(D2D1::Matrix3x2F::Scale(factor,factor)*
        D2D1::Matrix3x2F::Translation(x+(available-width*factor)/2,y+12)*old);
    const auto& theme=ui::colors();
    auto tint=[&](COLORREF c) {
        brush.SetColor(D2D1::ColorF(GetRValue(c)/255.f,GetGValue(c)/255.f,GetBValue(c)/255.f));
    };
    tint(theme.text);
    for(auto s:strokes) target.DrawLine({s.x,s.y},{s.u,s.v},&brush,1.5f);
    for(auto& item:labels) target.DrawTextLayout({item.x,item.y},item.layout.Get(),&brush);
    target.SetTransform(old);
}
