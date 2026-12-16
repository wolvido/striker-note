#include "editor_view.h"
#include "ui.h"

#include <cmath>

namespace {
D2D1_COLOR_F color(COLORREF value) {
    return D2D1::ColorF(GetRValue(value) / 255.0f, GetGValue(value) / 255.0f,
                       GetBValue(value) / 255.0f);
}

struct CalloutColors { COLORREF fill; COLORREF accent; };
CalloutColors calloutColors(std::wstring_view type) {
    const bool dark = ui::colors().dark;
    if (type == L"warning" || type == L"caution" || type == L"attention")
        return dark ? CalloutColors{RGB(56, 46, 34), RGB(236, 186, 118)}
                    : CalloutColors{RGB(252, 247, 237), RGB(150, 92, 30)};
    if (type == L"tip" || type == L"hint" || type == L"important" || type == L"success")
        return dark ? CalloutColors{RGB(35, 54, 47), RGB(141, 212, 170)}
                    : CalloutColors{RGB(239, 248, 243), RGB(47, 111, 78)};
    if (type == L"danger" || type == L"error" || type == L"failure" || type == L"bug")
        return dark ? CalloutColors{RGB(60, 42, 48), RGB(240, 160, 174)}
                    : CalloutColors{RGB(252, 241, 243), RGB(161, 64, 80)};
    return dark ? CalloutColors{RGB(35, 49, 56), RGB(147, 202, 213)}
                : CalloutColors{RGB(239, 245, 250), RGB(53, 91, 124)};
}

using Kind = MarkdownBlock::Kind;
}

void EditorView::setLivePreview(bool enabled) {
    if (live_ == enabled) return;
    live_ = enabled;
    needsLayout_ = true;
    needsSelection_ = enabled;
    InvalidateRect(window_, nullptr, FALSE);
}

const MarkdownBlock* EditorView::blockOf(const Line& line) const {
    return line.block == std::wstring::npos ? nullptr : &preview_->blocks()[line.block];
}

EditorView::Cell EditorView::layoutCell(const BlockText& text, float left, float width, int heading,
                                        ColumnAlignment align, bool wrap, bool monospace) const {
    Cell cell{nullptr, &text, left, std::max(1.0f, width)};
    if (FAILED(write_->CreateTextLayout(text.text.data(), static_cast<UINT32>(text.text.size()),
            format_.Get(), cell.width, 10000000.0f, cell.layout.GetAddressOf())))
        return cell;
    auto& layout = cell.layout;
    if (monospace) {
        layout->SetFontFamilyName(L"Consolas", {0, static_cast<UINT32>(text.text.size())});
        layout->SetIncrementalTabStop(4 * fontSize * 0.55f);
    }
    if (heading) {
        static constexpr float sizes[]{fontSize, 36, 28, 24, 21, 19, 17};
        const auto range = DWRITE_TEXT_RANGE{0, static_cast<UINT32>(text.text.size())};
        layout->SetFontSize(sizes[heading], range);
        layout->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, range);
        layout->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM,
                               sizes[heading] * 1.32f, sizes[heading] * 1.03f);
    }
    if (!wrap) {
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        layout->SetTrimming(&trimming, ellipsis_.Get());
    }
    layout->SetTextAlignment(align == ColumnAlignment::right ? DWRITE_TEXT_ALIGNMENT_TRAILING :
                             align == ColumnAlignment::center ? DWRITE_TEXT_ALIGNMENT_CENTER :
                                                                DWRITE_TEXT_ALIGNMENT_LEADING);
    for (const auto& run : text.runs) {
        const DWRITE_TEXT_RANGE range{run.start, run.length};
        if (run.style == BlockStyle::bold || run.style == BlockStyle::boldItalic)
            layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
        if (run.style == BlockStyle::italic || run.style == BlockStyle::boldItalic)
            layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, range);
        if (run.style == BlockStyle::code) layout->SetFontFamilyName(L"Consolas", range);
        if (run.style == BlockStyle::link) layout->SetUnderline(TRUE, range);
    }
    return cell;
}

