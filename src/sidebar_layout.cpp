#include "sidebar_layout.h"

#include <algorithm>
#include <cmath>
#include <iterator>

void SidebarLayout::reset(std::vector<Row> rows) {
    rows_ = std::move(rows);
    folds_.clear();
    pendingItem_ = nullptr;
    pendingDistance_ = 0;
    moving_ = false;
    updateRanges();
    layout();
    target_ = offset_;
}

void SidebarLayout::resize(int rowPixels, int pagePixels) {
    if (rowPixels <= 0 || pagePixels <= 0 ||
        (rowPixels_ == rowPixels && pagePixels_ == pagePixels)) return;
    rowPixels_ = rowPixels;
    pagePixels_ = pagePixels;
    updateRanges();
    layout();
    if (!moving_) target_ = offset_;
}

bool SidebarLayout::transitioning(HTREEITEM item) const {
    return std::ranges::find(folds_, item, &Fold::item) != folds_.end();
}

void SidebarLayout::pending(HTREEITEM item, bool opening) {
    const auto row = std::ranges::find(rows_, item, &Row::item);
    if (row != rows_.end()) row->pending = opening;
    if (opening || item == pendingItem_) {
        pendingItem_ = opening ? item : nullptr;
        pendingDistance_ = 0;
    }
}

void SidebarLayout::emptyFolder(HTREEITEM item) {
    pending(item, false);
    const auto row = std::ranges::find(rows_, item, &Row::item);
    if (row != rows_.end()) row->hasChildren = false;
}

void SidebarLayout::expand(HTREEITEM item, bool expanded, std::vector<Row> children,
                           Time now, bool animate) {
    const auto parent = std::ranges::find(rows_, item, &Row::item);
    if (parent == rows_.end() || parent->expanded == expanded) return;
    parent->expanded = expanded;
    parent->pending = false;
    auto fold = std::ranges::find(folds_, item, &Fold::item);
    if (fold == folds_.end()) {
        const auto first = static_cast<std::size_t>(parent - rows_.begin()) + 1;
        if (expanded) {
            rows_.insert(rows_.begin() + first, std::make_move_iterator(children.begin()),
                         std::make_move_iterator(children.end()));
        }
        folds_.push_back({item});
        fold = folds_.end() - 1;
        fold->height = expanded ? 0 : -1; // Resolve the current subtree height below.
    }
    fold->closing = !expanded;
    updateRanges();
    if (item == pendingItem_) {
        if (expanded) target_ = std::clamp(target_ + pendingDistance_, 0.0, finalMaximum_);
        pending(item, false);
    }
    retarget(now, animate, 140);
}

// Only structural changes scan the branch. Fold intervals are nested or disjoint.
// A parent accounts for the displayed size of each direct animated descendant.
void SidebarLayout::updateRanges() {
    for (auto& fold : folds_) {
        auto parent = std::ranges::find(rows_, fold.item, &Row::item);
        fold.first = static_cast<std::size_t>(parent - rows_.begin()) + 1;
        fold.end = fold.first;
        while (fold.end < rows_.size() && rows_[fold.end].depth > parent->depth) ++fold.end;
    }
    std::ranges::sort(folds_, {}, &Fold::first);
    for (auto it = folds_.rbegin(); it != folds_.rend(); ++it) {
        double current = static_cast<double>(it->end - it->first);
        double final = current;
        auto next = it->first;
        for (const auto& child : folds_) {
            if (child.first <= next || child.first > it->end) continue;
            current += child.height - (child.end - child.first);
            final += child.target - (child.end - child.first);
            next = child.end;
        }
        if (it->height < 0) it->height = current;
        it->target = it->closing ? 0 : final;
    }
    double count = static_cast<double>(rows_.size());
    std::size_t next = 0;
    for (const auto& fold : folds_) {
        if (fold.first <= next) continue;
        count += fold.target - (fold.end - fold.first);
        next = fold.end;
    }
    finalMaximum_ = std::max(0.0, count - double(pagePixels_) / rowPixels_);
    target_ = std::clamp(target_, 0.0, finalMaximum_);
}

void SidebarLayout::wheel(double rows, Time now, bool animate) {
    if (!rows) return;
    if (rows < 0) pendingDistance_ = 0;
    const double desired = target_ + pendingDistance_ + rows;
    const double next = std::clamp(desired, 0.0, finalMaximum_);
    pendingDistance_ = pendingItem_ ? std::max(0.0, desired - next) : 0;
    if (next == target_) return;
    const bool continuing = (target_ - offset_) * rows > 0;
    target_ = next;
    retarget(now, animate, continuing ? 165 : 205);
}

void SidebarLayout::retarget(Time now, bool animate, double duration) {
    // Use the same interpolation for content growth and viewport travel.
    // When both are linear in progress, a row cannot overshoot its destination.
    // Retarget from the time the displayed positions were sampled. A new
    // event between frames must not throw away that fraction of a frame.
    bool continuing = (target_ - offset_) * (offset_ - from_) > 0;
    for (const auto& fold : folds_)
        continuing |= (fold.target - fold.height) * (fold.height - fold.from) > 0;
    carry_ = moving_ && continuing ? 1.5 : 0.0;
    started_ = moving_ ? std::max(started_, lastSample_) : now;
    duration_ = duration;
    from_ = offset_;
    moving_ = target_ != offset_;
    for (auto& fold : folds_) {
        fold.from = fold.height;
        moving_ |= fold.from != fold.target;
    }
    if (!animate || !moving_) settle();
    layout();
}

