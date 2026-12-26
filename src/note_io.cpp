#include "note_io.h"
#include "vault_access.h"

#include <windows.h>
#include <objbase.h>
#include <limits>
#include <stdexcept>
#include <system_error>

namespace fs = std::filesystem;

namespace {
struct File {
    HANDLE handle;
    ~File() { if (*this) CloseHandle(handle); }
    explicit operator bool() const { return handle != INVALID_HANDLE_VALUE; }
};

[[noreturn]] void fileError(const char* operation) {
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
}

std::string readFile(HANDLE handle) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(handle, &size)) fileError("Could not get the file size");
    if (size.QuadPart < 0 || size.QuadPart > std::numeric_limits<int>::max())
        throw std::runtime_error("This file is too large for the editor.");
    std::string bytes(static_cast<std::size_t>(size.QuadPart), '\0');
    for (DWORD pos = 0; pos < bytes.size();) {
        DWORD read = 0;
        if (!ReadFile(handle, bytes.data() + pos, static_cast<DWORD>(bytes.size()) - pos, &read, nullptr))
            fileError("Could not read the file");
        if (!read) throw std::runtime_error("The file changed while reading it.");
        pos += read;
    }
    return bytes;
}

bool isBlocked(DWORD error) {
    return error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION ||
           error == ERROR_USER_MAPPED_FILE;
}

SaveResult failure(DWORD error) {
    return {isBlocked(error) ? SaveStatus::blocked : SaveStatus::failed, error};
}

DWORD writeFile(HANDLE handle, const std::string& bytes) {
    if (!SetFilePointerEx(handle, {}, nullptr, FILE_BEGIN)) return GetLastError();
    const auto size = static_cast<DWORD>(bytes.size());
    for (DWORD pos = 0; pos < size;) {
        DWORD written = 0;
        if (!WriteFile(handle, bytes.data() + pos, size - pos, &written, nullptr)) return GetLastError();
        if (!written) return ERROR_WRITE_FAULT;
        pos += written;
    }
    if (!SetEndOfFile(handle) || !FlushFileBuffers(handle)) return GetLastError();
    return ERROR_SUCCESS;
}

SaveResult updateExisting(const fs::path& path, const std::string& bytes, const std::string& original) {
    // A reader may share writes while preventing a rename. Revalidate under a
    // handle that excludes competing writers and keeps this file in place.
    const File existing{CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (!existing) return failure(GetLastError());
    try {
        if (readFile(existing.handle) != original) return {SaveStatus::conflict};
    } catch (const std::system_error& error) {
        return failure(static_cast<DWORD>(error.code().value()));
    } catch (const std::runtime_error&) {
        return {SaveStatus::conflict};
    }
    const auto error = writeFile(existing.handle, bytes);
    if (!error) return {SaveStatus::saved};
    if (writeFile(existing.handle, original)) return {SaveStatus::recovery, error};
    return failure(error);
}
}

std::string readBytes(const fs::path& path) {
    std::shared_lock reading(vaultHandles);
    const File file{CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    if (!file) fileError("Could not open the file");
    return readFile(file.handle);
}

SaveResult writeNote(const fs::path& path, const std::string& bytes,
                     const std::string& original) {
    GUID id{};
    wchar_t token[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, token, static_cast<int>(std::size(token))))
        return failure(ERROR_GEN_FAILURE);
    const auto temporary = path.parent_path() / (std::wstring(L".striker-") + token + L".tmp");
    DWORD error = ERROR_SUCCESS;
    {
        const File staged{CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
                                      CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (!staged) {
            error = GetLastError();
            return error == ERROR_ACCESS_DENIED ? updateExisting(path, bytes, original) : failure(error);
        }
        error = writeFile(staged.handle, bytes);
    }
    auto result = failure(error);
    if (!error) {
        try {
            if (readBytes(path) != original) result = {SaveStatus::conflict};
            else if (ReplaceFileW(path.c_str(), temporary.c_str(), nullptr, 0, nullptr, nullptr))
                return {SaveStatus::saved};
            else {
                error = GetLastError();
                result = isBlocked(error) || error == ERROR_ACCESS_DENIED || error == ERROR_UNABLE_TO_REMOVE_REPLACED
                    ? updateExisting(path, bytes, original) : failure(error);
            }
        } catch (const std::system_error& problem) {
            const auto code = static_cast<DWORD>(problem.code().value());
            result = code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND
                ? SaveResult{SaveStatus::conflict} : failure(code);
        } catch (const std::runtime_error&) {
            result = {SaveStatus::conflict};
        }
    }
    // A partial ReplaceFile failure may have moved the original out of the way.
    // Keep the staged edit as a recovery copy if the destination disappeared.
    if (result.status == SaveStatus::recovery ||
        (result.status == SaveStatus::failed && GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)) {
        result.status = SaveStatus::recovery;
        result.recoveryFile = temporary;
    } else DeleteFileW(temporary.c_str());
    return result;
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