std::vector<EditorView::Cell> EditorView::layoutCells(Line& line) const {
    const auto* block = blockOf(line);
    if (!block) {
        // Build the source-position map only for measured or visible rows.
        if (line.paragraph && !line.formatted)
            line.formatted = preview_->formatLine(preview_->lines()[*line.paragraph],
                                                   line.start == revealed_.line);
        return {line.formatted ?
            layoutCell(*line.formatted, 0, layoutWidth_, line.heading, ColumnAlignment::left, true) :
            Cell{makeLayout(line), nullptr, 0, layoutWidth_}};
    }
    if (block->kind == Kind::rule) return {};
    const auto& data = block->rows[line.row].cells;
    if (block->kind == Kind::code) {
        if (compactFenceHeight(line)) return {};
        return {layoutCell(data.front(), 13, layoutWidth_ - 26, 0, ColumnAlignment::left, true, true)};
    }
    std::vector<Cell> cells;
    cells.reserve(data.size());
    if (block->kind == Kind::table) {
        const auto width = layoutWidth_ / block->columns.size();
        for (std::size_t i = 0; i < data.size(); ++i)
            cells.push_back(layoutCell(data[i], i * width + 7, width - 14, line.row == 0 ? 6 : 0,
                                       block->columns[i], false));
    } else if (block->kind == Kind::tags) {
        float left = 0;
        for (const auto& tag : data) {
            if (layoutWidth_ - left < 20) break;
            auto cell = layoutCell(tag, left + 8, layoutWidth_ - left - 16, 0,
                                   ColumnAlignment::left, false);
            DWRITE_TEXT_METRICS metrics{};
            if (!cell.layout || FAILED(cell.layout->GetMetrics(&metrics))) continue;
            cell.width = std::min(cell.width, metrics.widthIncludingTrailingWhitespace);
            left += cell.width + 22;
            cells.push_back(std::move(cell));
        }
    } else {
        const bool title = block->kind == Kind::callout && line.row == 0;
        const float pad = block->kind == Kind::quote ? 16.0f : block->kind == Kind::bullets ? 23.0f :
                          title && block->foldable ? 27.0f : 13.0f;
        cells.push_back(layoutCell(data.front(), pad, layoutWidth_ - pad - 10, title ? 6 : 0,
                                   ColumnAlignment::left, true));
    }
    return cells;
}

bool EditorView::rowNeedsMeasurement(const Line& line) const {
    if (const auto* block = blockOf(line)) {
        if (block->kind == Kind::code) {
            if (compactFenceHeight(line)) return false;
            const auto& text = block->rows[line.row].cells.front().text;
            return text.find(L'\t') != text.npos || text.size() * fontSize > layoutWidth_ - 26;
        }
        return block->kind == Kind::callout || block->kind == Kind::quote || block->kind == Kind::bullets;
    }
    return line.heading != 0 ||
        !fitsOneLine(std::wstring_view(text_).substr(line.start, line.end - line.start));
}

float EditorView::compactFenceHeight(const Line& line) const {
    const auto* block = blockOf(line);
    if (!block || block->kind != Kind::code || revealed_.contains(line.block)) return 0;
    if (line.row == 0) return 19;
    return block->closingFence && line.row + 1 == block->rows.size() ? 8 : 0;
}

float EditorView::measureRow(const std::vector<Cell>& cells) const {
    float height = lineHeight;
    for (const auto& cell : cells) {
        DWRITE_TEXT_METRICS metrics{};
        if (cell.layout && SUCCEEDED(cell.layout->GetMetrics(&metrics)))
            height = std::max(height, metrics.height);
    }
    return height;
}

