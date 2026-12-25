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
bool booleanField(const BlockRow& row) {
    return row.cells.size()==2 && (row.cells.back().text==L"true" || row.cells.back().text==L"false");
}
}

void EditorView::setLivePreview(bool enabled) {
    if (live_ == enabled) return;
    live_ = enabled;
    needsLayout_ = true;
    needsSelection_ = enabled;
    InvalidateRect(window_, nullptr, FALSE);
}

const MarkdownBlock* EditorView::blockOf(const Line& line) const {
    if (line.nested) return line.nested;
    return line.block == std::wstring::npos ? nullptr : &preview_->blocks()[line.block];
}

EditorView::Cell EditorView::layoutCell(const BlockText& text, float left, float width, int heading,
                                        ColumnAlignment align, bool wrap, bool monospace) const {
    Cell cell{nullptr, &text, left, std::max(1.0f, width)};
    if (FAILED(surface_->write_->CreateTextLayout(text.text.data(), static_cast<UINT32>(text.text.size()),
            surface_->format_.Get(), cell.width, 10000000.0f, cell.layout.GetAddressOf())))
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
        layout->SetTrimming(&trimming, surface_->ellipsis_.Get());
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
        if (run.style == BlockStyle::strike) layout->SetStrikethrough(TRUE, range);
        if (run.style == BlockStyle::math) layout->SetFontFamilyName(L"Cambria Math", range);
        if (run.style == BlockStyle::footnote) {
            layout->SetFontSize(12, range);
            layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
        }
    }
    return cell;
}

float EditorView::nestingInset(const Line& line) const {
    return line.nested ? std::min(line.nested->depth * 20.f, layoutWidth_ * .65f) : 0.f;
}

std::vector<EditorView::Cell> EditorView::layoutCells(Line& line) const {
    const auto indent = nestingInset(line);
    auto cells = layoutContent(line, layoutWidth_ - indent);
    for (auto& cell : cells) cell.left += indent;
    return cells;
}

std::vector<EditorView::Cell> EditorView::layoutContent(Line& line, float available) const {
    const auto* block = blockOf(line);
    if (!block) {
        // Build the source-position map only for measured or visible rows.
        if (line.paragraph && !line.formatted)
            line.formatted = preview_->formatLine(preview_->lines()[*line.paragraph],
                                                   line.start == revealed_.line);
        return {line.formatted ?
            layoutCell(*line.formatted, 0, available, line.heading, ColumnAlignment::left, true) :
            Cell{makeLayout(line), nullptr, 0, available}};
    }
    if (line.graphic) return {};
    if (block->kind == Kind::rule || block->kind == Kind::image) return {};
    if (block->kind==Kind::embed) {
        if (const auto* body=line.embedded)
            return {layoutCell(body->text,16,available-28,body->heading,ColumnAlignment::left,true,body->code)};
        return {layoutCell(block->rows.front().cells.front(),16,available-28,6,ColumnAlignment::left,true)};
    }
    const auto& data = block->rows[line.row].cells;
    if (block->kind == Kind::code) {
        if (compactFenceHeight(line)) return {};
        return {layoutCell(data.front(), 13, available - 26, 0, ColumnAlignment::left, true, true)};
    }
    std::vector<Cell> cells;
    cells.reserve(data.size());
    if (block->kind == Kind::properties) {
        if (data.size()==2) {
            const float split = std::min(185.f,available*.39f);
            cells.push_back(layoutCell(data.front(),12,split-18,6,ColumnAlignment::left,true));
            const auto left = split+(booleanField(block->rows[line.row]) ? 23.f : 0.f);
            cells.push_back(layoutCell(data.back(),left,available-left-12,0,ColumnAlignment::left,true));
        } else cells.push_back(layoutCell(data.front(),12,available-24,line.row?0:5,ColumnAlignment::left,true));
    } else if (block->kind == Kind::equation) {
        cells.push_back(layoutCell(data.front(), 0, available, 0, ColumnAlignment::center, true));
    } else if (block->kind == Kind::table) {
        const auto width = available / block->columns.size();
        const auto padding = std::min(7.f,width/5);
        for (std::size_t i = 0; i < data.size(); ++i) {
            const auto& active = revealed_.cell;
            const bool editing = active && revealed_.line == line.start && active->column == i;
            if (editing && !line.formatted) {
                auto& raw = line.formatted.emplace();
                raw.sourceStart = active->start;
                raw.sourceLength = active->end-active->start;
                raw.text = text_.substr(raw.sourceStart,raw.sourceLength);
                for (long n=0; n<raw.sourceLength; ++n) raw.sourcePositions.push_back(n);
            }
            cells.push_back(layoutCell(editing ? *line.formatted : data[i], i * width + padding,
                                       width - 2*padding, line.row == 0 ? 6 : 0, block->columns[i], true));
        }
    } else if (block->kind == Kind::tags) {
        float left = 0;
        for (const auto& tag : data) {
            if (available - left < 20) break;
            auto cell = layoutCell(tag, left + 8, available - left - 16, 0,
                                   ColumnAlignment::left, false);
            DWRITE_TEXT_METRICS metrics{};
            if (!cell.layout || FAILED(cell.layout->GetMetrics(&metrics))) continue;
            cell.width = std::min(cell.width, metrics.widthIncludingTrailingWhitespace);
            left += cell.width + 22;
            cells.push_back(std::move(cell));
        }
    } else {
        const bool title = block->kind == Kind::callout && line.row == 0;
        const float pad = block->kind == Kind::quote ? 16.0f : block->kind == Kind::bullets ?
                          (block->rows[line.row].numbered && block->rows[line.row].checkbox < 0 ? 0.0f : 23.0f) :
                          title && block->foldable ? 27.0f : 13.0f;
        cells.push_back(layoutCell(data.front(), pad, available - pad - 10, title ? 6 : 0,
                                   ColumnAlignment::left, true));
    }
    return cells;
}

