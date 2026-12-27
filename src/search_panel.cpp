#include "search_panel.h"
#include "ui.h"

#include <windowsx.h>
#include <commctrl.h>
#include <algorithm>

namespace {
constexpr wchar_t panelClass[] = L"StrikerNote.Search";
constexpr UINT_PTR queryTimer = 1;
}

bool SearchPanel::attach(HWND owner, HINSTANCE instance,
    std::function<void(std::wstring)> search, std::function<void(SearchHit)> open,
    std::function<void()> close) {
    search_ = std::move(search);
    open_ = std::move(open);
    close_ = std::move(close);
    WNDCLASSW type{};
    type.lpfnWndProc = windowProc;
    type.hInstance = instance;
    type.lpszClassName = panelClass;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    panel_ = CreateWindowExW(WS_EX_CONTROLPARENT, panelClass, L"Find a note",
        WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0, owner, nullptr, instance, this);
    if (!panel_) return false;
    const auto child = [&](const wchar_t* cls, DWORD style) {
        return CreateWindowExW(0, cls, L"", WS_CHILD | WS_CLIPSIBLINGS | style,
            0, 0, 0, 0, panel_, nullptr, instance, nullptr);
    };
    input_ = child(L"EDIT", WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL);
    list_ = child(L"LISTBOX", WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
                            LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_NOTIFY);
    heading_ = child(L"STATIC", SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS | SS_NOPREFIX);
    empty_ = child(L"STATIC", SS_LEFT | SS_NOPREFIX);
    if (!input_ || !list_ || !heading_ || !empty_ ||
        !rail_.attach(panel_, instance) || !listRail_.attach(panel_, instance) ||
        !SetWindowSubclass(list_, listProc, 1, reinterpret_cast<DWORD_PTR>(this)) ||
        !previewSurface_.create(panel_, instance))
        return false;
    excerpt_.bind(markdown_, [](WPARAM) { return false; }, [] {}, [](long) { return false; },
                  [this] { rail_.update(wide_ ? excerpt_.window() : nullptr); });
    previewSurface_.present(&excerpt_);
    previewSurface_.backdrop=rail_.backdrop=listRail_.backdrop=glass::Area::panel;
    ui::themeHint(input_);
    excerpt_.setLivePreview(true);
    SendMessageW(input_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Find a note…"));
    SendMessageW(input_, EM_SETLIMITTEXT, 220, 0);
    return true;
}

bool SearchPanel::visible() const {
    return panel_ && (GetWindowLongPtrW(panel_, GWL_STYLE) & WS_VISIBLE);
}

std::wstring SearchPanel::queryText() const {
    std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(input_)) + 1, L'\0');
    text.resize(GetWindowTextW(input_, text.data(), static_cast<int>(text.size())));
    return text;
}

UINT SearchPanel::selectedCommand() const {
    const auto index = static_cast<std::size_t>(SendMessageW(list_, LB_GETCURSEL, 0, 0));
    return index < hits_.size() ? hits_[index].command : 0;
}

void SearchPanel::shortcutPrompt(const std::wstring& hint) {
    SendMessageW(input_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(hint.c_str()));
}

void SearchPanel::filter(std::wstring query) {
    if (!visible() || commands_) show(false);
    changeSuppressed_=true;
    SetWindowTextW(input_,query.c_str());
    SendMessageW(input_,EM_SETSEL,query.size(),query.size());
    changeSuppressed_=false;
    SetFocus(input_);
    search_(query);
}

void SearchPanel::show(bool commands) {
    if (!panel_) return;
    commands_ = commands;
    KillTimer(panel_, queryTimer);
    shortcutPrompt(commands ? L"Run a command…    F2 to change shortcut" : L"Find a note, #tag or [property:value]…");
    changeSuppressed_ = true;
    SetWindowTextW(input_, L"");
    changeSuppressed_ = false;
    ShowWindow(panel_, SW_SHOW);
    fit();
    SetFocus(input_);
    search_({});
}

void SearchPanel::hide() {
    if (!visible()) return;
    KillTimer(panel_, queryTimer);
    ShowWindow(panel_, SW_HIDE);
}