bool EditorView::visibleWidthLayoutIsStale() const {
    if (!partialWidthLayout_ || !viewportPixels_ || lines_.empty()) return false;
    const auto top = static_cast<float>(offset_ / scale());
    return top < lines_[measuredFirst_].top ||
        (measuredEnd_ < lines_.size() && top + page() > lines_[measuredEnd_ - 1].bottom);
}

void EditorView::reflowWidth(bool visibleOnly) {
    if (lines_.empty()) return;
    const auto oldTop = static_cast<float>(offset_ / scale());
    const auto anchor = lineAt(oldTop);
    const auto inset = oldTop - lines_[anchor].top;
    const auto first = visibleOnly && anchor > 0 ? anchor - 1 : 0;
    float limit = 0;
    float top = lines_[first].top;
    layouts_.clear();
    measuredFirst_ = first;
    measuredEnd_ = first;
    // During a drag, keep the previous heights outside the viewport to
    // estimate the scrollbar range. Commit exact heights on release.
    for (auto i = first; i < lines_.size(); ++i) {
        auto& line = lines_[i];
        auto height = line.bottom - line.top;
        if (i == anchor) limit = top + inset + page() + 2 * lineHeight;
        if (!visibleOnly || i <= anchor || top < limit) {
            measuredEnd_ = i + 1;
            height = compactFenceHeight(line);
            if (!height) height = lineHeight;
            if (rowNeedsMeasurement(line)) {
                auto cells = layoutCells(line);
                height = measureRow(cells);
                if (visibleOnly && layouts_.size() < 512)
                    layouts_.emplace(i, std::move(cells));
            }
        }
        line.top = top;
        top += height;
        line.bottom = top;
    }
    partialWidthLayout_ = visibleOnly;
    const auto& row = lines_[anchor];
    setOffset((row.top + std::min(inset, row.bottom - row.top)) * scale());
    updateRail();
}

void EditorView::rebuildPreview() {
    const auto previousOffset = static_cast<float>(offset_ / scale());
    const auto anchor = lines_.empty() ? Line{} : lines_[lineAt(previousOffset)];
    const auto inset = previousOffset - anchor.top;
    lines_.clear();
    layouts_.clear();
    const auto& blocks = preview_->blocks();
    const auto& paragraphs = preview_->lines();
    std::size_t nextBlock = 0;
    std::size_t paragraph = 0;
    long revealedThrough = 0;
    float top = 0;
    const auto sourceEnd = [this](long start) {
        const auto end = text_.find(L'\r', start);
        return static_cast<long>(end == text_.npos ? text_.size() : end);
    };
    const auto append = [&](Line line, bool measure) {
        auto height = measure ? measureRow(layoutCells(line)) : lineHeight;
        if (const auto compact = compactFenceHeight(line)) height = compact;
        line.top = top;
        top += height;
        line.bottom = top;
        lines_.push_back(std::move(line));
    };
    const auto length = static_cast<long>(text_.size());
    for (long start = 0; start <= length;) {
        while (nextBlock < blocks.size() && blocks[nextBlock].start < start) ++nextBlock;
        const bool inBlock = nextBlock < blocks.size() && blocks[nextBlock].start == start;
        if (inBlock && (blocks[nextBlock].kind == Kind::code || !revealed_.contains(nextBlock))) {
            const auto& block = blocks[nextBlock];
            const auto rows = block.collapsed ? std::size_t{1} : block.rows.size();
            for (std::size_t row = 0; row < rows; ++row) {
                const auto position = block.rows[row].start;
                const bool wraps = block.kind == Kind::callout || block.kind == Kind::quote ||
                                   block.kind == Kind::bullets;
                Line line{position, sourceEnd(position), 0, 0, nextBlock, row, 0, {}};
                const bool measure = wraps || (block.kind == Kind::code && rowNeedsMeasurement(line));
                append(std::move(line), measure);
            }
            if (block.lastText == length) break;
            start = block.end;
            ++nextBlock;
            continue;
        }

        const auto end = sourceEnd(start);
        Line line{start, end, 0, 0, std::wstring::npos, 0, 0, {}};
        while (paragraph < paragraphs.size() && paragraphs[paragraph].start < start) ++paragraph;
        const auto* parsed = paragraph < paragraphs.size() ? &paragraphs[paragraph] : nullptr;
        if (inBlock) revealedThrough = blocks[nextBlock].end;
        if (parsed && start >= revealedThrough && !parsed->spans.empty()) {
            if (start != revealed_.line) {
                line.heading = parsed->heading;
                line.paragraph = paragraph;
            } else if (std::ranges::any_of(parsed->spans, [](const auto& span) {
                return span.style == MarkdownPreview::Style::code;
            })) {
                line.paragraph = paragraph;
            }
        }
        const auto content = std::wstring_view(text_).substr(start, end - start);
        const bool measure = line.heading != 0 || !fitsOneLine(content);
        append(std::move(line), measure);
        start = end + 1;
    }
    if (!lines_.empty()) {
        const auto& visible = lines_[lineFor(anchor.start)];
        setOffset((visible.top + std::min(inset, visible.bottom - visible.top)) * scale());
    }
}

