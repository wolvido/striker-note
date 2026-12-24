#include "metadata.h"
#include <algorithm>
#include <cwctype>

namespace {
using View = std::wstring_view;
View trim(View s) {
    while (!s.empty() && iswspace(s.front())) s.remove_prefix(1);
    while (!s.empty() && iswspace(s.back())) s.remove_suffix(1);
    return s;
}
View unquote(View s) {
    s = trim(s);
    if (s.size()>=2 && (s.front()==L'"' || s.front()==L'\'') && s.front()==s.back())
        return s.substr(1,s.size()-2);
    return s;
}
bool tagKey(View key) {
    return CompareStringOrdinal(key.data(),static_cast<int>(key.size()),L"tags",4,TRUE)==CSTR_EQUAL;
}
BlockText literal(View value, long start) {
    BlockText cell;
    cell.text = value;
    cell.sourceStart = start;
    cell.sourceLength = static_cast<long>(value.size());
    for (long i=0;i<cell.sourceLength;++i) cell.sourcePositions.push_back(i);
    return cell;
}
}

bool tagChar(wchar_t c) {
    return iswalnum(c) || c==L'_' || c==L'-' || c==L'/' ||
        (c>=128 && !iswspace(c) && !iswpunct(c));
}
bool validTag(View name) {
    return !name.empty() && name.front()!=L'/' && name.back()!=L'/' && name.find(L"//")==name.npos &&
        std::ranges::all_of(name,tagChar) && !std::ranges::all_of(name,[](auto c){return iswdigit(c);});
}

std::size_t frontmatterEnd(View source) {
    const auto first = source.find(L'\r');
    if (first==source.npos || trim(source.substr(0,first))!=L"---") return 0;
    for (auto start=first+1;start<source.size();) {
        const auto end = source.find(L'\r',start);
        const auto raw = source.substr(start,end-start);
        if (!raw.empty() && !iswspace(raw.front()) && (trim(raw)==L"---" || trim(raw)==L"..."))
            return end==source.npos ? source.size() : end+1;
        if (end==source.npos) break;
        start = end+1;
    }
    return 0;
}

MarkdownBlock propertiesBlock(View source, std::size_t end) {
    MarkdownBlock block;
    block.kind = MarkdownBlock::Kind::properties;
    block.end = static_cast<long>(end);
    block.lastText = block.end - (source[end-1]==L'\r');
    for (long start=0;start<block.lastText;) {
        const auto next = std::min(source.find(L'\r',start),static_cast<std::size_t>(block.lastText));
        const auto line = source.substr(start,next-start);
        BlockRow row{start,{}};
        const auto colon = line.find(L':');
        if (!start || next==static_cast<std::size_t>(block.lastText)) {
            BlockText label;
            label.text = !start ? L"Properties" : L"+  Add property";
            label.sourceStart = start;
            row.cells.push_back(std::move(label));
        } else if (colon!=View::npos && colon && !iswspace(line.front()) && line.front()!=L'#' &&
                   (colon+1==line.size() || iswspace(line[colon+1]))) {
            const auto value = trim(line.substr(colon+1));
            row.cells.push_back(literal(trim(line.substr(0,colon)),start));
            row.cells.push_back(literal(value,static_cast<long>(value.data()-source.data())));
        } else row.cells.push_back(literal(line,start));
        block.rows.push_back(std::move(row));
        start = static_cast<long>(next)+1;
    }
    return block;
}

std::vector<MetadataField> metadata(View source,const MarkdownPreview& preview) {
    std::vector<MetadataField> result;
    for (const auto& block : preview.blocks()) {
        if (block.kind!=MarkdownBlock::Kind::properties) break;
        std::wstring key;
        for (const auto& row : block.rows) {
            const auto& cell = row.cells.back();
            View value = cell.text;
            if (row.cells.size()==2) key = row.cells.front().text;
            else if (trim(value).starts_with(L"- ") && !key.empty()) value = trim(value).substr(2);
            else {
                if (!trim(value).empty() && !trim(value).starts_with(L"#")) key.clear();
                continue;
            }
            if (value.starts_with(L"#")) continue;
            value = trim(value.substr(0,value.find(L" #")));
            const bool list = value.starts_with(L"[") && value.ends_with(L"]");
            if (list) value = value.substr(1,value.size()-2);
            do {
                const auto comma = list ? value.find(L',') : View::npos;
                auto item = unquote(value.substr(0,comma));
                if (tagKey(key) && item.starts_with(L"#")) item.remove_prefix(1);
                result.push_back({key,std::wstring(item),cell.sourceStart+static_cast<long>(item.data()-cell.text.data()),
                                  tagKey(key) && validTag(item)});
                if (comma==View::npos) break;
                value.remove_prefix(comma+1);
            } while (!value.empty());
        }
    }
    for (const auto& line : preview.lines()) {
        for (const auto& span : line.spans) {
            if (span.style!=MarkdownPreview::Style::tag) continue;
            const auto start = line.start+span.start+1;
            if (auto block=preview.blockAt(start); block && block->kind==MarkdownBlock::Kind::code) continue;
            result.push_back({L"tags",std::wstring(source.substr(start,span.end-span.start-1)),start,true});
        }
    }
    return result;
}

std::optional<long> tagPrefix(View text,long caret,const MarkdownPreview& preview) {
    auto start = caret;
    while (start && tagChar(text[start-1])) --start;
    if (!start || text[start-1]!=L'#' || (start>1 && !iswspace(text[start-2]) &&
        View(L"([{").find(text[start-2])==View::npos)) return {};
    const auto& lines = preview.lines();
    const auto next = std::ranges::upper_bound(lines,start-1,{},&MarkdownPreview::Line::start);
    if (next==lines.begin()) return {};
    const auto& line = *std::prev(next);
    if (!line.blockAvailable) return {};
    if (auto block=preview.blockAt(start-1);block && block->kind==MarkdownBlock::Kind::code) return {};
    for (const auto& span : line.spans)
        if (line.start+span.start<=start-1 && line.start+span.end>start-1 &&
            (span.style==MarkdownPreview::Style::code || span.style==MarkdownPreview::Style::link ||
             span.style==MarkdownPreview::Style::math || (span.style==MarkdownPreview::Style::marker && !line.heading)))
            return {};
    return start-1;
}
