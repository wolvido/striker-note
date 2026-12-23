#include "preview.h"

#include <richedit.h>

#include <algorithm>
#include <cwctype>
#include <functional>
#include <string_view>

namespace {
bool isSpace(wchar_t ch) {
    return std::iswspace(ch) != 0;
}

bool horizontalRule(std::wstring_view line) {
    const auto marker = line.front();
    if (marker != L'-' && marker != L'_' && marker != L'*') return false;
    int count = 0;
    for (const auto ch : line) {
        if (ch == marker) ++count;
        else if (ch != L' ' && ch != L'\t') return false;
    }
    return count >= 3;
}

std::size_t runLength(std::wstring_view text, std::size_t start) {
    std::size_t cursor = start + 1;
    while (cursor < text.size() && text[cursor] == text[start]) ++cursor;
    return cursor - start;
}

bool escaped(std::wstring_view text, std::size_t i) {
    const auto end = i;
    while (i && text[i - 1] == L'\\') --i;
    return (end - i) % 2 != 0;
}

bool identifier(wchar_t ch) {
    return std::iswalnum(ch) != 0 || ch == L'_';
}

std::wstring_view trimmed(std::wstring_view value) {
    while (!value.empty() && isSpace(value.front())) value.remove_prefix(1);
    while (!value.empty() && isSpace(value.back())) value.remove_suffix(1);
    return value;
}

std::wstring_view linkDestination(std::wstring_view content) {
    const auto pipe = content.find(L'|');
    const auto end = pipe != content.npos && escaped(content, pipe) ? pipe - 1 : pipe;
    return trimmed(content.substr(0, end));
}

std::wstring normalizedHeading(std::wstring_view value) {
    std::wstring result;
    bool space = false;
    for (const auto ch : trimmed(value)) {
        if (isSpace(ch)) {
            space = true;
        } else {
            if (space) result.push_back(L' ');
            result.push_back(ch);
            space = false;
        }
    }
    return result;
}

bool sameHeading(std::wstring_view actual, const std::wstring& expected) {
    const auto normalized = normalizedHeading(actual);
    return CompareStringOrdinal(normalized.c_str(), -1, expected.c_str(), -1, TRUE) == CSTR_EQUAL;
}

std::size_t frontmatterEnd(std::wstring_view text) {
    const auto first = text.find(L'\r');
    if (first == text.npos || trimmed(text.substr(0, first)) != L"---") return 0;
    for (auto start = first + 1; start < text.size();) {
        const auto end = text.find(L'\r', start);
        const auto line = trimmed(text.substr(start, end - start));
        if (line == L"---" || line == L"...") return end == text.npos ? text.size() : end + 1;
        if (end == text.npos) break;
        start = end + 1;
    }
    return 0;
}
} // namespace

