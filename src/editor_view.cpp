#include "menu.h"
#include "editor_view.h"
#include "link_edit.h"
#include "metadata.h"

#include "preview.h"
#include "ui.h"

#include <windowsx.h>
#include <imm.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cwctype>
#include <limits>
#include <utility>
#include <stdexcept>

using Microsoft::WRL::ComPtr;

std::wstring_view EditorView::snapshot() {
    return *content();
}

namespace {
constexpr wchar_t editorClass[] = L"StrikerNote.Editor";
constexpr UINT_PTR caretTimer = 1;
constexpr UINT_PTR dragTimer = 2;

D2D1_COLOR_F color(COLORREF value) {
    return D2D1::ColorF(GetRValue(value) / 255.0f, GetGValue(value) / 255.0f,
                       GetBValue(value) / 255.0f);
}
}

void EditorView::bind(MarkdownPreview& preview,
                        std::function<bool(WPARAM)> wheel, std::function<void()> interrupt,
                        std::function<bool(long)> follow, std::function<void()> rail,
                        std::function<void()> edited, std::function<bool()> dirty) {
    dirty_ = std::move(dirty);
    edited_ = std::move(edited);
    preview_ = &preview;
    wheel_ = std::move(wheel);
    interrupt_ = std::move(interrupt);
    follow_ = std::move(follow);
    rail_ = std::move(rail);
}

bool EditorSurface::create(HWND parent, HINSTANCE instance) {
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                  reinterpret_cast<IUnknown**>(write_.GetAddressOf()))) ||
        FAILED(write_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, EditorView::fontSize, L"",
            format_.GetAddressOf())) ||
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf())))
        return false;
    format_->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, EditorView::lineHeight, 18.0f);
    if (FAILED(write_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"",
        codeLabelFormat_.GetAddressOf()))) return false;
    codeLabelFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    format_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    write_->CreateEllipsisTrimmingSign(format_.Get(), ellipsis_.GetAddressOf());
    WNDCLASSW type{};
    type.style = CS_DBLCLKS;
    type.lpfnWndProc = windowProc;
    type.lpszClassName = editorClass;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    window_ = CreateWindowExW(WS_EX_ACCEPTFILES, editorClass, L"Markdown editor", WS_CHILD | WS_CLIPSIBLINGS |
                             WS_TABSTOP | WS_VSCROLL, 0, 0, 0, 0, parent, nullptr, instance, this);
    return window_ != nullptr;
}

EditorSurface::~EditorSurface() {
    if (window_) DestroyWindow(window_);
}

EditorView::~EditorView() {
    if (surface_) surface_->present(nullptr);
}

void EditorSurface::present(EditorView* view) {
    if (active_ == view) return;
    if (active_) {
        if (GetCapture() == window_) ReleaseCapture();
        if (GetFocus() == window_) SetFocus(GetParent(window_));
        // DirectWrite drawing effects hold references to target brushes.
        active_->layouts_.clear();
        active_->window_ = nullptr;
        active_->surface_ = nullptr;
    }
    images_.reset();
    active_ = view;
    if (!view) {
        ShowWindow(window_, SW_HIDE);
        return;
    }
    view->surface_ = this;
    view->window_ = window_;
    view->syncViewport();
    // The native scroll range belongs to the shared window. Restore it even
    // when the incoming document can reuse its existing layout unchanged.
    view->updateRail();
    InvalidateRect(window_, nullptr, FALSE);
}

void EditorView::syncViewport() {
    RECT area{};
    GetClientRect(window_, &area);
    dpi_ = GetDpiForWindow(window_);
    width_ = area.right / scale();
    height_ = area.bottom / scale();
}

void EditorSurface::discardTarget() {
    images_.discardDevice();
    if (active_) active_->layouts_.clear();
    syntaxBrushes_ = {};
    brush_.Reset();
    linkBrush_.Reset();
    codeBrush_.Reset();
    background_.reset();
    target_.Reset();
}

void EditorView::load(std::wstring_view source) {
    folded_.clear();
    buffer_.load(source);
    preview_->reset();
    highSurrogate_ = 0;
    preferredX_ = -1;
    needsText_ = true;
    if (window_) InvalidateRect(window_, nullptr, FALSE);
}

void EditorView::selectionChanged() {
    caretOn_ = true;
    // Hit testing and selection painting must use the same Markdown geometry
    // from mouse-down through the last captured move.
    needsSelection_ = live_ && !dragging_;
    if (window_) InvalidateRect(window_, nullptr, FALSE);
}

EditorView::TextLayout EditorView::makeLayout(const Line& line) const {
    TextLayout layout;
    surface_->write_->CreateTextLayout(text_.data() + line.start, static_cast<UINT32>(line.end - line.start),
                             surface_->format_.Get(), layoutWidth_, 10000000.0f, layout.GetAddressOf());
    return layout;
}

void EditorView::setViewportWidth(std::optional<int> pixels) {
    const auto before = viewportWidth();
    const bool wasResizing = viewportPixels_.has_value();
    viewportPixels_ = pixels;
    if (viewportWidth() == before && (!wasResizing || viewportPixels_)) return;
    InvalidateRect(window_, nullptr, FALSE);
}

bool EditorView::fitsOneLine(std::wstring_view content) const {
    return content.find(L'\t') == content.npos &&
        (content.size() * fontSize * 2 <= layoutWidth_ ||
         (content.size() * fontSize <= layoutWidth_ && std::ranges::all_of(content,
              [](wchar_t value) { return value >= L' ' && value <= L'~'; })));
}

void EditorView::setEmbeds(EmbedMap items) {
    if (!pendingEmbeds_ && items==embeds_) return;
    pendingEmbeds_=std::move(items);
    needsLayout_=true;
    if (window_) InvalidateRect(window_,nullptr,FALSE);
}

void EditorView::ensureLayout() {
    const float width = std::max(1.0f, viewportWidth() - 2 * inset_);
    const bool widthChanged = layoutWidth_ != width;
    if (!needsText_ && !needsLayout_ && !needsSelection_ && !widthChanged) {
        measureViewport();
        return;
    }

    const auto previousSnapshot = rendered_;
    const auto previousText = text_;
    const bool changed = needsText_;
    if (changed) {
        rendered_ = content();
        text_ = *rendered_;
    }
    if (changed && !folded_.empty()) {
        // Keep folds in unchanged prefixes and suffixes across structural edits.
        size_t left=0,tail=0,common=std::min(previousText.size(),text_.size());
        while(left<common && previousText[left]==text_[left]) ++left;
        while(tail<common-left && previousText[previousText.size()-1-tail]==text_[text_.size()-1-tail]) ++tail;
        std::map<long,long> moved;
        for (auto [start,end]:folded_) {
            if (size_t(start)<left) moved[start]=end;
            else if (size_t(start)>=previousText.size()-tail)
                moved[start+static_cast<long>(text_.size())-static_cast<long>(previousText.size())]=end;
        }
        folded_.swap(moved);
    }
    const auto oldReveal = revealed_;
    if (live_ && (changed || needsLayout_)) preview_->updateSnapshot(rendered_);
    if (changed || needsLayout_ || needsSelection_)
        revealed_ = live_ ? preview_->reveal(selection()) : MarkdownPreview::Reveal{};
    const bool rebuild = changed || needsLayout_ || oldReveal != revealed_;
    needsText_ = needsLayout_ = needsSelection_ = false;
    if (!rebuild && !widthChanged) {
        measureViewport();
        return;
    }

    const auto y = static_cast<float>(offset_ / scale());
    const auto first = lines_.empty() ? 0 : lineAt(y);
    const auto anchor = lines_.empty() ? 0 : lines_[first].start;
    const auto inset = lines_.empty() ? 0.f : y - lines_[first].top;
    const bool bottom = !changed && atBottom();
    layoutWidth_ = width;
    layouts_.clear(); // Cell pointers and source maps belong to this revision only.
    std::vector<Line> previous;
    if (rebuild) {
        previous.swap(lines_);
        if (pendingEmbeds_) {
            embeds_=std::move(*pendingEmbeds_);
            pendingEmbeds_.reset();
        }
        lines_.reserve(previous.size());
        if (live_) {
            rebuildPreview(previous,previousText);
            projectFolds();
        }
        else {
            for (std::size_t start = 0;;) {
                const auto sep = text_.find(L'\r', start);
                const auto end = sep == text_.npos ? text_.size() : sep;
                lines_.push_back({static_cast<long>(start), static_cast<long>(end), 0, 0,
                                  std::wstring::npos, 0, 0, {}});
                if (sep == text_.npos) break;
                start = end + 1;
            }
        }
    }
    prepareRows(std::move(previous), previousText, oldReveal.line, widthChanged);
    restoreViewport(lineFor(anchor), inset, bottom);
    measureViewport();
}

bool EditorView::canReuse(const Line& line, const Line& old, std::wstring_view oldText,
                          long oldReveal) const {
    if (old.pending) return false;
    if (const auto* block = blockOf(line)) {
        if (block->kind == MarkdownBlock::Kind::table || block->kind == MarkdownBlock::Kind::properties ||
            block->kind == MarkdownBlock::Kind::embed) return false;
        const auto& key = old.metrics;
        const auto& row = block->rows[line.row];
        if (!key || key->kind != block->kind || key->depth != block->depth ||
            key->numberedWithoutCheckbox != (row.numbered && row.checkbox < 0) ||
            key->title != (line.row == 0) ||
            key->foldable != block->foldable) return false;
        const auto& cell = block->rows[line.row].cells.front();
        return key->text == cell.text && key->runs == cell.runs;
    }
    // Inline parsing is local to the line. Context can turn it into a block,
    // a heading, literal source or an editing row, all checked separately.
    return old.block == std::wstring::npos && line.heading == old.heading &&
        line.paragraph.has_value() == old.paragraph.has_value() &&
        (!line.paragraph || (line.start == revealed_.line) == (old.start == oldReveal)) &&
        std::wstring_view(text_).substr(line.start, line.end - line.start) ==
            oldText.substr(old.start, old.end - old.start);
}