void EditorView::drawDecoration(const Line& line, const std::vector<Cell>& cells, float y) {
    const auto* block = blockOf(line);
    if (!block) return;
    const auto& theme = ui::colors();
    const auto height = line.bottom - line.top;
    const auto right = inset_ + layoutWidth_;
    const auto fill = [&](float left, float top, float end, float bottom, COLORREF tint) {
        brush_->SetColor(color(tint));
        target_->FillRectangle(D2D1::RectF(left, top, end, bottom), brush_.Get());
    };
    const auto mid = y + height / 2;
    switch (block->kind) {
        case Kind::code: {
            const bool first = line.row == 0;
            const bool last = line.row + 1 == block->rows.size();
            if (first && !revealed_.contains(line.block)) {
                brush_->SetColor(color(theme.secondary));
                const auto& label = block->codeLabel.text;
                target_->DrawText(label.data(), static_cast<UINT32>(label.size()), codeLabelFormat_.Get(),
                    D2D1::RectF(inset_ + 12, y + 3, right - 28, y + height), brush_.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_CLIP);
                const auto x = right - 16;
                target_->DrawRectangle(D2D1::RectF(x - 4, y + 7, x + 3, y + 14), brush_.Get());
                target_->DrawLine({x - 2, y + 5}, {x + 5, y + 5}, brush_.Get());
                target_->DrawLine({x + 5, y + 5}, {x + 5, y + 12}, brush_.Get());
            } else if (!first && !(last && block->closingFence) && !cells.empty() && cells.front().layout) {
                const auto& text = block->rows[line.row].cells.front().text;
                unsigned column = 0, nextGuide = 4;
                brush_->SetColor(color(theme.rule));
                for (UINT32 i = 0; i < text.size() && (text[i] == L' ' || text[i] == L'\t'); ++i) {
                    column += text[i] == L'\t' ? 4 - column % 4 : 1;
                    if (column < nextGuide || i + 1 >= text.size()) continue;
                    nextGuide += 4;
                    float x = 0, unused = 0;
                    DWRITE_HIT_TEST_METRICS metrics{};
                    if (SUCCEEDED(cells.front().layout->HitTestTextPosition(i + 1, FALSE, &x, &unused, &metrics))) {
                        x += inset_ + cells.front().left;
                        target_->DrawLine({x - 1, y}, {x - 1, y + height}, brush_.Get(), 0.75f);
                    }
                }
            }
            break;
        }
        case Kind::rule:
            fill(inset_, mid, right, mid + 2, theme.rule);
            break;
        case Kind::table: {
            const auto width = layoutWidth_ / block->columns.size();
            const auto pixel = 1.0f / scale();
            if (line.row == 0) {
                fill(inset_, y, right, y + height, theme.sidebar);
                fill(inset_, y, right, y + pixel, theme.rule);
            }
            for (std::size_t column = 0; column < block->columns.size(); ++column) {
                const auto left = inset_ + column * width;
                fill(left, y, left + pixel, y + height, theme.rule);
            }
            fill(right-pixel, y, right, y + height, theme.rule);
            fill(inset_, y + height - pixel, right, y + height, theme.rule);
            break;
        }
        case Kind::callout: {
            const auto palette = calloutColors(block->type);
            if (block->collapsed) {
                brush_->SetColor(color(palette.fill));
                target_->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(inset_, y, right, y + height), 5, 5), brush_.Get());
            } else {
                fill(inset_, y, right, y + height, palette.fill);
            }
            fill(inset_, y, inset_+3, y+height, palette.accent);
            if (line.row == 0 && block->foldable) {
                brush_->SetColor(color(palette.accent));
                const float left = inset_ + 11;
                const auto first = D2D1::Point2F(left, mid - (block->collapsed ? 4 : 2));
                const auto vertex = D2D1::Point2F(left + (block->collapsed ? 5 : 3), mid +
                                                                        (block->collapsed ? 0 : 2));
                const auto last = D2D1::Point2F(left + (block->collapsed ? 0 : 6), mid +
                                                                        (block->collapsed ? 4 : -2));
                target_->DrawLine(first, vertex, brush_.Get(), 1.5f);
                target_->DrawLine(vertex, last, brush_.Get(), 1.5f);
            }
            break;
        }
        case Kind::quote:
            fill(inset_, y, inset_+2, y+height, theme.accent);
            break;
        case Kind::bullets:
            brush_->SetColor(color(theme.secondary));
            target_->FillEllipse(D2D1::Ellipse({inset_+8, y+11}, 2.1f, 2.1f), brush_.Get());
            break;
        case Kind::tags:
            brush_->SetColor(color(theme.selection));
            for (const auto& cell : cells)
                target_->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(inset_+cell.left-8, y+1, inset_+cell.left+cell.width+8, y+height-1),
                    10, 10), brush_.Get());
            break;
    }
}

