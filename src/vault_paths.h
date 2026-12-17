#pragma once

#include <filesystem>
#include <windows.h>

bool isMarkdown(const std::filesystem::path& path);
bool samePath(const std::filesystem::path& left, const std::filesystem::path& right);
std::filesystem::path pathInVault(const std::filesystem::path& file, const std::filesystem::path& vault);
