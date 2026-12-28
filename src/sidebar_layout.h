#pragma once

#include <windows.h>
#include <commctrl.h>
#include <chrono>
#include <string>
#include <vector>

// Native handles identify rows until the next membership reconciliation.
// Geometry is in rows until the final conversion to viewport pixels.
class SidebarLayout {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    struct Row {
        HTREEITEM item;
        std::wstring label;
        int depth;
        bool hasChildren;
        bool expanded;
        bool pending = false;
        bool operator==(const Row&) const = default;
    };
    struct Placement {
        std::size_t index;
        double top, bottom;
        bool interactive;
    };
    struct Thumb {
        double top{}, size{};
    };

    bool matches(const std::vector<Row>& rows) const { return rows_==rows; }
    void reset(std::vector<Row> rows);
    void resize(int rowPixels, int pagePixels);
    void expand(HTREEITEM item, bool expanded, std::vector<Row> children, Time now, bool animate);
    void pending(HTREEITEM item, bool opening);
    void emptyFolder(HTREEITEM item);
    void wheel(double rows, Time now, bool animate);
    void jump(double offset);
    void reveal(HTREEITEM item);
    void advance(Time now);
    bool active() const { return moving_; }
    bool transitioning(HTREEITEM item) const;
    int rowPixels() const { return rowPixels_; }
    int pagePixels() const { return pagePixels_; }
    double offset() const { return offset_; }
    double maximum() const { return maximum_; }
    Thumb thumb() const;
    static constexpr std::size_t none = static_cast<std::size_t>(-1);
    std::size_t indexAt(double y) const;
    std::size_t size() const { return rows_.size(); }
    HTREEITEM itemAt(double y) const;
    const Row& row(std::size_t index) const { return rows_[index]; }
    const std::vector<Placement>& visible() const { return visible_; }

private:
    struct Fold {
        HTREEITEM item;
        std::size_t first{}, end{};
        double height{}, from{}, target{};
        bool closing{};
    };
    void retarget(Time now, bool animate, double duration);
    void settle();
    void layout();
    void place(std::size_t first, std::size_t end, double top, double clip, bool interactive);
    void updateRanges();

    std::vector<Row> rows_;
    std::vector<Fold> folds_;
    std::vector<Placement> visible_;
    int rowPixels_ = 1, pagePixels_ = 1;
    double offset_{}, maximum_{}, from_{}, target_{}, finalMaximum_{};
    double duration_{}, carry_{};
    Time started_{}, lastSample_{};
    bool moving_{};
    HTREEITEM pendingItem_{};
    double pendingDistance_{};
};
