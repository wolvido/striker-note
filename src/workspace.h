#pragma once

#include "document_session.h"
#include "editor_view.h"

#include <memory>
#include <vector>

// An open Document has stable identity regardless of its tab position or name.
// Navigation references retain just the location after the editor closes.
using NoteRef = std::shared_ptr<const std::filesystem::path>;
struct Location {
    NoteRef file;
    EditorView::Selection selection{};
    POINT scroll{};
};

class Document {
public:
    explicit Document(const std::filesystem::path& path)
        : location_(std::make_shared<std::filesystem::path>(path.lexically_normal())) {}
    ~Document() { if (editor) DestroyWindow(editor); }
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    HWND editor{};
    DocumentSession session;
    MarkdownPreview preview;
    EditorView view;
    bool settingText = false;

    bool dirty() const { return session.dirty(); }
    const std::filesystem::path& path() const { return *location_; }
    NoteRef reference() const { return location_; }

private:
    friend class Workspace;
    std::shared_ptr<std::filesystem::path> location_;
};

class Workspace {
public:
    const auto& tabs() const { return tabs_; }
    const auto& recent() const { return recent_; }
    Document* find(const std::filesystem::path& path) const;
    Document* add(std::unique_ptr<Document> doc);
    void remove(std::size_t index);
    void reset();
    Document* current() const { return current_; }
    void select(Document* doc, bool focusNote);
    bool settingsOpen() const { return settings_ != Settings::closed; }
    bool settingsSelected() const { return settings_ == Settings::active; }
    void showSettings() { settings_ = Settings::active; }
    void leaveSettings() { if (settingsSelected()) settings_ = Settings::background; }
    void closeSettings() { settings_ = Settings::closed; }
    std::wstring rename(Document& doc, const std::wstring& title);

    void remember(const Location& from, bool jumped = false);
    std::optional<Location> previous() const;
    void backCompleted() { history_.pop_back(); }
private:
    std::vector<Location> history_;
    enum class Settings { closed, background, active };
    Settings settings_ = Settings::closed;
    Document* current_{};
    std::vector<std::unique_ptr<Document>> tabs_;
    std::vector<NoteRef> recent_;
};
