#include "editor_view.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool value, const char* what) {
    if (!value) throw std::runtime_error(what);
}
}

// Exercise real DirectWrite layout without a visible window or a user's vault.
struct EditorLayoutTest {
    HWND parent = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 800, 600, nullptr,
                                nullptr, GetModuleHandleW(nullptr), nullptr);
    HWND buffer = CreateWindowW(MSFTEDIT_CLASS, L"", WS_CHILD | ES_MULTILINE, 0, 0, 800, 600,
                                parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    MarkdownPreview preview;
    EditorView view;

    EditorLayoutTest() {
        check(parent && buffer, "Rich Edit creation failed");
        SendMessageW(buffer, EM_EXLIMITTEXT, 0, 1000000);
        check(view.attach(parent, buffer, GetModuleHandleW(nullptr), preview,
            [](WPARAM) { return false; }, [] {}, [](long) { return false; }, [] {}),
            "Editor creation failed");
        view.width_ = 330;
        view.height_ = 300;
    }
    ~EditorLayoutTest() { DestroyWindow(parent); }

    void load(const std::wstring& source) {
        check(SetWindowTextW(buffer, source.c_str()), "Could not load fixture");
        view.textChanged();
        view.ensureLayout();
    }

    void visible() {
        const auto top = view.offset_ / view.scale();
        for (const auto& row : view.lines_)
            if (row.bottom > top && row.top < top + view.page())
                check(!row.pending, "Unmeasured visible row");
    }

    void finish() {
        for (int i = 0; view.hasLayoutWork() && i < 10000; ++i) view.layoutSlice();
        check(!view.hasLayoutWork(), "Idle layout did not converge");
        visible();
    }

    void compare() {
        finish();
        // A fresh parser, new cells and an eager measurement of every
        // variable-height row form the reference, independent of reuse.
        EditorLayoutTest reference;
        auto& fresh = reference.view;
        fresh.width_ = view.width_;
        fresh.setLivePreview(view.live_);
        reference.load(view.text_);
        fresh.restoreSelection(view.saveSelection());
        fresh.ensureLayout();
        float top = 0;
        check(view.lines_.size() == fresh.lines_.size(), "Row count");
        for (auto& row : fresh.lines_) {
            float height = fresh.compactFenceHeight(row);
            if (!height) height = fresh.rowNeedsMeasurement(row)
                ? fresh.measureRow(fresh.layoutCells(row)) : fresh.lineHeight;
            row.top = top;
            top += height;
            row.bottom = top;
        }
        for (std::size_t i = 0; i < view.lines_.size(); ++i) {
            const auto& a = view.lines_[i];
            const auto& b = fresh.lines_[i];
            check(!a.pending && a.start == b.start && a.end == b.end &&
                  a.top == b.top && a.bottom == b.bottom, "Stale row geometry");
            const auto y = (a.top + a.bottom) / 2;
            check(view.hit(74, y) == fresh.hit(74, y), "Stale hit test");
            const auto caret = view.caretAt(a.start);
            const auto other = fresh.caretAt(a.start);
            check(caret.x == other.x && caret.y == other.y, "Stale source mapping");
        }
    }

    void run(bool live) {
        view.setLivePreview(live);
        std::wstring content = L"intro\r";
        for (int i = 0; i < 150; ++i)
            content += L"Long **formatted** text [[Note|label]] repeated with " +
                std::to_wstring(i) + L" more words and extra text to wrap.\r";
        const auto mixed = L"# Title\r> [!tip] Test\r> " + content.substr(6, 70) +
            L"\r\r| A | B |\r| --- | --- |\r| x | y |\r\r" + content;
        load(mixed);
        visible();
        check(view.hasLayoutWork(), "Offscreen layout blocked opening");
        compare();
        load(L"new line\r" + mixed);
        check(!view.hasLayoutWork(), "Unchanged suffix lost measured heights");
        compare();
        load(L"~~~js\r" + mixed + L"~~~\r");
        compare();
        load(mixed);
        compare();
        view.setOffset(2700);
        view.ensureLayout();
        const auto anchor = view.lineAt(static_cast<float>(view.offset_ / view.scale()));
        for (float width : {560.f, 214.f, 310.f}) {
            view.width_ = width;
            view.ensureLayout();
            visible();
        }
        compare();
        check(anchor == view.lineAt(static_cast<float>(view.offset_ / view.scale())), "Anchor moved");
        view.setOffset(1e8);
        view.width_ = 195;
        view.ensureLayout();
        visible();
        compare();
        check(view.atBottom(), "Bottom no longer pinned");

        // Jump before a width change has completed. The target paragraph
        // starts offscreen and its neighbours still have estimated heights.
        view.setOffset(0);
        view.width_ = 1700;
        view.ensureLayout();
        view.layoutSlice();
        view.width_ = 190;
        view.ensureLayout();
        const auto target = view.lines_[120].end;
        view.restoreSelection({target, target});
        view.revealCaret();
        view.ensureLayout();
        visible();
        const auto checkCaret = [&] {
            const auto caret = view.caretAt(target);
            const auto y = caret.y - view.offset() / view.scale();
            check(y >= -1 && y + caret.height <= view.page() + 1, "Offscreen caret after jump");
        };
        checkCaret();
        compare();
        checkCaret();
    }
};

int main() try {
    check(LoadLibraryW(L"Msftedit.dll") != nullptr, "Missing Rich Edit");
    EditorLayoutTest{}.run(true);
    EditorLayoutTest{}.run(false);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
