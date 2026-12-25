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
    Graphic chart();
};


Graphic Builder::chart() {
    struct Node {
        View id,title;
        wchar_t shape=0;
        int incoming=0,rank=0;
        float x=0,y=0;
        Box caption{};
    };
    struct Edge { size_t from,to; View title; };
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    auto until=[&](wchar_t end) {
        auto n=src.find(end);
        if(!n || n==src.npos) throw Unsupported{};
        auto title=src.substr(0,n);
        if(title.find_first_of(L"\r\n")!=View::npos) throw Unsupported{};
        src.remove_prefix(n+1);
        if(title.size()>1 && title.front()==L'"' && title.back()==L'"')
            title=title.substr(1,title.size()-2);
        return title;
    };
    auto node=[&]() {
        spaces();
        size_t n=0;
        while(n<src.size() && (iswalnum(src[n]) || src[n]==L'_')) ++n;
        if(!n) throw Unsupported{};
        auto id=src.substr(0,n);
        if(id==L"subgraph" || id==L"end" || id==L"style" || id==L"class" ||
           id==L"classDef" || id==L"click" || id==L"linkStyle") throw Unsupported{};
        src.remove_prefix(n);
        size_t i=0;
        while(i<nodes.size() && nodes[i].id!=id) ++i;
        if(i>=100) throw Unsupported{};
        if(i==nodes.size()) nodes.push_back({id,id});
        if(!src.empty() && View(L"[({").find(src.front())!=View::npos) {
            auto shape=src.front();
            src.remove_prefix(1);
            nodes[i].shape=shape;
            nodes[i].title=until(shape==L'['?L']':shape==L'('?L')':L'}');
        }
        return i;
    };
    spaces();
    if(!take(L"graph") && !take(L"flowchart")) throw Unsupported{};
    spaces();
    auto direction=src.substr(0,2);
    bool horizontal=direction==L"LR" || direction==L"RL";
    if(!horizontal && direction!=L"TD" && direction!=L"TB" && direction!=L"BT") throw Unsupported{};
    src.remove_prefix(2);
    auto separator=[&]() {
        while(take(L" ") || take(L"\t")) {}
        if(!src.empty() && src.find_first_of(L"\r\n;")!=0 && !src.starts_with(L"%%"))
            throw Unsupported{};
    };
    separator();
    for(;;) {
        spaces();
        if(src.empty()) break;
        if(take(L";")) continue;
        if(take(L"%%")) {
            auto end=src.find_first_of(L"\r\n");
            if(end==View::npos) break;
            src.remove_prefix(end);
            continue;
        }
        auto from=node();
        while(take(L" ") || take(L"\t")) {}
        while(take(L"-->")) {
            spaces();
            View title;
            if(take(L"|")) title=until(L'|');
            if(src.empty() || src.front()==L'\r' || src.front()==L'\n') throw Unsupported{};
            auto to=node();
            edges.push_back({from,to,title});
            ++nodes[to].incoming;
            from=to;
            while(take(L" ") || take(L"\t")) {}
        }
        separator();
    }
    if(nodes.empty()) throw Unsupported{};
    // Assign layers by longest path. A cycle has no topological layout.
    std::vector<size_t> ready;
    float w=68,h=42;
    for(size_t i=0;i<nodes.size();++i) {
        auto& n=nodes[i];
        if(!n.incoming) ready.push_back(i);
        n.caption=label(n.title,16,false);
        w=std::max(w,n.caption.w*(n.shape==L'{'?2:1)+32);
        if(n.shape==L'{') h=66;
    }
    for(size_t i=0;i<ready.size();++i)
        for(auto& edge:edges) if(edge.from==ready[i]) {
            auto& next=nodes[edge.to];
            next.rank=std::max(next.rank,nodes[edge.from].rank+1);
            if(!--next.incoming) ready.push_back(edge.to);
        }
    if(ready.size()!=nodes.size()) throw Unsupported{};
    std::vector<int> counts(nodes.size()),used(nodes.size());
    int ranks=0,lanes=0;
    for(auto& n:nodes) {
        ranks=std::max(ranks,n.rank+1);
        lanes=std::max(lanes,++counts[n.rank]);
    }
    Box out;
    auto& g=out.g;
    const float dx=w+(horizontal?98:34),dy=h+(horizontal?28:62);
    g.width=(horizontal?ranks:lanes)*dx-dx+w+4;
    g.height=(horizontal?lanes:ranks)*dy-dy+h+4;
    for(auto& n:nodes) {
        float lane=used[n.rank]+++(lanes-counts[n.rank])*.5f;
        float rank=static_cast<float>((direction==L"RL" || direction==L"BT")?ranks-1-n.rank:n.rank);
        n.x=2+w/2+(horizontal?rank:lane)*dx;
        n.y=2+h/2+(horizontal?lane:rank)*dy;
        out.place(std::move(n.caption),n.x-n.caption.w/2,n.y);
        if(n.shape==L'{') {
            for(float a:{-1.f,1.f}) for(float b:{-1.f,1.f})
                g.strokes.push_back({n.x+a*w/2,n.y,n.x,n.y+b*h/2});
        } else g.frames.push_back({n.x-w/2,n.y-h/2,w,h,n.shape==L'('?h/2:5});
    }
    for(auto& e:edges) {
        auto& a=nodes[e.from]; auto& b=nodes[e.to];
        float sx=horizontal?(b.x>a.x?1.f:-1.f):0.f;
        float sy=horizontal?0.f:(b.y>a.y?1.f:-1.f);
        float x=a.x+sx*w/2,y=a.y+sy*h/2,u=b.x-sx*w/2,v=b.y-sy*h/2;
        float len=std::hypot(u-x,v-y),vx=(u-x)/len,vy=(v-y)/len;
        g.strokes.push_back({x,y,u,v});
        for(float sign:{-1.f,1.f})
            g.strokes.push_back({u,v,u-8*vx+sign*4*vy,v-8*vy-sign*4*vx});
        if(!e.title.empty()) {
            auto caption=label(e.title,14,false);
            float mid=(x+u)/2,cy=(y+v)/2;
            g.frames.push_back({mid-caption.w/2-4,cy-10,caption.w+8,20,-1});
            out.place(std::move(caption),mid-caption.w/2,cy);
        }
    }
    return std::move(g);
}
}

std::shared_ptr<Graphic> makeGraphic(IDWriteFactory& factory,IDWriteTextFormat& format,View source,bool math) {
    if(source.size()>(math?1024:8192)) return {};
    try {
        Builder parser{factory,format,source};
        return std::make_shared<Graphic>(math?parser.formula():parser.chart());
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
    tint(frames.empty()?theme.text:theme.accent);
    for(auto s:strokes) target.DrawLine({s.x,s.y},{s.u,s.v},&brush,1.5f);
    for(auto f:frames) {
        auto rect=D2D1::RectF(f.x,f.y,f.x+f.w,f.y+f.h);
        if(f.radius<0) { tint(theme.paper); target.FillRectangle(rect,&brush); continue; }
        auto box=D2D1::RoundedRect(rect,f.radius,f.radius);
        tint(theme.sidebar); target.FillRoundedRectangle(box,&brush);
        tint(theme.accent); target.DrawRoundedRectangle(box,&brush,1.5f);
    }
    tint(theme.text);
    for(auto& item:labels) target.DrawTextLayout({item.x,item.y},item.layout.Get(),&brush);
    target.SetTransform(old);
}
