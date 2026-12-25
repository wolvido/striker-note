#include "blocks.h"
#include "metadata.h"
#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <optional>
#include <unordered_map>

std::wstring decodeMarkdownPath(std::wstring_view path) {
    const auto hex = [](wchar_t c) -> int {
        if (c >= L'0' && c <= L'9') return c-L'0';
        if (c >= L'a' && c <= L'f') return c-L'a'+10;
        if (c >= L'A' && c <= L'F') return c-L'A'+10;
        return -1;
    };
    std::wstring result;
    for (std::size_t i = 0; i < path.size();) {
        const auto start = i;
        std::string bytes;
        while (i+2 < path.size() && path[i] == L'%') {
            const auto hi = hex(path[i+1]), lo = hex(path[i+2]);
            if (hi < 0 || lo < 0) break;
            bytes.push_back(static_cast<char>(16*hi+lo));
            i += 3;
        }
        if (bytes.empty()) {
            result.push_back(path[i++]);
            continue;
        }
        const auto offset = result.size();
        result.resize(offset+bytes.size());
        const auto length = static_cast<int>(bytes.size());
        const auto written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            bytes.data(), length, result.data()+offset, length);
        result.resize(offset+written);
        if (!written) result += path.substr(start, i-start);
    }
    return result;
}

ImageSize ImageSize::fit(float available, float nativeWidth, float nativeHeight) const {
    if (nativeWidth <= 0 || nativeHeight <= 0 || available <= 0) return {};
    const auto w = width ? width : nativeWidth;
    const auto h = height ? height : w * nativeHeight / nativeWidth;
    const auto scale = std::min({1.f, available / w, 520.f / h});
    return {w * scale, h * scale};
}

namespace {
std::wstring_view trim(std::wstring_view text) {
    while (!text.empty() && std::iswspace(text.front())) text.remove_prefix(1);
    while (!text.empty() && std::iswspace(text.back())) text.remove_suffix(1);
    return text;
}

std::optional<std::wstring_view> quote(std::wstring_view line) {
    const auto first = line.find_first_not_of(L' ');
    if (first >= 4 || line[first] != L'>') return std::nullopt;
    line.remove_prefix(first + 1);
    if (!line.empty() && (line.front() == L' ' || line.front() == L'\t')) line.remove_prefix(1);
    return line;
}

ImageSize imageDimensions(std::wstring_view label) {
    const auto pipe = label.rfind(L'|');
    if (pipe == label.npos) return {};
    const auto size = trim(label.substr(pipe+1));
    const auto x = size.find_first_of(L"xX");
    const auto number = [](std::wstring_view digits) {
        if (digits.empty() || digits.size() > 5) return 0.f;
        float result = 0;
        for (auto c : digits) {
            if (c < L'0' || c > L'9') return 0.f;
            result = result * 10 + (c-L'0');
        }
        return result;
    };
    const auto w = number(size.substr(0,x));
    const auto h = x == size.npos ? 0.f : number(size.substr(x+1));
    return w && (x == size.npos || h) ? ImageSize{w,h} : ImageSize{};
}

std::wstring imageName(std::wstring_view line, ImageSize& size) {
    line = trim(line);
    std::wstring_view path;
    if (line.starts_with(L"![[") && line.ends_with(L"]]")) {
        path = line.substr(3, line.size()-5);
        size = imageDimensions(path);
        path = path.substr(0, path.find(L'|'));
    } else if (line.starts_with(L"![") && line.ends_with(L")")) {
        const auto open = line.find(L"](");
        if (open == line.npos) return {};
        size = imageDimensions(line.substr(2,open-2));
        path = line.substr(open+2, line.size()-open-3);
        if (path.starts_with(L"<") && path.ends_with(L">")) path = path.substr(1, path.size()-2);
    } else return {};
    if (path.find_first_of(L":[]") != path.npos) return {};
    const auto dot = path.rfind(L'.');
    if (dot == path.npos) return {};
    std::wstring ext(path.substr(dot));
    for (auto& c : ext) c = static_cast<wchar_t>(std::towlower(c));
    if (ext != L".png" && ext != L".jpg" && ext != L".jpeg" && ext != L".gif" &&
        ext != L".bmp" && ext != L".webp" && ext != L".svg" && ext != L".pdf" && !ext.starts_with(L".pdf#page=")) return {};
    return line.starts_with(L"![[") ? std::wstring(path) : decodeMarkdownPath(path);
}

std::vector<std::wstring_view> standaloneTags(std::wstring_view line) {
    std::vector<std::wstring_view> tags;
    auto remaining = trim(line);
    if (!remaining.starts_with(L"#")) return tags;
    while (!remaining.empty()) {
        const auto end = remaining.find_first_of(L" \t");
        const auto tag = remaining.substr(0, end);
        if (tag.size() < 2 || tag.front() != L'#' || !validTag(tag.substr(1)))
            return {};
        tags.push_back(tag);
        if (end == remaining.npos) break;
        remaining = trim(remaining.substr(end));
    }
    return tags;
}

struct CalloutHeader {
    std::wstring type;
    std::wstring_view title;
    bool foldable;
    bool collapsed;
};

std::optional<CalloutHeader> callout(std::wstring_view text) {
    const auto body = quote(text);
    if (!body || !body->starts_with(L"[!")) return std::nullopt;
    const auto close = body->find(L']', 2);
    if (close == body->npos || close == 2) return std::nullopt;
    const auto type = body->substr(2, close - 2);
    if (!std::ranges::all_of(type, [](wchar_t ch) {
        return std::iswalnum(ch) || ch == L'-' || ch == L'_';
    })) return std::nullopt;
    auto title = body->substr(close + 1);
    const bool collapsed = title.starts_with(L"-");
    const bool foldable = collapsed || title.starts_with(L"+");
    if (foldable) title.remove_prefix(1);
    std::wstring name(type);
    for (auto& ch : name) ch = static_cast<wchar_t>(std::towlower(ch));
    return CalloutHeader{std::move(name), trim(title), foldable, collapsed};
}

} // namespace

