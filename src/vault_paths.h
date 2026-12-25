#pragma once

#include <filesystem>
#include <windows.h>

bool isMarkdown(const std::filesystem::path& path);
bool samePath(const std::filesystem::path& left, const std::filesystem::path& right);
std::filesystem::path pathInVault(const std::filesystem::path& file, const std::filesystem::path& vault);

inline bool withinPath(const std::filesystem::path& item,const std::filesystem::path& parent) {
    return samePath(item,parent) || !pathInVault(item,parent).empty();
}
inline std::filesystem::path relocated(const std::filesystem::path& path,const std::filesystem::path& from,
                                       const std::filesystem::path& to) {
    if (samePath(path,from)) return to;
    auto relative=pathInVault(path,from);
    return relative.empty()?path:to/relative;
}