void EditorView::prepareRows(std::vector<Line> previous, std::wstring_view oldText,
                             long oldReveal, bool widthChanged) {
    nextPending_ = lines_.size();
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        auto& line = lines_[i];
        line.metrics.reset();
        if (!line.diagram.empty()) {
            line.pending = false;
            line.height = surface_->images_.height(line.diagram, {}, layoutWidth_,
                EditorImages::diagramKind(ui::colors().dark));
            continue;
        }
        if (line.graphic) {
            line.pending=false;
            line.height=24+line.graphic->height*line.graphic->scale(layoutWidth_);
            continue;
        }
        line.pending = rowNeedsMeasurement(line);
        if (!line.pending) {
            if (const auto* block = blockOf(line); block && block->kind == MarkdownBlock::Kind::image) {
                line.height = surface_->images_.height(block->type, block->imageSize, layoutWidth_ - nestingInset(line));
                continue;
            }
            const float compact = compactFenceHeight(line);
            line.height = compact ? compact : lineHeight;
            continue;
        }
        // Match both ends so inserting a line doesn't invalidate the suffix.
        const auto remaining = lines_.size() - i;
        const auto suffix = remaining <= previous.size() ? previous.size() - remaining : previous.size();
        for (auto j : {i, suffix}) {
            if (j >= previous.size()) continue;
            auto& old = previous[j];
            if (j == i) line.height = old.height; // estimate until measured
            if (!widthChanged && canReuse(line, old, oldText, oldReveal)) {
                line.height = old.height;
                line.metrics = std::move(old.metrics);
                line.pending = false;
                break;
            }
            if (i == suffix || widthChanged) break;
        }
        if (line.pending) nextPending_ = std::min(nextPending_, i);
    }
    positionRows(0);
}

void EditorView::positionRows(std::size_t first) {
    float top = first ? lines_[first - 1].bottom : 0;
    for (auto i = first; i < lines_.size(); ++i) {
        auto& line = lines_[i];
        line.top = top;
        top += line.height;
        line.bottom = top;
    }
}

void EditorView::measure(std::size_t index) {
    auto& line = lines_[index];
    if (!line.pending) return;
    line.height = measureRow(layoutCells(line));
    if (const auto* block = blockOf(line); block && block->kind != MarkdownBlock::Kind::table &&
        block->kind != MarkdownBlock::Kind::embed) {
        const auto& row = block->rows[line.row];
        const auto& cell = row.cells.front();
        line.metrics = std::make_unique<BlockMetrics>(BlockMetrics{
            block->kind, block->depth, line.row == 0, block->foldable,
            row.numbered && row.checkbox < 0, cell.text, cell.runs});
    }
    line.pending = false;
    while (nextPending_ < lines_.size() && !lines_[nextPending_].pending)
        ++nextPending_;
}

bool EditorView::atBottom() const {
    return offset_ > 0 && !lines_.empty() &&
        offset_ + std::floor(page() * scale()) >= std::ceil(lines_.back().bottom * scale());
}

void EditorView::restoreViewport(std::size_t anchor, float inset, bool bottom) {
    const auto& row = lines_[anchor];
    // The bottom edge belongs to the next row. If wrapping removed the
    // anchored visual line, stay on the last visual line of this paragraph.
    if (inset >= row.height) inset = std::max(0.f, row.height - lineHeight);
    setOffset((bottom ? lines_.back().bottom : row.top + inset) * scale());
    updateRail();
}

void EditorView::measureViewport() {
    if (nextPending_ >= lines_.size()) return;
    const float y = static_cast<float>(offset_ / scale());
    const auto anchor = lineAt(y);
    const auto inset = y - lines_[anchor].top;
    const bool bottom = atBottom();
    const auto start = bottom ? lines_.size() - 1 : anchor;
    if (measureBand(start, bottom, page() + inset + 2 * lineHeight))
        restoreViewport(anchor, inset, bottom);
}

bool EditorView::measureBand(std::size_t start, bool backwards, float extent) {
    auto first = lines_.size();
    for (auto i = start; i < lines_.size(); backwards ? --i : ++i) {
        if (lines_[i].pending) {
            measure(i);
            first = std::min(first, i);
        }
        extent -= lines_[i].height;
        if (extent <= 0) break;
    }
    if (first == lines_.size()) return false;
    positionRows(first);
    return true;
}

void EditorView::layoutSlice() {
    ensureLayout();
    if (!hasLayoutWork()) return;
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::milliseconds(2);
    const auto first = nextPending_;
    const float y = static_cast<float>(offset_ / scale());
    const auto anchor = lineAt(y);
    const auto inset = y - lines_[anchor].top;
    const bool bottom = atBottom();
    bool changed = false;
    do {
        const auto index = nextPending_;
        const auto height = lines_[index].height;
        measure(index);
        changed |= height != lines_[index].height;
    } while (nextPending_ < lines_.size() && Clock::now() < deadline);
    if (changed) {
        positionRows(first);
        restoreViewport(anchor, inset, bottom);
        InvalidateRect(window_, nullptr, FALSE);
    }
}

const std::vector<EditorView::Cell>& EditorView::lineLayout(std::size_t index) {
    auto found = layouts_.find(index);
    if (found != layouts_.end()) return found->second;
    if (layouts_.size() >= 512) layouts_.clear();
    return layouts_.try_emplace(index, layoutCells(lines_[index])).first->second;
}

std::size_t EditorView::lineAt(float y) const {
    const auto line = std::ranges::upper_bound(lines_, y, {}, &Line::bottom);
    return std::min(static_cast<std::size_t>(line - lines_.begin()), lines_.size() - 1);
}

std::size_t EditorView::lineFor(long position) const {
    const auto line = std::ranges::upper_bound(lines_, position, {}, &Line::start);
    if (line!=lines_.begin() && std::prev(line)->embedded && std::prev(line)->start==position)
        return std::ranges::lower_bound(lines_,position,{},&Line::start)-lines_.begin();
    return line == lines_.begin() ? 0 : static_cast<std::size_t>(line - lines_.begin() - 1);
}

long EditorView::hit(float x, float y) {
    if (lines_.empty()) return 0;
    if (y >= lines_.back().bottom) return lines_.back().end;
    const auto index = lineAt(y);
    const auto& line = lines_[index];
    if (line.drawing()) {
        const auto& block=*blockOf(line);
        return block.rows[block.kind==MarkdownBlock::Kind::code ? 1 : 0].start;
    }
    if (const auto* block=blockOf(line); block && block->kind==MarkdownBlock::Kind::embed) {
        const auto marker=text_.find(L"![[",line.start);
        return marker<static_cast<std::size_t>(line.end) ? static_cast<long>(marker+1) : line.start;
    }
    const auto& cells = lineLayout(index);
    if (cells.empty()) return line.start;
    auto cell = std::ranges::find_if(cells, [x](const auto& value) { return x < value.left + value.width; });
    if (cell == cells.end()) --cell;
    if (const auto* block = blockOf(line); block && block->kind == MarkdownBlock::Kind::table) {
        const auto inset = nestingInset(line);
        const auto width = (layoutWidth_-inset)/cells.size();
        const auto col = static_cast<std::size_t>(std::clamp((x-inset)/width,0.f,float(cells.size()-1)));
        cell = cells.begin()+col;
        while (cell != cells.begin() && cell->content->sourceLength < 0) --cell;
    }
    BOOL trailing = FALSE;
    BOOL inside = FALSE;
    DWRITE_HIT_TEST_METRICS metrics{};
    if (!cell->layout || FAILED(cell->layout->HitTestPoint(x - cell->left, std::max(0.0f, y - line.top),
                                               &trailing, &inside, &metrics)))
        return line.start;
    return sourcePosition(*cell, line, metrics.textPosition + (trailing ? metrics.length : 0));
}

EditorView::Caret EditorView::caretAt(long position) {
    if (lines_.empty()) return {0, 0, lineHeight};
    const auto index = lineFor(position);
    const auto& line = lines_[index];
    float x = 0;
    float y = 0;
    DWRITE_HIT_TEST_METRICS metrics{};
    const auto& cells = lineLayout(index);
    if (!cells.empty()) {
        auto cell = std::ranges::find_if(cells, [position](const auto& value) {
            return !value.content || (!value.content->sourcePositions.empty() &&
                   position <= value.content->sourceStart + value.content->sourcePositions.back() + 1);
        });
        if (revealed_.cell && revealed_.line == line.start && revealed_.cell->column < cells.size())
            cell = cells.begin()+revealed_.cell->column;
        if (cell == cells.end()) --cell;
        const auto length = cell->content ? cell->content->text.size() :
                            static_cast<std::size_t>(line.end - line.start);
        const auto relative = displayPosition(*cell, line, position);
        const bool atEnd = length && relative >= length;
        if (cell->layout)
            cell->layout->HitTestTextPosition(relative - (atEnd ? 1 : 0), atEnd, &x, &y, &metrics);
        x += cell->left;
    }
    return {x, y + line.top, metrics.height > 0 ? metrics.height : lineHeight};
}

