#pragma once

#include <windows.h>
#include <richedit.h>

#include <optional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "blocks.h"
#include "table_edit.h"

struct WikiTarget {
    std::wstring file;
    std::wstring heading;
};

class MarkdownPreview {
public:
    explicit MarkdownPreview(bool syntaxHighlighting = true) : syntaxHighlighting_(syntaxHighlighting) {}
    void reset();
    void update(std::wstring_view source);
    void updateSnapshot(std::shared_ptr<const std::wstring> text);
    // Caller guarantees only this logical line changed. Return its index or
    // decline if the edit may change the structure of adjacent Markdown.
    std::optional<std::size_t> updateLine(std::shared_ptr<const std::wstring> text, long start, long end);
    std::optional<long> footnoteAt(std::wstring_view source, long position) const;
    std::optional<WikiTarget> noteLinkAt(std::wstring_view source, long position) const;
    static std::wstring_view destination(std::wstring_view raw);
    std::optional<long> headingPosition(std::wstring_view source, std::wstring_view heading) const;
    const std::vector<MarkdownBlock>& blocks() const { return blocks_; }
    const auto& embeds() const { return embeds_; }
    const MarkdownBlock* blockAt(long position) const;
    bool toggleCallout(const MarkdownBlock& block);

    struct Reveal {
        long line = -1;
        std::optional<TableCell> cell;
        std::size_t firstBlock = std::wstring::npos;
        std::size_t endBlock = std::wstring::npos;
        bool operator==(const Reveal&) const = default;
        bool contains(std::size_t index) const { return index >= firstBlock && index < endBlock; }
    };
    Reveal reveal(CHARRANGE selection) const;

    enum class Style { plain, marker, bold, italic, boldItalic, code, link, strike, highlight, footnote, math, tag };

    struct Span {
        long start;
        long end;
        Style style;
        bool operator==(const Span&) const = default;
    };

    struct Line {
        enum class Fence { none, open, body, close };
        long start;
        long end;
        int heading = 0;
        long headingStart = 0;
        long headingEnd = 0;
        int setextUnderline = 0;
        bool paragraph = false;
        bool blockAvailable = false;
        bool rule = false;
        std::vector<Span> spans;
        std::vector<std::pair<long, long>> links;
        Fence fence = Fence::none;
        long languageStart = 0;
        long languageLength = 0;
    };
    static int headingLevel(const std::vector<Line>& lines, std::size_t index);
    const std::vector<Line>& lines() const { return lines_; }
    BlockText formatLine(const Line& line, bool editing = false) const;

private:
    std::vector<Line> parse(std::wstring_view text) const;
    static void parseInline(std::wstring_view text, Line& line, std::size_t start);
    static BlockText formatBlockText(std::wstring_view text, long sourceStart);
    static BlockText formatText(std::wstring_view text, long sourceStart,
                                const std::vector<Span>& spans, bool unescapePipe);
    static std::size_t activeLine(const std::vector<Line>& lines, long start, long end);

    void parseChildren(MarkdownBlock& block, std::wstring_view source);
    unsigned nesting_ = 0;
    bool syntaxHighlighting_;
    std::shared_ptr<const std::wstring> text_ = std::make_shared<const std::wstring>();
    std::vector<Line> lines_;
    std::vector<MarkdownBlock> blocks_;
    std::vector<std::wstring> embeds_;
    std::unordered_map<std::wstring, bool> foldOverrides_;
};
