#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace ui {
// Segoe MDL2 Assets, available on Windows 10 and 11.
enum class Symbol : wchar_t {
    none=0, pin=0xE718, unpin=0xE77A, newNote=0xE70F, newFolder=0xE8F4, folder=0xE8B7, tab=0xE8A7,
    rename=0xE8AC, move=0xE8DE, search=0xE721, copy=0xE8C8, link=0xE71B,
    external=0xE8A7, remove=0xE74D, cut=0xE8C6, paste=0xE77F, select=0xE8B3,
    undo=0xE7A7, redo=0xE7A6, format=0xE8D2, bold=0xE8DD, italic=0xE8DB,
    highlight=0xE7E6, code=0xE943, insert=0xE710, table=0xE80A, list=0xEA37,
    picture=0xEB9F, check=0xE73E, close=0xE711, up=0xE74A, down=0xE74B,
    left=0xE72B, right=0xE72A, alignLeft=0xE8E4, center=0xE8E3, alignRight=0xE8E2
};

struct Menu {
    struct Item {
        UINT id;
        std::wstring label;
        Symbol icon;
        bool enabled,checked,danger;
        std::vector<Item> children;
    };
    std::vector<Item> items;
    void add(UINT id,std::wstring label,Symbol icon,bool enabled=true,bool checked=false,bool danger=false);
    void group(std::wstring label,Symbol icon,Menu children);
    void divider();
    UINT show(HWND owner,POINT screen);
};
}
