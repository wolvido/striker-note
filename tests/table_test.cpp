#include "preview.h"
#include <stdexcept>
#include <iostream>

void check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}
int main() try {
    using A = TableAction;
    std::wstring text = L"pre\r> [!note]\r> Name | Value\r> :--- | ---:\r> **A** | x\\|y\r> B | [[Note\\|Alias]]\rpost";
    MarkdownPreview preview;
    preview.update(text);
    auto run = [&](A action, const wchar_t* target) {
        const auto at = static_cast<long>(text.find(target));
        const auto* grid = preview.blockAt(at);
        check(grid && grid->kind == MarkdownBlock::Kind::table,"Missing table");
        const auto cell = tableCellAt(*grid,text,at,at);
        check(cell.has_value(),"Cell position");
        const auto change = editTable(*grid,text,*cell,action);
        check(change.has_value(),"Missing operation");
        text.replace(change->start,change->end-change->start,change->text);
        preview.update(text);
        check(preview.reveal({change->caret,change->caret}).cell.has_value(),"Caret lost after edit");
        check(text.starts_with(L"pre\r> [!note]\r> ") && text.ends_with(L"\rpost"),"Surrounding note");
    };
    run(A::right,L"Name");
    check(text.find(L"> | ---: | :--- |")!=text.npos && text.find(L"> | x\\|y | **A** |")!=text.npos,
          "Move content and alignment together");
    run(A::alignCenter,L"Name");
    check(text.find(L"> | ---: | :---: |")!=text.npos,"Center column");
    run(A::up,L"Alias");
    check(text.find(L"Alias") < text.find(L"**A**"),"Move row up");
    run(A::down,L"Alias");
    run(A::above,L"**A**");
    check(text.find(L"> |  |  |\r> | x")!=text.npos,"Quoted blank row");
    run(A::below,L"Name");
    run(A::after,L"Name");
    run(A::before,L"Value");
    run(A::removeColumn,L"Name");
    check(text.find(L"**A**")==text.npos && text.find(L"[[Note\\|Alias]]")!=text.npos,"Column removal");
    run(A::removeRow,L"Alias");
    check(text.find(L"Alias")==text.npos,"Row removal");
    text = L"| H |\r| --- |\r| A |";
    preview.update(text);
    const auto& table = preview.blocks().at(0);
    check(!canEditTable(table,{},A::removeColumn) && !canEditTable(table,{},A::removeRow),
          "Header and final column protected");
    check(tableInput(L"one|two\r\nthree\\|four",L"") == L"one\\|two<br>three\\|four","Paste escaped input");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
