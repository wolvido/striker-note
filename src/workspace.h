#pragma once

#include "document_session.h"
#include "editor_view.h"

#include <deque>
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
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    bool pinned = false;
    DocumentSession session;
    MarkdownPreview preview;
    EditorView view;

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
    Document* selected() const { return current_; }
    bool blankSelected() const { return current_ && current_->path().empty(); }
    Document* current() const { return blankSelected() ? nullptr : current_; }
    void consumeBlank();
    void select(Document* doc, bool focusNote);
    bool settingsOpen() const { return settings_ != Settings::closed; }
    bool settingsSelected() const { return settings_ == Settings::active; }
    void showSettings() { settings_ = Settings::active; }
    void leaveSettings() { if (settingsSelected()) settings_ = Settings::background; }
    void closeSettings() { settings_ = Settings::closed; }
    std::wstring rename(Document& doc, const std::wstring& title);

    static const wchar_t* invalidTitle(std::wstring_view title,std::size_t extensionLength);
    std::wstring relocate(const std::filesystem::path& from,const std::filesystem::path& to);
    void forget(const std::filesystem::path& path);
    void remember(const Location& from, bool jumped = false);
    std::optional<Location> previous(bool forward=false) const;
    void navigated(Location from,bool forward);
private:
    std::deque<Location> history_,future_;
    enum class Settings { closed, background, active };
    Settings settings_ = Settings::closed;
    Document* current_{};
    std::vector<std::unique_ptr<Document>> tabs_;
    std::vector<NoteRef> recent_;
};
