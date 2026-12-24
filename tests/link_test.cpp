#include "link_edit.h"
#include "note_io.h"
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

int main() try {
    RenameLinks plan;
    const fs::path root = L"C:\\Vault";
    const auto source = root/L"Source.md";
    plan.before.root = plan.after.root = root;
    plan.from = root/L"Ideas"/L"Old.md";
    plan.to = root/L"Ideas"/L"New Note.md";
    plan.before.notes[plan.from] = {};
    plan.after.notes[plan.to] = {};
    const auto rewrite = [&](std::wstring text) {
        const auto edits = plan.edits(source,text);
        for (auto it=edits.rbegin(); it!=edits.rend(); ++it)
            text.replace(it->start,it->end-it->start,it->replacement);
        return text;
    };
    check(rewrite(L"[[Old#H|alias]]\r\n[read](Ideas/Old.md#H)\n[[Ideas/Old]]") ==
                  L"[[New Note#H|alias]]\r\n[read](Ideas/New%20Note.md#H)\n[[Ideas/New Note]]",
                  "Mixed endings, headings and aliases");
    const std::wstring literal = L"\\[[Old]] \x60[[Old]]\x60 %%[[Old]]%%\r> ~~~\r> [[Old]]\r> ~~~";
    check(rewrite(literal)==literal,"Literal syntax must survive");
    check(rewrite(L"![[Old#Section]] and [out](https://example.com/Old.md)") ==
          L"![[New Note#Section]] and [out](https://example.com/Old.md)", "Note embeds and external links");
    plan.after.notes[root/L"New Note.md"] = {};
    check(rewrite(L"[[Old]]")==L"[[/Ideas/New Note.md]]","New conflict");
    plan.before.notes[root/L"Other"/L"Old.md"] = {};
    check(rewrite(L"[[Old]]")==L"[[Old]]","Old ambiguity");
    const auto choices = suggestLinks(plan.after,source,L"new");
    check(choices.size()==2 && choices[0].target!=choices[1].target,"Disambiguate suggestions");
    MarkdownPreview preview;
    preview.update(L"text [[ol");
    check(linkStart(L"text [[ol",9,preview)==5,"Completion trigger");
    preview.update(L"~~~\r[[ol");
    check(!linkStart(L"~~~\r[[ol",8,preview),"No completion in code");
    plan.tags=true;
    plan.from=L"work";
    plan.to=L"project";
    check(rewrite(L"---\r\ntags: [work, 'work/dev']\r\n---\n#work #workshop \x60#work\x60\r~~~\r#work\r~~~") ==
                  L"---\r\ntags: [project, 'project/dev']\r\n---\n#project #workshop \x60#work\x60\r~~~\r#work\r~~~","Rename tags");
    check(rewrite(L"---\ntags:\n  - work\n  - other\n---\n#WORK") ==
                  L"---\ntags:\n  - project\n  - other\n---\n#project","YAML list tags");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
