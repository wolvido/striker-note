#include "document_session.h"

#include <algorithm>
#include <chrono>
#include <cassert>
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

void DocumentSession::loaded(std::string bytes, std::wstring text, FileStamp stamp) {
    assert(!saving());
    baseline_ = std::make_shared<Baseline>(Baseline{std::move(bytes), std::move(text)});
    stamp_ = stamp;
    savedRevision_ = ++revision_;
    error_.clear();
    retries_ = 0;
    due_.reset();
}

bool DocumentSession::matchesDisk(const fs::path& path) const {
    try {
        return readBytes(path) == baseline_->bytes;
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

// One job per document at a time. No HWND is dereferenced by the worker,
// and the completion message carries no pointers into a possibly closed tab.
struct DocumentSession::Work {
    fs::path path;
    std::shared_ptr<const Baseline> original;
    std::shared_ptr<const std::wstring> snapshot;
    std::optional<FileStamp> stamp;
    HWND notify;
    UINT message;
    std::promise<Result> completion;

    Result write() const {
        auto next = std::make_shared<Baseline>();
        next->text = preserveEndings(original->text, *snapshot);
        next->bytes = encode(next->text, original->bytes.starts_with(utf8Bom));
        if (next->bytes == original->bytes) return {original, stamp, {SaveStatus::saved}};
        const auto result = writeNote(path, next->bytes, original->bytes);
        if (result.status != SaveStatus::saved) return {nullptr, {}, result};
        return {std::move(next), fileStamp(path), result};
    }

    static void CALLBACK run(PTP_CALLBACK_INSTANCE, void* context) noexcept {
        std::unique_ptr<Work> work(static_cast<Work*>(context));
        try {
            work->completion.set_value(work->write());
        } catch (...) {
            work->completion.set_exception(std::current_exception());
        }
        if (work->notify) PostMessageW(work->notify, work->message, 0, 0);
    }
};

void DocumentSession::startSave(const fs::path& path, std::shared_ptr<const std::wstring> text,
                                HWND notify, UINT message) {
    if (!dirty()) return;
    if (saving()) {
        // A manual save of a newer edit should follow the active write immediately.
        if (writingRevision_ != revision_) due_ = 0;
        return;
    }
    due_.reset();
    auto work = std::make_unique<Work>(Work{path, baseline_, std::move(text), stamp_, notify, message, {}});
    auto pending = work->completion.get_future();
    auto* job = work.release();
    if (!TrySubmitThreadpoolCallback(Work::run, job, nullptr)) {
        delete job;
        error_ = L"Windows could not start the save. Your edits are still in the editor.";
        return;
    }
    writingRevision_ = revision_;
    pending_ = std::move(pending);
}

std::optional<DocumentSession::Outcome> DocumentSession::finishSave(Tick now, bool wait) {
    if (!saving() || (!wait && pending_.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
        return {};
    try {
        auto result = pending_.get();
        if (result.write.status == SaveStatus::blocked && retries_ < 4) {
            ++retries_;
            due_ = now + 300;
            error_ = L"File locked. Retrying save…";
            return Outcome::retry;
        }
        if (!result.baseline) {
            error_ = L"Autosave failed. " + explain(result.write);
            return Outcome::failed;
        }
        const bool written = baseline_ != result.baseline;
        baseline_ = std::move(result.baseline);
        stamp_ = result.stamp;
        savedRevision_ = writingRevision_;
        retries_ = 0;
        error_.clear();
        return written ? Outcome::written : Outcome::unchanged;
    } catch (const std::exception&) {
        error_ = L"Autosave failed. Your edits are still in the editor.";
        return Outcome::failed;
    }
}
