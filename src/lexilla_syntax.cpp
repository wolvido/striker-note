#include "code_syntax.h"
#include "note_io.h"

#include <ILexer.h>
#include <Lexilla.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>

namespace {
struct KeywordList { int index; const char* words; };
struct LexerProfile { const char* name; std::span<const KeywordList> words; };
struct LexerAlias { std::string_view extension; std::size_t profile; };
struct LexerStyle { std::string_view lexer; unsigned style; CodeColor color; };
#include "lexer_catalog.h"

using Position = Sci_Position;

// Lexilla styles UTF-8 bytes. This document owns a temporary, read-only view of
// a fenced block and keeps style bytes and lexer line state separate from Markdown.
class CodeDocument final : public Scintilla::IDocument {
public:
    explicit CodeDocument(std::string text) : text_(std::move(text)), styles_(text_.size()) {
        starts_.push_back(0);
        for (Position i = 0; i < Length(); ++i)
            if (text_[i] == '\n') starts_.push_back(i + 1);
        states_.resize(starts_.size());
        levels_.resize(starts_.size(), 0x400);
    }

    int SCI_METHOD Version() const override { return Scintilla::dvRelease4; }
    void SCI_METHOD SetErrorStatus(int status) override { failed |= status != 0; }
    Position SCI_METHOD Length() const override { return static_cast<Position>(text_.size()); }
    void SCI_METHOD GetCharRange(char* buffer, Position start, Position count) const override {
        if (count > 0) {
            std::memset(buffer, 0, count);
            if (start >= 0 && start < Length())
                text_.copy(buffer, std::min(count, Length() - start), start);
        }
    }
    char SCI_METHOD StyleAt(Position position) const override {
        return position >= 0 && position < Length() ? styles_[position] : 0;
    }
    Position SCI_METHOD LineFromPosition(Position position) const override {
        return std::upper_bound(starts_.begin(), starts_.end(), std::max(Position{0}, position)) -
               starts_.begin() - 1;
    }
    Position SCI_METHOD LineStart(Position line) const override {
        if (line < 0) return 0;
        return static_cast<std::size_t>(line) < starts_.size() ? starts_[line] : Length();
    }
    int SCI_METHOD GetLevel(Position line) const override { return get(levels_, line, 0x400); }
    int SCI_METHOD SetLevel(Position line, int value) override { return set(levels_, line, value, 0x400); }
    int SCI_METHOD GetLineState(Position line) const override { return get(states_, line, 0); }
    int SCI_METHOD SetLineState(Position line, int value) override { return set(states_, line, value, 0); }
    void SCI_METHOD StartStyling(Position position) override { styled_ = std::clamp(position, Position{0}, Length()); }
    bool SCI_METHOD SetStyleFor(Position length, char style) override {
        if (length < 0 || length > Length() - styled_) return false;
        std::fill_n(styles_.begin() + styled_, length, style);
        styled_ += length;
        return true;
    }
    bool SCI_METHOD SetStyles(Position length, const char* styles) override {
        if (length < 0 || length > Length() - styled_) return false;
        std::copy_n(styles, length, styles_.begin() + styled_);
        styled_ += length;
        return true;
    }
    void SCI_METHOD DecorationSetCurrentIndicator(int) override {}
    void SCI_METHOD DecorationFillRange(Position, int, Position) override {}
    void SCI_METHOD ChangeLexerState(Position, Position) override {}
    int SCI_METHOD CodePage() const override { return 65001; }
    bool SCI_METHOD IsDBCSLeadByte(char) const override { return false; }
    const char* SCI_METHOD BufferPointer() override { return text_.c_str(); }
    int SCI_METHOD GetLineIndentation(Position line) override {
        int indentation = 0;
        for (auto i = LineStart(line); i < Length(); ++i) {
            if (text_[i] == '\t') indentation += 4 - indentation % 4;
            else if (text_[i] == ' ') ++indentation;
            else break;
        }
        return indentation;
    }
    Position SCI_METHOD LineEnd(Position line) const override {
        return line >= 0 && static_cast<std::size_t>(line + 1) < starts_.size()
            ? starts_[line + 1] - 1 : Length();
    }
    Position SCI_METHOD GetRelativePosition(Position position, Position distance) const override {
        if (position < 0 || position > Length()) return -1;
        while (distance < 0 && position > 0) {
            do { --position; }
            while (position > 0 && (static_cast<unsigned char>(text_[position]) & 0xc0) == 0x80);
            ++distance;
        }
        while (distance > 0 && position < Length()) {
            Position width = 0;
            GetCharacterAndWidth(position, &width);
            position += width;
            --distance;
        }
        return distance == 0 ? position : -1;
    }
    int SCI_METHOD GetCharacterAndWidth(Position position, Position* outWidth) const override {
        if (outWidth) *outWidth = 1;
        if (position < 0 || position >= Length()) return 0;
        const auto first = static_cast<unsigned char>(text_[position]);
        const Position width = first < 0xc0 ? 1 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
        if (width == 1 || position + width > Length()) return first;
        if (outWidth) *outWidth = width;
        int value = first & (0x7f >> width);
        for (Position i = 1; i < width; ++i) value = (value << 6) | (text_[position + i] & 0x3f);
        return value;
    }
    bool failed = false;

private:
    static int get(const std::vector<int>& values, Position i, int fallback) {
        return i >= 0 && static_cast<std::size_t>(i) < values.size() ? values[i] : fallback;
    }
    static int set(std::vector<int>& values, Position i, int value, int fallback) {
        const auto old = get(values, i, fallback);
        if (i >= 0 && static_cast<std::size_t>(i) < values.size()) values[i] = value;
        return old;
    }
    std::string text_;
    std::vector<char> styles_;
    std::vector<Position> starts_;
    std::vector<int> states_, levels_;
    Position styled_ = 0;
};

std::string_view alias(std::string_view name) {
    constexpr std::pair<std::string_view, std::string_view> common[]{
        {"bash", "sh"}, {"shell", "sh"}, {"zsh", "sh"}, {"sh-session", "sh"},
        {"powershell", "ps1"}, {"pwsh", "ps1"}, {"kotlin", "kt"}, {"haskell", "hs"},
        {"python", "py"}, {"ruby", "rb"}, {"rust", "rs"}, {"golang", "go"},
        {"javascript", "js"}, {"jsx", "js"}, {"typescript", "ts"}, {"tsx", "ts"},
        {"c++", "cpp"}, {"csharp", "cs"}, {"c#", "cs"}, {"fsharp", "fs"}, {"f#", "fs"},
        {"batch", "bat"}, {"cmd", "bat"},
        {"yml", "yaml"}, {"md", "markdown"}, {"latex", "tex"},
    };
    const auto found = std::ranges::find(common, name, [](const auto& entry) { return entry.first; });
    return found == std::end(common) ? name : found->second;
}

std::optional<CodeColor> namedColor(std::string_view tag) {
    const auto has = [&](auto part) { return tag.find(part) != tag.npos; };
    if (has("comment")) return CodeColor::comment;
    if (has("string") || has("literal.character") || has("regex")) return CodeColor::string;
    if (has("number") || has("numeric")) return CodeColor::number;
    if (has("type")) return CodeColor::type;
    if (has("keyword") || has("directive")) return CodeColor::keyword;
    if (has("operator")) return CodeColor::operation;
    if (has("function") || has("attribute") || has("tag") || has("variable") || has("label"))
        return CodeColor::name;
    return {};
}

struct ReleaseLexer {
    void operator()(ILexer5* lexer) const { lexer->Release(); }
};
}

