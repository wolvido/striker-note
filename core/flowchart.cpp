#include "flowchart.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <set>

namespace striker::flow {
namespace {
using Text = std::u16string_view;
using Row = std::vector<int>;
struct Parser {
    Text input;
    Chart chart;
    std::map<Text,int> ids;
    bool horizontal{}, reverse{};

    void space() { input.remove_prefix(std::min(input.size(),input.find_first_not_of(u" \t"))); }
    bool take(Text s) {
        space();
        if (!input.starts_with(s)) return false;
        input.remove_prefix(s.size());
        return true;
    }
    bool label(std::u16string& out, Text close) {
        bool quoted = take(u"\"");
        auto n=input.find(quoted ? u"\"" : close);
        if (!n || n==Text::npos || n>1024) return false;
        auto value=input.substr(0,n);
        if (value.find_first_of(u"\r\n<>\x60\"")!=Text::npos ||
            (!quoted && value.find_first_of(u"[]{}|")!=Text::npos)) return false;
        // Preserve literal ampersands. Encoded entities need the full parser.
        for (auto i=value.find(u'&');i!=Text::npos;i=value.find(u'&',i+1)) {
            auto end=value.find_first_of(u"; \t&",i+1);
            if (end!=Text::npos && value[end]==u';') return false;
        }
        out=value.substr(0,value.find_last_not_of(u" \t")+1);
        input.remove_prefix(n+quoted);
        return !out.empty() && take(close);
    }
    int node() {
        space();
        size_t n=0;
        for (auto c:input) {
            if (c==u'-' && !input.substr(n).starts_with(u"--") && n) { ++n; continue; }
            if (!(c==u'_' || (c>=u'0' && c<=u'9') || (c>=u'a' && c<=u'z') || (c>=u'A' && c<=u'Z'))) break;
            ++n;
        }
        auto id=input.substr(0,n);
        if (!n || id==u"end" || id==u"subgraph" || id==u"direction" || id==u"style" ||
            id==u"classDef" || id==u"class" || id==u"click" || id==u"linkStyle") return -1;
        input.remove_prefix(n);
        auto [it,added]=ids.emplace(id,int(ids.size()));
        if (added) {
            if (ids.size()>160) return -1;
            chart.nodes.emplace_back().label=id;
        }
        auto& v=chart.nodes[it->second];
        Text close;
        if (take(u"((")) { v.shape=Shape::circle; close=u"))"; }
        else if (take(u"([")) { v.shape=Shape::stadium; close=u"])"; }
        else if (take(u"(")) { v.shape=Shape::rounded; close=u")"; }
        else if (take(u"{")) { v.shape=Shape::diamond; close=u"}"; }
        else if (take(u"[")) {
            if (input.starts_with(u"/") || input.starts_with(u"\\") || input.starts_with(u"(")) return -1;
            v.shape=Shape::box; close=u"]";
        }
        if (!close.empty() && !label(v.label,close)) return -1;
        return it->second;
    }
    bool separator() { return take(u"\r") || take(u"\n") || take(u";"); }
    bool parse() {
        if (input.size()>65536) return false;
        while (separator()) {}
        if (!take(u"flowchart") && !take(u"graph")) return false;
        if (!input.starts_with(u" ") && !input.starts_with(u"\t")) return false;
        if (take(u"LR")) horizontal=true;
        else if (take(u"RL")) horizontal=reverse=true;
        else if (take(u"BT")) reverse=true;
        else if (!take(u"TD") && !take(u"TB")) return false;
        if (!separator()) return false;
        while (!input.empty()) {
            if (separator()) continue;
            if (input.empty()) break;
            if (take(u"%%")) {
                if (input.starts_with(u"{")) return false;
                input.remove_prefix(std::min(input.size(),input.find_first_of(u"\r\n")));
                continue;
            }
            int a=node();
            if (a<0) return false;
            while (!separator() && !input.empty()) {
                Edge e;
                e.from=a;
                e.dotted=take(u"-.-");
                e.arrow=e.dotted?take(u">"):take(u"-->");
                if (e.dotted || e.arrow || take(u"---")) {
                    if (take(u"|") && !label(e.label,u"|")) return false;
                } else if (take(u"--")) {
                    e.arrow=true;
                    if (!label(e.label,u"-->")) return false;
                } else return false;
                a=e.to=node();
                if (a<0 || a==e.from || chart.edges.size()>=300) return false;
                chart.edges.push_back(std::move(e));
            }
        }
        return !chart.nodes.empty();
    }
};

// Flat-graph port of Pele's layered layout and routePath (MIT, see licenses/Pele.txt).
// Work in top-to-bottom coordinates until emitting the scene.
struct Vertex {
    int rank{}, pos{};
    Row in,out;
    double x{},y{},w{},h{},span{},room{};
};
struct Link { int a,b; double start{},end{}; bool conflict{}; };
struct Route { bool back{}; int label{-1}; Row links; };
struct Layout {
    Chart& chart;
    bool horizontal,reverse;
    int count,step=1;
    std::vector<Vertex> v;
    std::vector<Link> links;
    std::vector<Route> routes;
    std::vector<Row> rows;
    std::vector<double> bands;

