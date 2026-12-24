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
    preview.update(L"**bold *both*** / ***both** italic*");
    const auto mixed = preview.formatLine(preview.lines()[0]);
    check(mixed.text == L"bold both / both italic" && mixed.runs.size() == 4 &&
          mixed.runs[0].start == 5 && mixed.runs[0].length == 4 &&
          mixed.runs[1].start == 0 && mixed.runs[1].length == 9, "Shared emphasis delimiters");
    const std::wstring escaped = L"\\*plain\\* %%[[hidden]]%% \x60%%raw%%\x60";
    preview.update(escaped);
    check(preview.formatLine(preview.lines()[0]).text == L"*plain*  %%raw%%" &&
          preview.formatLine(preview.lines()[0],true).text == escaped &&
          preview.lines()[0].links.empty(), "Inline comment and literal punctuation");
    preview.update(L"- parent\r\t- child\r\t\t- grandchild\r- peer");
    check(preview.blocks().at(0).children.at(0).children.at(0).rows.size() == 1,
          "Tab indented list hierarchy");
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
    check(preview.formatLine(preview.lines()[0]).text == L"site and ~~literal~~", "Link and escaped strike");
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
        const auto link = preview.noteLinkAt(links, 3);
        check(link && link->file == L"Other" && link->heading == L"One", "Wrong link target");
        check(preview.headingPosition(links, L"One#Two") == static_cast<long>(links.find(L"Two")),
              "Wrong setext heading offset");
        check(!preview.noteLinkAt(L"plain", 3), "Old link leaked into another revision");
    }
    const auto md = preview.noteLinkAt(L"[see](../Caf%C3%A9%20(2).md#A%20B)", 2);
    preview.update(L"![[photo.png|300]]\r![alt|300x200](a%20b.png)\r![[photo.png|20x0]]");
    const auto scaled = preview.blocks().at(0).imageSize.fit(500,600,300);
    const auto fixed = preview.blocks().at(1).imageSize.fit(150,600,300);
    check(scaled.width == 300 && scaled.height == 150 && fixed.width == 150 &&
          fixed.height == 100 && !preview.blocks().at(2).imageSize.width, "Image dimensions");
    const std::wstring quoted = L"> [!note]\r> ~~~\r> [[fake]] ^abc\r> ~~~\r> [[real]] ^abc";
    check(!preview.noteLinkAt(quoted, static_cast<long>(quoted.find(L"fake"))) &&
          preview.noteLinkAt(quoted, static_cast<long>(quoted.find(L"real"))).has_value() &&
          preview.headingPosition(quoted, L"^abc") == quoted.find(L"> [[real]]"),
          "Ignore links and block IDs inside nested code");
    check(md && md->file == L"../Caf\u00e9 (2).md" && md->heading == L"A B", "Markdown path");
    check(!preview.noteLinkAt(L"[web](https://example.org)", 2) &&
          !preview.noteLinkAt(L"[unsafe](foo%00.md)", 2), "Non-note targets");
    const std::wstring refs = L"~~~\rhidden ^ref\r~~~\rvisible ^ref\r- a\r- b\r\r^list";
    preview.update(refs);
    check(preview.headingPosition(refs, L"^ref") == refs.find(L"visible") &&
          preview.headingPosition(refs, L"^list") == refs.find(L"- a"), "Block references");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