std::vector<MarkdownPreview::Line> MarkdownPreview::parse(std::wstring_view text) const {
    std::vector<Line> lines;
    lines.reserve(lines_.size());
    const auto yamlEnd = frontmatterEnd(text);
    wchar_t fence = 0;
    std::size_t fenceWidth = 0;
    for (std::size_t start = 0;;) {
        const auto newline = text.find(L'\r', start);
        const auto end = newline == text.npos ? text.size() : newline;
        Line line{};
        line.start = static_cast<long>(start);
        line.end = static_cast<long>(end);
        if (fence) line.fence = Line::Fence::body;
        const auto source = text.substr(start, end - start);
        const auto first = source.find_first_not_of(L' ');
        if (start >= yamlEnd && first != source.npos && first < 4) {
            const wchar_t ch = source[first];
            const auto width = runLength(source, first);
            if ((ch == L'~' || ch == L'`') && width >= 3) {
                const auto tail = source.substr(first + width);
                if (!fence && (ch == L'~' || tail.find(L'`') == tail.npos)) {
                    fence = ch;
                    fenceWidth = width;
                    line.fence = Line::Fence::open;
                    const auto language = trimmed(tail);
                    if (!language.empty()) {
                        line.languageStart = static_cast<long>(language.data() - source.data());
                        const auto stop = language.find_first_of(L" \t");
                        line.languageLength = static_cast<long>(language.substr(0, stop).size());
                    }
                } else if (fence == ch && width >= fenceWidth &&
                           tail.find_first_not_of(L" \t") == tail.npos) {
                    fence = 0;
                    line.fence = Line::Fence::close;
                }
                lines.push_back(std::move(line));
                if (newline == text.npos) break;
                start = newline + 1;
                continue;
            }
            if (!fence && ch != L'\t') {
                // Both parses reached this line outside front matter and
                // fences. Inline spans and wiki links are line-relative, so
                // they survive edits before this paragraph without rebasing.
                if (lines.size() < lines_.size()) {
                    const auto& old = lines_[lines.size()];
                    if (old.blockAvailable &&
                        std::wstring_view(*text_).substr(old.start, old.end - old.start) == source) {
                        lines.push_back(old);
                        lines.back().start = line.start;
                        lines.back().end = line.end;
                        if (newline == text.npos) break;
                        start = newline + 1;
                        continue;
                    }
                }
                line.blockAvailable = true;
                const auto tail = trimmed(source.substr(first + width));
                if (tail.empty() && (ch == L'-' || ch == L'='))
                    line.setextUnderline = ch == L'=' ? 1 : 2;
                const auto content = source.substr(first);
                line.rule = horizontalRule(content);
                line.paragraph = !line.setextUnderline && !line.rule && ch != L'>' && !listPrefix(content);
                std::size_t inlineStart = 0;
                if (ch == L'#' && width <= 6 && (first + width == source.size() ||
                                                isSpace(source[first + width]))) {
                    line.heading = static_cast<int>(width);
                    line.paragraph = false;
                    inlineStart = source.find_first_not_of(L" \t", first + width);
                    if (inlineStart == source.npos) inlineStart = source.size();
                    line.spans.push_back({0, static_cast<long>(inlineStart), Style::marker});
                    const auto last = source.find_last_not_of(L" \t");
                    if (last != source.npos && source[last] == L'#') {
                        auto closing = last;
                        while (closing > inlineStart && source[closing - 1] == L'#') --closing;
                        if (closing > inlineStart && isSpace(source[closing - 1]))
                            line.spans.push_back({static_cast<long>(closing - 1),
                                                  static_cast<long>(source.size()), Style::marker});
                    }
                }
                const auto inlineEnd = line.spans.size() == 2
                    ? static_cast<std::size_t>(line.spans.back().start) : source.size();
                line.headingStart = static_cast<long>(inlineStart);
                line.headingEnd = static_cast<long>(inlineEnd);
                parseInline(source.substr(0, inlineEnd), line, inlineStart);
            }
        }
        lines.push_back(std::move(line));
        if (newline == text.npos) break;
        start = newline + 1;
    }
    return lines;
}