CHARRANGE EditorView::selection() const {
    const auto selected = buffer_.selection();
    return {selected.start(), selected.end()};
}

EditorView::Selection EditorView::saveSelection() const {
    return buffer_.selection();
}

void EditorView::restoreSelection(Selection saved) {
    preferredX_ = -1;
    select(saved.anchor, saved.caret);
}

long EditorView::caretPosition() const {
    return saveSelection().caret;
}

void EditorView::select(long anchor, long position) {
    if (anchor < 0) position = anchor = buffer_.selection().end();
    if (position < 0) position = buffer_.size();
    if (live_ && !dragging_ && anchor==position && !folded_.empty()) {
        if (std::erase_if(folded_,[&](const auto& fold) {
            return position>fold.first && position<fold.second && text_.find(L'\r',fold.first)<size_t(position);
        })) needsLayout_=true;
    }
    buffer_.select({anchor, position});
    selectionChanged();
}

void EditorView::setOffset(double value) {
    const auto view = std::max(1.0f, std::floor(page() * scale()));
    const double limit = lines_.empty() ? 0 :
        std::max(0.0f, std::ceil(lines_.back().bottom * scale()) - view);
    const auto next = std::clamp(value, 0.0, limit);
    if (next == offset_) return;
    offset_ = next;
    SCROLLINFO position{sizeof(SCROLLINFO), SIF_POS, 0, 0, 0,
                        static_cast<int>(std::lround(offset_)), 0};
    SetScrollInfo(window_, SB_VERT, &position, FALSE);
    rail_();
    InvalidateRect(window_, nullptr, FALSE);
}

void EditorView::updateRail() {
    const auto view = static_cast<UINT>(std::max(1.0f, std::floor(page() * scale())));
    const auto content = lines_.empty() ? 0 : static_cast<int>(std::ceil(lines_.back().bottom * scale()));
    SCROLLINFO scroll{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL,
                      0, std::max(0, content - 1), view, static_cast<int>(std::lround(offset_)), 0};
    SetScrollInfo(window_, SB_VERT, &scroll, FALSE);
    rail_();
}

void EditorView::revealCaret() {
    ensureLayout();
    if (lines_.empty()) return;
    const auto position = caretPosition();
    const auto index = lineFor(position);
    // Navigation can jump past the measured viewport. Resolve the destination
    // and the rows that will share its page before computing a scroll offset.
    const bool below = lines_[index].top >= offset_ / scale() + page();
    if (nextPending_ < lines_.size() && (below || lines_[index].pending) &&
        measureBand(index, below, page() + 2 * lineHeight))
        updateRail();
    const auto caret = caretAt(position);
    const auto y = offset_ / scale();
    if (caret.y < y) setOffset(caret.y * scale());
    else if (caret.y + caret.height > y + page())
        setOffset((caret.y + caret.height - page()) * scale());
    measureViewport();
    selectionChanged();
}

bool EditorSurface::createTarget() {
    if (target_) return true;
    RECT area{};
    GetClientRect(window_, &area);
    if (area.right <= 0 || area.bottom <= 0) return false;
    dpi_ = GetDpiForWindow(window_);
    const auto options = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        static_cast<float>(dpi_), static_cast<float>(dpi_));
    if (FAILED(d2d_->CreateHwndRenderTarget(options,
            D2D1::HwndRenderTargetProperties(window_, D2D1::SizeU(area.right, area.bottom)),
            target_.GetAddressOf()))) return false;
    if (FAILED(target_->CreateSolidColorBrush(color(ui::colors().text), brush_.ReleaseAndGetAddressOf())) ||
        FAILED(target_->CreateSolidColorBrush(color(ui::colors().accent), linkBrush_.ReleaseAndGetAddressOf())) ||
        FAILED(target_->CreateSolidColorBrush(color(ui::colors().code), codeBrush_.ReleaseAndGetAddressOf()))) {
        discardTarget();
        return false;
    }
    for (auto& syntax : syntaxBrushes_) {
        if (FAILED(target_->CreateSolidColorBrush(color(ui::colors().text), syntax.ReleaseAndGetAddressOf()))) {
            discardTarget();
            return false;
        }
    }
    target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    return true;
}

void EditorView::refreshImages() {
    if (!live_ || lines_.empty()) return;
    const auto y = static_cast<float>(offset_ / scale());
    const auto anchor = lineAt(y);
    const auto inset = y - lines_[anchor].top;
    const bool bottom = atBottom();
    auto first = lines_.size();
    for (auto i = anchor; i < lines_.size() && lines_[i].top < y + page(); ++i) {
        const auto* block = blockOf(lines_[i]);
        const auto& diagram = lines_[i].diagram;
        if (diagram.empty() && (!block || block->kind != MarkdownBlock::Kind::image)) continue;
        const auto height = diagram.empty()
            ? surface_->images_.height(block->type, block->imageSize, layoutWidth_ - nestingInset(lines_[i]))
            : surface_->images_.height(diagram, {}, layoutWidth_, EditorImages::diagramKind(ui::colors().dark));
        if (height == lines_[i].height) continue;
        lines_[i].height = height;
        first = std::min(first, i);
    }
    if (first != lines_.size()) {
        positionRows(first);
        restoreViewport(anchor, inset, bottom);
    }
}

void EditorView::paint() {
    PAINTSTRUCT state{};
    const auto dc = BeginPaint(window_, &state);
    ensureLayout();
    const auto& theme = ui::colors();
    if (!surface_->createTarget()) {
        ui::fill(dc, state.rcPaint, theme.paper);
        EndPaint(window_, &state);
        return;
    }
    if (!surface_->images_.empty() && !dragging_) refreshImages();
    surface_->images_.beginFrame();
    surface_->target_->BeginDraw();
    surface_->background_.paint(window_,*surface_->target_.Get(),theme.paper,surface_->backdrop);
    surface_->linkBrush_->SetColor(color(theme.link));
    surface_->codeBrush_->SetColor(color(theme.code));
    updateCodeColors();
    surface_->target_->PushAxisAlignedClip(D2D1::RectF(0, topInset, viewportWidth(), topInset + page()),
                                 D2D1_ANTIALIAS_MODE_ALIASED);
    const auto range = selection();
    const auto viewTop = static_cast<float>(offset_ / scale());
    if (!lines_.empty()) {
        const auto firstVisible = lineAt(viewTop);
        for (auto i = firstVisible; i < lines_.size() && lines_[i].top < viewTop + page(); ++i) {
            const auto& line = lines_[i];
            const auto y = line.top - viewTop + topInset;
            if (const auto* block = blockOf(line); block && block->kind == MarkdownBlock::Kind::code &&
                !line.drawing() && (i == firstVisible || line.row == 0)) {
                const auto first = i - line.row;
                const auto top = lines_[first].top - viewTop + topInset;
                const auto bottom = lines_[first + block->rows.size() - 1].bottom - viewTop + topInset;
                surface_->brush_->SetColor(color(theme.codeBlock));
                surface_->target_->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(inset_ + nestingInset(line), top, inset_ + layoutWidth_, bottom), 8, 8), surface_->brush_.Get());
            }
            const auto& cells = lineLayout(i);
            drawDecoration(line, cells, y);
            if (line.foldEnd>=0) {
                bool closed=folded_.contains(line.start);
                float cx=inset_-13,cy=y+std::min(20.f,line.height/2);
                auto point=[&](float u,float v){return D2D1::Point2F(cx+(closed?v:u),cy+(closed?u:v));};
                surface_->brush_->SetColor(color(closed?theme.accent:theme.secondary));
                for (float side:{-4.f,4.f})
                    surface_->target_->DrawLine(point(side,-2),point(0,2),surface_->brush_.Get(),1.6f);
            }
            for (const auto& cell : cells) drawInlineBackgrounds(cell, y);
            const long start = std::max(range.cpMin, line.start);
            const long end = std::min(range.cpMax, line.end);
            for (const auto& cell : cells) {
                if (start >= end || !cell.layout) continue;
                const auto first = displayPosition(cell, line, start);
                const auto last = displayPosition(cell, line, end);
                if (first >= last) continue;
                UINT32 count = 0;
                cell.layout->HitTestTextRange(first, last-first, inset_+cell.left, y, nullptr, 0, &count);
                if (count) {
                    std::vector<DWRITE_HIT_TEST_METRICS> boxes(count);
                    if (SUCCEEDED(cell.layout->HitTestTextRange(first, last-first, inset_+cell.left, y,
                                                           boxes.data(), count, &count))) {
                        surface_->brush_->SetColor(glass::enabled()?D2D1::ColorF(GetRValue(theme.accent)/255.f,GetGValue(theme.accent)/255.f,GetBValue(theme.accent)/255.f,.32f):color(theme.selection));
                        for (const auto& box : boxes)
                            surface_->target_->FillRectangle(D2D1::RectF(box.left, box.top, box.left + box.width,
                                                               box.top + box.height), surface_->brush_.Get());
                    }
                }
            }
            if (i + 1 < lines_.size() && range.cpMin <= line.end && range.cpMax > line.end) {
                const auto endCaret = caretAt(line.end);
                const auto x = inset_ + endCaret.x;
                const auto top = endCaret.y - viewTop + topInset;
                surface_->brush_->SetColor(glass::enabled()?D2D1::ColorF(GetRValue(theme.accent)/255.f,GetGValue(theme.accent)/255.f,GetBValue(theme.accent)/255.f,.32f):color(theme.selection));
                surface_->target_->FillRectangle(D2D1::RectF(x, top, x + 6, top + lineHeight), surface_->brush_.Get());
            }
            for (const auto& cell : cells) drawCell(cell, y, textColor(line));
        }
    }
    if (GetFocus() == window_) {
        const auto caret = caretAt(caretPosition());
        const auto x = caret.x + inset_;
        const auto y = caret.y - viewTop + topInset;
        if (caretOn_ && range.cpMin == range.cpMax) {
            surface_->brush_->SetColor(color(theme.text));
            surface_->target_->FillRectangle(D2D1::RectF(x, y + 2, x + 1.0f, y + caret.height - 2), surface_->brush_.Get());
        }
        SetCaretPos(static_cast<int>(x * scale()), static_cast<int>(y * scale()));
    }
    surface_->target_->PopAxisAlignedClip();
    if (FAILED(surface_->target_->EndDraw())) {
        surface_->discardTarget();
        InvalidateRect(window_, nullptr, FALSE);
    }
    EndPaint(window_, &state);
}

