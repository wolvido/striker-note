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
        background_.reset();
        target_.Reset();
    }
}

bool VaultTreeView::createTarget(HWND tree) {
    if (target_) {
        if ((target_->GetPixelFormat().alphaMode==D2D1_ALPHA_MODE_PREMULTIPLIED)==glass::live()) return true;
        ink_.Reset(); background_.reset(); target_.Reset();
    }
    RECT area{};
    GetClientRect(tree, &area);
    if (area.right <= 0 || area.bottom <= 0) return false;
    const auto dpi = static_cast<float>(GetDpiForWindow(tree));
    const auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, glass::live()?D2D1_ALPHA_MODE_PREMULTIPLIED:D2D1_ALPHA_MODE_IGNORE), dpi, dpi);
    if (FAILED(factory_->CreateHwndRenderTarget(properties,
        D2D1::HwndRenderTargetProperties(tree, D2D1::SizeU(area.right, area.bottom)),
        target_.GetAddressOf()))) return false;
    if (FAILED(target_->CreateSolidColorBrush(color(ui::colors().text), ink_.GetAddressOf()))) {
        background_.reset();
        target_.Reset();
        return false;
    }
    target_->SetTextAntialiasMode(glass::live()?D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE:D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    return true;
}

void VaultTreeView::paint(HWND tree, int width, int rail, const SidebarLayout& layout,
                          HTREEITEM selection, HTREEITEM context, HWND model, HTREEITEM source, HTREEITEM destination) {
    PAINTSTRUCT state{};
    const auto dc = BeginPaint(tree, &state);
    const auto& palette = ui::colors();
    if (!createTarget(tree)) {
        ui::fill(dc, state.rcPaint, palette.sidebar);
        EndPaint(tree, &state);
        return;
    }
    const auto scale = 96.0f / GetDpiForWindow(tree);
    const auto row = layout.rowPixels() * scale;
    const auto right = (width - rail) * scale;
    POINT cursor{};
    GetCursorPos(&cursor);
    const bool overTree = WindowFromPoint(cursor) == tree;
    ScreenToClient(tree, &cursor);
    target_->BeginDraw();
    background_.paint(tree,*target_.Get(),palette.sidebar,true);
    const auto hover = !source && overTree && cursor.x < width - rail ? layout.itemAt(cursor.y) : nullptr;
    for (const auto& pos : layout.visible()) {
        const auto top = static_cast<float>(pos.top * scale);
        const auto bottom = static_cast<float>(pos.bottom * scale);
        const bool clipped = bottom < top + row - 0.001f;
        if (clipped)
            target_->PushAxisAlignedClip(D2D1::RectF(0, 0, right, bottom), D2D1_ANTIALIAS_MODE_ALIASED);
        const auto& entry = layout.row(pos.index);
        const bool selected = entry.item == selection;
        if (destination) {
            auto ancestor=entry.item;
            while (ancestor && ancestor!=destination) ancestor=TreeView_GetParent(model,ancestor);
            if (ancestor) {
                auto shade=color(palette.accent);
                shade.a=ancestor==entry.item?.24f:.09f;
                ink_->SetColor(shade);
                target_->FillRectangle(D2D1::RectF(1,top,right-1,top+row),ink_.Get());
            }
        }
        if (selected || hover == entry.item) {
            ink_->SetColor(color(selected ? palette.selection : palette.hover));
            target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(1, top, right - 1, top + row), 5, 5),
                                          ink_.Get());
        }
        if (context && entry.item==context) {
            ink_->SetColor(color(palette.secondary));
            target_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(2,top+1,right-2,top+row-1),6,6),
                                          ink_.Get(),1.5f);
        }
        ink_->SetOpacity(entry.item==source?.42f:1.f);
        const auto left = std::min(30.0f + 20.0f * entry.depth, right - 22.0f);
        const auto caret = left - 11.0f;
        const auto mid = top + row / 2.0f;
        if (entry.hasChildren) {
            const bool expanded = entry.expanded || entry.pending;
            ink_->SetColor(color(palette.secondary));
            const auto a = expanded ? D2D1::Point2F(caret - 3, mid - 2) : D2D1::Point2F(caret - 2, mid - 3);
            const auto b = expanded ? D2D1::Point2F(caret, mid + 2) : D2D1::Point2F(caret + 2, mid);
            const auto c = expanded ? D2D1::Point2F(caret + 3, mid - 2) : D2D1::Point2F(caret - 2, mid + 3);
            target_->DrawLine(a, b, ink_.Get());
            target_->DrawLine(b, c, ink_.Get());
        }
        ink_->SetColor(color(selected ? palette.text : palette.secondary));
        target_->DrawText(entry.label.data(), static_cast<UINT32>(entry.label.size()), text_.Get(),
                          D2D1::RectF(left, top, right - 7, top + row), ink_.Get(),
                          D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
        ink_->SetOpacity(1.f);
        if (clipped) target_->PopAxisAlignedClip();
    }
    const auto thumb = layout.thumb();
    if (thumb.size > 0) {
        const bool hot = overTree && cursor.x >= width - rail;
        const auto center = (width - rail * 0.5f) * scale;
        const float half = hot ? 3 : 2;
        const auto top = static_cast<float>(thumb.top * scale);
        const auto bottom = static_cast<float>((thumb.top + thumb.size) * scale);
        const auto tint = hot ? palette.scrollHot : palette.scroll;
        ink_->SetColor(color(tint));
        target_->FillRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(center - half, top, center + half, bottom), half, half), ink_.Get());
    }
    if (FAILED(target_->EndDraw())) {
        ink_.Reset();
        background_.reset();
        target_.Reset();
        InvalidateRect(tree, nullptr, FALSE);
    }
    EndPaint(tree, &state);
}