void MarkdownPreview::parseInline(std::wstring_view text, Line& line, std::size_t start) {
    struct Delimiter { std::size_t start, width; wchar_t ch; };
    std::vector<Delimiter> emphasis;
    const auto span = [&line](std::size_t left, std::size_t right, Style style) {
        line.spans.push_back({static_cast<long>(left), static_cast<long>(right), style});
    };
    for (std::size_t i = start; i < text.size();) {
        const auto ch = text[i];
        if (ch == L'[' && i + 1 < text.size() && text[i + 1] == L'[' && !escaped(text, i)) {
            const auto close = text.find_first_of(L"[]", i + 2);
            if (close != text.npos && text.substr(close, 2) == L"]]" && close > i + 2) {
                const auto inside = text.substr(i + 2, close - i - 2);
                const auto pipe = inside.find(L'|');
                const auto target = linkDestination(inside);
                const bool embed = i > start && text[i - 1] == L'!' && !escaped(text, i - 1);
                if (!embed && !target.empty()) {
                    const auto alias = pipe == inside.npos ? std::wstring_view{} :
                                       trimmed(inside.substr(pipe + 1));
                    const auto label = alias.empty() ? target : alias;
                    const auto labelStart = static_cast<std::size_t>(label.data() - text.data());
                    const auto labelEnd = labelStart + label.size();
                    span(i, labelStart, Style::marker);
                    span(labelStart, labelEnd, Style::link);
                    span(labelEnd, close + 2, Style::marker);
                    line.links.emplace_back(static_cast<long>(i), static_cast<long>(close + 2));
                }
                i = close + 2;
                continue;
            }
        }
        if (ch == L'[' && !escaped(text, i) && (i == 0 || text[i-1] != L'!')) {
            const auto label = text.find_first_of(L"[]", i + 1);
            if (label != text.npos && label > i + 1 && text.substr(label, 2) == L"](") {
                const auto end = text.find_first_of(L"()", label+2);
                if (end != text.npos && text[end] == L')') {
                    span(i, i+1, Style::marker);
                    span(i+1, label, Style::link);
                    span(label, end+1, Style::marker);
                    i = end + 1;
                    continue;
                }
            }
        }
        if (ch == L'[' && text.substr(i, 2) == L"[^" && !escaped(text, i)) {
            const auto end = text.find_first_of(L"[] \t", i + 2);
            if (end != text.npos && text[end] == L']' && end > i + 2) {
                span(i, i + 2, Style::marker);
                span(i + 2, end, Style::footnote);
                span(end, end + 1, Style::marker);
                i = end + 1;
                continue;
            }
        }
        if (ch == L'$' && !escaped(text, i)) {
            const auto width = runLength(text, i);
            const auto open = i + width;
            auto close = text.find(ch, open);
            while (close != text.npos && escaped(text, close)) close = text.find(ch, close + 1);
            if (width <= 2 && close != text.npos && close > open && runLength(text, close) == width &&
                !isSpace(text[open]) && !isSpace(text[close - 1]) &&
                (close + width == text.size() || !std::iswdigit(text[close + width]))) {
                span(i, open, Style::marker);
                span(open, close, Style::math);
                span(close, close + width, Style::marker);
                i = close + width;
                continue;
            }
            i = open;
            continue;
        }
        if (ch != L'~' && ch != L'=' && ch != L'*' && ch != L'_' && ch != L'`') {
            ++i;
            continue;
        }
        if (escaped(text, i)) {
            ++i;
            continue;
        }
        const auto width = runLength(text, i);
        const auto end = i + width;
        if (ch == L'`') {
            auto next = text.find(ch, end);
            while (next != text.npos && runLength(text, next) != width)
                next = text.find(ch, next + runLength(text, next));
            if (next != text.npos && next > end) {
                span(i, end, Style::marker);
                span(end, next, Style::code);
                span(next, next + width, Style::marker);
                i = next + width;
                continue;
            }
        } else if ((ch == L'~' || ch == L'=') ? width == 2 : width <= 3) {
            const bool beforeWord = i > start && identifier(text[i - 1]);
            const bool afterWord = end < text.size() && identifier(text[end]);
            const bool insideWord = ch == L'_' && beforeWord && afterWord;
            const bool opens = !insideWord && end < text.size() && !isSpace(text[end]);
            const bool closes = !insideWord && i > start && !isSpace(text[i - 1]);
            if (closes && !emphasis.empty() && emphasis.back().ch == ch &&
                emphasis.back().width == width && emphasis.back().start + width < i) {
                const auto open = emphasis.back().start;
                emphasis.pop_back();
                span(open, open + width, Style::marker);
                span(open + width, i, ch == L'~' ? Style::strike : ch == L'=' ? Style::highlight :
                                      width == 1 ? Style::italic :
                                      width == 2 ? Style::bold : Style::boldItalic);
                span(i, end, Style::marker);
            } else if (opens) {
                emphasis.push_back({i, width, ch});
            }
        }
        i = end;
    }
}

std::size_t MarkdownPreview::activeLine(const std::vector<Line>& lines, long start, long end) {
    const auto next = std::upper_bound(lines.begin(), lines.end(), start,
                                      [](long position, const Line& line) {
                                          return position < line.start;
                                      });
    if (next == lines.begin() || end > (next - 1)->end) return std::wstring::npos;
    return static_cast<std::size_t>(next - lines.begin() - 1);
}

