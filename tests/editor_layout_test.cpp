#include "editor_view.h"

#include <cmath>
#include <chrono>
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
    MarkdownPreview preview;
    EditorView view;

    EditorLayoutTest() {
        check(parent, "Parent creation failed");
        check(view.attach(parent, GetModuleHandleW(nullptr), preview,
            [](WPARAM) { return false; }, [] {}, [](long) { return false; }, [] {}, [] {}),
            "Editor creation failed");
        view.width_ = 330;
        view.height_ = 300;
    }
    ~EditorLayoutTest() { DestroyWindow(parent); }

    void load(std::wstring_view source) {
        view.load(source);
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
            if (a.top != b.top || a.bottom != b.bottom || a.start != b.start || a.end != b.end)
                std::cerr << "live=" << view.live_ << " row=" << i << " actual=" << a.start << ","
                          << a.end << "," << a.top << "," << a.bottom << " expected=" << b.start
                          << "," << b.end << "," << b.top << "," << b.bottom << '\n';
            check(!a.pending && a.start == b.start && a.end == b.end &&
                  a.top == b.top && a.bottom == b.bottom, "Stale row geometry");
            const auto y = (a.top + a.bottom) / 2;
            check(view.hit(74, y) == fresh.hit(74, y), "Stale hit test");
            const auto caret = view.caretAt(a.start);
            const auto other = fresh.caretAt(a.start);
            check(caret.x == other.x && caret.y == other.y, "Stale source mapping");
        }
    }

    void editSequence(bool live) {
        view.setLivePreview(live);
        load(L"start\r**paragraph**\r> [!note] title\r> line\r\rA | B\r--- | ---\r1 | 2\r"
             L"\r~~~css\rbody { color: red; }\r~~~\rEnd");
        compare();
        for (auto text : {L"Some longer text with **format** and enough words to wrap",
                          L"Short", L"## Heading", L"", L"line", L"---", L"plain",
                          L"~~~js", L"plain", L"one\rtwo", L"#tags", L"normal"}) {
            const auto end = static_cast<long>(view.snapshot().find(L'\r'));
            view.restoreSelection({0, end});
            view.replace(text);
            compare();
        }
        view.restoreSelection({2,2});
        view.replace(L"abc");
        compare();
        SendMessageW(view.window(), WM_UNDO, 0, 0);
        compare();
        SendMessageW(view.window(), EM_REDO, 0, 0);
        compare();
    }

    // Isolate DirectWrite and row positioning from painting, search and file IO.
    void profileSlices(int width) {
        using Clock = std::chrono::steady_clock;
        view.setLivePreview(true);
        std::wstring body = L"intro\r";
        const auto line = std::wstring(width, L'a') + L'\r';
        for (int n = 0; n < 3900000 / width; ++n) body += line;
        load(body);
        std::vector<double> times;
        while (view.hasLayoutWork()) {
            const auto start = Clock::now();
            view.layoutSlice();
            times.push_back(std::chrono::duration<double, std::milli>(Clock::now()-start).count());
        }
        check(!times.empty(), "Missing offscreen rows");
        std::ranges::sort(times);
        std::cout << width << " chars, " << times.size() << " slices, median "
                  << times[times.size()/2] << " ms, max " << times.back() << " ms\n";
    }

    void blockEdits() {
        view.setLivePreview(true);
        load(L"intro\rA | B\r--- | ---\r1 | 2\r\r~~~css\rbody { color: red; }\r~~~\rend");
        const auto replace = [&](std::wstring_view from, std::wstring_view to) {
            const auto start = view.snapshot().find(from);
            check(start != std::wstring_view::npos, "Missing edit target");
            view.restoreSelection({static_cast<long>(start), static_cast<long>(start + from.size())});
            view.replace(to);
            compare();
        };
        for (int i = 0; i < 20; ++i) {
            replace(L"1 | 2", L"**long formatted cell** | 2");
            replace(L"--- | ---", L"not a delimiter");
            replace(L"~~~css", L"~~css");
            replace(L"~~css", L"~~~css");
            replace(L"red;", L"blue;\r  margin: 2px;");
            replace(L"blue;\r  margin: 2px;", L"red;");
            replace(L"not a delimiter", L"--- | ---");
            replace(L"**long formatted cell** | 2", L"1 | 2");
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

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--profile") {
        for (int width : {120, 65000, 130000}) EditorLayoutTest{}.profileSlices(width);
        return 0;
    }
    EditorLayoutTest{}.editSequence(true);
    EditorLayoutTest{}.editSequence(false);
    EditorLayoutTest{}.blockEdits();
    EditorLayoutTest{}.run(true);
    EditorLayoutTest{}.run(false);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
