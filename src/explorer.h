#pragma once
#include <windows.h>
#include <filesystem>
#include <optional>
#include <string>

namespace explorer {
enum Action { open=1, createNote, createFolder, duplicate, move, renameItem, recycle, search,
              copyAbsolute, copyRelative, copyLink, copyUri, reveal, external, toggle };
int menu(HWND owner,POINT pt,bool root,bool folder,bool expanded);
std::optional<std::wstring> prompt(HWND owner,std::wstring initial,bool folder,bool creating);
bool copy(HWND owner,int action,const std::filesystem::path& file,const std::filesystem::path& vault);
bool trash(HWND owner,const std::filesystem::path& file);
bool valid(const std::filesystem::path& path,const std::filesystem::path& root);
}