BlockText MarkdownPreview::formatBlockText(std::wstring_view text, long sourceStart) {
    Line line{};
    parseInline(text, line, 0);
    return formatText(text, sourceStart, line.spans, true);
}

namespace {
// Emit only transformations with an unambiguous source mapping. Unknown
// TeX commands stay readable and every displayed glyph still has a caret.
void mathGlyphs(std::wstring_view text, std::size_t start, std::size_t end,
                std::unordered_map<std::size_t, wchar_t>& glyphs, std::vector<bool>& hidden) {
    static const std::unordered_map<std::wstring_view, wchar_t> symbols{
        {L"alpha",L'α'}, {L"beta",L'β'}, {L"gamma",L'γ'}, {L"delta",L'δ'}, {L"epsilon",L'ε'},
        {L"theta",L'θ'}, {L"lambda",L'λ'}, {L"mu",L'μ'}, {L"pi",L'π'}, {L"rho",L'ρ'},
        {L"sigma",L'σ'}, {L"phi",L'φ'}, {L"omega",L'ω'}, {L"Delta",L'Δ'}, {L"Omega",L'Ω'},
        {L"sum",L'∑'}, {L"int",L'∫'}, {L"infty",L'∞'}, {L"sqrt",L'√'}, {L"partial",L'∂'},
        {L"times",L'×'}, {L"div",L'÷'}, {L"cdot",L'·'}, {L"pm",L'±'}, {L"neq",L'≠'},
        {L"leq",L'≤'}, {L"geq",L'≥'}, {L"approx",L'≈'}, {L"to",L'→'}, {L"in",L'∈'}
    };
    for (auto i = start; i + 1 < end; ++i) {
        if (text[i] == L'\\') {
            auto j = i + 1;
            while (j < end && std::iswalpha(text[j])) ++j;
            const auto token = text.substr(i + 1, j - i - 1);
            if (const auto it = symbols.find(token); it != symbols.end()) {
                glyphs[i] = it->second;
                std::fill(hidden.begin()+i+1, hidden.begin()+j, true);
            } else if (token == L"frac" && j < end && text[j] == L'{') {
                const auto mid = text.find_first_of(L"{}", j+1);
                if (mid < end && text.substr(mid,2) == L"}{") {
                    const auto last = text.find_first_of(L"{}", mid+2);
                    const auto simple = [](std::wstring_view term) {
                        return !term.empty() && std::ranges::all_of(term, [](wchar_t c) { return std::iswalnum(c); });
                    };
                    if (last < end && text[last] == L'}' && simple(text.substr(j+1, mid-j-1)) &&
                        simple(text.substr(mid+2, last-mid-2))) {
                        std::fill(hidden.begin()+i, hidden.begin()+j, true);
                        glyphs[j] = L'(';
                        glyphs[mid] = L'⁄';
                        hidden[mid+1] = true;
                        glyphs[last] = L')';
                    }
                }
            }
            i = j - 1;
        } else if (text[i] == L'^' || text[i] == L'_') {
            const std::wstring_view digits = text[i] == L'^' ? L"⁰¹²³⁴⁵⁶⁷⁸⁹" : L"₀₁₂₃₄₅₆₇₈₉";
            const bool group = text[i+1] == L'{';
            const auto first = i + (group ? 2 : 1);
            auto last = first;
            while (last < end && text[last] >= L'0' && text[last] <= L'9') {
                ++last;
                if (!group) break;
            }
            if (last == first || (group && (last == end || text[last] != L'}'))) continue;
            hidden[i] = true;
            if (group) hidden[i+1] = hidden[last] = true;
            for (auto k = first; k < last; ++k) glyphs[k] = digits[text[k] - L'0'];
            i = last - 1;
        }
    }
}
}