bool EditorView::rowNeedsMeasurement(const Line& line) const {
    if (const auto* block = blockOf(line)) {
        if (block->kind == Kind::table || block->kind == Kind::properties || block->kind==Kind::embed) return true;
        if (block->kind == Kind::code) {
            if (compactFenceHeight(line)) return false;
            const auto& text = block->rows[line.row].cells.front().text;
            return text.find(L'\t') != text.npos ||
                   text.size() * fontSize > layoutWidth_ - nestingInset(line) - 26;
        }
        return block->kind == Kind::equation || block->kind == Kind::callout || block->kind == Kind::quote || block->kind == Kind::bullets;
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

void EditorView::rebuildPreview(const std::vector<Line>& previous, std::wstring_view previousText) {
    std::unordered_map<std::wstring_view,std::shared_ptr<Graphic>> cache;
    for (const auto& line:previous)
        if (line.graphic) cache.emplace(previousText.substr(line.start,line.end-line.start),line.graphic);
    const auto& blocks = preview_->blocks();
    const auto& paragraphs = preview_->lines();
    std::size_t nextBlock = 0;
    std::size_t paragraph = 0;
    long revealedThrough = 0;
    const auto sourceEnd = [this](long start) {
        const auto end = text_.find(L'\r', start);
        return static_cast<long>(end == text_.npos ? text_.size() : end);
    };
    const auto length = static_cast<long>(text_.size());
    for (long start = 0; start <= length;) {
        while (nextBlock < blocks.size() && blocks[nextBlock].start < start) ++nextBlock;
        const bool inBlock = nextBlock < blocks.size() && blocks[nextBlock].start == start;
        if (inBlock && (blocks[nextBlock].kind == Kind::code || !revealed_.contains(nextBlock))) {
            const auto& block = blocks[nextBlock];
            // Flatten only visible descendants. The root remains the editing
            // unit, so a drag, reveal or undo still targets original Markdown.
            const auto project = [&](auto&& self, const MarkdownBlock& node) -> void {
                auto child = node.children.begin();
                const auto count = node.collapsed ? std::size_t{1} : node.rows.size();
                for (std::size_t row = 0; row < count;) {
                    const auto position = node.rows[row].start;
                    if (child != node.children.end() && child->start == position) {
                        self(self, *child);
                        while (row < count && node.rows[row].start <= child->lastText) ++row;
                        ++child;
                        continue;
                    }
                    lines_.push_back({position, sourceEnd(position), 0, 0, nextBlock, row, 0, {}});
                    if (&node != &block) lines_.back().nested = &node;
                    if (node.kind==Kind::embed) {
                        // All read-only display rows belong to the one host
                        // marker. Never expose target offsets to the buffer.
                        const auto it=embeds_.find(node.type);
                        if (it!=embeds_.end()) {
                            const auto end=lines_.back().end;
                            for (const auto& body:it->second->rows) {
                                lines_.push_back({position,end,0,0,nextBlock,0,0,{}});
                                if (&node!=&block) lines_.back().nested=&node;
                                lines_.back().embedded=&body;
                            }
                        }
                    }
                    ++row;
                }
            };
            const bool math=block.kind==Kind::equation;
            const bool chart=block.kind==Kind::code && block.closingFence && block.codeLabel.text==L"mermaid";
            std::shared_ptr<Graphic> graphic;
            if ((math || chart) && !revealed_.contains(nextBlock)) {
                const auto raw=std::wstring_view(text_).substr(block.start,block.lastText-block.start);
                if (auto it=cache.find(raw);it!=cache.end()) graphic=it->second;
                else {
                    const auto first=math ? block.rows.front().start : block.rows[1].start;
                    auto end=math ? sourceEnd(block.rows.back().start) : block.rows.back().start;
                    if (math && first<sourceEnd(block.start)) end=block.start+static_cast<long>(raw.rfind(L"$$"));
                    graphic=makeGraphic(*surface_->write_.Get(),*surface_->format_.Get(),
                        std::wstring_view(text_).substr(first,end-first),math);
                    if (graphic) cache.emplace(raw,graphic);
                }
            }
            if (graphic) {
                lines_.push_back({block.start,block.lastText,0,0,nextBlock,0,0,{}});
                lines_.back().graphic=std::move(graphic);
            } else project(project, block);
            if (block.lastText == length) break;
            start = block.end;
            ++nextBlock;
            continue;
        }

        const auto end = sourceEnd(start);
        Line line{start, end, 0, 0, std::wstring::npos, 0, 0, {}};
        while (paragraph < paragraphs.size() && paragraphs[paragraph].start < start) ++paragraph;
        if (inBlock) revealedThrough = blocks[nextBlock].end;
        if (paragraph < paragraphs.size() && start >= revealedThrough)
            describeParagraph(line, paragraph);
        lines_.push_back(std::move(line));
        start = end + 1;
    }
}

void EditorView::projectFolds() {
    const auto& rows=preview_->lines();
    std::vector<long> ends(rows.size(),-1);
    struct Parent { size_t index,level; };
    std::vector<Parent> headings,lists;
    auto close=[&](auto& stack,size_t level,size_t past) {
        while(!stack.empty() && stack.back().level>=level) {
            auto i=stack.back().index;
            stack.pop_back();
            if (past>i+1) ends[i]=past<rows.size()?rows[past].start:static_cast<long>(text_.size()+1);
        }
    };
    for (size_t i=0;i<rows.size();++i) {
        const auto& r=rows[i];
        auto raw=std::wstring_view(text_).substr(r.start,r.end-r.start);
        auto level=MarkdownPreview::headingLevel(rows,i);
        if (level) {
            close(headings,level,i);
            headings.push_back({i,static_cast<size_t>(level)});
        }
        auto item=r.blockAvailable ? listPrefix(raw) : std::nullopt;
        if (!item) { close(lists,0,i); continue; }
        size_t indent=0;
        for (auto c:raw.substr(0,item->indent)) indent+=c==L'\t'?4:1;
        close(lists,indent,i);
        lists.push_back({i,indent});
    }
    close(lists,0,rows.size());
    close(headings,0,rows.size());
    size_t i=0;
    long hiddenUntil=-1;
    std::map<long,long> retained;
    for (size_t j=0;j<rows.size();++j)
        if (ends[j]>=0 && folded_.contains(rows[j].start)) retained.emplace(rows[j].start,ends[j]);
    folded_.swap(retained);
    std::erase_if(lines_,[&](Line& line) {
        if (line.start<hiddenUntil) return true;
        while(i<rows.size() && rows[i].start<line.start) ++i;
        if (i<rows.size() && rows[i].start==line.start && ends[i]>=0) {
            line.foldEnd=ends[i];
            if (folded_.contains(line.start)) hiddenUntil=line.foldEnd;
        }
        return false;
    });
}

bool EditorView::foldAt(float x,float y) {
    if (!live_ || x>=0 || x< -27 || lines_.empty() || y<0 || y>=lines_.back().bottom) return false;
    auto& line=lines_[lineAt(y)];
    if (line.foldEnd<0) return false;
    if (!folded_.erase(line.start)) {
        folded_[line.start]=line.foldEnd;
        if (selection().cpMax>line.end && selection().cpMin<line.foldEnd) select(line.end,line.end);
    }
    needsLayout_=true;
    InvalidateRect(window_,nullptr,FALSE);
    return true;
}

void EditorView::describeParagraph(Line& row, std::size_t index) const {
    const auto& parsed = preview_->lines()[index];
    if (parsed.spans.empty()) return;
    if (row.start != revealed_.line) {
        row.heading = parsed.heading;
        row.paragraph = index;
    } else if (std::ranges::any_of(parsed.spans, [](const auto& span) {
        return span.style == MarkdownPreview::Style::code;
    })) {
        row.paragraph = index;
    }
}

void EditorView::drawDecoration(const Line& line, const std::vector<Cell>& cells, float y) {
    const auto* block = blockOf(line);
    if (!block) return;
    const auto& theme = ui::colors();
    const auto height = line.bottom - line.top;
    const auto right = inset_ + layoutWidth_;
    const auto fill = [&](float left, float top, float end, float bottom, COLORREF tint) {
        surface_->brush_->SetColor(color(tint));
        surface_->target_->FillRectangle(D2D1::RectF(left, top, end, bottom), surface_->brush_.Get());
    };
    const auto origin = inset_ + nestingInset(line);
    for (auto* parent = block->parent; parent; parent = parent->parent) {
        const auto x = inset_ + std::min(parent->depth * 20.f, layoutWidth_ * .65f);
        if (parent->kind == Kind::callout) {
            const auto palette = calloutColors(parent->type);
            fill(x, y, std::min(x + 20, origin), y+height, palette.fill);
            fill(x, y, x+3, y+height, palette.accent);
        } else if (parent->kind == Kind::quote) {
            fill(x, y, x+2, y+height, theme.accent);
        }
    }
    if (line.graphic) {
        line.graphic->draw(*surface_->target_.Get(),*surface_->brush_.Get(),origin,y,right-origin);
        return;
    }
    const auto mid = y + height / 2;
    switch (block->kind) {
        case Kind::embed:
            fill(origin,y,right,y+height,line.embedded ? theme.paper : theme.sidebar);
            fill(origin,y,origin+3,y+height,theme.accent);
            break;
        case Kind::properties: {
            const bool active = line.row && line.row+1<block->rows.size() && revealed_.line==line.start;
            fill(origin,y,right,y+height,active ? theme.hover : theme.sidebar);
            if (active) fill(origin,y,origin+2,y+height,theme.accent);
            const auto& row=block->rows[line.row];
            if (booleanField(row)) {
                const auto x = origin+std::min(185.f,layoutWidth_*.39f);
                auto* brush=surface_->brush_.Get();
                brush->SetColor(color(theme.accent));
                surface_->target_->DrawRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(x,y+5,x+14,y+19),3,3),brush,1.5f);
                if (row.cells.back().text==L"true") {
                    surface_->target_->DrawLine({x+3,y+12},{x+6,y+15},brush,2);
                    surface_->target_->DrawLine({x+6,y+15},{x+11,y+9},brush,2);
                }
            }
            if (!line.row || line.row+1==block->rows.size())
                fill(origin,y+height-1,right,y+height,theme.rule);
            break;
        }
        case Kind::code: {
            const bool first = line.row == 0;
            const bool last = line.row + 1 == block->rows.size();
            if (first && !revealed_.contains(line.block)) {
                surface_->brush_->SetColor(color(theme.secondary));
                const auto& label = block->codeLabel.text;
                surface_->target_->DrawText(label.data(), static_cast<UINT32>(label.size()), surface_->codeLabelFormat_.Get(),
                    D2D1::RectF(origin + 12, y + 3, right - 28, y + height), surface_->brush_.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_CLIP);
                const auto x = right - 16;
                surface_->target_->DrawRectangle(D2D1::RectF(x - 4, y + 7, x + 3, y + 14), surface_->brush_.Get());
                surface_->target_->DrawLine({x - 2, y + 5}, {x + 5, y + 5}, surface_->brush_.Get());
                surface_->target_->DrawLine({x + 5, y + 5}, {x + 5, y + 12}, surface_->brush_.Get());
            } else if (!first && !(last && block->closingFence) && !cells.empty() && cells.front().layout) {
                const auto& text = block->rows[line.row].cells.front().text;
                unsigned column = 0, nextGuide = 4;
                surface_->brush_->SetColor(color(theme.rule));
                for (UINT32 i = 0; i < text.size() && (text[i] == L' ' || text[i] == L'\t'); ++i) {
                    column += text[i] == L'\t' ? 4 - column % 4 : 1;
                    if (column < nextGuide || i + 1 >= text.size()) continue;
                    nextGuide += 4;
                    float x = 0, unused = 0;
                    DWRITE_HIT_TEST_METRICS metrics{};
                    if (SUCCEEDED(cells.front().layout->HitTestTextPosition(i + 1, FALSE, &x, &unused, &metrics))) {
                        x += inset_ + cells.front().left;
                        surface_->target_->DrawLine({x - 1, y}, {x - 1, y + height}, surface_->brush_.Get(), 0.75f);
                    }
                }
            }
            break;
        }
        case Kind::equation: break;
        case Kind::image:
            surface_->brush_->SetColor(color(theme.secondary));
            surface_->images_.draw(window_, *surface_->target_.Get(), root_, folder_, block->type,
                block->imageSize, D2D1::RectF(origin, y, right, y+height), surface_->format_.Get(), surface_->brush_.Get());
            break;
        case Kind::rule:
            fill(origin, mid, right, mid + 2, theme.rule);
            break;
        case Kind::table: {
            const auto width = (right-origin) / block->columns.size();
            const auto pixel = 1.0f / scale();
            if (line.row == 0) {
                fill(origin, y, right, y + height, theme.sidebar);
                fill(origin, y, right, y + pixel, theme.rule);
            }
            for (std::size_t column = 0; column < block->columns.size(); ++column) {
                const auto left = origin + column * width;
                fill(left, y, left + pixel, y + height, theme.rule);
            }
            fill(right-pixel, y, right, y + height, theme.rule);
            fill(origin, y + height - pixel, right, y + height, theme.rule);
            if (revealed_.cell && revealed_.line == line.start && GetFocus() == window_) {
                const auto left = origin + width * revealed_.cell->column;
                surface_->brush_->SetColor(color(theme.accent));
                surface_->target_->DrawRectangle(D2D1::RectF(left+pixel, y+pixel,
                    left+width-pixel, y+height-pixel),surface_->brush_.Get(),1.5f);
            }
            break;
        }
        case Kind::callout: {
            const auto palette = calloutColors(block->type);
            if (block->collapsed) {
                surface_->brush_->SetColor(color(palette.fill));
                surface_->target_->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(origin, y, right, y + height), 5, 5), surface_->brush_.Get());
            } else {
                fill(origin, y, right, y + height, palette.fill);
            }
            fill(origin, y, origin+3, y+height, palette.accent);
            if (line.row == 0 && block->foldable) {
                surface_->brush_->SetColor(color(palette.accent));
                const float left = origin + 11;
                const auto first = D2D1::Point2F(left, mid - (block->collapsed ? 4 : 2));
                const auto vertex = D2D1::Point2F(left + (block->collapsed ? 5 : 3), mid +
                                                                        (block->collapsed ? 0 : 2));
                const auto last = D2D1::Point2F(left + (block->collapsed ? 0 : 6), mid +
                                                                        (block->collapsed ? 4 : -2));
                surface_->target_->DrawLine(first, vertex, surface_->brush_.Get(), 1.5f);
                surface_->target_->DrawLine(vertex, last, surface_->brush_.Get(), 1.5f);
            }
            break;
        }
        case Kind::quote:
            fill(origin, y, origin+2, y+height, theme.accent);
            break;
        case Kind::bullets: {
            const auto& row = block->rows[line.row];
            if (row.checkbox >= 0) {
                const auto checked = text_[row.start + row.checkbox] != L' ';
                auto* brush = surface_->brush_.Get();
                brush->SetColor(color(checked ? theme.accent : theme.secondary));
                const auto box = D2D1::RoundedRect(D2D1::RectF(origin+1, y+5, origin+15, y+19), 3, 3);
                surface_->target_->DrawRoundedRectangle(box, brush, 1.5f);
                if (checked) {
                    surface_->target_->DrawLine({origin+4,y+12}, {origin+7,y+15}, brush, 2);
                    surface_->target_->DrawLine({origin+7,y+15}, {origin+12,y+9}, brush, 2);
                }
            } else if (!row.numbered) {
                surface_->brush_->SetColor(color(theme.secondary));
                surface_->target_->FillEllipse(D2D1::Ellipse({origin+8, y+11}, 2.1f, 2.1f), surface_->brush_.Get());
            }
            break;
        }
        case Kind::tags:
            surface_->brush_->SetColor(color(theme.selection));
            for (const auto& cell : cells)
                surface_->target_->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(inset_+cell.left-8, y+1, inset_+cell.left+cell.width+8, y+height-1),
                    10, 10), surface_->brush_.Get());
            break;
    }
}

