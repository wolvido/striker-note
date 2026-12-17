#pragma once

#include "sidebar_layout.h"
#include "vault_catalog.h"

#include <deque>

// Only materialize branches the user has visited. Native items provide keyboard
// navigation. The catalog decides membership, even when a branch is collapsed.
class VaultTree {
public:
    struct Node {
        std::filesystem::path path;
        HTREEITEM item{};
        std::wstring label;
        bool folder{}, requested{}, queued{};
        VaultSnapshot::Listing applied;
    };
    void reset(HWND tree);
    void accept(VaultRevision snapshot, SidebarLayout& sidebar);
    HTREEITEM find(const std::filesystem::path& path) const;
    bool deferExpansion(Node& node, SidebarLayout& sidebar);
    void cancelDescendants(HTREEITEM item, SidebarLayout& sidebar);
    void deleted(Node& node);
    bool busy() const { return !queue_.empty(); }
    enum class Change { pending, expanded, refresh, initial };
    Change step(SidebarLayout& sidebar);
private:
    void queue(Node& node);
    void insert(Node& parent, const VaultSnapshot::Entry& entry);
    HWND tree_{};
    VaultRevision snapshot_;
    std::map<std::filesystem::path, Node> nodes_;
    std::deque<std::filesystem::path> queue_;
    VaultSnapshot::Listing inserting_;
    std::size_t remaining_{};
};
