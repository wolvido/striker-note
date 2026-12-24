#pragma once

#include "blocks.h"

struct TableCell {
    std::size_t row, column;
    long start, end;
    bool operator==(const TableCell&) const = default;
};

enum class TableAction {
    above, below, up, down, removeRow,
    before, after, left, right, removeColumn,
    alignLeft, alignCenter, alignRight
};

struct TableEdit {
    long start, end;
    std::wstring text;
    long caret;
};

std::optional<TableCell> tableCellAt(const MarkdownBlock& table, std::wstring_view source,
                                     long start, long end);
bool canEditTable(const MarkdownBlock& table, TableCell cell, TableAction action);
std::optional<TableEdit> editTable(const MarkdownBlock& table, std::wstring_view source,
                                   TableCell cell, TableAction action);
std::wstring tableInput(std::wstring_view input, std::wstring_view preceding);