BlockText MarkdownPreview::formatText(std::wstring_view text, long sourceStart,
                                      const std::vector<Span>& spans, bool unescapePipe) {
    std::vector<bool> hidden(text.size());
    std::unordered_map<std::size_t, wchar_t> glyphs;
    for (const auto& span : spans) {
        if (span.style == Style::math) mathGlyphs(text, span.start, span.end, glyphs, hidden);
        if (span.style == Style::marker)
            std::fill(hidden.begin() + span.start, hidden.begin() + span.end, true);
    }
    BlockText formatted;
    formatted.sourceStart = sourceStart;
    std::vector<std::uint32_t> displayPosition(text.size() + 1);
    for (std::size_t i = 0; i < text.size(); ++i) {
        displayPosition[i] = static_cast<std::uint32_t>(formatted.text.size());
        const bool escape = unescapePipe && text[i] == L'\\' && i + 1 < text.size() &&
                            text[i + 1] == L'|' && !escaped(text, i);
        if (!hidden[i] && !escape) {
            const auto glyph = glyphs.empty() ? glyphs.end() : glyphs.find(i);
            formatted.text.push_back(glyph == glyphs.end() ? text[i] : glyph->second);
            formatted.sourcePositions.push_back(static_cast<long>(i));
        }
    }
    displayPosition.back() = static_cast<std::uint32_t>(formatted.text.size());
    for (const auto& span : spans) {
        BlockStyle style;
        switch (span.style) {
            case Style::bold: style = BlockStyle::bold; break;
            case Style::italic: style = BlockStyle::italic; break;
            case Style::boldItalic: style = BlockStyle::boldItalic; break;
            case Style::code: style = BlockStyle::code; break;
            case Style::link: style = BlockStyle::link; break;
            case Style::strike: style = BlockStyle::strike; break;
            case Style::highlight: style = BlockStyle::highlight; break;
            case Style::footnote: style = BlockStyle::footnote; break;
            case Style::math: style = BlockStyle::math; break;
            default: continue;
        }
        const auto start = displayPosition[span.start];
        const auto length = displayPosition[span.end] - start;
        if (length) formatted.runs.push_back({start, length, style});
    }
    return formatted;
}

std::optional<long> MarkdownPreview::footnoteAt(std::wstring_view source, long position) const {
    const bool cached = source == *text_ && !lines_.empty();
    const auto parsed = cached ? std::vector<Line>{} : parse(source);
    const auto& rows = cached ? lines_ : parsed;
    const auto index = activeLine(rows, position, position);
    if (index == std::wstring::npos) return {};
    const auto& row = rows[index];
    for (const auto& span : row.spans) {
        if (span.style != Style::footnote || position < row.start+span.start-2 ||
            position > row.start+span.end+1) continue;
        const auto ref = source.substr(row.start+span.start-2, span.end-span.start+3);
        const auto definition = std::wstring(ref) + L":";
        const bool reverse = source.substr(row.start).starts_with(definition);
        for (const auto& candidate : rows) {
            if (candidate.fence != Line::Fence::none) continue;
            if (!reverse && source.substr(candidate.start).starts_with(definition))
                return candidate.start + static_cast<long>(definition.size());
            if (!reverse || source.substr(candidate.start).starts_with(definition)) continue;
            for (const auto& other : candidate.spans)
                if (other.style == Style::footnote &&
                    source.substr(candidate.start + other.start-2, ref.size()) == ref)
                    return candidate.start + other.start;
        }
    }
    return {};
}

std::optional<WikiTarget> MarkdownPreview::wikiLinkAt(std::wstring_view source, long position) const {
    const bool cached = source == *text_ && !lines_.empty();
    const auto parsed = cached ? std::vector<Line>{} : parse(source);
    const auto& lines = cached ? lines_ : parsed;
    const auto index = activeLine(lines, position, position);
    if (index == std::wstring::npos) return std::nullopt;
    const auto& line = lines[index];
    const auto found = std::ranges::find_if(line.links, [&](const auto& range) {
        return position >= line.start + range.first && position < line.start + range.second;
    });
    if (found == line.links.end()) return std::nullopt;
    const auto content = std::wstring_view(source).substr(line.start + found->first + 2,
                                                           found->second - found->first - 4);
    const auto target = linkDestination(content);
    const auto anchor = target.find(L'#');
    const auto heading = anchor == target.npos ? std::wstring_view{} : trimmed(target.substr(anchor + 1));
    const auto file = trimmed(target.substr(0, anchor));
    if (file.empty() && heading.empty()) return std::nullopt;
    return WikiTarget{std::wstring(file), std::wstring(heading)};
}

