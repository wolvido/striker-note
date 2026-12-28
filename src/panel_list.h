#pragma once
#include "sidebar_view.h"
#include <optional>

// Selection, hit testing and scrolling share one fractional viewport. Owners
// supply row content and actions; only the application schedules frames.
class PanelList {
public:
    using Wheel = std::function<bool(SidebarLayout&, HWND, WPARAM)>;
    HWND create(HWND parent, HINSTANCE instance, UINT id, const wchar_t* name, int height, Wheel wheel);
    void reset(std::vector<SidebarLayout::Row> rows, size_t selected=0, bool preserveOffset=false);
    void rowHeight(int dip);
    bool active() const { return rows_.active(); }
    void advance(SidebarLayout::Time now);
    size_t selected() const { return selected_; }
    bool navigate(WPARAM key);
    bool matches(const std::vector<SidebarLayout::Row>& rows) const { return rows_.matches(rows); }
    std::function<void()> changed, activate, blur;
    std::function<void(size_t,SidebarView::RowState&)> describe;
    std::wstring empty;
    bool singleClick=false;
private:
    void select(size_t index);
    void resize();
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
    LRESULT message(UINT,WPARAM,LPARAM);
    HWND hwnd_{};
    std::wstring name_;
    SidebarLayout rows_;
    SidebarView view_;
    size_t selected_=SidebarLayout::none;
    std::optional<double> grip_;
    Wheel wheel_;
    int dip_=0, rail_=0;
};
