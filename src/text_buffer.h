#pragma once

#include <algorithm>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

// Offsets are UTF-16 code units. Each logical newline occupies one CR,
// matching the Markdown parser, selection, search and DirectWrite offsets.
class TextBuffer {
public:
    struct Selection {
        long anchor{}, caret{};
        long start() const { return std::min(anchor, caret); }
        long end() const { return std::max(anchor, caret); }
        bool operator==(const Selection&) const = default;
    };
    enum class Action { single, typing, backspace, forwardDelete };
    using Snapshot = std::shared_ptr<const std::wstring>;

    TextBuffer() = default;
    TextBuffer(const TextBuffer&) = delete;
    TextBuffer& operator=(const TextBuffer&) = delete;

    void load(std::wstring_view text);
    long size() const;
    Snapshot snapshot() const;
    Selection selection() const { return current_.selection; }
    void select(Selection selection);
    long adjacent(long position, bool forward, bool byWord) const;
    Selection wordAt(long position) const;
    bool replace(Selection range, std::wstring_view text, Action action = Action::single,
                 long caretAfter = -1);
    // Return the replaced range in the outgoing revision for layout invalidation.
    std::optional<Selection> undo();
    std::optional<Selection> redo();
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    void breakGroup() { group_ = Action::single; }

private:
    struct Backing;
    struct Node;
    using Tree = std::shared_ptr<const Node>;
    struct Revision { Tree root; Selection selection; };
    struct History { Revision revision; long first, end; };
    std::optional<Selection> restore(std::deque<History>& from, std::deque<History>& to);
    void trimHistory(std::deque<History>& preserve);
    // Referenced only by this buffer's trees. Snapshots can outlive the trees.
    std::size_t backingBytes_ = 0;
    Revision current_;
    std::deque<History> undo_, redo_;
    Action group_ = Action::single;
    mutable Snapshot flat_;
};
