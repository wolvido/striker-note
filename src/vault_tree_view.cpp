#include "vault_tree_view.h"
#include "ui.h"

#include <algorithm>
#include <cmath>
#include <iterator>

using Microsoft::WRL::ComPtr;

namespace {
D2D1_COLOR_F color(COLORREF value) {
    return D2D1::ColorF(GetRValue(value) / 255.0f, GetGValue(value) / 255.0f,
                        GetBValue(value) / 255.0f);
}
}

bool VaultTreeView::initialize() {
    ComPtr<IDWriteFactory> write;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf())) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(write.GetAddressOf()))) ||
        FAILED(write->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 40.0f / 3.0f, L"",
            text_.GetAddressOf()))) return false;
    text_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    text_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    ComPtr<IDWriteInlineObject> ellipsis;
    if (FAILED(write->CreateEllipsisTrimmingSign(text_.Get(), ellipsis.GetAddressOf()))) return false;
    const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    return SUCCEEDED(text_->SetTrimming(&trimming, ellipsis.Get()));
}

void VaultTreeView::resize(HWND tree) {
    if (!target_) return;
    RECT area{};
    GetClientRect(tree, &area);
    const auto dpi = static_cast<float>(GetDpiForWindow(tree));
    target_->SetDpi(dpi, dpi);
    if (FAILED(target_->Resize(D2D1::SizeU(area.right, area.bottom)))) {
        ink_.Reset();
        target_.Reset();
    }
}

bool VaultTreeView::createTarget(HWND tree) {
    if (target_) return true;
    RECT area{};
    GetClientRect(tree, &area);
    if (area.right <= 0 || area.bottom <= 0) return false;
    const auto dpi = static_cast<float>(GetDpiForWindow(tree));
    const auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_IGNORE), dpi, dpi);
    if (FAILED(factory_->CreateHwndRenderTarget(properties,
        D2D1::HwndRenderTargetProperties(tree, D2D1::SizeU(area.right, area.bottom)),
        target_.GetAddressOf()))) return false;
    if (FAILED(target_->CreateSolidColorBrush(color(ui::colors().text), ink_.GetAddressOf()))) {
        target_.Reset();
        return false;
    }
    target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    return true;
}

void VaultTreeView::finish() {
    if (animating() && fold_.to == 0)
        rows.erase(rows.begin() + fold_.first, rows.begin() + fold_.end);
    fold_ = {};
}

void VaultTreeView::setExpanded(HTREEITEM item, bool expanded, std::vector<Row> children, double pageRows) {
    if (animating() && !folding(item)) finish();
    const auto parent = std::ranges::find(rows, item, &Row::item);
    if (parent == rows.end() || parent->expanded == expanded) return;
    parent->expanded = expanded;
    if (!animating()) {
        const auto first = static_cast<std::size_t>(parent - rows.begin()) + 1;
        auto end = first;
        if (expanded) {
            end += children.size();
            rows.insert(rows.begin() + first, std::make_move_iterator(children.begin()),
                        std::make_move_iterator(children.end()));
        } else {
            while (end < rows.size() && rows[end].depth > parent->depth) ++end;
        }
        if (first == end) return;
        fold_.first = first;
        fold_.end = end;
        fold_.visible = expanded ? 0.0 : static_cast<double>(end - first);
    }
    // Reversals start at the last displayed height, even between frame ticks.
    fold_.from = fold_.visible;
    fold_.to = expanded ? static_cast<double>(fold_.end - fold_.first) : 0.0;
    fold_.extent = std::max(1.0, pageRows);
    fold_.start = Clock::now();
    BOOL motion = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0);
    if (!motion || fold_.from == fold_.to) finish();
}

void VaultTreeView::advance() {
    if (!animating()) return;
    const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - fold_.start).count();
    const double distance = std::abs(fold_.to - fold_.from) / (fold_.end - fold_.first);
    const double t = elapsed / (65.0 + 75.0 * distance);
    if (t >= 1.0) {
        finish();
        return;
    }
    // A thousand children should take more than one frame to fill the screen.
    // Compress offscreen distances while interpolating, then recover the row count.
    const double extent = fold_.extent;
    const auto compressed = [extent](double rows) { return rows / (rows + extent); };
    const double progress = t * t * (3.0 - 2.0 * t);
    const auto height = std::lerp(compressed(fold_.from), compressed(fold_.to), progress);
    fold_.visible = extent * height / (1.0 - height);
}

