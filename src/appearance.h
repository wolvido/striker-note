#pragma once
#include "ui.h"
#include <string>
#include <vector>

class Appearance {
public:
    static constexpr UINT pageId=147, first=700, buttons=19;
    void load(const std::wstring& custom,const std::wstring& light,const std::wstring& dark,bool night);
    void create(HWND window);
    void layout(int x,int y,int width,int height,bool visible,UINT dpi);
    void draw(const DRAWITEMSTRUCT& item,HFONT font,UINT dpi) const;
    void click(UINT id);
    void toggle();
    void focus() const;
    void cancel();
    std::wstring saved() const;
    const std::wstring& preferred(bool dark) const {return themes[prefs[dark]].name;}
private:
    struct Theme { std::wstring name; ui::Palette colors; };
    std::vector<Theme> themes;
    size_t prefs[2]{1,0},active=0,page=0;
    HWND owner{},controls[buttons]{};
    bool editing=false;
    ui::Palette draft{};
    void select(size_t index);
    void saveCopy(ui::Palette palette,std::wstring name);
    std::wstring validate(const std::wstring& name) const;
};