void SearchPanel::fit() {
    if (!visible()) return;
    RECT bounds{};
    GetClientRect(GetParent(panel_), &bounds);
    const auto dpi = GetDpiForWindow(panel_);
    const auto px = [dpi](int dip) { return MulDiv(dip, dpi, 96); };
    const auto width = std::clamp(bounds.right - px(48), 1L, static_cast<long>(px(commands_ ? 540 : 880)));
    const auto height = std::clamp(bounds.bottom - px(96), 1L, static_cast<long>(px(505)));
    SetWindowPos(panel_, HWND_TOP, (bounds.right - width) / 2, px(56), width, height,
                 SWP_NOACTIVATE | SWP_NOCOPYBITS);
    layout();
}

void SearchPanel::fonts() {
    const auto dpi = GetDpiForWindow(panel_);
    if (dpi == dpi_) return;
    dpi_ = dpi;
    const auto make = [&](int size, int weight) {
        return CreateFontW(-MulDiv(size,dpi,96),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    };
    const auto oldNormal = normal_;
    const auto oldBold = bold_;
    normal_ = make(14,FW_NORMAL);
    bold_ = make(16,FW_SEMIBOLD);
    SendMessageW(input_,WM_SETFONT,reinterpret_cast<WPARAM>(bold_),TRUE);
    SendMessageW(heading_,WM_SETFONT,reinterpret_cast<WPARAM>(bold_),TRUE);
    SendMessageW(empty_,WM_SETFONT,reinterpret_cast<WPARAM>(normal_),TRUE);
    if (oldNormal) DeleteObject(oldNormal);
    if (oldBold) DeleteObject(oldBold);
}

void SearchPanel::layout() {
    if (!list_) return;
    fonts();
    const auto px = [this](int dip) { return MulDiv(dip,dpi_,96); };
    RECT rect{};
    GetClientRect(panel_,&rect);
    const auto width = rect.right;
    const auto height = rect.bottom;
    wide_ = !commands_ && width >= px(700);
    SendMessageW(list_, LB_SETITEMHEIGHT, 0, px(commands_ ? 38 : 69));
    const int listWidth = wide_ ? width * 43 / 100 : width - px(24);
    const int left = px(12) + listWidth + px(8);
    MoveWindow(input_,px(17),px(18),width-px(34),px(26),TRUE);
    MoveWindow(list_,px(12),px(57),listWidth,height-px(69),TRUE);
    MoveWindow(empty_,px(20),px(68),listWidth-px(18),px(130),TRUE);
    MoveWindow(heading_,left+px(15),px(60),std::max(0L,width-left-px(25)),px(28),TRUE);
    MoveWindow(excerpt_.window(),left,px(88),std::max(0L,width-left-px(12)),height-px(100),TRUE);
    ShowWindow(list_,hits_.empty() ? SW_HIDE : SW_SHOWNA);
    listRail_.update(hits_.empty() ? nullptr : list_);
    ShowWindow(empty_,hits_.empty() ? SW_SHOWNA : SW_HIDE);
    ShowWindow(heading_,wide_ && !hits_.empty() ? SW_SHOWNA : SW_HIDE);
    ShowWindow(excerpt_.window(),wide_ && !hits_.empty() ? SW_SHOWNA : SW_HIDE);
    rail_.update(wide_ && !hits_.empty() ? excerpt_.window() : nullptr);
    InvalidateRect(panel_,nullptr,FALSE);
}

void SearchPanel::setHits(std::vector<SearchHit> hits, const wchar_t* empty) {
    if (!panel_) return;
    hits_ = std::move(hits);
    SendMessageW(list_,WM_SETREDRAW,FALSE,0);
    SendMessageW(list_,LB_RESETCONTENT,0,0);
    for (std::size_t i = 0; i < hits_.size(); ++i) SendMessageW(list_,LB_ADDSTRING,0,i);
    if (!hits_.empty()) SendMessageW(list_,LB_SETCURSEL,0,0);
    SendMessageW(list_,WM_SETREDRAW,TRUE,0);
    SetWindowTextW(empty_,empty);
    layout();
    previewSelection();
    InvalidateRect(list_,nullptr,FALSE);
}

void SearchPanel::previewSelection() {
    if (commands_) return;
    const auto index = static_cast<std::size_t>(SendMessageW(list_,LB_GETCURSEL,0,0));
    if (index >= hits_.size()) return;
    const auto& hit = hits_[index];
    auto label = hit.title;
    if (!hit.heading.empty()) label += L"  ›  " + hit.heading;
    SetWindowTextW(heading_,label.c_str());
    excerpt_.load(hit.excerpt);
    const auto start = hit.position < 0 ? static_cast<long>(hit.excerpt.size()) :
        hit.position - hit.excerptStart;
    excerpt_.restoreSelection({start, start + static_cast<long>(hit.matched.size())});
    excerpt_.ensureLayout();
    excerpt_.setOffset(0);
    if (hit.position >= 0) SendMessageW(excerpt_.window(), EM_SCROLLCARET, 0, 0);
    rail_.update(wide_ ? excerpt_.window() : nullptr);
}

void SearchPanel::openSelection() {
    const auto index = static_cast<std::size_t>(SendMessageW(list_,LB_GETCURSEL,0,0));
    if (index < hits_.size()) open_(hits_[index]);
}

bool SearchPanel::keyboard(const MSG& msg) {
    if (!visible() || msg.message != WM_KEYDOWN || !IsChild(panel_,msg.hwnd)) return false;
    if (!commands_ && msg.wParam==VK_F2) {
        const auto i=static_cast<std::size_t>(SendMessageW(list_,LB_GETCURSEL,0,0));
        if (i<hits_.size() && hits_[i].path.empty() && hits_[i].title.starts_with(L"#"))
            filter(hits_[i].title+L" -> #");
        return true;
    }
    switch (msg.wParam) {
        case VK_ESCAPE: close_(); return true;
        case VK_RETURN: openSelection(); return true;
        case VK_UP:
        case VK_DOWN:
            if (msg.hwnd == input_ && !hits_.empty()) {
                const auto current = static_cast<int>(SendMessageW(list_,LB_GETCURSEL,0,0));
                const auto next = std::clamp(current+(msg.wParam==VK_UP ? -1 : 1),
                                             0,static_cast<int>(hits_.size())-1);
                SendMessageW(list_,LB_SETCURSEL,next,0);
                previewSelection();
                return true;
            }
            break;
    }
    return false;
}

void SearchPanel::paintRow(const DRAWITEMSTRUCT& item) const {
    const auto& palette = ui::colors();
    const auto selected = (item.itemState & ODS_SELECTED) != 0;
    glass::paint(item.hDC,item.rcItem,glass::Area::panel,glass::enabled()?palette.paper:palette.sidebar,list_);
    if (item.itemID >= hits_.size()) return;
    if(selected && glass::enabled()) glass::overlay(item.hDC,item.rcItem,palette.accent,24,5);
    else if(selected) ui::rounded(item.hDC,item.rcItem,palette.selection,5);
    const auto& hit = hits_[item.itemID];
    const auto px = [this](int dip) { return MulDiv(dip,dpi_,96); };
    RECT area = item.rcItem;
    area.left += px(10);
    area.right -= px(10);
    area.top += px(5);
    area.bottom = area.top+px(22);
    SetBkMode(item.hDC,TRANSPARENT);
    SelectObject(item.hDC,bold_);
    SetTextColor(item.hDC,palette.text);
    constexpr UINT style = DT_SINGLELINE | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX | DT_VCENTER;
    if (commands_) {
        area.top = item.rcItem.top;
        area.bottom = item.rcItem.bottom;
        SelectObject(item.hDC,normal_);
        SetTextColor(item.hDC,palette.secondary);
        DrawTextW(item.hDC,hit.snippet.c_str(),-1,&area,style | DT_RIGHT);
        area.right -= px(122);
        SetTextColor(item.hDC,palette.text);
    }
    DrawTextW(item.hDC,hit.title.c_str(),-1,&area,style);
    if (commands_) return;
    SelectObject(item.hDC,normal_);
    SetTextColor(item.hDC,palette.secondary);
    area.top = area.bottom;
    area.bottom += px(18);
    auto context = hit.folder;
    if (!hit.heading.empty()) {
        if (!context.empty()) context += L"  ·  ";
        context += hit.heading;
    }
    DrawTextW(item.hDC,context.c_str(),-1,&area,style);
    area.top = area.bottom;
    area.bottom += px(18);
    SetTextColor(item.hDC,selected ? palette.text : palette.secondary);
    DrawTextW(item.hDC,hit.snippet.c_str(),-1,&area,style);
}

LRESULT SearchPanel::message(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_SIZE: layout(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            const auto dc = BeginPaint(panel_,&paint);
            const auto& theme = ui::colors();
            RECT rect{};
            GetClientRect(panel_,&rect);
            ui::fill(dc,rect,theme.rule);
            InflateRect(&rect,-1,-1);
            glass::paint(dc,rect,glass::Area::panel,glass::enabled()?theme.paper:theme.sidebar,panel_);
            const auto px = [this](int dip) { return MulDiv(dip,dpi_,96); };
            ui::rounded(dc,{px(10),px(10),rect.right-px(10),px(49)},glass::enabled()?theme.hover:theme.paper,px(6));
            if(glass::enabled() && wide_ && !hits_.empty()) {
                int divider=rect.right*43/100+px(16);
                ui::fill(dc,{divider,px(57),divider+1,rect.bottom-px(12)},theme.rule);
            }
            EndPaint(panel_,&paint);
            return 0;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            const auto dc = reinterpret_cast<HDC>(wParam);
            const auto& theme = ui::colors();
            auto child=reinterpret_cast<HWND>(lParam);
            if(glass::enabled() && child!=input_) {
                if(child==list_) glass::paintListGap(child,dc);
                else {
                    RECT box{};GetClientRect(child,&box);
                    glass::paint(dc,box,glass::Area::panel,theme.paper,child);
                }
                SetTextColor(dc,theme.text);
                SetBkMode(dc,TRANSPARENT);
                return reinterpret_cast<LRESULT>(GetStockObject(NULL_BRUSH));
            }
            const auto background = child==input_ ? (glass::enabled()?theme.hover:theme.paper) : theme.sidebar;
            SetTextColor(dc,theme.text);
            SetBkColor(dc,background);
            SetDCBrushColor(dc,background);
            return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        case WM_DRAWITEM:
            paintRow(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        case WM_COMMAND: {
            const auto child = reinterpret_cast<HWND>(lParam);
            if (child==input_ && HIWORD(wParam)==EN_CHANGE && !changeSuppressed_) {
                if (commands_) { search_(queryText()); return 0; }
                setHits({}, L"Searching…");
                SetTimer(panel_,queryTimer,80,nullptr);
            } else if (child==list_ && HIWORD(wParam)==LBN_SELCHANGE) previewSelection();
            else if (child==list_ && HIWORD(wParam)==LBN_DBLCLK) openSelection();
            return 0;
        }
        case WM_TIMER:
            if (wParam==queryTimer) {
                KillTimer(panel_,queryTimer);
                search_(queryText());
            }
            return 0;
        case WM_DESTROY:
            if (normal_) DeleteObject(normal_);
            if (bold_) DeleteObject(bold_);
            normal_ = bold_ = nullptr;
            break;
    }
    return DefWindowProcW(panel_,message,wParam,lParam);
}

LRESULT CALLBACK SearchPanel::windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        auto* panel = static_cast<SearchPanel*>(create->lpCreateParams);
        panel->panel_ = window;
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(panel));
    }
    auto* panel = reinterpret_cast<SearchPanel*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    return panel ? panel->message(message,wParam,lParam) : DefWindowProcW(window,message,wParam,lParam);
}

LRESULT CALLBACK SearchPanel::listProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                                      UINT_PTR id, DWORD_PTR state) {
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, listProc, id);
    if (message == WM_NCPAINT) return 0;
    const auto result = DefSubclassProc(window, message, wParam, lParam);
    auto& panel = *reinterpret_cast<SearchPanel*>(state);
    if (!panel.hits_.empty() && (message == WM_MOUSEWHEEL || message == WM_VSCROLL ||
        message == WM_KEYDOWN || message == LB_SETCURSEL))
        panel.listRail_.update(window);
    return result;
}