// Apply the entire command as one edit, including multi-line selections.
// Keep the inner text selected so a second invocation removes the marks.
void EditorView::toggleMarkup(std::wstring_view marker) {
    if (!edited_ || composing_ || marker.empty()) return;
    const auto original = saveSelection();
    const auto source = content();
    const std::wstring_view text(*source);
    auto from = original.start(), to = original.end();
    const auto n = static_cast<long>(marker.size());
    const auto surrounds = [&](long count) {
        if (from < count || to + static_cast<std::size_t>(count) > text.size()) return false;
        for (long i = 0; i < count; ++i)
            if (text[from-i-1] != marker.front() || text[to+i] != marker.front()) return false;
        return true;
    };
    // One star inside a pair of bold markers should add italic.
    const bool combine = marker == L"*" && surrounds(2) && !surrounds(3);
    if (!combine && surrounds(n)) {
        from -= n;
        to += n;
    }
    const auto input = text.substr(from, to - from);
    const auto marked = [&](std::wstring_view part) {
        return part.size() >= marker.size() * 2 && part.starts_with(marker) && part.ends_with(marker);
    };
    bool unwrap = true;
    for (std::size_t i = 0; i < input.size();) {
        const auto end = input.find(L'\r', i);
        const auto part = input.substr(i, end - i);
        if (!part.empty() && !marked(part)) unwrap = false;
        if (end == input.npos) break;
        i = end + 1;
    }
    const bool empty = input.empty();
    std::wstring out;
    for (std::size_t i = 0;;) {
        const auto end = input.find(L'\r', i);
        auto part = input.substr(i, end - i);
        if (empty || !part.empty()) {
            if (unwrap && !empty) out += part.substr(n, part.size() - 2 * n);
            else out.append(marker).append(part).append(marker);
        }
        if (end == input.npos) break;
        out += L'\r';
        i = end + 1;
    }
    if (input == out) return;
    const auto inner = !unwrap || empty;
    const auto first = from + (inner && !input.starts_with(L'\r') ? n : 0);
    const auto last = from + static_cast<long>(out.size()) - (inner && !input.ends_with(L'\r') ? n : 0);
    interrupt_();
    if (!buffer_.replace({from, to}, out)) return;
    buffer_.select(original.anchor > original.caret ? Selection{last, first} : Selection{first, last});
    edited({from, to});
}

POINT EditorView::completionAnchor() {
    ensureLayout();
    const auto caret = caretAt(caretPosition());
    return {static_cast<LONG>((caret.x + inset_) * scale()),
            static_cast<LONG>((caret.y + topInset + caret.height) * scale() - offset_)};
}

void EditorView::completeLink(long from, long to, std::wstring_view text) {
    select(from,to);
    replace(text);
}

bool EditorView::applyLinks(const std::vector<LinkChange>& changes) {
    if (changes.empty()) return true;
    if (composing_ || dragging_) return false;
    const auto original = content();
    const auto first = changes.front().start, last = changes.back().end;
    auto selection = saveSelection();
    std::wstring replacement;
    long cursor = first;
    for (const auto& change : changes) {
        replacement.append(*original,cursor,change.start-cursor);
        replacement += change.replacement;
        cursor = change.end;
    }
    for (auto it = changes.rbegin(); it != changes.rend(); ++it) {
        for (auto* pos : {&selection.anchor, &selection.caret})
            if (*pos > it->start)
                *pos = std::max(0L,*pos-it->end) + it->start + static_cast<long>(it->replacement.size());
    }
    if (!buffer_.replace({first,last},replacement)) return false;
    buffer_.select(selection);
    needsText_ = true;
    selectionChanged();
    edited_();
    return true;
}

void EditorView::addProperty() {
    if (!edited_ || composing_) return;
    const auto raw = content();
    const auto end = frontmatterEnd(*raw);
    const auto at = end ? static_cast<long>(raw->rfind(L'\r',end-2)+1) : 0L;
    std::wstring key=L"property";
    for (int n=2; end && raw->find(L"\r"+key+L":")<end; ++n) key=L"property"+std::to_wstring(n);
    const auto value = end ? key+L": \r" : L"---\r"+key+L": \r---\r";
    const auto first = at+(end ? 0 : 4);
    interrupt_();
    if (buffer_.replace({at,at},value)) {
        buffer_.select({first,first+static_cast<long>(key.size())});
        edited({at,at});
    }
}

bool EditorView::moveProperty(bool backwards) {
    if (!live_ || composing_) return false;
    ensureLayout();
    const auto range=selection();
    const auto* block=preview_->blockAt(range.cpMin);
    if (!block || block->kind!=MarkdownBlock::Kind::properties || revealed_.line<0) return false;
    const auto i=lineFor(range.cpMin);
    if (i>=block->rows.size()) return false;
    const auto& row=block->rows[i];
    const BlockText* target=nullptr;
    if (row.cells.size()==2 && (range.cpMin<row.cells.back().sourceStart)!=backwards)
        target=&row.cells[backwards ? 0 : 1];
    else if (backwards && i>1) target=&block->rows[i-1].cells.back();
    else if (!backwards && i+2<block->rows.size()) target=&block->rows[i+1].cells.front();
    if (target) select(target->sourceStart,target->sourceStart+target->sourceLength);
    else if (!backwards) {
        const auto end=block->end;
        if (end==block->lastText) {
            if (buffer_.replace({end,end},L"\r")) edited({end,end});
        } else select(end,end);
    }
    revealCaret();
    return true;
}

void EditorView::insertLink() {
    if (!edited_ || composing_) return;
    const auto range = selection();
    auto label = std::wstring(snapshot().substr(range.cpMin, range.cpMax-range.cpMin));
    if (label.find(L'\r') != label.npos) return;
    const auto cursor = label.empty() ? range.cpMin+1 : range.cpMax+3;
    replace(L"[" + label + L"]()", TextBuffer::Action::single, cursor);
}

bool EditorView::editGrid(TableAction action) {
    if (!live_ || composing_ || !edited_) return false;
    ensureLayout();
    if (!revealed_.cell) return false;
    const auto* table = preview_->blockAt(revealed_.line);
    if (!table) return false;
    const auto change = editTable(*table,text_,*revealed_.cell,action);
    if (!change) return false;
    interrupt_();
    // Retain unchanged rows in the text buffer and the undo history.
    auto before = text_.substr(change->start,change->end-change->start);
    std::wstring_view after(change->text);
    long first = change->start;
    while (!before.empty() && !after.empty() && before.front() == after.front()) {
        before.remove_prefix(1);
        after.remove_prefix(1);
        ++first;
    }
    while (!before.empty() && !after.empty() && before.back() == after.back()) {
        before.remove_suffix(1);
        after.remove_suffix(1);
    }
    const Selection range{first,first+static_cast<long>(before.size())};
    if (buffer_.replace(range,after,TextBuffer::Action::single,change->caret)) edited(range);
    return true;
}

bool EditorView::moveTableCell(bool backwards) {
    if (!live_ || composing_) return false;
    ensureLayout();
    if (!revealed_.cell) {
        const auto pos = selection();
        const auto* first = preview_->blockAt(pos.cpMin);
        if (!first || first->kind != MarkdownBlock::Kind::table || pos.cpMin != pos.cpMax ||
            pos.cpMin != first->start) return false;
        const auto& cell = first->rows.front().cells.front();
        restoreSelection({cell.sourceStart,cell.sourceStart+cell.sourceLength});
        revealCaret();
        return true;
    }
    const auto* table = preview_->blockAt(revealed_.line);
    const auto& rows = table->rows;
    auto row = revealed_.cell->row;
    auto col = revealed_.cell->column;
    if (backwards) {
        if (!col && !row) return true;
        if (!col) col = rows[--row].cells.size();
        do { --col; } while (col && rows[row].cells[col].sourceLength < 0);
    } else if (++col == rows[row].cells.size() || rows[row].cells[col].sourceLength < 0) {
        if (++row == rows.size()) {
            if (!editGrid(TableAction::below)) return true;
            ensureLayout();
            table = preview_->blockAt(caretPosition());
            if (!table || table->kind != MarkdownBlock::Kind::table) return true;
        }
        col = 0;
    }
    const auto& cell = table->rows[row].cells[col];
    restoreSelection({cell.sourceStart,cell.sourceStart+cell.sourceLength});
    revealCaret();
    return true;
}

