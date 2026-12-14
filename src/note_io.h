#pragma once

#include <filesystem>
#include <string>
#include <string_view>

inline constexpr std::string_view utf8Bom = "\xEF\xBB\xBF";
std::string readBytes(const std::filesystem::path& path);
std::wstring decode(std::string_view bytes);
std::string encode(std::wstring_view text, bool bom);
