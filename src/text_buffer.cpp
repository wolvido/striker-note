#include "text_buffer.h"

#include <windows.h>
#include <climits>
#include <cstring>
#include <cwctype>
#include <stdexcept>
#include <utility>
#include <unordered_set>

namespace {
std::wstring normalize(std::wstring_view text) {
    if (text.size() > LONG_MAX - 1) throw std::length_error("Note too large");
    std::wstring out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto ch = text[i];
        if (ch == L'\r' && i + 1 < text.size() && text[i+1] == L'\n') ++i;
        out.push_back(ch == L'\n' ? L'\r' : ch);
    }
    return out;
}

// Use the Windows ICU break iterator for graphemes (including emoji sequences)
// and language-aware word boundaries. Older Windows 10 ships split ICU DLLs.
struct BreakApi {
    struct Iterator;
    HMODULE dll = LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    Iterator* (*open)(int, const char*, const wchar_t*, int, int*){};
    void (*close)(Iterator*){};
    int (*preceding)(Iterator*, int){};
    int (*following)(Iterator*, int){};
    BreakApi() {
        if (!dll) dll = LoadLibraryExW(L"icuin.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) return;
        auto load = [this](auto& fn, const char* name) {
            const auto address = GetProcAddress(dll, name);
            static_assert(sizeof(address) == sizeof(fn));
            std::memcpy(&fn, &address, sizeof(fn));
        };
        load(open, "ubrk_open");
        load(close, "ubrk_close");
        load(preceding, "ubrk_preceding");
        load(following, "ubrk_following");
    }
    ~BreakApi() { if (dll) FreeLibrary(dll); }
};

long boundary(std::wstring_view text, long position, bool forward, bool word) {
    const long end = static_cast<long>(text.size());
    if (forward ? position >= end : position <= 0) return position;
    static const BreakApi api;
    if (api.open && api.close && api.preceding && api.following) {
        int status = 0;
        auto* it = api.open(word ? 1 : 0, nullptr, text.data(), end, &status);
        if (it) {
            const int next = forward ? api.following(it, position) : api.preceding(it, position);
            api.close(it);
            if (next >= 0) return next;
        }
    }
    auto next = position + (forward ? 1 : -1);
    if (word) {
        const auto isWord = [](wchar_t c) { return std::iswalnum(c) || c == L'_'; };
        while (next > 0 && next < end && isWord(text[next-1]) && isWord(text[next]))
            next += forward ? 1 : -1;
    }
    if (next > 0 && next < end && IS_SURROGATE_PAIR(text[next-1], text[next]))
        next += forward ? 1 : -1;
    return next;
}
}

// Count each allocation once, regardless of how many leaves or revisions
// share it. Asynchronous saves own the string, never the accounting object.
struct TextBuffer::Backing {
    std::size_t& total;
    Snapshot text;
    std::size_t bytes() const { return (text->capacity() + 1) * sizeof(wchar_t); }
    Backing(std::size_t& total, Snapshot text) : total(total), text(std::move(text)) {
        total += bytes();
    }
    Backing(const Backing&) = delete;
    ~Backing() { total -= bytes(); }
};

// Persistent AVL rope. Leaves are slices of immutable backing strings. Splits
// share the original allocation, and undo retains only roots, never flat copies.
struct TextBuffer::Node {
    Tree left, right;
    using Source = std::shared_ptr<const Backing>;
    Source source;
    long offset{}, length;
    int height;

    Node(Source data, long start, long count)
        : source(std::move(data)), offset(start), length(count), height(1) {}
    Node(Tree a, Tree b) : left(std::move(a)), right(std::move(b)),
        length(left->length + right->length), height(1 + std::max(left->height, right->height)) {}

    static Tree leaf(const Source& text, long start, long count) {
        return count ? std::make_shared<Node>(text, start, count) : nullptr;
    }
    static Tree branch(const Tree& a, const Tree& b) {
        return std::make_shared<Node>(a, b);
    }
    static Tree balance(const Tree& a, const Tree& b) {
        if (a->height > b->height + 1) {
            const auto& mid = a->right;
            if (a->left->height >= mid->height) return branch(a->left, branch(mid, b));
            return branch(branch(a->left, mid->left), branch(mid->right, b));
        }
        if (b->height > a->height + 1) {
            const auto& mid = b->left;
            if (b->right->height >= mid->height) return branch(branch(a, mid), b->right);
            return branch(branch(a, mid->left), branch(mid->right, b->right));
        }
        return branch(a, b);
    }
    static Tree join(const Tree& a, const Tree& b) {
        if (!a) return b;
        if (!b) return a;
        if (a->height > b->height + 1) return balance(a->left, join(a->right, b));
        if (b->height > a->height + 1) return balance(join(a, b->left), b->right);
        // Keep a run of keystrokes from becoming one allocation per character.
        if (a->source && b->source && a->length + b->length <= 256) {
            auto merged = std::make_shared<std::wstring>();
            a->append(*merged);
            b->append(*merged);
            return leaf(std::make_shared<Backing>(a->source->total, merged), 0, a->length + b->length);
        }
        return branch(a, b);
    }
    static std::pair<Tree,Tree> split(const Tree& node, long at) {
        if (!at) return {nullptr, node};
        if (at == node->length) return {node, nullptr};
        if (node->source)
            return {leaf(node->source, node->offset, at),
                    leaf(node->source, node->offset + at, node->length - at)};
        if (at < node->left->length) {
            auto [prefix, tail] = split(node->left, at);
            return {prefix, join(tail, node->right)};
        }
        auto [head, suffix] = split(node->right, at - node->left->length);
        return {join(node->left, head), suffix};
    }
    std::size_t storage(std::unordered_set<const Backing*>& seen) const {
        if (source) return seen.insert(source.get()).second ? source->bytes() : 0;
        return left->storage(seen) + right->storage(seen);
    }
    void append(std::wstring& out) const {
        if (source) out.append(*source->text, offset, length);
        else { left->append(out); right->append(out); }
    }
};