COLORREF EditorView::textColor(const Line& line) const {
    const auto* block = blockOf(line);
    if (block && block->kind==Kind::embed && !line.embedded) return ui::colors().accent;
    if (block && block->kind == Kind::quote) return ui::colors().secondary;
    if (block && block->kind == Kind::tags) return ui::colors().accent;
    if (block && block->kind == Kind::properties && line.row+1==block->rows.size()) return ui::colors().accent;
    if (block && block->kind == Kind::callout && line.row == 0)
        return calloutColors(block->type).accent;
    if (block && block->kind == Kind::code &&
        (line.row == 0 || (block->closingFence && line.row + 1 == block->rows.size())))
        return ui::colors().secondary;
    return ui::colors().text;
}

void EditorView::drawInlineBackgrounds(const Cell& cell, float y) {
    if (!cell.content || !cell.layout) return;
    for (const auto& run : cell.content->runs) {
        if (run.style != BlockStyle::code && run.style != BlockStyle::highlight) continue;
        UINT32 count = 0;
        const auto x = inset_ + cell.left;
        cell.layout->HitTestTextRange(run.start, run.length, x, y, nullptr, 0, &count);
        if (!count) continue;
        std::vector<DWRITE_HIT_TEST_METRICS> boxes(count);
        if (FAILED(cell.layout->HitTestTextRange(run.start, run.length, x, y, boxes.data(), count, &count)))
            continue;
        const auto tint = run.style == BlockStyle::highlight
            ? (ui::colors().dark ? RGB(99, 81, 19) : RGB(255, 235, 141))
            : (ui::colors().dark ? RGB(43, 49, 49) : RGB(232, 237, 240));
        surface_->brush_->SetColor(color(tint));
        for (const auto& box : boxes)
            surface_->target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(box.left - 1, box.top + 2,
                box.left + box.width + 1, box.top + box.height - 2), 4, 4), surface_->brush_.Get());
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
    for (std::size_t i = 0; i < surface_->syntaxBrushes_.size(); ++i)
        surface_->syntaxBrushes_[i]->SetColor(color(ui::colors().dark ? dark[i] : light[i]));
}

