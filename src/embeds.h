#pragma once
#include "vault_links.h"

struct EmbedRow {
    BlockText text;
    int heading = 0;
    bool code = false;
};
struct EmbedContent {
    std::filesystem::path path;
    std::optional<FileStamp> stamp;
    std::shared_ptr<const std::wstring> draft;
    std::vector<EmbedRow> rows;
    std::wstring error;
};
using EmbedMap = std::map<std::wstring,std::shared_ptr<const EmbedContent>>;
using EmbedDrafts = std::map<std::filesystem::path,std::shared_ptr<const std::wstring>,VaultSnapshot::PathLess>;

EmbedMap loadEmbeds(const VaultSnapshot& vault, const std::filesystem::path& host,
                    const std::vector<std::wstring>& targets, const EmbedDrafts& drafts,
                    const EmbedMap& previous);
