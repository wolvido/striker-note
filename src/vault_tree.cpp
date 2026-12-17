#include "vault_tree.h"
#include "vault_paths.h"

#include <algorithm>
#include <utility>

namespace fs = std::filesystem;

namespace {
int CALLBACK compareItems(LPARAM a, LPARAM b, LPARAM) {
    const auto& left = *reinterpret_cast<VaultTree::Node*>(a);
    const auto& right = *reinterpret_cast<VaultTree::Node*>(b);
    if (left.folder != right.folder) return left.folder ? -1 : 1;
    return _wcsicmp(left.path.c_str(), right.path.c_str());
}
}

void VaultTree::reset(HWND tree) {
    tree_ = tree;
    TreeView_DeleteAllItems(tree_);
    nodes_.clear();
    queue_.clear();
    inserting_.reset();
    snapshot_.reset();
}

void VaultTree::deleted(Node& node) {
    nodes_.erase(nodes_.find(node.path));
}

HTREEITEM VaultTree::find(const fs::path& path) const {
    if (path.empty()) return nullptr;
    if (const auto i = nodes_.find(path); i != nodes_.end()) return i->second.item;
    for (const auto& [key, node] : nodes_)
        if (samePath(key, path)) return node.item;
    return nullptr;
}

void VaultTree::queue(Node& node) {
    if (node.queued) return;
    const auto listing = snapshot_->listing(node.path);
    if (!listing || listing == node.applied) return;
    node.queued = true;
    queue_.push_back(node.path);
}

void VaultTree::accept(VaultRevision snapshot, SidebarLayout& sidebar) {
    snapshot_ = std::move(snapshot);
    auto& root = nodes_[snapshot_->root];
    root.path = snapshot_->root;
    root.item = TVI_ROOT;
    queue(root);
    for (auto& [path, node] : nodes_) {
        if (!node.folder || (!node.applied && !node.requested)) continue;
        if (snapshot_->partial && node.requested && !snapshot_->listing(path)) {
            node.requested = false;
            sidebar.pending(node.item, false);
        } else queue(node);
    }
}

bool VaultTree::deferExpansion(Node& node, SidebarLayout& sidebar) {
    if (node.applied) return false;
    node.requested = !node.requested;
    sidebar.pending(node.item, node.requested);
    if (node.requested) queue(node);
    return true;
}

void VaultTree::cancelDescendants(HTREEITEM item, SidebarLayout& sidebar) {
    for (auto& [path, node] : nodes_) {
        if (!node.requested) continue;
        for (auto p = TreeView_GetParent(tree_, node.item); p; p = TreeView_GetParent(tree_, p)) {
            if (p != item) continue;
            node.requested = false;
            sidebar.pending(node.item, false);
            break;
        }
    }
}

void VaultTree::insert(Node& parent, const VaultSnapshot::Entry& entry) {
    const auto [it, added] = nodes_.try_emplace(entry.path);
    if (!added) return;
    auto& node = it->second;
    node.path = entry.path;
    node.folder = entry.folder;
    node.label = (entry.folder ? entry.path.filename() : entry.path.stem()).wstring();
    TVINSERTSTRUCTW data{};
    data.hParent = parent.item;
    data.hInsertAfter = TVI_FIRST;
    data.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN;
    data.item.pszText = node.label.data();
    data.item.lParam = reinterpret_cast<LPARAM>(&node);
    data.item.cChildren = node.folder;
    node.item = TreeView_InsertItem(tree_, &data);
    if (!node.item) nodes_.erase(it);
}

VaultTree::Change VaultTree::step(SidebarLayout& sidebar) {
    const auto it = nodes_.find(queue_.front());
    if (it == nodes_.end() || !it->second.queued) {
        queue_.pop_front();
        return Change::pending;
    }
    auto& parent = it->second;
    if (!inserting_) {
        inserting_ = snapshot_->listing(parent.path);
        if (!inserting_ || inserting_ == parent.applied) {
            parent.queued = false;
            queue_.pop_front();
            return Change::pending;
        }
        remaining_ = inserting_->size();
    }
    // Keep stable sibling handles. Add in reverse order in bounded idle slices.
    // Remove stale items only at the end, when visible rows can be replaced.
    const auto until = SidebarLayout::Clock::now() + std::chrono::milliseconds(3);
    const bool redraw = (GetWindowLongPtrW(tree_, GWL_STYLE) & WS_VISIBLE) != 0;
    if (redraw) SendMessageW(tree_, WM_SETREDRAW, FALSE, 0);
    while (remaining_) {
        insert(parent, (*inserting_)[--remaining_]);
        if (SidebarLayout::Clock::now() >= until) break;
    }
    const bool initial = !parent.applied;
    if (!remaining_ && !initial) {
        for (const auto& old : *parent.applied) {
            const auto match = std::ranges::lower_bound(*inserting_, old, VaultSnapshot::less);
            if (match != inserting_->end() && *match == old) continue;
            if (const auto stale = nodes_.find(old.path); stale != nodes_.end()) {
                if (TreeView_GetSelection(tree_) == stale->second.item) TreeView_SelectItem(tree_, nullptr);
                TreeView_DeleteItem(tree_, stale->second.item);
            }
            const VaultSnapshot::Entry replacement{old.path, !old.folder};
            if (std::ranges::binary_search(*inserting_, replacement, VaultSnapshot::less))
                insert(parent, replacement);
        }
        TVSORTCB order{parent.item, compareItems, 0};
        TreeView_SortChildrenCB(tree_, &order, FALSE);
    }
    if (redraw) SendMessageW(tree_, WM_SETREDRAW, TRUE, 0);
    if (remaining_) return Change::pending;
    parent.applied = std::move(inserting_);
    parent.queued = false;
    queue_.pop_front();
    queue(parent); // A newer revision may have arrived between slices.
    if (parent.item == TVI_ROOT) return initial ? Change::initial : Change::refresh;

    TVITEMW item{};
    item.mask = TVIF_CHILDREN;
    item.hItem = parent.item;
    item.cChildren = !parent.applied->empty();
    TreeView_SetItem(tree_, &item);
    if (std::exchange(parent.requested, false) && item.cChildren)
        TreeView_Expand(tree_, parent.item, TVE_EXPAND);
    sidebar.pending(parent.item, false);
    if (!item.cChildren) sidebar.emptyFolder(parent.item);
    return initial ? Change::expanded : Change::refresh;
}