std::vector<std::wstring_view> tableFields(std::wstring_view line) {
    line = trim(line);
    std::vector<std::wstring_view> result;
    std::size_t from = 0;
    bool escape = false;
    bool sawPipe = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const auto ch = line[i];
        if (ch == L'|' && !escape) {
            if (i) {
                const auto raw = line.substr(from, i-from);
                const auto value = trim(raw);
                result.push_back(value.empty() ? raw.substr(raw.size()/2,0) : value);
            }
            from = i + 1;
            sawPipe = true;
        }
        escape = ch == L'\\' && !escape;
    }
    if (!sawPipe) return {};
    if (from < line.size()) result.push_back(trim(line.substr(from)));
    return result;
}

namespace {
std::optional<ColumnAlignment> alignment(std::wstring_view delimiter) {
    const bool left = delimiter.starts_with(L":");
    const bool right = delimiter.ends_with(L":");
    if (left) delimiter.remove_prefix(1);
    if (right && !delimiter.empty()) delimiter.remove_suffix(1);
    if (delimiter.size() < 2 || delimiter.find_first_not_of(L'-') != delimiter.npos)
        return std::nullopt;
    if (right) return left ? ColumnAlignment::center : ColumnAlignment::right;
    return ColumnAlignment::left;
}

} // namespace

std::optional<ListPrefix> listPrefix(std::wstring_view line) {
    const auto first = line.find_first_not_of(L" \t");
    if (first == line.npos) return {};
    const auto end = line.find_first_not_of(L"0123456789", first);
    if (end == line.npos || end - first > 9 || end + 1 >= line.size() ||
        !std::iswspace(line[end + 1])) return {};
    const bool numbered = first != end;
    if (numbered ? line[end] != L'.' && line[end] != L')'
                 : line[end] != L'*' && line[end] != L'+' && line[end] != L'-') return {};
    ListPrefix prefix{first, end + 2, numbered};
    const auto mark = line.substr(prefix.length, 3);
    if ((mark == L"[ ]" || mark == L"[x]" || mark == L"[X]") &&
        (line.size() == prefix.length + 3 || std::iswspace(line[prefix.length + 3]))) {
        prefix.checkbox = static_cast<int>(prefix.length + 1);
        prefix.length = std::min(line.size(), prefix.length + 4);
    }
    return prefix;
}

