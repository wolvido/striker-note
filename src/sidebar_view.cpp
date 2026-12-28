#include "sidebar_view.h"
#include "ui.h"

#include <algorithm>

using Microsoft::WRL::ComPtr;

namespace {
D2D1_COLOR_F color(COLORREF value) {
    return D2D1::ColorF(GetRValue(value) / 255.0f, GetGValue(value) / 255.0f,
                        GetBValue(value) / 255.0f);
}
}

bool SidebarView::initialize() {
    auto& write=write_;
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

void SidebarView::resize(HWND tree) {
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

bool SidebarView::createTarget(HWND tree) {
    if (target_) return true;
    RECT area{};
    GetClientRect(tree, &area);
    if (area.right <= 0 || area.bottom <= 0) return false;
    const auto dpi = static_cast<float>(GetDpiForWindow(tree));
    const auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi, dpi);
    if (FAILED(factory_->CreateHwndRenderTarget(properties,
        D2D1::HwndRenderTargetProperties(tree, D2D1::SizeU(area.right, area.bottom)),
        target_.GetAddressOf()))) return false;
    if (FAILED(target_->CreateSolidColorBrush(color(ui::colors().text), ink_.GetAddressOf()))) {
        background_.reset();
        target_.Reset();
        return false;
    }
    target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    return true;
}

void SidebarView::paint(HWND tree, int width, int rail, const SidebarLayout& layout,
                        const Style& style, const Describe& describe) {
    PAINTSTRUCT state{};
    const auto dc = BeginPaint(tree, &state);
    const auto& palette = ui::colors();
    if (!createTarget(tree)) {
        ui::fill(dc, state.rcPaint, style.background);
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
    background_.paint(tree,*target_.Get(),style.background,style.area);
    if(!style.emptyLabel.empty() && !layout.size()) {
        ink_->SetColor(color(palette.secondary));
        target_->DrawText(style.emptyLabel.data(),static_cast<UINT32>(style.emptyLabel.size()),text_.Get(),
                          D2D1::RectF(style.inset,0,right,row),ink_.Get());
    }
    const auto hover = style.hover && overTree && cursor.x < width - rail
                     ? layout.indexAt(cursor.y) : SidebarLayout::none;
    for (const auto& pos : layout.visible()) {
        const auto top = static_cast<float>(pos.top * scale);
        const auto bottom = static_cast<float>(pos.bottom * scale);
        const bool clipped = bottom < top + row - 0.001f;
        if (clipped)
            target_->PushAxisAlignedClip(D2D1::RectF(0, 0, right, bottom), D2D1_ANTIALIAS_MODE_ALIASED);
        const auto& entry = layout.row(pos.index);
        const auto appearance=describe(pos.index);
        const bool selected=appearance.selected;
        if (appearance.tint>0) {
            auto shade=color(palette.accent);
            shade.a=appearance.tint;
            ink_->SetColor(shade);
            target_->FillRectangle(D2D1::RectF(1,top,right-1,top+row),ink_.Get());
        }
        if (selected || hover == pos.index) {
            auto highlight=color(selected ? palette.selection : palette.hover);
            if(glass::enabled()){highlight=color(palette.accent);highlight.a=selected?.26f:.12f;}
            ink_->SetColor(highlight);
            target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(1, top, right - 1, top + row), 5, 5),
                                          ink_.Get());
        }
        if (appearance.outlined) {
            ink_->SetColor(color(palette.secondary));
            target_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(2,top+1,right-2,top+row-1),6,6),
                                          ink_.Get(),1.5f);
        }
        ink_->SetOpacity(appearance.opacity);
        const auto left = std::min(style.inset + style.indent * entry.depth, right - 22.0f);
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
        drawLabel(entry.label,appearance,D2D1::RectF(left,top,right-7,top+row),
                  selected ? palette.text : style.text);
        ink_->SetOpacity(1.f);
        if (clipped) target_->PopAxisAlignedClip();
    }
    const auto thumb = layout.thumb();
    if (thumb.size > 0) {
        const bool hot = overTree && cursor.x >= width - rail;
        const auto center = (width - rail * 0.5f) * scale;
        const float half = hot ? 3.f : 2.f;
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

void SidebarView::drawLabel(std::wstring_view label,const RowState& state,D2D1_RECT_F bounds,COLORREF foreground) {
    const auto& t=ui::colors();
    const auto flags=D2D1_DRAW_TEXT_OPTIONS_CLIP|D2D1_DRAW_TEXT_OPTIONS_NO_SNAP;
    auto line=[&](std::wstring_view value,D2D1_RECT_F r,COLORREF tone,std::wstring_view term,bool bold) {
        if(value.empty() || r.right<=r.left) return;
        ink_->SetColor(color(tone));
        auto length=static_cast<UINT32>(value.size());
        if(!bold && term.empty()) {
            target_->DrawText(value.data(),length,text_.Get(),r,ink_.Get(),flags);
            return;
        }
        ComPtr<IDWriteTextLayout> layout;
        if(FAILED(write_->CreateTextLayout(value.data(),length,text_.Get(),r.right-r.left,r.bottom-r.top,&layout))) return;
        if(bold) layout->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD,{0,length});
        if(!term.empty()) {
            int at=FindStringOrdinal(FIND_FROMSTART,value.data(),length,term.data(),static_cast<int>(term.size()),TRUE);
            if(at>=0) {
                ComPtr<ID2D1SolidColorBrush> match;
                if(SUCCEEDED(target_->CreateSolidColorBrush(color(t.link),&match)))
                    layout->SetDrawingEffect(match.Get(),{static_cast<UINT32>(at),static_cast<UINT32>(term.size())});
            }
        }
        target_->DrawTextLayout(D2D1::Point2F(r.left,r.top),layout.Get(),ink_.Get(),flags);
    };
    auto title=bounds;
    if(state.twoLines) {
        title.top+=4;
        title.bottom=title.top+22;
        auto detail=bounds;
        detail.top=title.bottom;
        detail.bottom-=5;
        line(state.detail,detail,t.secondary,state.detailTerm,false);
    }
    if(!state.trailing.empty()) {
        auto side=title;
        const float pad=state.badge?10.f:0.f;
        const float available=(side.right-side.left)*(state.badge?.55f:.35f);
        ComPtr<IDWriteTextLayout> measure;
        DWRITE_TEXT_METRICS metrics{};
        if(available>2*pad && SUCCEEDED(write_->CreateTextLayout(state.trailing.data(),
           static_cast<UINT32>(state.trailing.size()),text_.Get(),available-2*pad,side.bottom-side.top,&measure))
           && SUCCEEDED(measure->GetMetrics(&metrics))) {
            side.left=side.right-std::min(available,metrics.width+2*pad+1);
            title.right=side.left-9;
            if(state.badge) {
                side.top+=8;
                side.bottom-=8;
                auto badge=color(state.recording?t.action:t.toolbar);
                if(!state.recording && glass::enabled()) {
                    badge=color(t.text);
                    badge.a=.10f;
                }
                ink_->SetColor(badge);
                target_->FillRoundedRectangle(D2D1::RoundedRect(side,5,5),ink_.Get());
                side.left+=pad;
            }
            line(state.trailing,side,state.recording?t.actionText:state.muted?t.secondary:t.text,{},false);
        }
    }
    line(label,title,foreground,state.term,state.twoLines);
}
