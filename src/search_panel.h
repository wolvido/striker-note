#pragma once

#include "editor_view.h"
#include "navigation.h"
#include "vault_search.h"

class SearchPanel {
public:
    bool attach(HWND owner, HINSTANCE instance,
                std::function<void(std::wstring)> search,
                std::function<void(SearchHit)> open,
                std::function<void()> close);
    void show(bool commands = false);
    void filter(std::wstring query);
    UINT selectedCommand() const;
    void shortcutPrompt(const std::wstring& hint);
    bool commands() const { return commands_; }
    void hide();
    bool visible() const;
    EditorView* pendingLayout() {
        return wide_ && visible() && !hits_.empty() && excerpt_.hasLayoutWork() ? &excerpt_ : nullptr;
    }
    void fit();
    void setHits(std::vector<SearchHit> hits, const wchar_t* empty);
    bool keyboard(const MSG& message);
    bool contains(HWND window) const { return window == panel_ || IsChild(panel_, window); }
    std::wstring queryText() const;

private:
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK listProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                                     UINT_PTR id, DWORD_PTR state);
    LRESULT message(UINT message, WPARAM wParam, LPARAM lParam);
    void layout();
    void paintRow(const DRAWITEMSTRUCT& item) const;
    void previewSelection();
    void openSelection();
    void fonts();
    HWND panel_{}, input_{}, clear_{}, list_{}, heading_{}, empty_{};
    HFONT normal_{}, bold_{}, queryFont_{};
    std::wstring query_;
    unsigned dpi_{};
    bool changeSuppressed_ = false;
    bool commands_ = false;
    bool wide_ = true;
    std::vector<SearchHit> hits_;
    MarkdownPreview markdown_;
    EditorSurface previewSurface_;
    EditorView excerpt_;
    ScrollRail rail_;
    ScrollRail listRail_;
    std::function<void(std::wstring)> search_;
    std::function<void(SearchHit)> open_;
    std::function<void()> close_;
};
