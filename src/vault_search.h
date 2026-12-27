#pragma once

#include "vault_catalog.h"
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

struct SearchHit {
    std::filesystem::path path;
    std::wstring title, folder, heading, snippet, excerpt, matched;
    long position = -1;
    long excerptStart = 0;
    UINT command = 0;
    void previewStart(std::wstring_view text);
};

struct SearchDraft {
    std::filesystem::path path;
    std::shared_ptr<const std::wstring> text;
};

struct SearchResults {
    unsigned generation = 0;
    std::vector<SearchHit> hits;
};

std::vector<std::pair<long, long>> findNoteText(std::wstring_view text, std::wstring_view query);

class VaultSearch {
public:
    void setVault(HWND notifyWindow, UINT message, const std::filesystem::path& root);
    void reconcile(VaultRevision revision);
    void changed(std::filesystem::path path);
    unsigned query(std::wstring text, std::vector<SearchDraft> drafts);
    std::optional<SearchResults> takeResults();

private:
    struct Query {
        unsigned generation;
        std::wstring text;
        std::vector<SearchDraft> drafts;
    };
    void run(std::stop_token stop);
    std::mutex lock_;
    std::condition_variable_any ready_;
    std::atomic<unsigned> vaultGeneration_{0};
    unsigned queryGeneration_ = 0;
    std::filesystem::path root_;
    HWND window_{};
    UINT message_{};
    VaultRevision scan_;
    std::vector<std::filesystem::path> dirty_;
    std::optional<Query> query_;
    std::optional<SearchResults> results_;
    std::jthread worker_;
};
