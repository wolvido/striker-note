#include "table_edit.h"

#include <algorithm>
#include <cwctype>

using Action = TableAction;

std::optional<TableCell> tableCellAt(const MarkdownBlock& table, std::wstring_view source,
                                     long start, long end) {
    if (table.kind != MarkdownBlock::Kind::table || start < table.start || end > table.lastText)
        return {};
    auto row = std::ranges::upper_bound(table.rows, start, {}, &BlockRow::start);
    if (row == table.rows.begin()) return {};
    --row;
    // Include padding only as far as the caret travels into it. This keeps
    // typed spaces editable without exposing the Markdown separators.
    for (std::size_t i = 0; i < row->cells.size(); ++i) {
        const auto& cell = row->cells[i];
        if (cell.sourceLength < 0) continue;
        const auto left = cell.sourceStart, right = left + cell.sourceLength;
        const auto spaces = [&](long from, long to) {
            return source.substr(from,to-from).find_first_not_of(L" \t") == source.npos;
        };
        if ((start < left && !spaces(start,left)) || (end > right && !spaces(right,end))) continue;
        return TableCell{static_cast<std::size_t>(row-table.rows.begin()), i,
                         std::min(start,left),std::max(end,right)};
    }
    return {};
}

bool canEditTable(const MarkdownBlock& table, TableCell cell, Action action) {
    if (cell.row >= table.rows.size() || cell.column >= table.columns.size()) return false;
    switch (action) {
        case Action::above: case Action::removeRow: return cell.row != 0;
        case Action::up: return cell.row > 1;
        case Action::down: return cell.row && cell.row+1 < table.rows.size();
        case Action::left: return cell.column > 0;
        case Action::right: return cell.column+1 < table.columns.size();
        case Action::removeColumn: return table.columns.size() > 1;
        default: return true;
    }
}

std::optional<TableEdit> editTable(const MarkdownBlock& table, std::wstring_view source,
                                   TableCell cell, Action action) {
    if (!canEditTable(table,cell,action)) return {};
    // Work on physical lines, including the alignment line that the grid omits.
    struct Row {
        std::wstring_view raw, prefix;
        std::vector<std::wstring_view> fields;
        bool changed = false;
    };
    std::vector<Row> rows;
    const auto width = table.columns.size();
    for (long start=table.start; start<=table.lastText;) {
        const auto end = std::min(source.find(L'\r',start),static_cast<std::size_t>(table.lastText));
        const auto line = source.substr(start,end-start);
        const auto offset = line.find_first_not_of(L" \t>");
        if (offset == line.npos) return {};
        auto fields = tableFields(line.substr(offset));
        if (fields.empty()) return {};
        rows.push_back({line,line.substr(0,offset),std::move(fields)});
        start = static_cast<long>(end)+1;
    }
    if (rows.size() != table.rows.size()+1) return {};
    auto r = cell.row ? cell.row+1 : 0;
    auto c = cell.column;
    switch (action) {
        case Action::above: case Action::below: {
            Row blank{{},rows[r].prefix,std::vector<std::wstring_view>(width),true};
            if (action == Action::below) r = r ? r+1 : 2;
            rows.insert(rows.begin()+r,std::move(blank));
            break;
        }
        case Action::removeRow:
            rows.erase(rows.begin()+r);
            if (r == rows.size()) r = r == 2 ? 0 : r-1;
            break;
        case Action::up: std::swap(rows[r],rows[r-1]); --r; break;
        case Action::down: std::swap(rows[r],rows[r+1]); ++r; break;
        case Action::alignLeft: case Action::alignCenter: case Action::alignRight:
            rows[1].fields[c] = action == Action::alignLeft ? L":---" :
                action == Action::alignRight ? L"---:" : L":---:";
            rows[1].changed = true;
            break;
        default:
            for (std::size_t i=0; i<rows.size(); ++i) {
                auto& fields = rows[i].fields;
                if (fields.size() < width) fields.resize(width);
                // Keep any extra fields beyond the displayed header intact.
                if (action == Action::removeColumn) fields.erase(fields.begin()+c);
                else if (action == Action::before || action == Action::after)
                    fields.insert(fields.begin()+c+(action==Action::after), i==1 ? L"---" : L"");
                else std::swap(fields[c], fields[action==Action::left ? c-1 : c+1]);
                rows[i].changed = true;
            }
            if (action == Action::after || action == Action::right) ++c;
            if (action == Action::left || (action == Action::removeColumn && c+1 == width)) --c;
    }

    TableEdit edit{table.start,table.lastText,{},table.start};
    for (std::size_t i=0; i<rows.size(); ++i) {
        const auto& row = rows[i];
        if (i) edit.text += L'\r';
        const auto offset = edit.text.size();
        if (!row.changed) {
            edit.text += row.raw;
        } else {
            edit.text += row.prefix;
            edit.text += L'|';
            for (auto value : row.fields) {
                edit.text += L' ';
                edit.text += value;
                edit.text += L" |";
            }
        }
        if (i == r) {
            const auto output = std::wstring_view(edit.text).substr(offset+row.prefix.size());
            const auto cells = tableFields(output);
            if (cells.empty()) return {};
            edit.caret += static_cast<long>(cells[std::min(c,cells.size()-1)].data()-edit.text.data());
        }
    }
    return edit;
}

std::wstring tableInput(std::wstring_view input, std::wstring_view preceding) {
    bool escaped = false;
    while (preceding.ends_with(L'\\')) {
        escaped = !escaped;
        preceding.remove_suffix(1);
    }
    std::wstring result;
    for (std::size_t i=0; i<input.size(); ++i) {
        const auto ch = input[i];
        if (ch == L'\r' || ch == L'\n') {
            if (input.substr(i,2) == L"\r\n") ++i;
            result += L"<br>";
        } else {
            if (ch == L'|' && !escaped) result += L'\\';
            result += ch;
        }
        escaped = ch == L'\\' && !escaped;
    }
    return result;
}