// Coordinates are measured in rows. The same moving boundary drives drawing,
// pointer hit testing and the scrollbar's content height.
double VaultTreeView::rowTop(std::size_t index) const {
    if (!animating() || index < fold_.end) return static_cast<double>(index);
    return static_cast<double>(index - fold_.end + fold_.first) + fold_.visible;
}

std::size_t VaultTreeView::indexAt(double position) const {
    if (animating() && position >= rowTop(fold_.end))
        return fold_.end + static_cast<std::size_t>(position - rowTop(fold_.end));
    return static_cast<std::size_t>(position);
}

HTREEITEM VaultTreeView::itemAt(double position) const {
    const auto index = indexAt(position);
    if (index >= rows.size()) return nullptr;
    if (animating() && fold_.to == 0 && index >= fold_.first && index < fold_.end)
        return nullptr;
    return rows[index].item;
}

void VaultTreeView::paint(HWND tree, int width, double offset, int rowHeight) {
    PAINTSTRUCT state{};
    const auto dc = BeginPaint(tree, &state);
    const auto& palette = ui::colors();
    if (!createTarget(tree)) {
        ui::fill(dc, state.rcPaint, palette.sidebar);
        EndPaint(tree, &state);
        return;
    }
    const auto scale = 96.0f / GetDpiForWindow(tree);
    const auto row = rowHeight * scale;
    const auto viewTop = static_cast<float>(offset * scale);
    const auto right = width * scale;
    const auto bottom = target_->GetSize().height;
    const auto first = indexAt(offset / rowHeight);
    const auto boundary = static_cast<float>(rowTop(fold_.end)) * row - viewTop;
    const auto selection = TreeView_GetSelection(tree);
    POINT cursor{};
    GetCursorPos(&cursor);
    const bool overTree = WindowFromPoint(cursor) == tree;
    ScreenToClient(tree, &cursor);
    target_->BeginDraw();
    target_->Clear(color(palette.sidebar));
    for (auto index = first; index < rows.size(); ++index) {
        const bool child = animating() && index >= fold_.first && index < fold_.end;
        const auto top = static_cast<float>(rowTop(index)) * row - viewTop;
        if (top >= bottom) break;
        if (child && top >= boundary) {
            index = fold_.end - 1;
            continue;
        }
        const bool clipped = child && top + row > boundary;
        if (clipped)
            target_->PushAxisAlignedClip(D2D1::RectF(0, 0, right, boundary), D2D1_ANTIALIAS_MODE_ALIASED);
        const auto& entry = rows[index];
        const bool selected = entry.item == selection;
        if (selected || (overTree && cursor.x >= 0 && cursor.x < width &&
                         cursor.y * scale >= top && cursor.y * scale < top + row)) {
            ink_->SetColor(color(selected ? palette.selection : palette.hover));
            target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(1, top, right - 1, top + row), 5, 5),
                                          ink_.Get());
        }
        const auto left = std::min(30.0f + 20.0f * entry.depth, right - 22.0f);
        const auto caret = left - 11.0f;
        const auto mid = top + row / 2.0f;
        if (entry.hasChildren) {
            ink_->SetColor(color(palette.secondary));
            const auto a = entry.expanded ? D2D1::Point2F(caret - 3, mid - 2) : D2D1::Point2F(caret - 2, mid - 3);
            const auto b = entry.expanded ? D2D1::Point2F(caret, mid + 2) : D2D1::Point2F(caret + 2, mid);
            const auto c = entry.expanded ? D2D1::Point2F(caret + 3, mid - 2) : D2D1::Point2F(caret - 2, mid + 3);
            target_->DrawLine(a, b, ink_.Get());
            target_->DrawLine(b, c, ink_.Get());
        }
        ink_->SetColor(color(selected ? palette.text : palette.secondary));
        target_->DrawText(entry.label.data(), static_cast<UINT32>(entry.label.size()), text_.Get(),
                          D2D1::RectF(left, top, right - 7, top + row), ink_.Get(),
                          D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
        if (clipped) target_->PopAxisAlignedClip();
    }
    if (FAILED(target_->EndDraw())) {
        ink_.Reset();
        target_.Reset();
        InvalidateRect(tree, nullptr, FALSE);
    }
    EndPaint(tree, &state);
}
