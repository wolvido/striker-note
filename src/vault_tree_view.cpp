#include "vault_tree_view.h"
#include "ui.h"

#include <algorithm>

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
    const auto first = static_cast<std::size_t>(offset / rowHeight);
    const auto selection = TreeView_GetSelection(tree);
    POINT cursor{};
    GetCursorPos(&cursor);
    const bool overTree = WindowFromPoint(cursor) == tree;
    ScreenToClient(tree, &cursor);
    target_->BeginDraw();
    target_->Clear(color(palette.sidebar));
    for (auto index = first; index < rows.size(); ++index) {
        const auto top = index * row - viewTop;
        if (top >= bottom) break;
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
    }
    if (FAILED(target_->EndDraw())) {
        ink_.Reset();
        target_.Reset();
        InvalidateRect(tree, nullptr, FALSE);
    }
    EndPaint(tree, &state);
}
