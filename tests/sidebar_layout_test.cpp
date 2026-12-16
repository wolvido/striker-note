#include "sidebar_layout.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace std::chrono_literals;
using Rows = std::vector<SidebarLayout::Row>;
constexpr SidebarLayout::Time start{};

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

HTREEITEM id(int n) {
    return reinterpret_cast<HTREEITEM>(static_cast<UINT_PTR>(n + 1));
}

Rows rows(int first, int count, int depth = 0) {
    Rows result;
    for (int i = 0; i < count; ++i)
        result.push_back({id(first + i), L"", depth, depth == 0 || (depth == 1 && i < 6), false});
    return result;
}

SidebarLayout fixture(int count = 90) {
    SidebarLayout view;
    view.resize(38, 916);
    view.reset(rows(0, count));
    return view;
}

double label(const SidebarLayout& view, int n) {
    for (const auto& pos : view.visible())
        if (view.row(pos.index).item == id(n)) return pos.top + 4;
    throw std::runtime_error("Missing label");
}

void geometry(const SidebarLayout& view) {
    double edge = 0;
    for (const auto& pos : view.visible()) {
        check(pos.top <= edge + .001 && (edge == 0 || pos.top >= edge - .001), "Gap or overlap");
        check(pos.bottom <= view.pagePixels() + .001 && pos.bottom > pos.top, "Invalid clip");
        const double middle = (std::max(0., pos.top) + pos.bottom) / 2;
        check(view.itemAt(middle) == (pos.interactive ? view.row(pos.index).item : nullptr), "Wrong hit");
        edge = pos.bottom;
    }
    const auto thumb = view.thumb();
    check(view.offset() >= 0 && view.offset() <= view.maximum(), "Offset out of range");
    check(thumb.top >= 0 && thumb.top + thumb.size <= view.pagePixels() + .001, "Thumb out of range");
}

void overlap(int count, int delay, bool up) {
    auto view = fixture(count);
    if (up) view.jump(3);
    view.expand(id(9), true, rows(100, 9, 1), start, true);
    for (int t = 0; t < delay; t += 5) view.advance(start + t * 1ms);
    view.wheel(up ? -3 : 3, start + delay * 1ms, true);
    const double end = up ? 726 : 612;
    double distance = std::abs(label(view, 10) - end);
    for (int t = delay; t <= delay + 220; t += 5) {
        view.advance(start + t * 1ms);
        geometry(view);
        const double next = std::abs(label(view, 10) - end);
        check(next <= distance + .001, "Row reversed after wheel input");
        distance = next;
    }
    check(!view.active() && distance < .001, "Wrong lower label");
    check(std::abs(label(view, 6) - (up ? 232 : 118)) < .001, "Lost wheel distance");
}

void nested() {
    auto view = fixture();
    view.expand(id(9), true, rows(100, 9, 1), start, true);
    view.advance(start + 60ms);
    const auto before = label(view, 10);
    view.expand(id(100), true, rows(200, 1, 2), start + 75ms, true);
    check(label(view, 10) == before, "Parent snapped on child click");
    view.advance(start + 76ms);
    check(label(view, 10) > before + 5 && label(view, 10) < 726, "Parent paused or finished early");
    for (int t = 76; t <= 220; ++t) {
        view.advance(start + t * 1ms);
        geometry(view);
    }
    check(label(view, 10) == 764, "Nested height incorrect");
    view.expand(id(100), false, {}, start + 230ms, true);
    view.advance(start + 265ms);
    check(!view.itemAt(11 * 38 + 1), "Closing child allowed click-through");
    view.expand(id(9), false, {}, start + 270ms, true);
    view.expand(id(11), true, rows(300, 2, 1), start + 271ms, true);
    view.advance(start + 500ms);
    geometry(view);
    check(label(view, 10) == 384 && label(view, 12) == 536, "Sibling range corrupted");
}

void interruptions() {
    auto view = fixture(23);
    view.pending(id(9), true);
    view.wheel(3, start, true);
    view.expand(id(9), true, rows(100, 9, 1), start + 50ms, false);
    check(!view.active() && view.offset() == 3, "Lost input during loading");
    view.jump(100);
    check(view.offset() == view.maximum(), "Bottom clamp");
    view.expand(id(9), false, {}, start + 60ms, false);
    check(view.offset() == 0 && view.maximum() == 0, "Collapse left blank space");
    view.pending(id(9), true);
    view.wheel(3, start + 70ms, true);
    view.pending(id(9), false);
    for (int i = 0; i < 24; ++i) {
        const auto now = start + 100ms + 35ms * i;
        view.expand(id(9), i % 2 == 0, view.transitioning(id(9)) ? Rows{} : rows(100, 9, 1), now, true);
        view.advance(now + 30ms);
        geometry(view);
        check(view.offset() == 0, "Stale pending input replayed");
    }
    view.advance(start + 2s);
    check(!view.active() && label(view, 10) == 384, "Rapid reversal failed");
    view.expand(id(9), true, rows(100, 1000, 1), start + 3s, false);
    view.wheel(.125, start + 4s, true);
    view.advance(start + 5s);
    check(view.offset() == .125, "Fractional wheel ignored");
    view.reveal(id(1099));
    check(view.visible().size() <= 26 && label(view, 1099) <= 883, "Reveal or culling failed");
    geometry(view);
}
}

int main() try {
    for (int delay : {0, 30, 60, 100, 200}) {
        overlap(23, delay, false);
        overlap(90, delay, false);
        overlap(90, delay, true);
    }
    nested();
    interruptions();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
