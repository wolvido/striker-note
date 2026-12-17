#pragma once

#include "vault_catalog.h"
#include "preview.h"
#include <windows.h>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

enum class LinkStatus { found, missing, ambiguous, invalid };

struct ResolvedLink {
    LinkStatus status = LinkStatus::missing;
    std::filesystem::path file;
    std::wstring heading;
};

class VaultLinks {
public:
    ~VaultLinks();
    VaultLinks() = default;
    VaultLinks(const VaultLinks&) = delete;
    VaultLinks& operator=(const VaultLinks&) = delete;

    void request(HWND window, UINT message, VaultRevision catalog,
                 const std::filesystem::path& source, WikiTarget target);
    void cancel();
    std::optional<ResolvedLink> takeResult();

private:
    struct Request {
        HWND window;
        UINT message;
        VaultRevision catalog;
        std::filesystem::path source;
        WikiTarget target;
    };

    void run(std::stop_token stop);

    std::mutex mutex_;
    std::condition_variable_any pending_;
    std::optional<Request> request_;
    std::optional<ResolvedLink> result_;
    std::stop_source inFlight_;
    std::jthread worker_;
};