int MarkdownPreview::headingLevel(const std::vector<Line>& lines, std::size_t index) {
    const auto& line = lines[index];
    if (line.heading) return line.heading;
    return line.paragraph && index + 1 < lines.size() ? lines[index + 1].setextUnderline : 0;
}

std::optional<long> MarkdownPreview::headingPosition(std::wstring_view source, std::wstring_view heading) const {
    const bool cached = source == *text_ && !lines_.empty();
    const auto parsed = cached ? std::vector<Line>{} : parse(source);
    const auto& lines = cached ? lines_ : parsed;
    std::vector<std::wstring> expected;
    while (!heading.empty()) {
        const auto separator = heading.find(L'#');
        auto name = normalizedHeading(heading.substr(0, separator));
        if (name.empty()) return std::nullopt;
        expected.push_back(std::move(name));
        if (separator == heading.npos) break;
        heading.remove_prefix(separator + 1);
    }
    if (expected.empty()) return std::nullopt;

    struct Heading { int level; std::wstring_view source; std::wstring display; };
    std::vector<Heading> trail;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        const int level = headingLevel(lines, i);
        if (!level) continue;
        const auto label = std::wstring_view(source).substr(line.start + line.headingStart,
                                                             line.headingEnd - line.headingStart);
        std::wstring display(label);
        auto spans = line.spans;
        std::ranges::sort(spans, std::greater{}, &Span::start);
        for (const auto& span : spans) {
            if (span.style == Style::marker && span.start >= line.headingStart &&
                span.end <= line.headingEnd)
                display.erase(span.start - line.headingStart, span.end - span.start);
        }
        while (!trail.empty() && trail.back().level >= level) trail.pop_back();
        trail.push_back({level, label, std::move(display)});
        if (trail.size() < expected.size()) continue;
        if (std::equal(expected.begin(), expected.end(), trail.end() - expected.size(),
                       [](const std::wstring& name, const Heading& part) {
                           return sameHeading(part.source, name) || sameHeading(part.display, name);
                       })) return line.start;
    }
    return std::nullopt;
}

void MarkdownPreview::reset() {
    text_ = std::make_shared<const std::wstring>();
    lines_.clear();
    blocks_.clear();
    foldOverrides_.clear();
}

void MarkdownPreview::update(std::wstring_view source) {
    updateSnapshot(std::make_shared<const std::wstring>(source));
}

