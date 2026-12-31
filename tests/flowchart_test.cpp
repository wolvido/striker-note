#include "../core/flowchart.h"
#include <cstdlib>
#include <iostream>
using namespace striker::flow;
void check(bool ok,const char* message) {
    if (!ok) { std::cerr<<message<<"\n"; std::exit(1); }
}
int main() {
    auto measure=[](auto s,bool edge){ return Point{8.*s.size(),edge?18.:22.}; };
    auto chart=layout(u"flowchart TD\r\n A[Open note] --> B{Changed?}\nB -->|Yes| C[Save]\nB -->|No| D[Close]\nC --> D\nC -->|Retry| B",measure);
    check(chart && chart->edges.size()==5 && chart->nodes.size()==4,"Retry diagram");
    auto& e=chart->edges;
    auto& n=chart->nodes;
    check(e[1].labelCenter.x+e[1].labelSize.x/2 < e[4].labelCenter.x-e[4].labelSize.x/2,"Separate return lane");
    check(e[2].labelCenter.x-e[2].labelSize.x/2 > n[2].center.x+n[2].size.x/2,"No bypasses Save");
    check(e[4].tip.y<e[4].start.y && e[4].tip.y>n[1].center.y,"Retry points to decision");
    check(e[3].path.size()==2,"No bend at an empty intermediate rank");
    auto pills=layout(u"graph LR; A([Start]) --> B([Check]) --> A",measure);
    check(pills && pills->edges[0].start.y!=pills->edges[1].tip.y,"Separate ports on rounded ends");
    for (auto dir:{u"TB",u"BT",u"LR",u"RL"}) {
        auto c=layout(std::u16string(u"graph ")+dir+u"; A --> B --> A",measure);
        check(c && c->edges.size()==2,"Cycle");
        auto a=c->nodes[0].center,b=c->nodes[1].center;
        check(dir[0]==u'T'?a.y<b.y:dir[0]==u'B'?a.y>b.y:dir[0]==u'L'?a.x<b.x:a.x>b.x,"Direction");
        check(c->edges[0].start.x!=c->edges[1].tip.x || c->edges[0].start.y!=c->edges[1].tip.y,"Distinct ports");
    }
    check(layout(u"graph LR; A((a)) -- go --> B([b]) --- C(\"c\")",measure).has_value(),"Shapes and inline label");
    auto mixed=layout(u"flowchart TD\nA --> B[\"Research & Development\"]\nB -.->|later| C\nB -.- D",measure);
    check(mixed && mixed->nodes[1].label==u"Research & Development" && mixed->edges.size()==3 &&
          !mixed->edges[0].dotted && mixed->edges[1].dotted && mixed->edges[1].arrow &&
          mixed->edges[1].label==u"later" && mixed->edges[2].dotted && !mixed->edges[2].arrow,
          "Mixed solid and dotted links preserve labels and arrowheads");
    for (auto bad:{u"graph TD; A -->",u"graph TD; A --> A",u"graph TD; subgraph X; A; end",
                   u"sequenceDiagram\nAlice->>Bob: Hello",u"graph TD; A --> B:::red",u"graph TD; A[&amp;]"})
        check(!layout(bad,measure),"Unsupported syntax falls back");
}
