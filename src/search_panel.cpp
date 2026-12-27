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
    clear_ = child(L"BUTTON", BS_OWNERDRAW | BS_NOTIFY);
    SetWindowTextW(clear_,L"Clear search");
    list_ = child(L"LISTBOX", WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
                            LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_NOTIFY);
    heading_ = child(L"STATIC", SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS | SS_NOPREFIX);
    empty_ = child(L"STATIC", SS_LEFT | SS_NOPREFIX);
    if (!input_ || !clear_ || !list_ || !heading_ || !empty_ ||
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
    shortcutPrompt(commands ? L"Run a command…    F2 to change shortcut" : L"Search notes, tags, or properties…");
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
    const int row=px(commands_?36:54);
    const int available=std::max(1L,bounds.bottom-px(96));
    const int rows=std::min(commands_?11:7,(available-px(133))/row);
    const int height=rows>0 ? px(133)+rows*row : available;
    RECT old{};
    GetClientRect(panel_,&old);
    SetWindowPos(panel_, HWND_TOP, (bounds.right - width) / 2, (bounds.bottom-height)/2, width, height,
                 SWP_NOACTIVATE | SWP_NOCOPYBITS);
    if (old.right!=width || old.bottom!=height || dpi!=dpi_) {
        auto region=CreateRoundRectRgn(0,0,width+1,height+1,px(22),px(22));
        if(region && !SetWindowRgn(panel_,region,TRUE)) DeleteObject(region);
    }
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
    normal_ = make(13,FW_NORMAL);
    bold_ = make(14,FW_SEMIBOLD);
    auto oldQuery=queryFont_;
    queryFont_=make(19,FW_NORMAL);
    SendMessageW(input_,WM_SETFONT,reinterpret_cast<WPARAM>(queryFont_),TRUE);
    if(oldQuery) DeleteObject(oldQuery);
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
    const int row=px(commands_ ? 36 : 54);
    SendMessageW(list_, LB_SETITEMHEIGHT, 0, row);
    const int listWidth = wide_ ? width * 43 / 100 : width - px(24);
    const int left = px(12) + listWidth + px(8);
    MoveWindow(input_,px(48),px(17),std::max(1L,width-px(146)),px(27),TRUE);
    MoveWindow(clear_,width-px(94),px(17),px(27),px(27),TRUE);
    ShowWindow(clear_,GetWindowTextLengthW(input_) ? SW_SHOWNA : SW_HIDE);
    MoveWindow(list_,px(12),px(92),listWidth,std::max(1L,height-px(133)),TRUE);
    MoveWindow(empty_,px(20),px(100),listWidth-px(18),px(130),TRUE);
    MoveWindow(heading_,left+px(32),px(73),std::max(0L,width-left-px(53)),px(24),TRUE);
    MoveWindow(excerpt_.window(),left,px(99),std::max(1L,width-left-px(12)),std::max(1L,height-px(140)),TRUE);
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
    query_=queryText();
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
    auto label = hit.folder.empty() || hit.folder==L"." ? hit.title : hit.folder + L"  ›  " + hit.title;
    if (!hit.heading.empty()) label += L"  ›  " + hit.heading;
    SetWindowTextW(heading_,label.c_str());
    excerpt_.load(hit.excerpt.empty() && query_.empty() && !hit.snippet.empty() ? L"Open this note to view its contents." : hit.excerpt);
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
    glass::paint(item.hDC,item.rcItem,glass::Area::panel,palette.paper,list_);
    if (item.itemID >= hits_.size()) return;
    auto box=item.rcItem;
    const auto radius=MulDiv(7,dpi_,96);
    InflateRect(&box,0,-1);
    if(selected) glass::overlay(item.hDC,box,palette.accent,18,radius);
    if(selected) ui::rounded(item.hDC,{box.left,box.top+radius,box.left+MulDiv(3,dpi_,96),box.bottom-radius},palette.accent,2);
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
    if(commands_) {
        DrawTextW(item.hDC,hit.title.c_str(),-1,&area,style);
        return;
    }
    // Repaint only the matching span so the ellipsis and shaping stay intact.
    auto line=[&](const std::wstring& text, RECT bounds, const std::wstring& term) {
        DrawTextW(item.hDC,text.c_str(),-1,&bounds,style);
        if(term.empty()) return;
        const int at=FindStringOrdinal(FIND_FROMSTART,text.c_str(),-1,term.c_str(),-1,TRUE);
        if(at<0) return;
        SIZE before{},end{};
        GetTextExtentPoint32W(item.hDC,text.c_str(),at,&before);
        GetTextExtentPoint32W(item.hDC,text.c_str(),at+static_cast<int>(term.size()),&end);
        const int saved=SaveDC(item.hDC);
        IntersectClipRect(item.hDC,bounds.left+before.cx,bounds.top,bounds.left+end.cx,bounds.bottom);
        SetTextColor(item.hDC,palette.link);
        DrawTextW(item.hDC,text.c_str(),-1,&bounds,style);
        RestoreDC(item.hDC,saved);
    };
    auto title=area;
    if(!hit.folder.empty() && hit.folder!=L".") {
        SelectObject(item.hDC,normal_);
        SIZE size{};
        GetTextExtentPoint32W(item.hDC,hit.folder.c_str(),static_cast<int>(hit.folder.size()),&size);
        auto path=area;
        path.left=path.right-std::min(size.cx,(area.right-area.left)/3);
        title.right=path.left-px(10);
        SetTextColor(item.hDC,palette.secondary);
        DrawTextW(item.hDC,hit.folder.c_str(),-1,&path,style|DT_RIGHT);
        SelectObject(item.hDC,bold_);
        SetTextColor(item.hDC,palette.text);
    }
    line(hit.title,title,query_);
    SelectObject(item.hDC,normal_);
    SetTextColor(item.hDC,palette.secondary);
    area.top = area.bottom;
    area.bottom += px(19);
    line(hit.snippet,area,hit.matched.empty()?query_:hit.matched);
}