void MarkdownPreview::updateSnapshot(std::shared_ptr<const std::wstring> text) {
    if (!lines_.empty() && text == text_) return;
    const std::wstring_view source(*text);
    auto parsed = parse(source);
    std::vector<BlockSourceLine> blockLines;
    blockLines.reserve(parsed.size());
    for (const auto& line : parsed)
        blockLines.push_back({line.start, line.end, line.blockAvailable && !line.heading,
                              line.paragraph, line.setextUnderline, line.rule});
    std::vector<MarkdownBlock> equations;
    const auto delimiter = [&](std::size_t i) {
        const auto& line = parsed[i];
        return line.blockAvailable && trimmed(source.substr(line.start, line.end-line.start)) == L"$$";
    };
    for (std::size_t i = 0; i < parsed.size(); ++i) {
        if (!delimiter(i)) continue;
        auto end = i + 1;
        while (end < parsed.size() && !delimiter(end) && parsed[end].fence == Line::Fence::none) ++end;
        if (end == parsed.size() || !delimiter(end) || end == i+1) continue;
        MarkdownBlock block;
        block.kind = MarkdownBlock::Kind::equation;
        block.start = parsed[i].start;
        block.lastText = parsed[end].end;
        block.end = end+1 < parsed.size() ? parsed[end+1].start : static_cast<long>(source.size());
        for (auto j = i; j <= end; ++j) {
            blockLines[j].available = false;
            if (j == i || j == end) continue;
            const auto& line = parsed[j];
            const auto raw = source.substr(line.start, line.end-line.start);
            block.rows.push_back({line.start, {formatText(raw, line.start,
                {{0, line.end-line.start, Style::math}}, false)}});
        }
        equations.push_back(std::move(block));
        i = end;
    }
    auto blocks = parseBlocks(source, blockLines, formatBlockText);
    for (auto& equation : equations) blocks.push_back(std::move(equation));
    std::unordered_map<std::wstring_view, const MarkdownBlock*> previousCode;
    if (syntaxHighlighting_) {
        for (const auto& block : blocks_) {
            if (block.kind == MarkdownBlock::Kind::code)
                previousCode.emplace(std::wstring_view(*text_).substr(block.start, block.end - block.start), &block);
        }
    }
    using Fence = Line::Fence;
    for (std::size_t i = 0; i < parsed.size();) {
        const auto& opener = parsed[i];
        if (opener.fence != Fence::open) {
            ++i;
            continue;
        }
        MarkdownBlock block;
        block.kind = MarkdownBlock::Kind::code;
        block.start = opener.start;
        const auto name = source.substr(opener.start + opener.languageStart, opener.languageLength);
        const auto language = codeLanguage(name);
        block.codeLabel.text = name;
        switch (language) {
            case CodeLanguage::csharp: block.codeLabel.text = L"C#"; break;
            case CodeLanguage::python: block.codeLabel.text = L"Python"; break;
            case CodeLanguage::css: block.codeLabel.text = L"CSS"; break;
            case CodeLanguage::json: block.codeLabel.text = L"JSON"; break;
            case CodeLanguage::javascript:
                if (name == L"js") block.codeLabel.text = L"JavaScript";
                if (name == L"ts") block.codeLabel.text = L"TypeScript";
                break;
            default: break;
        }
        do {
            const auto& line = parsed[i++];
            const auto raw = source.substr(line.start, line.end - line.start);
            block.rows.push_back({line.start, {formatText(raw, line.start, {}, false)}});
            block.lastText = line.end;
            block.closingFence = line.fence == Fence::close;
        } while (i < parsed.size() && !block.closingFence && parsed[i].fence != Fence::none);
        block.end = i < parsed.size() ? parsed[i].start : static_cast<long>(source.size());
        const auto pastBody = block.rows.size() - (block.closingFence ? 1 : 0);
        if (syntaxHighlighting_ && !name.empty() && pastBody > 1) {
            const auto entire = source.substr(block.start, block.end - block.start);
            if (const auto cached = previousCode.find(entire); cached != previousCode.end()) {
                for (std::size_t row = 1; row < pastBody; ++row)
                    block.rows[row].cells.front().syntax = cached->second->rows[row].cells.front().syntax;
            } else {
                const auto from = block.rows[1].start;
                const auto to = block.closingFence ? block.rows.back().start : block.lastText;
                // Preserve the existing tuned C# and CSS presentation.
                auto runs = language == CodeLanguage::csharp || language == CodeLanguage::css
                    ? std::vector<std::vector<CodeToken>>{} : highlightCode(name, source.substr(from, to - from));
                if (!runs.empty()) {
                    for (std::size_t row = 1; row < pastBody && row <= runs.size(); ++row)
                        block.rows[row].cells.front().syntax = std::move(runs[row - 1]);
                } else if (language != CodeLanguage::plain) {
                    CodeLexer lexer(language);
                    for (std::size_t row = 1; row < pastBody; ++row) {
                        auto& cell = block.rows[row].cells.front();
                        cell.syntax = lexer.line(cell.text);
                    }
                }
            }
        }
        blocks.push_back(std::move(block));
    }
    std::ranges::sort(blocks, {}, &MarkdownBlock::start);
    for (auto& block : blocks) {
        if (const auto saved = foldOverrides_.find(block.key); saved != foldOverrides_.end())
            block.collapsed = saved->second;
    }
    text_ = std::move(text);
    lines_ = std::move(parsed);
    blocks_ = std::move(blocks);
}

