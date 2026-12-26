#pragma once
#include "vault_tree.h"

class SidebarDrag {
    using Path=std::filesystem::path;
    using Clock=SidebarLayout::Clock;
    HWND surface,footer,preview{};
    Path root;
    POINT start;
    std::wstring label;
    bool folder;
    Clock::time_point last{},expandAt{};
    int rail;
    void showPreview();
    static LRESULT CALLBACK paint(HWND,UINT,WPARAM,LPARAM);
public:
    Path source,target;
    POINT pointer;
    bool active=false;
    std::vector<Path> opened;
    SidebarDrag(HWND view,HWND vault,const Path& base,const VaultTree::Node& node,POINT pt,int gutter)
        : surface(view),footer(vault),root(base),start(pt),label(node.label),folder(node.folder),
          rail(gutter),source(node.path),pointer(pt) {}
    SidebarDrag(const SidebarDrag&)=delete;
    ~SidebarDrag();
    void move(POINT pt,const SidebarLayout& layout,const VaultTree::Node* row,Clock::time_point now);
    bool scroll(SidebarLayout& layout,Clock::time_point now);
    bool shouldExpand(const VaultTree::Node* row,Clock::time_point now);
};