void SidebarLayout::advance(Time now) {
    if (!moving_) return;
    lastSample_ = now;
    const double t = std::clamp(std::chrono::duration<double, std::milli>(now - started_).count()
                                / duration_, 0.0, 1.0);
    if (t >= 1) {
        settle();
    } else {
        const double p = t * t * (3 - 2 * t) + carry_ * t * (1 - t) * (1 - t);
        offset_ = std::lerp(from_, target_, p);
        const double page = double(pagePixels_) / rowPixels_;
        for (auto& fold : folds_) {
            // Compress very long offscreen runs so opening a large folder
            // still reveals the first screenful over several frames.
            if (std::max(fold.from, fold.target) > page) {
                const auto ratio = [page](double h) { return h / (page + h); };
                const double h = std::lerp(ratio(fold.from), ratio(fold.target), p);
                fold.height = page * h / (1 - h);
            } else {
                fold.height = std::lerp(fold.from, fold.target, p);
            }
        }
    }
    layout();
}

void SidebarLayout::settle() {
    // Erase disjoint closed ranges from back to front. A closed parent
    // already contains all its descendants, including other closing rows.
    std::size_t next = 0;
    for (auto& fold : folds_) {
        if (!fold.closing) continue;
        if (fold.first <= next) fold.closing = false;
        else next = fold.end;
    }
    for (auto it = folds_.rbegin(); it != folds_.rend(); ++it)
        if (it->closing) rows_.erase(rows_.begin() + it->first, rows_.begin() + it->end);
    folds_.clear();
    offset_ = target_;
    moving_ = false;
}

void SidebarLayout::jump(double offset) {
    pendingDistance_ = 0;
    offset_ = std::clamp(offset, 0.0, maximum_);
    from_ = target_ = std::min(offset_, finalMaximum_);
    if (folds_.empty()) moving_ = false;
    layout();
}

void SidebarLayout::reveal(HTREEITEM item) {
    if (!item) return;
    for (const auto& pos : visible_) {
        if (rows_[pos.index].item != item) continue;
        if (pos.top < 0) jump(offset_ + pos.top / rowPixels_);
        else if (pos.top + rowPixels_ > pagePixels_)
            jump(offset_ + (pos.top + rowPixels_ - pagePixels_) / rowPixels_);
        return;
    }
    settle();
    layout();
    const auto found = std::ranges::find(rows_, item, &Row::item);
    if (found == rows_.end()) return;
    const double index = static_cast<double>(found - rows_.begin());
    jump(index < offset_ ? index : index + 1 - double(pagePixels_) / rowPixels_);
}

void SidebarLayout::layout() {
    double height = static_cast<double>(rows_.size());
    std::size_t next = 0;
    for (const auto& fold : folds_) {
        if (fold.first <= next) continue;
        height += fold.height - (fold.end - fold.first);
        next = fold.end;
    }
    const double page = double(pagePixels_) / rowPixels_;
    maximum_ = std::max(0.0, height - page);
    offset_ = std::clamp(offset_, 0.0, maximum_);
    visible_.clear();
    place(0, rows_.size(), -offset_, page, true);
}

void SidebarLayout::place(std::size_t first, std::size_t end, double top, double clip, bool interactive) {
    if (clip <= 0 || top >= clip) return;
    const auto run = [&](std::size_t until) {
        const auto skip = static_cast<std::size_t>(std::max(0.0, -top));
        for (auto index = first + skip; index < until; ++index) {
            const double y = top + (index - first);
            if (y >= clip) break;
            visible_.push_back({index, y * rowPixels_, std::min(y + 1, clip) * rowPixels_, interactive});
        }
        top += until - first;
    };
    for (const auto& fold : folds_) {
        if (fold.first <= first || fold.first > end) continue;
        run(fold.first);
        place(fold.first, fold.end, top, std::min(clip, top + fold.height), interactive && !fold.closing);
        top += fold.height;
        first = fold.end;
        if (top >= clip) return;
    }
    run(end);
}

HTREEITEM SidebarLayout::itemAt(double y) const {
    const auto index=indexAt(y);
    return index==none ? nullptr : rows_[index].item;
}

std::size_t SidebarLayout::indexAt(double y) const {
    for (const auto& pos : visible_)
        if (y >= pos.top && y < pos.bottom && pos.interactive) return pos.index;
    return none;
}

SidebarLayout::Thumb SidebarLayout::thumb() const {
    if (maximum_ <= 0) return {};
    const double size = std::clamp(pagePixels_ / (1 + maximum_ * rowPixels_ / pagePixels_),
                                   std::min(24.0, double(pagePixels_)), double(pagePixels_));
    return {offset_ / maximum_ * (pagePixels_ - size), size};
}
