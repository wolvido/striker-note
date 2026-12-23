#include "preview.h"

#include <iostream>
#include <stdexcept>

namespace {
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void compare(MarkdownPreview& cached, std::wstring_view text) {
    MarkdownPreview fresh;
    fresh.update(text);
    cached.update(text);
    check(fresh.lines().size() == cached.lines().size(), "Line count changed");
    for (std::size_t i = 0; i < fresh.lines().size(); ++i) {
        const auto& a = fresh.lines()[i];
        const auto& b = cached.lines()[i];
        check(a.start == b.start && a.end == b.end && a.spans == b.spans &&
              a.fence == b.fence && a.links == b.links && a.heading == b.heading &&
              a.blockAvailable == b.blockAvailable, "Stale Markdown parse");
        for (bool editing : {false, true}) {
            const auto expected = fresh.formatLine(a, editing);
            const auto actual = cached.formatLine(b, editing);
            check(expected.text == actual.text && expected.sourcePositions == actual.sourcePositions &&
                  expected.sourceStart == actual.sourceStart, "Stale display or caret mapping");
        }
    }
    check(fresh.blocks().size() == cached.blocks().size(), "Block count changed");
    for (std::size_t i = 0; i < fresh.blocks().size(); ++i) {
        const auto& a = fresh.blocks()[i];
        const auto& b = cached.blocks()[i];
        check(a.kind == b.kind && a.start == b.start && a.end == b.end &&
              a.rows.size() == b.rows.size(), "Stale block boundary");
    }
}
}

int main() try {
    MarkdownPreview preview;
    const std::wstring rich = L"~~old~~ ==mark== " L"\x60==raw==\x60" L" $x^2 + \\pi$ [^n]\r[^n]: Note";
    preview.update(rich);
    const auto rendered = preview.formatLine(preview.lines().front());
    check(rendered.text == L"old mark ==raw== x² + π n", "Inline live formatting");
    check(rendered.runs.size() == 5 && rendered.runs[0].style == BlockStyle::strike &&
          rendered.runs[1].style == BlockStyle::highlight, "Strike and highlight styles");
    check(preview.footnoteAt(rich, static_cast<long>(rich.find(L"[^n]"))) ==
          static_cast<long>(rich.rfind(L": Note")+1), "Footnote definition");
    check(preview.footnoteAt(rich, static_cast<long>(rich.rfind(L"[^n]"))) ==
          static_cast<long>(rich.find(L"[^n]")+2), "Footnote backlink");
    preview.update(L"1. One\r2. Two\r- [x] Done\r- [ ] Next\r![[photo.png]]\r![alt](media/a%20b.jpg)");
    check(preview.blocks().size() == 3 && preview.blocks()[0].rows.size() == 4 &&
          preview.blocks()[0].rows[0].numbered && preview.blocks()[0].rows[3].checkbox == 3 &&
          preview.blocks()[1].type == L"photo.png" && preview.blocks()[2].type == L"media/a b.jpg",
          "Lists and local image references");
    preview.update(L"intro\r$$\rx^{12} + y_2 = \\frac{1}{2}\r$$\rend");
    check(preview.blocks().size() == 1 && preview.blocks()[0].kind == MarkdownBlock::Kind::equation &&
          preview.blocks()[0].rows.front().cells.front().text == L"x¹² + y₂ = (1⁄2)", "Display equation");
    preview.update(L"[site](https://example.com) and \\~~literal~~");
    check(preview.formatLine(preview.lines()[0]).text == L"site and \\~~literal~~", "Link and escaped strike");
    const std::wstring body =
        L"\r**Bold** [[File|alias]] and `x()`\r## Heading\r"
        L"Name | Value\r--- | ---\rFoo | Bar\r> [!tip] Try it\r> text\r";
    for (const auto prefix : {L"Intro", L"Longer 台灣 introduction", L"X", L"```c#",
                              L"Intro", L"~~~", L"Intro", L"Two\rlines", L""})
        compare(preview, prefix + body);
    compare(preview, L"---\r**Hidden**\r---\rText");
    compare(preview, L"Title\r**Hidden**\r---\rText");
    compare(preview, L"---\r**Hidden**\r---\rText");
    compare(preview, L"Text\r```c#\rint value = 12;\r```\r**After**");
    compare(preview, L"Longer text\r```c#\rint value = 12;\r```\r**After**");
    const std::wstring links = L"[[Other#One|Label]]\r# One\rTwo\r---\r";
    for (bool cached : {false, true}) {
        if (cached) preview.update(links);
        const auto link = preview.wikiLinkAt(links, 3);
        check(link && link->file == L"Other" && link->heading == L"One", "Wrong link target");
        check(preview.headingPosition(links, L"One#Two") == static_cast<long>(links.find(L"Two")),
              "Wrong setext heading offset");
        check(!preview.wikiLinkAt(L"plain", 3), "Old link leaked into another revision");
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
