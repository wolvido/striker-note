#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

enum class CodeLanguage { plain, csharp, cpp, javascript, python, css, json };
enum class CodeColor : unsigned { keyword, string, number, comment, name, type, operation, count };

struct CodeToken {
    std::uint32_t start, length;
    CodeColor color;
};

CodeLanguage codeLanguage(std::wstring_view name);
std::vector<std::vector<CodeToken>> highlightCode(std::wstring_view language, std::wstring_view body);

class CodeLexer {
public:
    explicit CodeLexer(CodeLanguage language) : language_(language) {}
    std::vector<CodeToken> line(std::wstring_view source);

private:
    CodeLanguage language_;
    bool blockComment_ = false;
    wchar_t quote_ = 0;
    std::size_t quoteWidth_ = 0;
    bool verbatim_ = false;
    unsigned cssDepth_ = 0;
};
