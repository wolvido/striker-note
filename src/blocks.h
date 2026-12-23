#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include "code_syntax.h"

enum class BlockStyle { bold, italic, boldItalic, code, link };
enum class ColumnAlignment { left, center, right };

struct BlockText {
    struct Run {
        std::uint32_t start, length;
        BlockStyle style;
        bool operator==(const Run&) const = default;
    };
    std::wstring text;
    std::vector<Run> runs;
    std::vector<long> sourcePositions; // offsets relative to sourceStart
    long sourceStart = 0;
    std::vector<CodeToken> syntax;
};

struct BlockRow {
    long start;
    std::vector<BlockText> cells;
};

struct MarkdownBlock {
    enum class Kind { callout, table, rule, quote, bullets, tags, code };
    Kind kind = Kind::callout;
    long start = 0;
    long end = 0;
    long lastText = 0;
    bool foldable = false;
    bool collapsed = false;
    std::wstring type;
    std::wstring key;
    std::vector<ColumnAlignment> columns;
    std::vector<BlockRow> rows;
    BlockText codeLabel;
    bool closingFence = false;
};

struct BlockSourceLine {
    long start, end;
    bool available;
    bool paragraph;
    int headingUnderline;
    bool rule;
};
using FormatBlockText = BlockText (*)(std::wstring_view, long);

std::vector<MarkdownBlock> parseBlocks(std::wstring_view source,
                                       const std::vector<BlockSourceLine>& lines,
                                       FormatBlockText format);