bool EditorView::enterTableRow() {
    if (!live_ || composing_) return false;
    ensureLayout();
    if (!revealed_.cell) return false;
    const auto* table = preview_->blockAt(revealed_.line);
    if (GetKeyState(VK_SHIFT) < 0) {
        const auto end = table->end;
        if (end == table->lastText) {
            if (buffer_.replace({end,end},L"\r")) edited({end,end});
        } else {
            select(end,end);
            revealCaret();
        }
        return true;
    }
    const auto& rows = table->rows;
    const auto next = revealed_.cell->row+1;
    if (next == rows.size()) return editGrid(TableAction::below);
    const auto& cells = rows[next].cells;
    auto col = revealed_.cell->column;
    while (col && cells[col].sourceLength < 0) --col;
    const auto& cell = cells[col];
    restoreSelection({cell.sourceStart,cell.sourceStart+cell.sourceLength});
    revealCaret();
    return true;
}

bool EditorView::continueList() {
    const auto range = selection();
    if (!live_ || range.cpMin != range.cpMax || GetKeyState(VK_SHIFT) < 0) return false;
    ensureLayout();
    const auto& row = lines_[lineFor(range.cpMin)];
    const auto* block = preview_->blockAt(range.cpMin);
    if (range.cpMin != row.end || !block || block->kind != MarkdownBlock::Kind::bullets) return false;
    const auto raw = text_.substr(row.start, row.end-row.start);
    const auto prefixEnd = raw.find_first_not_of(L" \t>");
    const auto quote = raw.substr(0, prefixEnd).rfind(L'>');
    const auto offset = quote == raw.npos ? 0 : quote+1;
    const auto line = raw.substr(offset);
    const auto prefix = listPrefix(line);
    if (!prefix) return false;
    if (line.size() == prefix->length) {
        const Selection removed{row.start + static_cast<long>(offset), row.end};
        if (buffer_.replace(removed, L"")) edited(removed);
        return true;
    }
    std::wstring next(line.substr(0, prefix->length));
    if (prefix->checkbox >= 0) next[prefix->checkbox] = L' ';
    if (prefix->numbered) {
        const auto count = next.find_first_not_of(L"0123456789", prefix->indent) - prefix->indent;
        next.replace(prefix->indent, count, std::to_wstring(std::stoul(next.substr(prefix->indent,count))+1));
    }
    replace(L"\r" + std::wstring(raw.substr(0,offset)) + next);
    return true;
}

bool EditorView::shortcut(const MSG& message) {
    if (message.hwnd != window_ || message.message != WM_KEYDOWN || GetKeyState(VK_MENU) < 0)
        return false;
    const bool control = GetKeyState(VK_CONTROL) < 0;
    const bool shift = GetKeyState(VK_SHIFT) < 0;
    UINT action = 0;
    switch (message.wParam) {
        case 'Z': if (control) action = shift ? EM_REDO : EM_UNDO; break;
        case 'Y': if (control && !shift) action = EM_REDO; break;
        case 'C': if (control) action = WM_COPY; break;
        case 'X': if (control) action = WM_CUT; break;
        case 'V': if (control) action = WM_PASTE; break;
        case VK_INSERT:
            if (control) action = WM_COPY;
            else if (shift) action = WM_PASTE;
            break;
        case VK_DELETE: if (shift) action = WM_CUT; break;
    }
    if (!action) return false;
    SendMessageW(window_, action, 0, 0);
    return true;
}

bool EditorView::updateLine(Selection replaced) {
    if (needsLayout_ || needsText_ || lines_.empty()) return false;
    const auto index = lineFor(replaced.start());
    auto& row = lines_[index];
    if (row.block != std::wstring::npos || row.start > replaced.start() ||
        replaced.end() > row.end) return false;

    const auto next = content();
    const auto delta = buffer_.size() - static_cast<long>(text_.size());
    const auto end = row.end + delta;
    if (selection().cpMin < row.start || selection().cpMax > end) return false;
    const auto inserted = replaced.end() - replaced.start() + delta;
    if (std::wstring_view(*next).substr(replaced.start(), inserted).find(L'\r') != text_.npos)
        return false;
    std::optional<std::size_t> paragraph;
    if (live_) {
        // Moving out of an editing row or block also changes its presentation.
        if (revealed_.firstBlock != std::wstring::npos ||
            (revealed_.line >= 0 && revealed_.line != row.start)) return false;
        paragraph = preview_->updateLine(next, row.start, end);
        if (!paragraph) return false;
        revealed_ = preview_->reveal(selection());
    }

    rendered_ = next;
    text_ = *rendered_;
    // No row moved in the vector. Keep DirectWrite layouts and wrap heights
    // for all other rows. Their character maps are relative to the row/cell.
    layouts_.erase(index);
    row.end = end;
    row.formatted.reset();
    row.heading = 0;
    row.paragraph.reset();
    if (paragraph) describeParagraph(row, *paragraph);
    if (delta) {
        if (!folded_.empty()) {
            std::map<long,long> moved;
            for (const auto& [start,stop]:folded_)
                moved[start>row.start?start+delta:start]=stop>row.start?stop+delta:stop;
            folded_.swap(moved);
        }
        for (auto& line:lines_) if (line.foldEnd>row.start) line.foldEnd+=delta;
        for (auto i = index + 1; i < lines_.size(); ++i) {
            auto& later = lines_[i];
            later.start += delta;
            later.end += delta;
            if (later.formatted) later.formatted->sourceStart += delta;
        }
    }
    const auto height = row.height;
    row.pending = rowNeedsMeasurement(row);
    if (row.pending) measure(index);
    else {
        row.height = lineHeight;
        while (nextPending_ < lines_.size() && !lines_[nextPending_].pending) ++nextPending_;
    }
    if (height != row.height) {
        positionRows(index);
        updateRail();
        setOffset(offset_);
    }
    return true;
}

void EditorView::edited(Selection replaced) {
    preferredX_ = -1;
    needsText_ = !updateLine(replaced);
    selectionChanged();
    edited_();
    revealCaret();
}

void EditorView::replace(std::wstring_view text, TextBuffer::Action action, long caretAfter) {
    if (!edited_) return;
    interrupt_();
    const auto range = saveSelection();
    if (text.empty() && clearEdgeCell(range)) return;
    if (live_ && range.start()==range.end() && range.start()==buffer_.size() && !text.empty() &&
        text.front()!=L'\r' && !needsText_ && !preview_->blocks().empty()) {
        const auto& first=preview_->blocks().front();
        if (first.kind==MarkdownBlock::Kind::properties && first.lastText==range.start()) {
            if (buffer_.replace(range,L"\r"+std::wstring(text))) edited(range);
            return;
        }
    }
    if (buffer_.replace(range, text, action, caretAfter)) edited(range);
}

bool EditorView::clearEdgeCell(Selection range) {
    if (!live_ || range.start() == range.end()) return false;
    ensureLayout();
    if (!revealed_.cell || range.start() != revealed_.cell->start ||
        range.end() != revealed_.cell->end) return false;
    // For "A | B", deleting A or B would turn the remaining separator
    // into an outer pipe and silently remove a column.
    const auto& row = lines_[lineFor(range.start())];
    const auto prefix = text_.substr(row.start,range.start()-row.start);
    const auto suffix = text_.substr(range.end(),row.end-range.end());
    const bool left = prefix.find_first_not_of(L" \t>") == prefix.npos;
    const bool right = suffix.find_first_not_of(L" \t") == suffix.npos;
    if (!left && !right) return false;
    const auto caret = range.start() + (left ? 2 : 0);
    if (buffer_.replace(range,left ? L"| " : L" |",TextBuffer::Action::single,caret)) edited(range);
    return true;
}

void EditorView::erase(bool forward, bool word) {
    if (!edited_) return;
    interrupt_();
    ensureLayout();
    auto range = saveSelection();
    auto action = TextBuffer::Action::single;
    if (range.anchor == range.caret) {
        range.caret = buffer_.adjacent(range.anchor, forward, word);
        if (live_ && !preview_->blocks().empty()) {
            const auto& first=preview_->blocks().front();
            if (first.kind==MarkdownBlock::Kind::properties && range.anchor>=first.end &&
                range.caret<first.end) return;
        }
        if (revealed_.cell)
            range.caret = std::clamp(range.caret,revealed_.cell->start,revealed_.cell->end);
        if (!word) action = forward ? TextBuffer::Action::forwardDelete : TextBuffer::Action::backspace;
    }
    if (!clearEdgeCell(range) && buffer_.replace(range, {}, action)) edited(range);
}