COLORREF EditorView::textColor(const Line& line) const {
    const auto* block = blockOf(line);
    if (block && block->kind == Kind::quote) return ui::colors().secondary;
    if (block && block->kind == Kind::tags) return ui::colors().accent;
    if (block && block->kind == Kind::callout && line.row == 0)
        return calloutColors(block->type).accent;
    if (block && block->kind == Kind::code &&
        (line.row == 0 || (block->closingFence && line.row + 1 == block->rows.size())))
        return ui::colors().secondary;
    return ui::colors().text;
}

void EditorView::drawInlineCode(const Cell& cell, float y) {
    if (!cell.content || !cell.layout) return;
    for (const auto& run : cell.content->runs) {
        if (run.style != BlockStyle::code) continue;
        UINT32 count = 0;
        const auto x = inset_ + cell.left;
        cell.layout->HitTestTextRange(run.start, run.length, x, y, nullptr, 0, &count);
        if (!count) continue;
        std::vector<DWRITE_HIT_TEST_METRICS> boxes(count);
        if (FAILED(cell.layout->HitTestTextRange(run.start, run.length, x, y, boxes.data(), count, &count)))
            continue;
        brush_->SetColor(color(ui::colors().dark ? RGB(43, 49, 49) : RGB(232, 237, 240)));
        for (const auto& box : boxes)
            target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(box.left - 1, box.top + 2,
                box.left + box.width + 1, box.top + box.height - 2), 4, 4), brush_.Get());
    }
}

