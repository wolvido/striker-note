#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <functional>
#include <optional>

namespace ui {
void notice(HWND owner,std::wstring message);
bool confirm(HWND owner,std::wstring title,std::wstring message,std::wstring action,bool destructive=false);
std::optional<std::wstring> askName(HWND owner,std::wstring title,std::wstring value,std::wstring action,
    std::function<std::wstring(const std::wstring&)> validate);
int chooseFolder(HWND owner,std::wstring title,std::vector<std::wstring> folders);
}