std::vector<std::vector<CodeToken>> highlightCode(std::wstring_view language, std::wstring_view body) {
    if (language.empty() || body.empty()) return {};
    auto source = std::wstring(body.substr(0, 256 * 1024));
    if (!source.empty() && source.back() >= 0xd800 && source.back() <= 0xdbff) source.pop_back();
    std::ranges::replace(source, L'\r', L'\n');
    try {
        const auto input = encode(language, false);
        auto lowercase = input;
        for (auto& ch : lowercase)
            if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
        const auto token = alias(lowercase);
        const auto extension = std::ranges::lower_bound(extensions, token, {}, &LexerAlias::extension);
        const LexerProfile* profile = extension != std::end(extensions) && extension->extension == token
            ? &profiles[extension->profile] : nullptr;
        if (!profile) {
            const auto named = std::ranges::find_if(profiles, [token](const auto& item) { return item.name == token; });
            if (named != std::end(profiles)) profile = named;
        }
        const std::string lexerName = profile ? profile->name : std::string(token);
        std::unique_ptr<ILexer5, ReleaseLexer> lexer(CreateLexer(lexerName.c_str()));
        if (!lexer) return {};
        if (profile) for (const auto& word : profile->words) lexer->WordListSet(word.index, word.words);
        if (lexerName == "toml") lexer->WordListSet(0, "false inf nan true");
        if (lexerName == "zig") {
            lexer->WordListSet(0, "addrspace align allowzero and anyframe anytype asm break callconv catch "
                "comptime const continue defer else enum errdefer error export extern fn for if inline "
                "linksection noalias noinline nosuspend opaque or orelse packed pub resume return struct "
                "suspend switch test threadlocal try union unreachable usingnamespace var volatile while");
            lexer->WordListSet(3, "anyerror anyopaque bool c_int c_uint c_long c_ulong f16 f32 f64 f80 f128 "
                "i8 i16 i32 i64 i128 isize noreturn type u8 u16 u32 u64 u128 usize void");
        }

        CodeDocument document(encode(source, false));
        lexer->Lex(0, document.Length(), 0, &document);
        if (document.failed) return {};
        std::array<std::optional<CodeColor>, 256> colors{};
        for (auto style = std::ranges::lower_bound(styleDefaults, std::string_view(lexerName), {},
                 &LexerStyle::lexer);
             style != std::end(styleDefaults) && style->lexer == lexerName; ++style)
            colors[style->style] = style->color;
        for (int style = 0; style < std::min(256, lexer->NamedStyles()); ++style) {
            const char* tags = lexer->TagsOfStyle(style);
            const char* name = lexer->NameOfStyle(style);
            if (auto color = namedColor(tags ? tags : "")) colors[style] = color;
            else if (auto color = namedColor(name ? name : "")) colors[style] = color;
        }
        colors[0].reset();
        std::vector<std::vector<CodeToken>> rows(1);
        std::uint32_t column = 0;
        for (Position pos = 0; pos < document.Length();) {
            Position width;
            const auto character = document.GetCharacterAndWidth(pos, &width);
            if (character == '\n') {
                rows.emplace_back();
                column = 0;
            } else {
                const std::uint32_t units = width == 4 ? 2 : 1;
                if (const auto color = colors[static_cast<unsigned char>(document.StyleAt(pos))]) {
                    auto& row = rows.back();
                    if (!row.empty() && row.back().color == color && row.back().start + row.back().length == column)
                        row.back().length += units;
                    else row.push_back({column, units, *color});
                }
                column += units;
            }
            pos += width;
        }
        return rows;
    } catch (const std::runtime_error&) {
        return {};
    }
}
