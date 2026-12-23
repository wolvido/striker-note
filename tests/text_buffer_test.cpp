#include "text_buffer.h"

#include <iostream>
#include <random>
#include <stdexcept>

namespace {
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void history() {
    TextBuffer b;
    b.load(L"abc\r\nxyz\n");
    check(*b.snapshot() == L"abc\rxyz\r", "Newlines");
    const auto original = b.snapshot();
    b.select({3, 1});
    for (wchar_t ch : std::wstring_view(L"word"))
        check(b.replace(b.selection(), {&ch, 1}, TextBuffer::Action::typing), "Typing");
    check(*b.snapshot() == L"aword\rxyz\r" && *original == L"abc\rxyz\r", "Snapshot isolation");
    check(b.undo() && !b.canUndo() && b.selection() == TextBuffer::Selection{3, 1} &&
          *b.snapshot() == *original, "Grouped undo and direction");
    check(b.redo() && *b.snapshot() == L"aword\rxyz\r", "Redo");
    b.undo();
    b.replace(b.selection(), L"else");
    check(!b.canRedo(), "Edit did not discard redo");
    for (bool forward : {false, true}) {
        b.load(L"abcdef");
        b.select(forward ? TextBuffer::Selection{2,2} : TextBuffer::Selection{5,5});
        for (int i = 0; i < 3; ++i) {
            auto pos = b.selection().caret;
            b.replace({pos, pos + (forward ? 1 : -1)}, L"",
                      forward ? TextBuffer::Action::forwardDelete : TextBuffer::Action::backspace);
        }
        check(*b.snapshot() == L"abf", "Grouped delete");
        check(b.undo() == TextBuffer::Selection{2,2} && *b.snapshot() == L"abcdef", "Deleted range");
        check(b.redo() == TextBuffer::Selection{2,5} && *b.snapshot() == L"abf", "Restored range");
    }
    b.load(L"");
    check(!b.canUndo() && !b.canRedo() && b.size() == 0, "Reload");
}

void boundedHistory() {
    TextBuffer b;
    b.load(L"");
    const std::wstring chunk(3 * 1024 * 1024, L'x');
    for (int i = 0; i < 12; ++i) {
        b.replace({0,0}, chunk);
        b.replace({0,b.size()}, L"");
    }
    int steps = 0;
    while (b.undo()) {
        ++steps;
        check(b.size() == (steps % 2 ? static_cast<long>(chunk.size()) : 0), "Undo continuity");
    }
    check(steps >= 8 && steps <= 11, "Old backing strings were not evicted");
    for (int i = 0; i < steps; ++i) check(b.redo().has_value(), "Redo continuity");
    check(!b.canRedo() && !b.size(), "Redo end");
    b.load(std::wstring(18 * 1024 * 1024, L'a'));
    auto saved = b.snapshot();
    for (int i = 0; i < 40; ++i) b.replace({1000,1000}, L"x");
    for (int i = 0; i < 40; ++i) check(b.undo().has_value(), "Shared source charged repeatedly");
    b.replace({0,b.size()}, L"");
    check(b.undo() && *b.snapshot() == *saved, "Oversized deletion lost undo");
    check(b.redo() && !b.size(), "Oversized deletion lost redo");
    b.load(L"");
    check(!b.canUndo() && !b.canRedo() && saved->front() == L'a', "Snapshot survived reload");
}

void unicode() {
    for (auto cluster : {L"\U0001F642", L"e\u0301", L"\U0001F469\u200d\U0001F4BB",
                         L"\U0001F1F5\U0001F1ED"}) {
        TextBuffer b;
        b.load(std::wstring(L"a") + cluster + L"b");
        check(b.adjacent(1, true, false) == b.size() - 1, "Forward cluster");
        check(b.adjacent(b.size() - 1, false, false) == 1, "Backward cluster");
    }
    TextBuffer b;
    b.load(L"first second");
    check(b.adjacent(0, true, true) == 6 && b.adjacent(6, false, true) == 0 &&
          b.wordAt(7) == TextBuffer::Selection{6,12}, "Word navigation");
}

void differential() {
    TextBuffer b;
    std::mt19937 rng(947);
    std::wstring ref(25000, L'a');
    b.load(ref);
    for (int i = 0; i < 12000; ++i) {
        const auto start = static_cast<long>(rng() % (ref.size() + 1));
        const long count = std::min<long>(rng() % 64, static_cast<long>(ref.size()) - start);
        const std::wstring added(rng() % 73, static_cast<wchar_t>(L'a' + rng() % 26));
        if (!count && added.empty()) continue;
        const auto baseline = b.snapshot();
        b.select({start + count, start});
        b.replace(b.selection(), added);
        ref.replace(start, count, added);
        check(*b.snapshot() == ref && b.size() == static_cast<long>(ref.size()), "Piece splice");
        if (i % 7 == 0) {
            check(b.undo() && *b.snapshot() == *baseline, "Undo splice");
            check(b.redo() && *b.snapshot() == ref, "Redo splice");
        }
    }
}
}

int main() try {
    history();
    boundedHistory();
    unicode();
    differential();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