void EditorView::drawCell(const Cell& cell, float y, COLORREF tint) {
    if (!cell.layout) return;
    if (cell.content) {
        for (const auto& run : cell.content->runs) {
            if (run.style == BlockStyle::link || run.style == BlockStyle::tag || run.style == BlockStyle::footnote || run.style == BlockStyle::code)
                cell.layout->SetDrawingEffect(run.style != BlockStyle::code ? surface_->linkBrush_.Get() :
                    surface_->codeBrush_.Get(), {run.start, run.length});
        }
        for (const auto& token : cell.content->syntax)
            cell.layout->SetDrawingEffect(surface_->syntaxBrushes_[static_cast<std::size_t>(token.color)].Get(),
                                          {token.start, token.length});
    }
    surface_->brush_->SetColor(color(tint));
    surface_->target_->DrawTextLayout({inset_ + cell.left, y}, cell.layout.Get(), surface_->brush_.Get(),
                            D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
}

UINT32 EditorView::displayPosition(const Cell& cell, const Line& line, long source) {
    if (!cell.content) return static_cast<UINT32>(std::clamp(source, line.start, line.end) - line.start);
    const auto& positions = cell.content->sourcePositions;
    return static_cast<UINT32>(std::ranges::lower_bound(positions, source - cell.content->sourceStart) - positions.begin());
}

long EditorView::sourcePosition(const Cell& cell, const Line& line, UINT32 display) {
    if (!cell.content) return std::min(line.end, line.start + static_cast<long>(display));
    const auto& positions = cell.content->sourcePositions;
    if (positions.empty()) return std::clamp(cell.content->sourceStart, line.start, line.end);
    return cell.content->sourceStart + (display < positions.size() ? positions[display] : positions.back() + 1);
}

bool EditorView::toggleAt(float x, float y) {
    if (!live_ || x < 0 || lines_.empty() || y < 0 || y >= lines_.back().bottom)
        return false;
    const auto& line = lines_[lineAt(y)];
    const auto* block = blockOf(line);
    if (block && block->kind==Kind::embed && !line.embedded && follow_ && x<layoutWidth_)
        return follow_(hit(x,y));
    if (block && block->kind==Kind::properties && edited_ && x<layoutWidth_) {
        if (!line.row) return true;
        if (line.row+1==block->rows.size()) { addProperty(); return true; }
        const auto& row=block->rows[line.row];
        const float split=std::min(185.f,layoutWidth_*.39f);
        if (booleanField(row) && x>=split && x<split+21 && y-line.top<=24) {
            const auto& value=row.cells.back();
            const Selection range{value.sourceStart,value.sourceStart+value.sourceLength};
            if (buffer_.replace(range,value.text==L"true" ? L"false" : L"true")) edited(range);
            return true;
        }
    }
    x -= nestingInset(line);
    if (x < 0 || x >= 25) return false;
    if (block && block->kind == Kind::bullets && edited_ && x <= 18 && y - line.top <= 22) {
        const auto mark = block->rows[line.row].checkbox;
        if (mark < 0) return false;
        const long at = line.start + mark;
        const auto before = saveSelection();
        if (buffer_.replace({at, at+1}, text_[at] == L' ' ? L"x" : L" ")) {
            buffer_.select(before);
            edited({at, at+1});
        }
        return true;
    }
    if (!block || line.row != 0 || !preview_->toggleCallout(*block)) return false;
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
    if (line.graphic || !block || block->kind != Kind::code || line.row != 0 || !compactFenceHeight(line)) return false;
    std::wstring code;
    const auto end = block->rows.size() - (block->closingFence ? 1 : 0);
    for (std::size_t row = 1; row < end; ++row) {
        if (row > 1) code += L"\r\n";
        code += block->rows[row].cells.front().text;
    }
    if (!code.empty() && !copyText(code)) MessageBeep(MB_ICONWARNING);
    return true;
}
