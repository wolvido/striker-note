#include "code_syntax.h"

#include <algorithm>
#include <cwctype>
#include <string>

namespace {
bool in(std::wstring_view word, std::wstring_view words) {
    for (auto start = std::size_t{0}; start < words.size();) {
        const auto end = words.find(L' ', start);
        if (word == words.substr(start, end - start)) return true;
        if (end == words.npos) break;
        start = end + 1;
    }
    return false;
}

bool keyword(CodeLanguage language, std::wstring_view word) {
    switch (language) {
        case CodeLanguage::csharp:
            return in(word, L"abstract async await bool break byte case catch char checked class const continue decimal default delegate do double else enum event false finally float for foreach get if in int interface internal is let lock long namespace new null object out override partial private protected public readonly record ref required return sbyte sealed set short static string struct switch this throw true try uint ulong unchecked unsafe ushort using var virtual void volatile when where while yield");
        case CodeLanguage::cpp:
            return in(word, L"alignas auto bool break case catch char class concept const constexpr consteval constinit continue decltype default delete do double else enum explicit extern false float for friend if inline int long namespace new noexcept nullptr operator private protected public register requires return short signed sizeof static static_assert struct switch template this throw true try typedef typename union unsigned using virtual void volatile while");
        case CodeLanguage::javascript:
            return in(word, L"as async await boolean break case catch class const continue debugger declare default delete do else enum export extends false finally for from function if implements import in instanceof interface keyof let new null number of private protected public readonly return static string super switch this throw true try type typeof undefined unknown var void while yield");
        case CodeLanguage::python:
            return in(word, L"and as assert async await break case class continue def del elif else except False finally for from global if import in is lambda match None nonlocal not or pass raise return True try while with yield");
        case CodeLanguage::json: return in(word, L"true false null");
        default: return false;
    }
}

bool nameChar(wchar_t ch) {
    return std::iswalnum(ch) || ch == L'_' || ch == L'$';
}
}

CodeLanguage codeLanguage(std::wstring_view name) {
    std::wstring key(name);
    std::ranges::transform(key, key.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    if (in(key, L"c# csharp cs")) return CodeLanguage::csharp;
    if (in(key, L"c c++ cpp cxx h hpp")) return CodeLanguage::cpp;
    if (in(key, L"js javascript jsx ts typescript tsx")) return CodeLanguage::javascript;
    if (in(key, L"python py")) return CodeLanguage::python;
    if (in(key, L"css")) return CodeLanguage::css;
    if (in(key, L"json jsonc")) return CodeLanguage::json;
    return CodeLanguage::plain;
}

std::vector<CodeToken> CodeLexer::line(std::wstring_view source) {
    std::vector<CodeToken> tokens;
    if (language_ == CodeLanguage::plain) return tokens;
    const bool python = language_ == CodeLanguage::python;
    const bool css = language_ == CodeLanguage::css;
    const bool csharp = language_ == CodeLanguage::csharp;
    const bool js = language_ == CodeLanguage::javascript;
    const auto add = [&](std::size_t start, std::size_t end, CodeColor tint) {
        if (start < end) tokens.push_back({static_cast<std::uint32_t>(start),
                                          static_cast<std::uint32_t>(end - start), tint});
    };
    const auto size = source.size();
    bool csharpImport = false;
    for (std::size_t i = 0; i < size;) {
        const auto from = i;
        const auto ch = source[i];
        if (blockComment_ || (!quote_ && !python && source.substr(i, 2) == L"/*")) {
            auto end = source.find(L"*/", blockComment_ ? i : i + 2);
            blockComment_ = end == source.npos;
            i = blockComment_ ? size : end + 2;
            add(from, i, CodeColor::comment);
        } else if (quote_ || ch == L'"' || ch == L'\'' || (js && ch == L'`') ||
                   (csharp && source.substr(i, 2) == L"@\"")) {
            if (!quote_) {
                verbatim_ = csharp && ch == L'@';
                if (verbatim_) ++i;
                quote_ = source[i];
                quoteWidth_ = 1;
                if ((python || (csharp && quote_ == L'"')) && source.substr(i, 3) == std::wstring(3, quote_)) {
                    quoteWidth_ = 3;
                    if (csharp) while (i + quoteWidth_ < size && source[i + quoteWidth_] == quote_) ++quoteWidth_;
                }
                i += quoteWidth_;
            }
            while (i < size) {
                if (source[i] == L'\\' && !verbatim_ && !(csharp && quoteWidth_ > 1)) {
                    i += std::min<std::size_t>(2, size - i);
                } else if (source[i] == quote_) {
                    auto end = i + 1;
                    while (end < size && source[end] == quote_) ++end;
                    if (verbatim_ && end - i >= 2) i += 2;
                    else if (end - i >= quoteWidth_) {
                        i += quoteWidth_;
                        quote_ = 0;
                        break;
                    } else i = end;
                } else ++i;
            }
            if (quoteWidth_ == 1 && !verbatim_ && quote_ != L'`') quote_ = 0;
            add(from, i, CodeColor::string);
        } else if ((python && ch == L'#') ||
                   (!python && !css && source.substr(i, 2) == L"//")) {
            add(from, size, CodeColor::comment);
            break;
        } else if (std::iswdigit(ch) || (ch == L'.' && i + 1 < size && std::iswdigit(source[i + 1]))) {
            ++i;
            while (i < size && (nameChar(source[i]) || source[i] == L'.' ||
                   ((source[i] == L'+' || source[i] == L'-') && (source[i - 1] == L'e' || source[i - 1] == L'E'))))
                ++i;
            add(from, i, CodeColor::number);
        } else if (nameChar(ch) || (css && (ch == L'@' || ch == L'-' || ch == L'#'))) {
            ++i;
            while (i < size && (nameChar(source[i]) || (css && source[i] == L'-'))) ++i;
            const auto word = source.substr(from, i - from);
            const auto next = source.find_first_not_of(L" \t", i);
            if (csharp && in(word, L"bool byte char decimal double dynamic float int long nint nuint object sbyte short string uint ulong ushort"))
                add(from, i, CodeColor::type);
            else if (keyword(language_, word) || (css && ch == L'@')) {
                add(from, i, CodeColor::keyword);
                if (csharp && word == L"using") csharpImport = true;
            }
            else if (css && cssDepth_ && ch == L'#' && word.size() > 1)
                add(from, i, CodeColor::number);
            else if (next != source.npos && (source[next] == L'(' || (css && cssDepth_ && source[next] == L':')))
                add(from, i, CodeColor::name);
            else if (csharp && (csharpImport || std::iswlower(ch) ||
                (next != source.npos && source[next] == L'.') || (from && source[from - 1] == L'.')))
                add(from, i, CodeColor::name);
        } else {
            if (css && ch == L'{') ++cssDepth_;
            if (css && ch == L'}' && cssDepth_) --cssDepth_;
            if (csharp && ch == L';') csharpImport = false;
            if (csharp && std::wstring_view(L"=+-*/%!<>|&^~?").find(ch) != source.npos)
                add(i, i + 1, CodeColor::operation);
            ++i;
        }
    }
    return tokens;
}
