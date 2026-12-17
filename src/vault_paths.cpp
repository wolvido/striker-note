#include "vault_paths.h"

namespace fs = std::filesystem;

bool isMarkdown(const fs::path& path) {
    return _wcsicmp(path.extension().c_str(), L".md") == 0;
}

bool samePath(const fs::path& left, const fs::path& right) {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

fs::path pathInVault(const fs::path& file, const fs::path& vault) {
    if (vault.empty() || file.empty()) return {};
    auto part = file.begin();
    for (const auto& parent : vault) {
        if (part == file.end() || !samePath(*part, parent)) return {};
        ++part;
    }
    fs::path relative;
    for (; part != file.end(); ++part) relative /= *part;
    return relative;
}
