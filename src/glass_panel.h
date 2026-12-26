#pragma once
#include "glass.h"
#include <commctrl.h>
#include <string>

class GlassPanel {
    HWND root{}, buttons[6]{}, sliders[6]{}, labels[6]{}, values[6]{}, headings[3]{};
    static LRESULT CALLBACK track(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
public:
    static constexpr UINT page=715, first=720, slider=730;
    void create(HWND window,HINSTANCE instance);
    void layout(int x,int y,int width,int height,bool show,HFONT font,HFONT bold);
    void focus(){SetFocus(buttons[int(glass::settings().material)]);}
    void click(UINT id);
    bool scroll(HWND control);
    bool selected(UINT id) const;
    std::wstring save() const;
    void load(const std::wstring& data);
};