void EditorView::updateCodeColors() {
    // In CodeColor order. Keep each token legible on both code surfaces.
    static constexpr COLORREF dark[]{RGB(245, 148, 200), RGB(78, 220, 146), RGB(248, 186, 134),
                                     RGB(149, 155, 171), RGB(77, 219, 229), RGB(232, 221, 112),
                                     RGB(249, 112, 125)};
    static constexpr COLORREF light[]{RGB(104, 48, 159), RGB(42, 107, 54), RGB(155, 71, 27),
                                      RGB(82, 105, 105), RGB(17, 95, 119), RGB(117, 88, 14),
                                      RGB(177, 38, 59)};
    for (std::size_t i = 0; i < syntaxBrushes_.size(); ++i)
        syntaxBrushes_[i]->SetColor(color(ui::colors().dark ? dark[i] : light[i]));
}

void EditorView::drawCell(const Cell& cell, float y, COLORREF tint) {
    if (!cell.layout) return;
    if (cell.content) {
        for (const auto& run : cell.content->runs) {
            if (run.style == BlockStyle::link || run.style == BlockStyle::code)
                cell.layout->SetDrawingEffect(run.style == BlockStyle::link ? linkBrush_.Get() :
                    codeBrush_.Get(), {run.start, run.length});
        }
        for (const auto& token : cell.content->syntax)
            cell.layout->SetDrawingEffect(syntaxBrushes_[static_cast<std::size_t>(token.color)].Get(),
                                          {token.start, token.length});
    }
    brush_->SetColor(color(tint));
    target_->DrawTextLayout({inset_ + cell.left, y}, cell.layout.Get(), brush_.Get(),
                            D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
}

UINT32 EditorView::displayPosition(const Cell& cell, const Line& line, long source) {
    if (!cell.content) return static_cast<UINT32>(std::clamp(source, line.start, line.end) - line.start);
    const auto& positions = cell.content->sourcePositions;
    return static_cast<UINT32>(std::ranges::lower_bound(positions, source) - positions.begin());
}

long EditorView::sourcePosition(const Cell& cell, const Line& line, UINT32 display) {
    if (!cell.content) return std::min(line.end, line.start + static_cast<long>(display));
    const auto& positions = cell.content->sourcePositions;
    if (positions.empty()) return std::clamp(cell.content->sourceStart, line.start, line.end);
    return display < positions.size() ? positions[display] : positions.back() + 1;
}

bool EditorView::toggleAt(float x, float y) {
    if (!live_ || x < 0 || x >= 25 || lines_.empty() || y < 0 || y >= lines_.back().bottom)
        return false;
    const auto& line = lines_[lineAt(y)];
    const auto* block = blockOf(line);
    if (!block || line.row != 0 || !preview_->toggleCallout(line.block)) return false;
    needsLayout_ = true;
    ensureLayout();
    InvalidateRect(window_, nullptr, FALSE);
    return true;
}

bool EditorView::copyCodeAt(float x, float y) {
    if (!live_ || x < layoutWidth_ - 26 || x >= layoutWidth_ || lines_.empty() ||
        y < 0 || y >= lines_.back().bottom) return false;
    const auto& line = lines_[lineAt(y)];
    const auto* block = blockOf(line);
    if (!block || block->kind != Kind::code || line.row != 0 || !compactFenceHeight(line)) return false;
    std::wstring code;
    const auto end = block->rows.size() - (block->closingFence ? 1 : 0);
    for (std::size_t row = 1; row < end; ++row) {
        if (row > 1) code += L"\r\n";
        code += block->rows[row].cells.front().text;
    }
    if (code.empty() || !OpenClipboard(window_)) return true;
    const auto size = (code.size() + 1) * sizeof(wchar_t);
    const auto memory = GlobalAlloc(GMEM_MOVEABLE, size);
    if (memory) {
        if (auto* data = GlobalLock(memory)) {
            CopyMemory(data, code.c_str(), size);
            GlobalUnlock(memory);
            if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory)) {
                CloseClipboard();
                return true;
            }
        }
        GlobalFree(memory);
    }
    CloseClipboard();
    return true;
}
