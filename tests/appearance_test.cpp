#include "appearance.h"
#include <objbase.h>
#include <iostream>
#include <stdexcept>

void expect(bool ok,const char* what) {
    if(!ok) throw std::runtime_error(what);
}

int main() try {
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 1;
    Appearance original;
    original.load(LR"([
        {"name":"Broken","base":"light","colors":{"text":"red"}},
        {"name":"Invisible","base":"dark","colors":{"text":"#1E2020"}},
        {"name":"Lake","base":"dark","colors":{"accent":"#80DEEA","background":"#111628"}},
        {"name":"Cotton","base":"light","colors":{"sidebar":"#DDEEFF"}}
    ])",L"Cotton",L"Lake",true);
    expect(ui::colors().accent==RGB(128,222,234),"Custom accent");
    expect(ui::colors().paper==RGB(17,22,40),"Custom paper");
    auto json=original.saved();
    expect(json.find(L"Broken")==json.npos && json.find(L"Invisible")==json.npos,"Invalid theme accepted");
    Appearance restored;
    restored.load(json,original.preferred(false),original.preferred(true),false);
    expect(ui::colors().sidebar==RGB(221,238,255),"Light preference");
    restored.toggle();
    expect(ui::colors().paper==RGB(17,22,40),"Dark preference");
    expect(ui::colors().link==RGB(118,199,183),"Inherited link");
    restored.load(L"bad JSON",L"missing",L"missing",false);
    expect(restored.preferred(false)==L"Striker Light","Missing light fallback");
    restored.toggle();
    expect(restored.preferred(true)==L"Striker Dark","Missing dark fallback");
    CoUninitialize();
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what();
    return 1;
}
