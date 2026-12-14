#pragma once

#include <filesystem>
#include <string>
#include <string_view>

inline constexpr std::string_view utf8Bom = "\xEF\xBB\xBF";
std::string readBytes(const std::filesystem::path& path);
std::wstring decode(std::string_view bytes);
std::string encode(std::wstring_view text, bool bom);

enum class SaveStatus { saved, conflict, blocked, failed, recovery };
struct SaveResult {
    SaveStatus status;
    unsigned long error = 0;
    std::filesystem::path recoveryFile{};
};

SaveResult writeNote(const std::filesystem::path& path, const std::string& bytes,
                     const std::string& original);