    Layout(Parser& p):chart(p.chart),horizontal(p.horizontal),reverse(p.reverse),
        count(int(chart.nodes.size())),v(count),routes(chart.edges.size()) {}

    void size(int i,Point s) {
        auto& u=v[i];
        u.w=horizontal?s.y:s.x;
        u.h=horizontal?s.x:s.y;
        u.room=u.w/2+(i<count?20:8);
    }
    bool rank() {
        std::vector<Row> next(count);
        std::set<std::pair<int,int>> pairs;
        int index=0;
        for (auto& e:chart.edges) {
            next[e.from].push_back(index++);
            if (!pairs.emplace(std::min(e.from,e.to),std::max(e.from,e.to)).second || !e.label.empty()) step=2;
        }
        Row state(count),order;
        auto visit=[&](auto&& self,int i)->void {
            state[i]=1;
            for (int k:next[i]) {
                int b=chart.edges[k].to;
                if (!state[b]) self(self,b);
                else if (state[b]==1) routes[k].back=true;
            }
            state[i]=2;
            order.push_back(i);
        };
        for (int i=0;i<count;i++) if (!state[i]) visit(visit,i);
        for (int k=0;k<index;k++) {
            auto& e=chart.edges[k];
            int a=e.from,b=e.to;
            if (routes[k].back) std::swap(a,b);
            v[a].out.push_back(b);
            v[b].in.push_back(a);
        }
        int last=0;
        for (auto i=order.rbegin();i!=order.rend();++i)
            for (int b:v[*i].out) last=std::max(last,v[b].rank=std::max(v[b].rank,v[*i].rank+step));
        for (int pass=0;pass<8;pass++) for (int i:order) {
            auto& u=v[i];
            if (u.out.size()>u.in.size()) {
                u.rank=last;
                for (int b:u.out) u.rank=std::min(u.rank,v[b].rank-step);
            } else if (u.in.size()>u.out.size()) {
                u.rank=0;
                for (int a:u.in) u.rank=std::max(u.rank,v[a].rank+step);
            }
        }
        rows.resize(last+1);
        for (auto& u:v) { u.in.clear(); u.out.clear(); }
        for (int k=0;k<index;k++) {
            auto& e=chart.edges[k];
            auto& r=routes[k];
            int a=e.from,b=e.to;
            if (r.back) std::swap(a,b);
            int end=v[b].rank,mid=(v[a].rank+end)/2;
            if (end-v[a].rank>=4 && mid%2) mid+=r.back?1:-1;
            for (int j=v[a].rank+1;j<=end;j++) {
                int t=b;
                if (j<end) {
                    if (v.size()>=2000) return false;
                    t=int(v.size());
                    v.emplace_back().rank=j;
                    if (j==mid && !e.label.empty()) { r.label=t; size(t,e.labelSize); }
                    else size(t,{});
                }
                int l=int(links.size());
                links.push_back({a,t});
                r.links.push_back(l);
                v[a].out.push_back(l);
                v[t].in.push_back(l);
                a=t;
            }
        }
        bands.resize(rows.size());
        for (auto& u:v) bands[u.rank]=std::max(bands[u.rank],u.h);
        return true;
    }
    int other(int k,bool up) const { return up?links[k].a:links[k].b; }
    double& port(int k,bool up) { return up?links[k].end:links[k].start; }
    Row& side(int i,bool up) { return up?v[i].in:v[i].out; }
    void number(const Row& row) {
        int p=0;
        for (int i:row) v[i].pos=p++;
    }
    int crossings() const {
        int total=0;
        for (auto& row:rows) {
            Row ends;
            for (int i:row) {
                auto n=ends.size();
                for (int k:v[i].out) {
                    int x=v[links[k].b].pos;
                    for (size_t j=0;j<n;j++) total+=ends[j]>x;
                    ends.push_back(x);
                }
            }
        }
        return total;
    }
    void orderRows() {
        Row seen(v.size());
        auto visit=[&](auto&& self,int i)->void {
            if (seen[i]++) return;
            rows[v[i].rank].push_back(i);
            for (int k:v[i].out) self(self,links[k].b);
        };
        for (int i=0;i<count;i++) if (v[i].in.empty()) visit(visit,i);
        for (auto& row:rows) number(row);
        auto best=rows;
        int score=crossings();
        std::vector<double> key(v.size());
        for (int pass=0;pass<12 && score;pass++) {
            bool up=pass%2==0;
            for (size_t j=1;j<rows.size();j++) {
                auto& row=rows[up?j:rows.size()-1-j];
                for (int i:row) {
                    auto& adj=side(i,up);
                    double sum=0;
                    for (int k:adj) sum+=v[other(k,up)].pos;
                    key[i]=adj.empty()?v[i].pos:sum/double(adj.size());
                }
                if (pass%4>=2) std::reverse(row.begin(),row.end());
                std::stable_sort(row.begin(),row.end(),[&](int a,int b){return key[a]<key[b];});
                number(row);
            }
            int s=crossings();
            if (s<score) { best=rows; score=s; }
        }
        rows=std::move(best);
        for (auto& row:rows) number(row);
        for (auto& e:links) {
            if (e.a>=count && e.b>=count) continue;
            for (int i:rows[v[e.a].rank]) if (i>=count) {
                int b=links[v[i].out.front()].b;
                if (b>=count && (v[e.a].pos-v[i].pos)*(v[e.b].pos-v[b].pos)<0) e.conflict=true;
            }
        }
    }
    double wanted(int i,int k,bool up,bool again) {
        int t=other(k,up);
        while (!bands[v[t].rank]) {
            k=side(t,up).front();
            t=other(k,up);
        }
        double target=v[t].x+port(k,!up)-v[i].x;
        double span=v[i].span;
        if (!span) return 0;
        if (again && std::abs(target)<=span/2) return target;
        double w=side(t,!up).size()>1?v[t].span:0;
        double middle=w?v[t].x-v[i].x:target;
        double low=std::max(-span/2,middle-w/2),high=std::min(span/2,middle+w/2);
        if (low<=high) return std::clamp(middle*span/(span+w),low,high);
        double lean=std::max(0.,span/2-40);
        return std::clamp(target,-lean,lean);
    }
    // Ordered attachment points. Pool adjacent violations of minimum pitch.
    void spread(int pass) {
        for (int i=0;i<count;i++) for (bool up:{false,true}) {
            auto& adj=side(i,up);
            if (adj.size()<2) continue;
            auto& u=v[i];
            if (!pass) std::stable_sort(adj.begin(),adj.end(),[&](int a,int b){
                return v[other(a,up)].pos<v[other(b,up)].pos;
            });
            double n=double(adj.size()-1),pitch=std::min(16.,u.span/n);
            struct Pool { double sum; int n; double mean() const { return sum/n; } };
            std::vector<Pool> groups;
            int j=0;
            for (int k:adj) {
                double dx=pass?wanted(i,k,up,pass>1):(j-n/2)*pitch;
                Pool p{dx-j++*pitch,1};
                while (!groups.empty() && groups.back().mean()>p.mean()) {
                    p.sum+=groups.back().sum;
                    p.n+=groups.back().n;
                    groups.pop_back();
                }
                groups.push_back(p);
            }
            j=0;
            for (auto p:groups) {
                double x=std::clamp(p.mean(),-u.span/2,std::max(-u.span/2,u.span/2-n*pitch));
                for (int m=0;m<p.n;m++,j++) port(adj[j],up)=x+j*pitch;
            }
        }
    }
    // Brandes-Kopf alignment, with each block offset by its ports.
    std::vector<double> compact(bool up,bool right) {
        Row root(v.size()),degree(v.size()),queue;
        std::iota(root.begin(),root.end(),0);
        std::vector<double> shift(v.size()),x(v.size());
        double sign=right?-1:1;
        for (size_t j=0;j<rows.size();j++) {
            auto& row=rows[up?j:rows.size()-1-j];
            int prev=-int(v.size())-1;
            for (size_t h=0;h<row.size();h++) {
                int i=row[right?row.size()-1-h:h];
                auto& adj=side(i,up);
                if (adj.empty()) continue;
                for (bool high:{right,!right}) {
                    int k=adj[(adj.size()-1+high)/2],w=other(k,up);
                    int pos=right?-v[w].pos:v[w].pos;
                    if (pos<=prev || links[k].conflict) continue;
                    root[i]=root[w];
                    shift[i]=shift[w]+port(k,!up)-port(k,up);
                    prev=pos;
                    break;
                }
            }
        }
        std::vector<std::vector<std::pair<int,double>>> constraints(v.size());
        for (auto& row:rows) for (size_t j=1;j<row.size();j++) {
            int a=row[j-1],b=row[j];
            if (right) std::swap(a,b);
            constraints[root[a]].emplace_back(root[b],v[a].room+v[b].room+sign*(shift[a]-shift[b]));
            ++degree[root[b]];
        }
        for (int i=0;i<int(v.size());i++) if (root[i]==i && !degree[i]) queue.push_back(i);
        for (size_t j=0;j<queue.size();j++) {
            int i=queue[j];
            for (auto [b,d]:constraints[i]) {
                x[b]=std::max(x[b],x[i]+d);
                if (!--degree[b]) queue.push_back(b);
            }
        }
        for (auto it=queue.rbegin();it!=queue.rend();++it) {
            double bound=INFINITY;
            for (auto [b,d]:constraints[*it]) bound=std::min(bound,x[b]-d);
            if (std::isfinite(bound)) x[*it]=bound;
        }
        for (size_t i=0;i<v.size();i++) shift[i]+=sign*x[root[i]];
        return shift;
    }
    void position() {
        spread(0);
        std::array<std::vector<double>,4> xs;
        double lo[4],hi[4];
        int best=0;
        for (int j=0;j<4;j++) {
            xs[j]=compact(j<2,j%2!=0);
            lo[j]=INFINITY; hi[j]=-INFINITY;
            for (size_t i=0;i<v.size();i++) {
                lo[j]=std::min(lo[j],xs[j][i]-v[i].w/2);
                hi[j]=std::max(hi[j],xs[j][i]+v[i].w/2);
            }
            if (hi[j]-lo[j]<hi[best]-lo[best]) best=j;
        }
        for (size_t i=0;i<v.size();i++) {
            std::array<double,4> x;
            for (int j=0;j<4;j++) x[j]=xs[j][i]+(j%2?hi[best]-hi[j]:lo[best]-lo[j]);
            std::sort(x.begin(),x.end());
            v[i].x=(x[1]+x[2])/2;
        }
        // Straighten a long edge only inside the free corridor shared by all its ranks.
        for (auto& r:routes) if (r.links.size()>1) {
            double left=-INFINITY,right=INFINITY;
            for (int k:r.links) {
                auto& u=v[links[k].b];
                if (links[k].b<count) break;
                if (!bands[u.rank]) continue;
                auto& row=rows[u.rank];
                if (u.pos) {
                    auto& a=v[row[u.pos-1]];
                    left=std::max(left,a.x+a.room+u.room-(a.w && u.w?0:8));
                }
                if (u.pos+1<int(row.size())) {
                    auto& b=v[row[u.pos+1]];
                    right=std::min(right,b.x-b.room-u.room+(b.w && u.w?0:8));
                }
            }
            if (left>right) continue;
            auto& a=links[r.links.front()];
            auto& b=links[r.links.back()];
            double x=v[a.b].x;
            double start=v[a.a].x+a.start,end=v[b.b].x+b.end;
            auto out=v[a.a].out.size(),in=v[b.b].in.size();
            if (out>in || (out==in && std::abs(end-x)<std::abs(start-x))) std::swap(start,end);
            x=(start<left || start>right) && end>=left && end<=right?end:start;
            for (int k:r.links) if (links[k].b>=count) v[links[k].b].x=std::clamp(x,left,right);
        }
        for (int j=1;j<=6;j++) spread(j);
    }
    double depth(int i,double dx) const {
        auto& u=v[i];
        switch (chart.nodes[i].shape) {
        case Shape::diamond: return u.h*(.5-std::abs(dx)/u.w);
        case Shape::stadium:
            if (!horizontal) return u.h/2;
            return (u.h-u.w)/2+std::sqrt(std::max(0.,u.w*u.w/4-dx*dx));
        case Shape::circle: return std::sqrt(std::max(0.,u.h*u.h/4-dx*dx));
        default: return u.h/2;
        }
    }
    void emit() {
        double left=INFINITY,right=-INFINITY,y=8;
        for (auto& row:rows) {
            double h=row.empty()?0:bands[v[row.front()].rank];
            double gap=48./step;
            for (int i:row) {
                auto& u=v[i];
                for (int k:u.out) {
                    auto& l=links[k];
                    double run=std::abs(u.x+l.start-v[l.b].x-l.end);
                    gap=std::max(gap,std::min(144./step,run*.125));
                }
                if (!h) continue;
                left=std::min(left,u.x-u.w/2);
                right=std::max(right,u.x+u.w/2);
            }
            for (int i:row) v[i].y=y+h/2;
            y+=h+gap;
        }
        double height=y-48./step+8,width=right-left+16;
        chart.size=horizontal?Point{height,width}:Point{width,height};
        auto map=[&](double x,double along) {
            x+=8-left;
            if (reverse) along=height-along;
            return horizontal?Point{along,x}:Point{x,along};
        };
        for (int i=0;i<count;i++) chart.nodes[i].center=map(v[i].x,v[i].y);
        for (size_t j=0;j<routes.size();j++) {
            auto& r=routes[j];
            auto& e=chart.edges[j];
            if (r.label>=0) {
                auto& u=v[r.label];
                e.labelCenter=map(u.x,u.y);
            }
            auto& a=links[r.links.front()];
            auto& b=links[r.links.back()];
            std::vector<Point> p{{v[a.a].x+a.start,v[a.a].y+depth(a.a,a.start)}};
            for (int k:r.links) if (links[k].b>=count) {
                auto& u=v[links[k].b];
                double h=bands[u.rank];
                if (!h) continue;
                p.push_back({u.x,u.y-h/2});
                if (h) p.push_back({u.x,u.y+h/2});
            }
            // Finish the bend before entering the target's band. Keep a
            // straight lead to a sloping face or a shorter node in the row.
            auto endpoint=[&](const Link& link,bool bottom) {
                int i=bottom?link.a:link.b;
                auto& u=v[i];
                double dx=bottom?link.start:link.end;
                double sign=bottom?1:-1;
                return Point{u.x+dx,u.y+sign*bands[u.rank]/2};
            };
            auto exit=endpoint(a,true),entry=endpoint(b,false);
            if (exit.y>p.front().y) p.insert(p.begin()+1,exit);
            Point endPoint{v[b.b].x+b.end,v[b.b].y-depth(b.b,b.end)};
            if (entry.y<endPoint.y) p.push_back(entry);
            p.push_back(endPoint);
            if (r.back) std::reverse(p.begin(),p.end());
            e.start=map(p.front().x,p.front().y);
            e.tip=map(p.back().x,p.back().y);
            if (e.arrow) {
                double sign=r.back?-1:1;
                p.back().y-=7*sign;
                while (p.size()>2 && sign*(p.back().y-p[p.size()-2].y)<0) p.erase(p.end()-2);
                auto prev=p[p.size()-2];
                if (prev.x!=p.back().x) {
                    auto end=p.back();
                    p.back().y-=sign*std::min(6.,std::abs(end.y-prev.y)/4);
                    p.push_back(end);
                }
            }
            for (size_t k=1;k<p.size();k++) {
                auto s=p[k-1],t=p[k];
                double along=t.y-s.y;
                double handle=along*std::clamp(4*std::abs(along)/std::max(1.,std::abs(t.x-s.x)),.25,.5);
                e.path.push_back({map(s.x,s.y+handle),map(t.x,t.y-handle),map(t.x,t.y)});
            }
        }
    }
};
}

std::optional<Chart> layout(Text source,const Measure& measure) {
    Parser p{};
    p.input=source;
    if (!p.parse()) return {};
    Layout graph(p);
    for (int i=0;i<graph.count;i++) {
        auto& n=p.chart.nodes[i];
        auto [w,h]=measure(n.label,false);
        if (!(w>0 && h>0)) return {};
        n.size={w+32,h+24};
        if (n.shape==Shape::diamond) n.size={w+16+1.6*(h+8),(w+16)/1.6+h+8};
        if (n.shape==Shape::circle) n.size.x=n.size.y=std::hypot(w,h)+24;
        if (n.shape==Shape::stadium) n.size.x=w+n.size.y;
        graph.size(i,n.size);
        auto& u=graph.v[i];
        u.span=u.w-16;
        if (n.shape==Shape::diamond || n.shape==Shape::circle) u.span=.6*u.w;
        if (n.shape==Shape::stadium) u.span=graph.horizontal?.6*u.w:u.w-u.h;
    }
    for (auto& e:p.chart.edges) if (!e.label.empty()) {
        auto [w,h]=measure(e.label,true);
        if (!(w>0 && h>0)) return {};
        e.labelSize={w+12,h+4};
    }
    if (!graph.rank()) return {};
    graph.orderRows();
    graph.position();
    graph.emit();
    return std::move(p.chart);
}
}
