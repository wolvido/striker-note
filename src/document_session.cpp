#include "document_session.h"

#include <algorithm>
#include <cwctype>
#include <stdexcept>
#include <vector>

namespace fs = std::filesystem;

namespace {
struct Lines {
    std::vector<std::wstring_view> content;
    std::vector<std::wstring_view> endings;

    explicit Lines(std::wstring_view text) {
        std::size_t start = 0;
        while (true) {
            const auto end = text.find_first_of(L"\r\n", start);
            content.push_back(text.substr(start, end - start));
            if (end == text.npos) break;
            const auto width = text.substr(end, 2) == L"\r\n" ? 2u : 1u;
            endings.push_back(text.substr(end, width));
            start = end + width;
        }
    }
};

std::wstring preserveEndings(std::wstring_view original, std::wstring_view edited) {
    const Lines oldLines(original);
    const Lines newLines(edited);
    const auto& old = oldLines.content;
    const auto& now = newLines.content;
    std::size_t prefix = 0;
    while (prefix < std::min(old.size(), now.size()) && old[prefix] == now[prefix])
        ++prefix;
    std::size_t suffix = 0;
    while (suffix < std::min(old.size(), now.size()) - prefix &&
           old[old.size() - 1 - suffix] == now[now.size() - 1 - suffix]) ++suffix;
    const std::wstring_view defaultEnding = oldLines.endings.empty()
        ? L"\n" : oldLines.endings.front();

    std::wstring result;
    result.reserve(edited.size());
    for (std::size_t i = 0; i < now.size(); ++i) {
        result.append(now[i]);
        if (i == newLines.endings.size()) break;
        const auto oldIndex = i >= now.size() - suffix ? old.size() - (now.size() - i) : i;
        const bool corresponding = i < prefix || i >= now.size() - suffix ||
                                   now.size() == old.size();
        result.append(corresponding && oldIndex < oldLines.endings.size()
            ? oldLines.endings[oldIndex] : defaultEnding);
    }
    return result;
}

std::wstring explain(const SaveResult& result) {
    switch (result.status) {
        case SaveStatus::blocked:
            return L"Another process has locked the file. Your edits are still in the editor.";
        case SaveStatus::conflict:
            return L"The file changed on disk. Your edits are still in the editor.";
        case SaveStatus::recovery: {
            std::wstring message = L"Windows could not complete or restore the write. Your edits are still in the editor.";
            if (!result.recoveryFile.empty())
                message += L" Recovery copy in the note's folder: " + result.recoveryFile.filename().wstring();
            return message;
        }
        default: {
            wchar_t buffer[256]{};
            FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                           result.error, 0, buffer, static_cast<DWORD>(std::size(buffer)), nullptr);
            std::wstring message(buffer);
            while (!message.empty() && std::iswspace(message.back())) message.pop_back();
            return message + L" (Windows error " + std::to_wstring(result.error) +
                L"). Your edits are still in the editor.";
        }
    }
}
} // namespace

std::optional<FileStamp> fileStamp(const fs::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        return std::nullopt;
    return FileStamp{data.ftLastWriteTime, data.nFileSizeHigh, data.nFileSizeLow};
}

void DocumentSession::loaded(std::string bytes, std::wstring text, FileStamp stamp) {
    bytes_ = std::move(bytes);
    text_ = std::move(text);
    stamp_ = stamp;
    savedRevision_ = ++revision_;
    error_.clear();
    retries_ = 0;
    due_.reset();
}

bool DocumentSession::matchesDisk(const fs::path& path) const {
    try {
        return readBytes(path) == bytes_;
    } catch (const std::runtime_error&) {
        return false;
    }
}

void DocumentSession::edited(Tick now) {
    ++revision_;
    if (!due_ || retries_) deadline_ = now + 2000;
    due_ = std::min(now + 650, deadline_);
    retries_ = 0;
}

void DocumentSession::deferForGesture(Tick now) {
    if (due_ && *due_ <= now && !retries_ && now < deadline_)
        due_ = std::min(now + 150, deadline_);
}

DocumentSession::Outcome DocumentSession::flush(const fs::path& path, Tick now,
                                                const std::function<std::wstring()>& readBuffer) {
    if (!dirty()) return Outcome::unchanged;
    const auto revision = revision_;
    due_.reset();
    try {
        auto text = preserveEndings(text_, readBuffer());
        auto bytes = encode(text, bytes_.starts_with(utf8Bom));
        const bool write = bytes != bytes_;
        if (write) {
            const auto result = writeNote(path, bytes, bytes_);
            if (result.status != SaveStatus::saved) {
                if (result.status == SaveStatus::blocked && retries_ < 4) {
                    ++retries_;
                    due_ = now + 300;
                    error_ = L"File locked. Retrying save…";
                    return Outcome::retry;
                }
                error_ = L"Autosave failed. " + explain(result);
                return Outcome::failed;
            }
            stamp_ = fileStamp(path);
        }
        bytes_ = std::move(bytes);
        text_ = std::move(text);
        savedRevision_ = revision;
        retries_ = 0;
        error_.clear();
        return write ? Outcome::written : Outcome::unchanged;
    } catch (const std::runtime_error&) {
        error_ = L"Autosave failed. Your edits are still in the editor.";
        return Outcome::failed;
    }
}