void TextBuffer::load(std::wstring_view text) {
    auto source = std::make_shared<const std::wstring>(normalize(text));
    current_ = {Node::leaf(std::make_shared<Backing>(backingBytes_, source), 0, static_cast<long>(source->size())), {}};
    flat_ = std::move(source);
    undo_.clear();
    redo_.clear();
    breakGroup();
}

long TextBuffer::size() const { return current_.root ? current_.root->length : 0; }

TextBuffer::Snapshot TextBuffer::snapshot() const {
    if (!flat_) {
        const auto& root = current_.root;
        if (root && root->source && root->source->text->size() == static_cast<std::size_t>(root->length))
            return flat_ = root->source->text;
        auto text = std::make_shared<std::wstring>();
        text->reserve(size());
        if (root) root->append(*text);
        flat_ = std::move(text);
    }
    return flat_;
}

void TextBuffer::select(Selection selection) {
    const auto clamp = [&](long offset) {
        offset = std::clamp(offset, 0L, size());
        if (offset > 0 && offset < size()) {
            const auto& text = *snapshot();
            if (IS_SURROGATE_PAIR(text[offset-1], text[offset])) ++offset;
        }
        return offset;
    };
    current_.selection = {clamp(selection.anchor), clamp(selection.caret)};
    breakGroup();
}

long TextBuffer::adjacent(long position, bool forward, bool byWord) const {
    const auto& text = *snapshot();
    if (byWord && !forward)
        while (position > 0 && std::iswblank(text[position-1])) --position;
    auto next = boundary(text, position, forward, byWord);
    if (byWord && forward)
        while (next < size() && std::iswblank(text[next])) ++next;
    return next;
}

TextBuffer::Selection TextBuffer::wordAt(long position) const {
    const auto& text = *snapshot();
    const auto start = boundary(text, std::min(position + 1, size()), false, true);
    return {start, boundary(text, start, true, true)};
}

bool TextBuffer::replace(Selection range, std::wstring_view text, Action action, long caretAfter) {
    const auto first = range.start(), last = range.end();
    if (first < 0 || last > size() || (first == last && text.empty())) return false;
    const auto inserted = std::make_shared<const std::wstring>(normalize(text));
    const auto remaining = size() - (last - first);
    if (inserted->size() > static_cast<std::size_t>(LONG_MAX - 1 - remaining)) return false;
    const auto count = static_cast<long>(inserted->size());
    Tree result;
    {
        auto [prefix, rest] = Node::split(current_.root, first);
        const auto suffix = Node::split(rest, last - first).second;
        const auto added = count ? Node::leaf(std::make_shared<Backing>(backingBytes_, inserted), 0, count) : nullptr;
        result = Node::join(Node::join(prefix, added), suffix);
    }
    // The saved range always describes the text in the original revision.
    // Typing grows only the result. Repeated deletions extend the original range.
    if (action == Action::single || action != group_ || selection().start() != selection().end()) {
        undo_.push_back({current_, first, last});
        if (undo_.size() > 512) undo_.pop_front();
    } else if (action == Action::backspace) {
        undo_.back().first = first;
    } else if (action == Action::forwardDelete) {
        undo_.back().end += last - first;
    }
    redo_.clear();
    group_ = action;
    const auto caret = caretAfter < 0 ? first + count : std::min(caretAfter, remaining + count);
    current_ = {std::move(result), {caret, caret}};
    flat_.reset();
    trimHistory(undo_);
    return true;
}

void TextBuffer::trimHistory(std::deque<History>& preserve) {
    constexpr std::size_t budget = 32 * 1024 * 1024;
    // Live slices never overlap. Their logical size is a cheap lower bound
    // on storage that eviction cannot free. Only walk the tree under pressure.
    if (undo_.size() + redo_.size() <= 1 || backingBytes_ <= budget + size() * sizeof(wchar_t)) return;
    std::unordered_set<const Backing*> seen;
    const auto live = current_.root ? current_.root->storage(seen) : 0;
    // Drop the most distant states first. Keep the immediate inverse of
    // the last action even for a single deletion larger than the budget.
    auto& other = &preserve == &undo_ ? redo_ : undo_;
    while (backingBytes_ > budget + live && undo_.size() + redo_.size() > 1) {
        auto& farthest = preserve.size() > other.size() ? preserve : other;
        farthest.pop_front();
    }
}

std::optional<TextBuffer::Selection> TextBuffer::restore(
        std::deque<History>& from, std::deque<History>& to) {
    if (from.empty()) return {};
    auto& entry = from.back();
    const auto restoredSize = entry.revision.root ? entry.revision.root->length : 0;
    const Selection replaced{entry.first, size() - (restoredSize - entry.end)};
    to.push_back({current_, replaced.anchor, replaced.caret});
    current_ = std::move(entry.revision);
    from.pop_back();
    flat_.reset();
    breakGroup();
    trimHistory(to);
    return replaced;
}

std::optional<TextBuffer::Selection> TextBuffer::undo() { return restore(undo_, redo_); }
std::optional<TextBuffer::Selection> TextBuffer::redo() { return restore(redo_, undo_); }