std::vector<MarkdownBlock> parseBlocks(std::wstring_view source,
                                       const std::vector<BlockSourceLine>& lines,
                                       FormatBlockText format) {
    std::vector<MarkdownBlock> blocks;
    std::unordered_map<std::wstring, unsigned> appearances;
    const auto text = [&](std::size_t i) {
        const auto& line = lines[i];
        return source.substr(line.start, line.end - line.start);
    };
    const auto formatted = [&](std::wstring_view cell) {
        return format(cell, static_cast<long>(cell.data() - source.data()));
    };
    const auto addRow = [&](MarkdownBlock& block, std::size_t row,
                            const std::vector<std::wstring_view>& data) {
        BlockRow entry{lines[row].start, {}};
        for (const auto cell : data) {
            if (entry.cells.size() == block.columns.size()) break;
            entry.cells.push_back(formatted(cell));
        }
        entry.cells.resize(block.columns.size());
        block.rows.push_back(std::move(entry));
    };

    for (std::size_t i = 0; i < lines.size();) {
        const auto first = i++;
        if (!lines[first].available) continue;
        const auto line = text(first);
        MarkdownBlock block;
        block.start = lines[first].start;
        const bool followsBlock = !blocks.empty() && blocks.back().end == block.start;
        const bool underlinesHeading = lines[first].headingUnderline == 2 && first > 0 &&
                                       lines[first - 1].paragraph && !followsBlock;
        if (lines[first].rule && !underlinesHeading) {
            block.kind = MarkdownBlock::Kind::rule;
            block.rows.push_back({block.start, {}});
        } else if (auto image = imageName(line, block.imageSize); !image.empty()) {
            block.kind = MarkdownBlock::Kind::image;
            block.type = std::move(image);
            block.rows.push_back({block.start, {}});
        } else if (const auto ref = trim(line); ref.starts_with(L"![[") && ref.ends_with(L"]]") &&
                   ref.size()>5 && ref.substr(3,ref.size()-5).find_first_of(L"[]")==ref.npos) {
            const auto inside = ref.substr(3,ref.size()-5);
            const auto pipe = inside.find(L'|');
            const auto target = trim(inside.substr(0,pipe));
            if (target.empty()) continue;
            block.kind = MarkdownBlock::Kind::embed;
            block.type = target;
            BlockText label;
            if (pipe!=inside.npos) label.text = trim(inside.substr(pipe+1));
            if (label.text.empty()) label.text = target;
            label.text += L"  ↗";
            label.sourceStart = block.start;
            block.rows.push_back({block.start,{std::move(label)}});
        } else if (const auto header = callout(line)) {
            block.type = header->type;
            block.foldable = header->foldable;
            block.collapsed = header->collapsed;
            block.key = std::wstring(line) + L'\0' + std::to_wstring(++appearances[std::wstring(line)]);
            BlockText title;
            if (header->title.empty()) {
                title.text = header->type;
                title.text.front() = static_cast<wchar_t>(std::towupper(title.text.front()));
                title.sourceStart = block.start;
            } else {
                title = formatted(header->title);
            }
            block.rows.push_back({block.start, {std::move(title)}});
            while (i < lines.size() && lines[i].available) {
                const auto body = quote(text(i));
                if (!body || callout(text(i))) break;
                block.rows.push_back({lines[i].start, {formatted(*body)}});
                ++i;
            }
            block.foldable = block.foldable && block.rows.size() > 1;
        } else if (const auto quoted = quote(line)) {
            block.kind = MarkdownBlock::Kind::quote;
            block.rows.push_back({block.start, {formatted(*quoted)}});
            while (i < lines.size() && lines[i].available) {
                const auto body = quote(text(i));
                if (!body || callout(text(i))) break;
                block.rows.push_back({lines[i].start, {formatted(*body)}});
                ++i;
            }
        } else if (auto item = listPrefix(line)) {
            block.kind = MarkdownBlock::Kind::bullets;
            i = first;
            do {
                const auto raw = text(i);
                const auto offset = item->numbered && item->checkbox < 0 ? item->indent : item->length;
                block.rows.push_back({lines[i].start, {formatted(trim(raw.substr(offset)))},
                                      item->checkbox, item->numbered});
                ++i;
            } while (i < lines.size() && lines[i].available && !lines[i].rule &&
                     (item = listPrefix(text(i))));
        } else if (const auto tags = standaloneTags(line);
                   !tags.empty() && (i == lines.size() || !lines[i].headingUnderline)) {
            block.kind = MarkdownBlock::Kind::tags;
            BlockRow row{block.start, {}};
            for (const auto tag : tags) row.cells.push_back(formatted(tag));
            block.rows.push_back(std::move(row));
        } else if (i < lines.size() && lines[i].available && line.find(L'|') != line.npos) {
            if (quote(line) || quote(text(i))) continue;
            const auto headings = tableFields(line);
            const auto dividers = tableFields(text(i));
            if (headings.empty() || headings.size() != dividers.size()) continue;
            for (const auto delimiter : dividers) {
                const auto align = alignment(delimiter);
                if (!align) break;
                block.columns.push_back(*align);
            }
            if (block.columns.size() != headings.size()) continue;
            block.kind = MarkdownBlock::Kind::table;
            addRow(block,first,headings);
            ++i;
            while (i < lines.size() && lines[i].available && !quote(text(i))) {
                const auto row = tableFields(text(i));
                if (row.empty()) break;
                addRow(block,i++,row);
            }
        } else {
            continue;
        }
        block.lastText = lines[i - 1].end;
        block.end = i < lines.size() ? lines[i].start : static_cast<long>(source.size());
        blocks.push_back(std::move(block));
    }
    return blocks;
}