void EditorView::paste() {
    if (!edited_ || !OpenClipboard(window_)) return;
    std::wstring text;
    if (auto files=GetClipboardData(CF_HDROP)) {
        insertAttachments(files,nullptr);
        CloseClipboard();
        return;
    }
    if (auto bitmap=GetClipboardData(CF_BITMAP)) {
        auto copy=static_cast<HBITMAP>(CopyImage(bitmap,IMAGE_BITMAP,0,0,LR_CREATEDIBSECTION));
        CloseClipboard();
        if (copy) {
            insertAttachments(nullptr,copy);
            DeleteObject(copy);
        }
        return;
    }
    if (const auto handle = GetClipboardData(CF_UNICODETEXT)) {
        if (auto* data = static_cast<const wchar_t*>(GlobalLock(handle))) {
            const auto capacity = GlobalSize(handle) / sizeof(wchar_t);
            const auto end = std::find(data, data + capacity, L'\0');
            if (end != data + capacity) text.assign(data, end);
            GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    if (text.empty()) return;
    ensureLayout();
    if (revealed_.cell) {
        const auto start = revealed_.cell->start;
        text = tableInput(text,text_.substr(start,selection().cpMin-start));
    }
    replace(text);
}

bool EditorView::typeBacktick() {
    if (!live_) return false;
    ensureLayout();
    const auto range = selection();
    const auto position = range.cpMin;
    const auto* block = lines_.empty() ? nullptr : blockOf(lines_[lineFor(position)]);
    if (block && block->kind == MarkdownBlock::Kind::code) return false;
    const std::wstring_view doc(text_);
    const auto from = position > 0 ? doc.rfind(L'\r', position - 1) : doc.npos;
    const auto start = from == doc.npos ? 0 : from + 1;
    const auto prior = doc.substr(start, position - start);
    const auto indent = prior.find_first_not_of(L' ');
    std::wstring replacement;
    long caret = position + 1;
    if (range.cpMin != range.cpMax) {
        const auto selected = doc.substr(position, range.cpMax - position);
        if (selected.find_first_of(L"`\r") != selected.npos) return false;
        replacement = L"`" + std::wstring(selected) + L"`";
        caret = range.cpMax + 2;
    } else if (indent <= 3 && prior.substr(indent) == L"``" &&
               (static_cast<std::size_t>(position) == doc.size() || doc[position] == L'\r')) {
        replacement = L"`\r" + std::wstring(indent, L' ') + L"```";
    } else if (static_cast<std::size_t>(position) < doc.size() && doc[position] == L'`') {
        select(caret, caret);
        revealCaret();
        return true;
    } else {
        if ((!prior.empty() && prior.back() == L'`') ||
            (static_cast<std::size_t>(position) < doc.size() &&
             (std::iswalnum(doc[position]) || doc[position] == L'_'))) return false;
        replacement = L"``";
    }
    replace(replacement, TextBuffer::Action::single, caret);
    return true;
}

void EditorView::keyboard(WPARAM key, LPARAM) {
    interrupt_();
    ensureLayout();
    const bool control = GetKeyState(VK_CONTROL) < 0;
    const bool shift = GetKeyState(VK_SHIFT) < 0;
    if (key == VK_UP || key == VK_DOWN || key == VK_PRIOR || key == VK_NEXT ||
        (!control && (key == VK_HOME || key == VK_END))) {
        const auto selected = saveSelection();
        const auto position = selected.caret;
        const auto current = caretAt(position);
        long next = position;
        if (control && (key == VK_UP || key == VK_DOWN) && !lines_.empty()) {
            const auto line = lineFor(position);
            if (key == VK_UP) {
                next = position == lines_[line].start && line > 0 ?
                    lines_[line - 1].start : lines_[line].start;
            } else {
                next = line + 1 < lines_.size() ? lines_[line + 1].start : lines_.back().end;
            }
            preferredX_ = -1;
        } else if (revealed_.cell && (key == VK_HOME || key == VK_END)) {
            next = key == VK_HOME ? revealed_.cell->start : revealed_.cell->end;
            preferredX_ = -1;
        } else if (key == VK_HOME || key == VK_END) {
            next = hit(key == VK_HOME ? -1.0f : layoutWidth_ + 1, current.y + current.height / 2);
            preferredX_ = -1;
        } else {
            if (preferredX_ < 0) preferredX_ = current.x;
            const auto pageStep = std::max(lineHeight, page() - lineHeight);
            const auto target = key == VK_UP ? current.y - 1 :
                                key == VK_DOWN ? current.y + current.height + 1 :
                                current.y + (key == VK_PRIOR ? -pageStep : pageStep);
            next = hit(preferredX_, target);
        }
        select(shift ? selected.anchor : next, next);
        revealCaret();
        return;
    }
    if (control && key == 'A') {
        select(0, buffer_.size());
        return;
    }
    if (key == VK_DELETE || (key == VK_BACK && control)) {
        erase(key == VK_DELETE, control);
        return;
    }
    const auto range = saveSelection();
    long next;
    if (key == VK_LEFT || key == VK_RIGHT) {
        const bool forward = key == VK_RIGHT;
        if (!shift && !control && range.start() != range.end())
            next = forward ? range.end() : range.start();
        else next = buffer_.adjacent(range.caret, forward, control);
        if (revealed_.cell && (next < revealed_.cell->start || next > revealed_.cell->end)) {
            const auto& active = *revealed_.cell;
            const auto& cells = preview_->blockAt(revealed_.line)->rows[active.row].cells;
            if (!shift && forward && active.column+1 < cells.size() && cells[active.column+1].sourceLength >= 0)
                next = cells[active.column+1].sourceStart;
            else if (!shift && !forward && active.column) {
                const auto& previous = cells[active.column-1];
                next = previous.sourceStart + previous.sourceLength;
            } else next = forward ? active.end : active.start;
        }
    } else if (control && (key == VK_HOME || key == VK_END)) {
        next = key == VK_HOME ? 0 : buffer_.size();
    } else return;
    preferredX_ = -1;
    select(shift ? range.anchor : next, next);
    revealCaret();
}

std::optional<long> EditorView::linkHit(float x,float y) {
    if (!live_ || lines_.empty() || y<0 || y>=lines_.back().bottom) return {};
    auto index=lineAt(y);
    const auto& line=lines_[index];
    if (line.embedded) return {};
    for (const auto& cell:lineLayout(index)) {
        if (!cell.layout || !cell.content) continue;
        BOOL trailing=FALSE,inside=FALSE;
        DWRITE_HIT_TEST_METRICS m{};
        if (FAILED(cell.layout->HitTestPoint(x-cell.left,y-line.top,&trailing,&inside,&m)) || !inside) continue;
        for (const auto& run:cell.content->runs) {
            if (run.style!=BlockStyle::link || m.textPosition<run.start || m.textPosition>=run.start+run.length) continue;
            // Leave a narrow edit zone at both ends, even for a one-letter alias.
            const float edge=std::min(3.f,m.width*.25f);
            if ((m.textPosition==run.start && x-cell.left<m.left+edge) ||
                (m.textPosition+1==run.start+run.length && x-cell.left>m.left+m.width-edge)) return {};
            return sourcePosition(cell,line,m.textPosition);
        }
    }
    return {};
}

void EditorView::pointer(LPARAM position, bool extend, bool word) {
    ensureLayout();
    const auto x = GET_X_LPARAM(position) / scale() - inset_;
    const auto y = GET_Y_LPARAM(position) / scale() - topInset + static_cast<float>(offset_ / scale());
    const auto next = hit(x, y);
    if (word) {
        const auto range = buffer_.wordAt(next);
        select(range.anchor, range.caret);
    } else {
        const auto previous = saveSelection();
        if (extend && previous.caret == next) return;
        select(extend ? previous.anchor : next, next);
    }
    preferredX_ = -1;
}

bool EditorView::imageAt(float x,float y) const {
    if (!live_ || lines_.empty() || y<0 || y>=lines_.back().bottom) return false;
    const auto& line=lines_[lineAt(y)];
    const auto* block=blockOf(line);
    if (!block || block->kind!=MarkdownBlock::Kind::image) return false;
    const auto dot=block->type.rfind(L'.');
    if (dot!=std::wstring::npos && !_wcsnicmp(block->type.c_str()+dot,L".pdf",4)) return false;
    const auto left=nestingInset(line);
    const auto size=surface_->images_.displayed(block->type,block->imageSize,layoutWidth_-left);
    return x>=left && x<left+size.width && y>=line.top+4 && y<line.top+4+size.height;
}

void EditorView::contextMenu(LPARAM position) {
    ensureLayout();
    bool onImage=false;
    POINT point{GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    if (point.x == -1 && point.y == -1) {
        GetCaretPos(&point);
        ClientToScreen(window_, &point);
    } else if (live_) {
        auto client = point;
        ScreenToClient(window_,&client);
        const auto x = client.x / scale() - inset_;
        const auto y = client.y / scale() - topInset + static_cast<float>(offset_/scale());
        onImage=imageAt(x,y);
        const auto at = hit(x,y);
        const auto* block = preview_->blockAt(at);
        if (selection().cpMin == selection().cpMax ||
            (block && block->kind == MarkdownBlock::Kind::table) || revealed_.cell) {
            if (!onImage && (at < selection().cpMin || at > selection().cpMax)) select(at,at);
            ensureLayout();
        }
    }
    const auto range = selection();
    const bool selected = range.cpMin != range.cpMax;
    const bool editable = static_cast<bool>(edited_);
    using S=ui::Symbol;
    ui::Menu menu;
    constexpr UINT link=4000,markup=4010,sizeMenu=4080,property=4099,insertTable=4100,command=4101;
    constexpr unsigned widths[]{0,320,480,640,960};
    struct Format { const wchar_t* name; const wchar_t* marker; S icon; };
    constexpr Format formats[]{
        {L"Bold",L"**",S::bold},{L"Italic",L"*",S::italic},
        {L"Strikethrough",L"~~",S::format},{L"Highlight",L"==",S::highlight},
        {L"Inline code",L"\x60",S::code}
    };
    const bool inTable=editable && live_ && revealed_.cell && !onImage;
    if (inTable) {
        const auto& table=*preview_->blockAt(revealed_.line);
        ui::Menu rows,columns,alignment;
        const auto add=[&](ui::Menu& group,TableAction action,const wchar_t* label,S icon,bool danger=false) {
            group.add(command+static_cast<UINT>(action),label,icon,canEditTable(table,*revealed_.cell,action),
                      false,danger);
        };
        add(rows,TableAction::above,L"Insert row above",S::insert);
        add(rows,TableAction::below,L"Insert row below",S::insert);
        rows.divider();
        add(rows,TableAction::up,L"Move row up",S::up);
        add(rows,TableAction::down,L"Move row down",S::down);
        rows.divider();
        add(rows,TableAction::removeRow,L"Delete row",S::remove,true);
        add(columns,TableAction::before,L"Insert column left",S::insert);
        add(columns,TableAction::after,L"Insert column right",S::insert);
        columns.divider();
        add(columns,TableAction::left,L"Move column left",S::left);
        add(columns,TableAction::right,L"Move column right",S::right);
        columns.divider();
        add(columns,TableAction::removeColumn,L"Delete column",S::remove,true);
        add(alignment,TableAction::alignLeft,L"Align left",S::alignLeft);
        add(alignment,TableAction::alignCenter,L"Center",S::center);
        add(alignment,TableAction::alignRight,L"Align right",S::alignRight);
        alignment.items[static_cast<size_t>(table.columns[revealed_.cell->column])].checked=true;
        menu.group(L"Row",S::list,std::move(rows));
        menu.group(L"Column",S::table,std::move(columns));
        menu.group(L"Align column",S::alignLeft,std::move(alignment));
        menu.divider();
    } else if (onImage && attachmentWidth_) {
        ui::Menu sizes;
        auto width=attachmentWidth_(std::nullopt);
        for (UINT i=0;i<std::size(widths);++i)
            sizes.add(sizeMenu+i,i?std::to_wstring(widths[i])+L" px":L"Automatic",S::none,true,width==widths[i]);
        menu.group(L"Default width for new images",S::picture,std::move(sizes));
        menu.divider();
    }
    if (editable && !onImage && text_.find(L'\r',range.cpMin)>=static_cast<size_t>(range.cpMax)) {
        menu.add(link,L"Add link",S::link);
        menu.divider();
    }
    menu.add(EM_SETSEL,L"Select all\tCtrl+A",S::select);
    if (editable && !onImage) {
        ui::Menu format;
        for (UINT i=0;i<std::size(formats);++i)
            format.add(markup+i,formats[i].name,formats[i].icon);
        menu.group(L"Format",S::format,std::move(format));
        if (!inTable && !selected) {
            ui::Menu insert;
            insert.add(insertTable,L"Table",S::table);
            insert.add(property,L"Property",S::list);
            menu.group(L"Insert",S::insert,std::move(insert));
        }
    }
    menu.divider();
    menu.add(EM_UNDO,L"Undo\tCtrl+Z",S::undo,buffer_.canUndo());
    menu.add(EM_REDO,L"Redo\tCtrl+Y",S::redo,buffer_.canRedo());
    menu.divider();
    menu.add(WM_CUT,L"Cut\tCtrl+X",S::cut,editable && selected);
    menu.add(WM_COPY,L"Copy\tCtrl+C",S::copy,selected);
    menu.add(WM_PASTE,L"Paste\tCtrl+V",S::paste,editable && (IsClipboardFormatAvailable(CF_UNICODETEXT) ||
        IsClipboardFormatAvailable(CF_BITMAP) || IsClipboardFormatAvailable(CF_HDROP)));
    const auto action=menu.show(window_,point);
    if (action==link) return insertLink();
    if (action>=markup && action<markup+std::size(formats)) return toggleMarkup(formats[action-markup].marker);
    if (action>=sizeMenu && action<sizeMenu+std::size(widths)) attachmentWidth_(widths[action-sizeMenu]);
    else if (action >= command) editGrid(static_cast<TableAction>(action-command));
    else if (action == property) addProperty();
    else if (action == insertTable) {
        const auto pos = caretPosition();
        std::wstring value = pos && text_[pos-1] != L'\r' ? L"\r\r" : L"";
        const auto first = pos + static_cast<long>(value.size()) + 2;
        value += L"| Column 1 | Column 2 |\r| --- | --- |\r|  |  |\r";
        if (pos < buffer_.size() && text_[pos] != L'\r') value += L'\r';
        replace(value);
        restoreSelection({first,first+8});
        revealCaret();
    } else if (action) SendMessageW(window_, action, 0, action == EM_SETSEL ? -1 : 0);
}

bool EditorView::copyText(const std::wstring& text) const {
    const auto bytes = (text.size() + 1) * sizeof(wchar_t);
    const auto memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory) return false;
    bool copied = false;
    if (auto* data = GlobalLock(memory)) {
        CopyMemory(data, text.c_str(), bytes);
        GlobalUnlock(memory);
        if (OpenClipboard(window_)) {
            copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
            CloseClipboard();
        }
    }
    if (!copied) GlobalFree(memory);
    return copied;
}

bool EditorView::copySelection() {
    const auto range = selection();
    if (range.cpMin == range.cpMax) return false;
    try {
        const auto source = snapshot();
        const auto start = std::min(static_cast<std::size_t>(range.cpMin), source.size());
        std::wstring text;
        for (auto ch : source.substr(start, range.cpMax - range.cpMin)) {
            text.push_back(ch);
            if (ch == L'\r') text.push_back(L'\n');
        }
        if (!text.empty() && copyText(text)) return true;
    } catch (const std::runtime_error&) {
        // A failed read must leave the selection intact, including on Cut.
    }
    MessageBeep(MB_ICONWARNING);
    return false;
}

bool EditorView::commitComposition() {
    const auto context = ImmGetContext(window_);
    if (!context) return false;
    const auto bytes = ImmGetCompositionStringW(context, GCS_RESULTSTR, nullptr, 0);
    std::wstring result;
    if (bytes > 0 && bytes % sizeof(wchar_t) == 0) {
        result.resize(bytes / sizeof(wchar_t));
        if (ImmGetCompositionStringW(context, GCS_RESULTSTR, result.data(), bytes) != bytes)
            result.clear();
    }
    ImmReleaseContext(window_, context);
    if (result.empty()) return false;
    replace(result);
    return true;
}

LRESULT EditorView::message(UINT event, WPARAM wParam, LPARAM lParam) {
    switch (event) {
        case WM_SIZE: {
            syncViewport();
            if (IsWindowVisible(window_) && !viewportPixels_) {
                ensureLayout();
                setOffset(offset_);
                updateRail();
            }
            InvalidateRect(window_, nullptr, FALSE);
            return 0;
        }
        case WM_PAINT: paint(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_NCPAINT: return 0; // ScrollRail draws the scroll area.
        case WM_GETDLGCODE: return DLGC_WANTCHARS | DLGC_WANTARROWS | DLGC_WANTTAB;
        case WM_GETTEXTLENGTH: return buffer_.size();
        case WM_GETTEXT: {
            if (!wParam || !lParam) return 0;
            const auto text = content();
            const auto copied = text->copy(reinterpret_cast<wchar_t*>(lParam), wParam - 1);
            reinterpret_cast<wchar_t*>(lParam)[copied] = 0;
            return static_cast<LRESULT>(copied);
        }
        case WM_SETTEXT:
            if (!edited_) return FALSE;
            select(0, buffer_.size());
            replace(lParam ? reinterpret_cast<const wchar_t*>(lParam) : L"");
            return TRUE;
        case EM_GETMODIFY: return dirty_ && dirty_();
        case EM_CANREDO: return buffer_.canRedo();
        case EM_CANUNDO: return buffer_.canUndo();
        case EM_EXGETSEL:
            if (auto* range = reinterpret_cast<CHARRANGE*>(lParam)) *range = selection();
            return 0;
        case EM_EXSETSEL:
            if (const auto* range = reinterpret_cast<const CHARRANGE*>(lParam))
                restoreSelection({range->cpMin, range->cpMax});
            return 0;
        case EM_SETSEL:
            restoreSelection({static_cast<long>(wParam), static_cast<long>(lParam)});
            return 0;
        case EM_GETRECT:
            if (auto* area = reinterpret_cast<RECT*>(lParam))
                *area = {static_cast<long>(inset_ * scale()), static_cast<long>(topInset * scale()),
                         static_cast<long>((viewportWidth() - inset_) * scale()),
                         static_cast<long>((topInset + page()) * scale())};
            return 0;
        case EM_POSFROMCHAR:
            if (auto* point = reinterpret_cast<POINTL*>(wParam)) {
                ensureLayout();
                const auto caret = caretAt(static_cast<long>(lParam));
                *point = {static_cast<long>(std::lround((inset_ + caret.x) * scale())),
                          static_cast<long>(std::lround((topInset + caret.y) * scale() - offset_))};
            }
            return 0;
        case EM_CHARFROMPOS:
            if (const auto* point = reinterpret_cast<const POINTL*>(lParam)) {
                ensureLayout();
                return hit(point->x / scale() - inset_,
                           (point->y + offset_) / scale() - topInset);
            }
            return -1;
        case EM_GETSCROLLPOS:
            if (auto* point = reinterpret_cast<POINT*>(lParam))
                *point = {0, static_cast<long>(std::lround(offset_))};
            return 0;
        case EM_SETSCROLLPOS:
            interrupt_();
            ensureLayout();
            if (const auto* point = reinterpret_cast<const POINT*>(lParam)) setOffset(point->y);
            return 0;
        case EM_SCROLLCARET: interrupt_(); revealCaret(); return 0;
        case WM_SETFOCUS: {
            CreateCaret(window_, nullptr, 1, static_cast<int>(lineHeight * scale()));
            const auto blink = GetCaretBlinkTime();
            if (blink != INFINITE) SetTimer(window_, caretTimer, blink, nullptr);
            selectionChanged();
            return 0;
        }
        case WM_KILLFOCUS:
            composing_ = false;
            highSurrogate_ = 0;
            buffer_.breakGroup();
            interrupt_();
            KillTimer(window_, caretTimer);
            DestroyCaret();
            InvalidateRect(window_, nullptr, FALSE);
            return 0;
        case WM_TIMER:
            if (wParam == caretTimer) {
                caretOn_ = !caretOn_;
                InvalidateRect(window_, nullptr, FALSE);
            } else if (wParam == dragTimer && dragging_) {
                POINT point{};
                GetCursorPos(&point);
                ScreenToClient(window_, &point);
                const auto y = point.y / scale();
                if (y < topInset || y > topInset + page()) {
                    setOffset(offset_ + std::clamp(y < topInset ? y - topInset : y - topInset - page(),
                                                   -lineHeight * 3, lineHeight * 3) * scale());
                    pointer(MAKELPARAM(point.x, point.y), true, false);
                }
            }
            return 0;
        case WM_KEYDOWN: keyboard(wParam, lParam); return 0;
        case WM_CHAR: {
            if (!edited_) return 0;
            const auto ch = static_cast<wchar_t>(wParam);
            const auto high = std::exchange(highSurrogate_, wchar_t{});
            if (IS_HIGH_SURROGATE(ch)) {
                highSurrogate_ = ch;
            } else if (IS_LOW_SURROGATE(ch)) {
                if (high) {
                    const wchar_t pair[] = {high, ch};
                    replace({pair, 2}, TextBuffer::Action::typing);
                }
            } else if (ch == L'\b') {
                if (GetKeyState(VK_CONTROL) >= 0) erase(false, false);
            } else if (ch == L'\r' || ch == L'\t') {
                if (moveProperty(GetKeyState(VK_SHIFT)<0)) return 0;
                if (ch == L'\r' ? !enterTableRow() && !continueList() : !moveTableCell(GetKeyState(VK_SHIFT) < 0))
                    replace({&ch, 1});
            } else if (ch == L'|') {
                ensureLayout();
                if (revealed_.cell) {
                    const auto start = revealed_.cell->start;
                    replace(tableInput(L"|",text_.substr(start,selection().cpMin-start)));
                } else replace(L"|",TextBuffer::Action::typing);
            } else if (ch >= L' ' && ch != 127 && !(ch == L'`' && typeBacktick())) {
                replace({&ch, 1}, TextBuffer::Action::typing);
            }
            return 0;
        }
        case WM_COPY: copySelection(); return 0;
        case WM_CUT:
            if (edited_ && copySelection()) replace({});
            return 0;
        case WM_CLEAR: replace({}); return 0;
        case WM_DROPFILES: {
            auto drop=reinterpret_cast<HDROP>(wParam);
            POINT point{};
            if (DragQueryPoint(drop,&point)) {
                SetFocus(window_);
                interrupt_();
                ensureLayout();
                pointer(MAKELPARAM(point.x,point.y),false,false);
                insertAttachments(drop,nullptr);
            }
            DragFinish(drop);
            return 0;
        }
        case WM_PASTE: paste(); return 0;
        case WM_UNDO:
        case EM_UNDO:
        case EM_REDO:
            if (!edited_) return FALSE;
            interrupt_();
            if (auto range = event == EM_REDO ? buffer_.redo() : buffer_.undo()) {
                edited(*range);
                return TRUE;
            }
            return FALSE;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            SetFocus(window_);
            interrupt_();
            ensureLayout();
            const auto x = GET_X_LPARAM(lParam) / scale() - inset_;
            const auto y = GET_Y_LPARAM(lParam) / scale() - topInset + static_cast<float>(offset_ / scale());
            if (event == WM_LBUTTONDOWN && (foldAt(x,y) || copyCodeAt(x, y) || toggleAt(x, y))) return 0;
            if (wParam & MK_CONTROL) {
                if (follow_(hit(x, y))) return 0;
            }
            if (event == WM_LBUTTONDOWN) {
                clickedLink_=(wParam&MK_SHIFT)?std::nullopt:linkHit(x,y);
                SetCapture(window_);
                dragging_ = GetCapture() == window_;
                if (dragging_) SetTimer(window_, dragTimer, 25, nullptr);
            }
            pointer(lParam, (wParam & MK_SHIFT) != 0, event == WM_LBUTTONDBLCLK);
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lParam)==HTCLIENT && live_ && !dragging_ && !needsText_ && !needsLayout_) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(window_,&pt);
                auto x=pt.x/scale()-inset_;
                auto y=pt.y/scale()-topInset+static_cast<float>(offset_/scale());
                bool fold=x<0 && x>=-27 && !lines_.empty() && y>=0 && y<lines_.back().bottom &&
                          lines_[lineAt(y)].foldEnd>=0;
                SetCursor(LoadCursorW(nullptr,fold || linkHit(x,y)?IDC_HAND:IDC_IBEAM));
                return TRUE;
            }
            break;
        case WM_MOUSEMOVE:
            if (dragging_ && (wParam & MK_LBUTTON)) pointer(lParam, true, false);
            return 0;
        case WM_LBUTTONUP:
            if (dragging_ && GetCapture()==window_) {
                auto link=clickedLink_;
                if (link && (selection().cpMin!=selection().cpMax ||
                    linkHit(GET_X_LPARAM(lParam)/scale()-inset_,
                        GET_Y_LPARAM(lParam)/scale()-topInset+static_cast<float>(offset_/scale()))!=link)) link.reset();
                ReleaseCapture();
                if (link && follow_) follow_(*link);
            }
            return 0;
        case WM_CAPTURECHANGED:
            clickedLink_.reset();
            // ReleaseCapture and interrupted drags share the same completion.
            if (dragging_) {
                dragging_ = false;
                KillTimer(window_, dragTimer);
                selectionChanged();
            }
            return 0;
        case WM_CONTEXTMENU: interrupt_(); contextMenu(lParam); return 0;
        case WM_MOUSEWHEEL: {
            ensureLayout();
            if (wheel_(wParam)) return 0;
            if (GET_KEYSTATE_WPARAM(wParam) & (MK_CONTROL | MK_SHIFT)) return 0;
            UINT lines = 3;
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
            const auto step = lines == WHEEL_PAGESCROLL ? page() : lineHeight * lines;
            setOffset(offset_ - GET_WHEEL_DELTA_WPARAM(wParam) * step * scale() / WHEEL_DELTA);
            return 0;
        }
        case WM_VSCROLL: {
            interrupt_();
            ensureLayout();
            SCROLLINFO scroll{sizeof(SCROLLINFO), SIF_TRACKPOS, 0, 0, 0, 0, 0};
            switch (LOWORD(wParam)) {
                case SB_LINEUP: setOffset(offset_ - lineHeight * scale()); break;
                case SB_LINEDOWN: setOffset(offset_ + lineHeight * scale()); break;
                case SB_PAGEUP: setOffset(offset_ - page() * scale()); break;
                case SB_PAGEDOWN: setOffset(offset_ + page() * scale()); break;
                case SB_TOP: setOffset(0); break;
                case SB_BOTTOM: if (!lines_.empty()) setOffset(lines_.back().bottom * scale()); break;
                case SB_THUMBPOSITION:
                case SB_THUMBTRACK:
                    GetScrollInfo(window_, SB_VERT, &scroll);
                    setOffset(scroll.nTrackPos);
                    break;
            }
            return 0;
        }
        case WM_IME_STARTCOMPOSITION: {
            interrupt_();
            composing_ = true;
            revealCaret();
            const auto context = ImmGetContext(window_);
            if (context) {
                COMPOSITIONFORM form{};
                form.dwStyle = CFS_POINT;
                const auto caret = caretAt(caretPosition());
                form.ptCurrentPos = {static_cast<LONG>(std::lround((caret.x + inset_) * scale())),
                                     static_cast<LONG>(std::lround((caret.y + topInset) * scale() - offset_))};
                ImmSetCompositionWindow(context, &form);
                ImmReleaseContext(window_, context);
            }
            break;
        }
        case WM_IME_COMPOSITION:
            if ((lParam & GCS_RESULTSTR) && commitComposition()) return 0;
            break;
        case WM_IME_ENDCOMPOSITION:
            composing_ = false;
            break;
    }
    return DefWindowProcW(window_, event, wParam, lParam);
}

LRESULT CALLBACK EditorSurface::windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto* surface = static_cast<EditorSurface*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        surface->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(surface));
    }
    auto* surface = reinterpret_cast<EditorSurface*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!surface) return DefWindowProcW(window, message, wParam, lParam);
    if (message == WM_NCDESTROY) {
        if (auto* view = surface->active_) {
            view->window_ = nullptr;
            view->surface_ = nullptr;
            surface->active_ = nullptr;
        }
        surface->window_ = nullptr;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    }
    if (message == EditorImages::ready) {
        const bool failed = surface->images_.finish();
        if (failed && surface->active_) surface->active_->needsLayout_ = true;
        if (surface->active_) {
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    }
    if (message == WM_SIZE && surface->target_) {
        RECT area{};
        GetClientRect(window, &area);
        if (surface->dpi_ != GetDpiForWindow(window) ||
            FAILED(surface->target_->Resize(D2D1::SizeU(area.right, area.bottom))))
            surface->discardTarget();
    }
    if (surface->active_) return surface->active_->message(message, wParam, lParam);
    return DefWindowProcW(window, message, wParam, lParam);
}
