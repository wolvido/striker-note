#pragma once

#include "vault_links.h"
#include <set>

struct LinkChange {
    long start, end;
    std::wstring replacement;
};

// Claim a note before loading it. The worker can only commit a file while
// it is unclaimed. A tab opened during the scan therefore sees either the
// completed write or the original text, which the editor updates itself.
class RenameAccess {
    friend struct RenameLinks;
    std::mutex mutex_;
    std::set<std::filesystem::path,VaultSnapshot::PathLess> claimed_;
public:
    void claim(const std::filesystem::path& file) {
        std::lock_guard lock(mutex_);
        claimed_.insert(file);
    }
};

struct RenameLinks {
    bool tags = false;
    std::filesystem::path from, to;
    VaultSnapshot before, after;
    std::vector<std::filesystem::path> written;
    unsigned skipped = 0;

    static RenameLinks run(const std::filesystem::path& root, const std::filesystem::path& from,
                           const std::filesystem::path& to, RenameAccess& access, bool tags = false);
    std::vector<LinkChange> edits(const std::filesystem::path& source, std::wstring_view text) const;
};

struct LinkSuggestion {
    std::wstring label, target;
};

std::vector<LinkSuggestion> suggestAnchors(const MarkdownPreview& preview,std::wstring_view text,
    std::wstring_view query);
std::vector<LinkSuggestion> suggestLinks(const VaultSnapshot& vault,
    const std::filesystem::path& source, std::wstring_view query);
std::optional<long> linkStart(std::wstring_view text, long caret, const MarkdownPreview& preview);
