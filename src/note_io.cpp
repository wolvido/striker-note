#include "note_io.h"

#include <windows.h>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace fs = std::filesystem;

std::string readBytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("Could not open the file.");
    const auto size = file.tellg();
    if (size < 0 || size > std::numeric_limits<int>::max())
        throw std::runtime_error("This file is too large for the editor.");
    std::string bytes(static_cast<std::size_t>(size), '\0');
    file.seekg(0);
    if (!file.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
        throw std::runtime_error("Could not read the file.");
    return bytes;
}

std::wstring decode(std::string_view bytes) {
    if (bytes.starts_with(utf8Bom)) bytes.remove_prefix(utf8Bom.size());
    if (bytes.empty()) return {};
    const int size = static_cast<int>(bytes.size());
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(),
                                           size, nullptr, 0);
    if (!length || bytes.find('\0') != bytes.npos)
        throw std::runtime_error("Striker Note opens UTF-8 Markdown files.");
    std::wstring text(length, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), size,
                        text.data(), length);
    return text;
}

std::string encode(std::wstring_view text, bool bom) {
    std::string bytes = bom ? std::string(utf8Bom) : std::string();
    if (text.empty()) return bytes;
    const int size = static_cast<int>(text.size());
    const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                           size, nullptr, 0, nullptr, nullptr);
    if (!length) throw std::runtime_error("Could not encode the edited text as UTF-8.");
    const auto offset = bytes.size();
    bytes.resize(offset + length);
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), size,
                        bytes.data() + offset, length, nullptr, nullptr);
    return bytes;
}