std::optional<std::size_t> MarkdownPreview::updateLine(
        std::shared_ptr<const std::wstring> text, long start, long end) {
    const auto index = activeLine(lines_, start, start);
    if (index == std::wstring::npos || lines_[index].start != start) return {};
    auto& old = lines_[index];
    const long delta = end - old.end;
    const std::wstring_view before(*text_), after(*text);
    const auto raw = after.substr(start, end - start);
    if (trimmed(raw) == L"$$" || trimmed(before.substr(start, old.end-start)) == L"$$") return {};
    if (old.fence != Line::Fence::none || raw.find(L'|') != raw.npos ||
        start < static_cast<long>(frontmatterEnd(before)) || start < static_cast<long>(frontmatterEnd(after))) return {};

    const auto block = std::ranges::lower_bound(blocks_, start, {}, &MarkdownBlock::lastText);
    if (block != blocks_.end() && block->start <= start) return {};
    // Parse without the old document's positional cache. Never reuse a row
    // when it could open a fence, form a table, or change a Setext underline.
    auto parsed = MarkdownPreview(false).parse(raw);
    auto& line = parsed.front();
    if (parsed.size() != 1 || line.fence != Line::Fence::none ||
        line.setextUnderline || old.setextUnderline || line.rule ||
        (index + 1 < lines_.size() && lines_[index+1].setextUnderline)) return {};
    if (line.blockAvailable && !line.heading) {
        const BlockSourceLine input{0, line.end, true, line.paragraph, 0, false};
        if (!parseBlocks(raw, {input}, formatBlockText).empty()) return {};
    }
    line.start = start;
    line.end = end;
    old = std::move(line);
    if (delta) {
        for (auto i = index + 1; i < lines_.size(); ++i) {
            lines_[i].start += delta;
            lines_[i].end += delta;
        }
        for (auto it = block; it != blocks_.end(); ++it) {
            it->start += delta;
            it->end += delta;
            it->lastText += delta;
            for (auto& row : it->rows) {
                row.start += delta;
                for (auto& cell : row.cells) cell.sourceStart += delta;
            }
        }
    }
    text_ = std::move(text);
    return index;
}

MarkdownPreview::Reveal MarkdownPreview::reveal(CHARRANGE selection) const {
    Reveal result;
    const auto line = activeLine(lines_, selection.cpMin, selection.cpMax);
    if (line != std::wstring::npos && !lines_[line].spans.empty()) result.line = lines_[line].start;
    const auto first = std::ranges::lower_bound(blocks_, selection.cpMin, {},
        [](const MarkdownBlock& block) { return block.end - (block.lastText != block.end ? 1 : 0); });
    if (first == blocks_.end() || first->start > selection.cpMax) return result;
    const auto end = std::ranges::upper_bound(first, blocks_.end(), selection.cpMax, {},
                                              &MarkdownBlock::start);
    result.firstBlock = static_cast<std::size_t>(first - blocks_.begin());
    result.endBlock = static_cast<std::size_t>(end - blocks_.begin());
    return result;
}

BlockText MarkdownPreview::formatLine(const Line& line, bool editing) const {
    const auto source = std::wstring_view(*text_).substr(line.start, line.end - line.start);
    if (!editing) return formatText(source, line.start, line.spans, false);
    std::vector<Span> code;
    for (const auto& span : line.spans) if (span.style == Style::code) code.push_back(span);
    return formatText(source, line.start, code, false);
}

bool MarkdownPreview::toggleCallout(std::size_t index) {
    if (index >= blocks_.size() || !blocks_[index].foldable) return false;
    auto& block = blocks_[index];
    block.collapsed = !block.collapsed;
    foldOverrides_[block.key] = block.collapsed;
    return true;
}