LRESULT SearchPanel::message(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_SIZE: layout(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_LBUTTONDOWN: {
            RECT r{};
            GetClientRect(panel_,&r);
            const int inset=r.right-GET_X_LPARAM(lParam);
            const int y=GET_Y_LPARAM(lParam);
            if(y<MulDiv(61,dpi_,96)) {
                if(inset<=MulDiv(55,dpi_,96)) close_();
                else SetFocus(input_);
            }
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            const auto dc = BeginPaint(panel_,&paint);
            const auto& theme = ui::colors();
            RECT rect{};
            GetClientRect(panel_,&rect);
            ui::fill(dc,rect,theme.rule);
            InflateRect(&rect,-1,-1);
            glass::paint(dc,rect,glass::Area::panel,theme.paper,panel_);
            const auto px = [this](int dip) { return MulDiv(dip,dpi_,96); };
            const int footer=rect.bottom-px(35);
            ui::fill(dc,{1,px(61),rect.right,px(62)},theme.rule);
            ui::fill(dc,{1,footer,rect.right,footer+1},theme.rule);
            RECT field{px(10),px(8),rect.right-px(61),px(53)};
            const bool focused=GetFocus()==input_;
            ui::rounded(dc,field,focused?theme.accent:theme.rule,px(9));
            const int border=px(1);
            InflateRect(&field,-border,-border);
            ui::rounded(dc,field,theme.toolbar,px(9)-border);
            ui::drawIcon(dc,{px(14),0,px(46),px(61)},dpi_,ui::Icon::search,theme.secondary);
            SetBkMode(dc,TRANSPARENT);
            SetTextColor(dc,theme.secondary);
            SelectObject(dc,normal_);
            auto label=[&](RECT r,const std::wstring& value,UINT align=DT_LEFT) {
                DrawTextW(dc,value.c_str(),-1,&r,DT_SINGLELINE|DT_NOPREFIX|DT_VCENTER|DT_END_ELLIPSIS|align);
            };
            RECT escape{rect.right-px(51),px(19),rect.right-px(15),px(42)};
            ui::rounded(dc,escape,theme.toolbar,px(5));
            label(escape,L"Esc",DT_CENTER);
            std::wstring section=commands_?L"Commands":query_.empty()?L"Recently opened":L"Results";
            if(!hits_.empty()) section+=L"   ·   "+std::to_wstring(hits_.size());
            label({px(22),px(62),rect.right-px(20),px(92)},section);
            if(wide_ && !hits_.empty()) {
                int divider=rect.right*43/100+px(16);
                ui::fill(dc,{divider,px(62),divider+1,footer},theme.rule);
            }
            label({px(20),footer,rect.right/2,rect.bottom},L"↑ ↓   Navigate");
            label({rect.right/2,footer,rect.right-px(20),rect.bottom},
                  commands_?L"Enter   Run command":L"Enter   Open note",DT_RIGHT);
            auto previous=SelectObject(dc,GetStockObject(NULL_BRUSH));
            auto pen=SelectObject(dc,GetStockObject(DC_PEN));
            SetDCPenColor(dc,theme.rule);
            RoundRect(dc,0,0,rect.right+1,rect.bottom+1,px(22),px(22));
            SelectObject(dc,pen);
            SelectObject(dc,previous);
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
            const auto background = child==input_ ? theme.toolbar : theme.paper;
            SetTextColor(dc,theme.text);
            SetBkColor(dc,background);
            SetDCBrushColor(dc,background);
            return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        case WM_DRAWITEM:
            if(auto& item=*reinterpret_cast<DRAWITEMSTRUCT*>(lParam); item.hwndItem==clear_)
                ui::paintIconButton(item,dpi_,ui::Icon::close,ui::colors().toolbar);
            else paintRow(item);
            return TRUE;
        case WM_COMMAND: {
            const auto child = reinterpret_cast<HWND>(lParam);
            if(child==clear_ && HIWORD(wParam)==BN_CLICKED) {
                SetFocus(input_);
                SetWindowTextW(input_,L"");
                return 0;
            }
            if(child==input_ && (HIWORD(wParam)==EN_SETFOCUS || HIWORD(wParam)==EN_KILLFOCUS)) {
                RECT header{};
                GetClientRect(panel_,&header);
                header.bottom=MulDiv(61,dpi_,96);
                InvalidateRect(panel_,&header,FALSE);
            }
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
            if(queryFont_) DeleteObject(queryFont_);
            normal_ = bold_ = queryFont_ = nullptr;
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
    auto& panel = *reinterpret_cast<SearchPanel*>(state);
    const bool scrolling=message==WM_MOUSEWHEEL || message==WM_VSCROLL ||
                         message==WM_KEYDOWN || message==LB_SETCURSEL;
    const auto top=scrolling ? SendMessageW(window,LB_GETTOPINDEX,0,0) : 0;
    const auto result = DefSubclassProc(window, message, wParam, lParam);
    if(scrolling && glass::enabled() && top!=SendMessageW(window,LB_GETTOPINDEX,0,0))
        InvalidateRect(window,nullptr,FALSE);
    if (scrolling && !panel.hits_.empty())
        panel.listRail_.update(window);
    return result;
}
