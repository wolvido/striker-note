#include "workspace.h"
#include "vault_access.h"
#include <mutex>
#include "vault_paths.h"

namespace fs = std::filesystem;

const wchar_t* Workspace::invalidTitle(std::wstring_view title, std::size_t extensionLength) {
    if (title.empty() || title.find_first_not_of(L" .") == title.npos)
        return L"Enter a note title.";
    if (title.back() == L'.' || title.back() == L' ')
        return L"A note title cannot end with a space or a period.";
    if (title.find_first_of(L"<>:\"/\\|?*") != title.npos ||
        std::ranges::any_of(title, [](wchar_t ch) { return ch < L' '; }))
        return L"A note title cannot contain < > : \" / \\ | ? * or control characters.";
    if (title.size() + extensionLength > 255) return L"The note title is too long.";
    auto device = title.substr(0, title.find(L'.'));
    while (!device.empty() && device.back() == L' ') device.remove_suffix(1);
    const auto equals = [](std::wstring_view value, std::wstring_view expected) {
        return CompareStringOrdinal(value.data(), static_cast<int>(value.size()),
                                    expected.data(), static_cast<int>(expected.size()), TRUE) == CSTR_EQUAL;
    };
    for (const auto reserved : {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"})
        if (equals(device, reserved)) return L"Windows reserves this file name.";
    if (device.size() == 4 && (equals(device.substr(0, 3), L"COM") || equals(device.substr(0, 3), L"LPT")) &&
        std::wstring_view(L"123456789¹²³").find(device.back()) != device.npos)
        return L"Windows reserves this file name.";
    return nullptr;
}

Document* Workspace::find(const fs::path& path) const {
    const auto key = path.lexically_normal();
    for (const auto& tab : tabs_)
        if (samePath(tab->path(), key)) return tab.get();
    return nullptr;
}

void Workspace::consumeBlank() {
    if (!blankSelected()) return;
    const auto blank = current_;
    current_ = nullptr;
    std::erase_if(tabs_, [blank](const auto& tab) { return tab.get() == blank; });
}

Document* Workspace::add(std::unique_ptr<Document> doc) {
    if (doc->path().empty()) return tabs_.emplace_back(std::move(doc)).get();
    if (auto* open = find(doc->path())) return open;
    // A reopened note becomes the target of older Back locations.
    for (auto* stack : {&history_,&future_}) for (auto& location : *stack)
        if (samePath(*location.file, doc->path())) location.file = doc->reference();
    if (blankSelected()) {
        const auto slot = std::ranges::find_if(tabs_, [&](const auto& tab) { return tab.get() == current_; });
        current_ = nullptr;
        *slot = std::move(doc);
        return slot->get();
    }
    return tabs_.emplace_back(std::move(doc)).get();
}

void Workspace::select(Document* target, bool focusNote) {
    current_ = target;
    if (focusNote) leaveSettings();
    if (!target || blankSelected()) return;
    const auto& doc = *target;
    std::erase_if(recent_, [&](const auto& ref) { return samePath(*ref, doc.path()); });
    recent_.insert(recent_.begin(), doc.reference());
    if (recent_.size() > 12) recent_.pop_back();
}

void Workspace::remember(const Location& from, bool jumped) {
    constexpr std::size_t limit = 256;
    if (!from.file || !current() || (!jumped && from.file == current_->reference())) return;
    future_.clear();
    history_.push_back(from);
    if (history_.size() > limit) history_.pop_front();
}

std::optional<Location> Workspace::previous(bool forward) const {
    const auto& stack=forward?future_:history_;
    if (stack.empty()) return std::nullopt;
    return stack.back();
}

void Workspace::navigated(Location from,bool forward) {
    (forward?future_:history_).pop_back();
    if (from.file && !from.file->empty()) (forward?history_:future_).push_back(std::move(from));
}

void Workspace::remove(std::size_t index) {
    tabs_.erase(tabs_.begin() + index);
}

void Workspace::reset() {
    current_ = nullptr;
    leaveSettings();
    recent_.clear();
    history_.clear();
    future_.clear();
    tabs_.clear();
}

std::wstring Workspace::rename(Document& doc, const std::wstring& title) {
    const auto extension = doc.path().extension().native();
    if (const auto* error = invalidTitle(title, extension.size())) return error;
    return relocate(doc.path(),doc.path().parent_path() / (title + extension));
}

void Workspace::forget(const fs::path& path) {
    for (auto stack:{&history_,&future_})
        std::erase_if(*stack,[&](const auto& entry){return withinPath(*entry.file,path);});
    std::erase_if(recent_,[&](const auto& file){return withinPath(*file,path);});
}

std::wstring Workspace::relocate(const fs::path& source,const fs::path& destination) {
    const auto from=source;
    if (from==destination) return {};
    if (!pathInVault(destination,from).empty()) return L"A folder cannot contain itself.";
    for (auto& tab:tabs_) {
        if (withinPath(tab->path(),from)) {
            if (tab->dirty() || tab->session.saving() || !tab->session.matchesDisk(tab->path()))
                return L"An open note has unsaved or external changes. Resolve them before moving it.";
        } else if (withinPath(tab->path(),destination)) return L"The destination is already open.";
    }
    {
        std::unique_lock moving(vaultHandles);
        if (!MoveFileExW(from.c_str(),destination.c_str(),0))
            return L"Cannot move or rename this item. Check for an existing name or a locked file. (Windows error "+
                std::to_wstring(GetLastError())+L")";
    }
    for (auto& tab:tabs_) if (withinPath(tab->path(),from))
        *tab->location_=relocated(tab->path(),from,destination);
    auto remap=[&](NoteRef& ref) {
        if (withinPath(*ref,from)) ref=std::make_shared<fs::path>(relocated(*ref,from,destination));
    };
    for (auto stack:{&history_,&future_}) for (auto& location:*stack) remap(location.file);
    for (auto& ref:recent_) remap(ref);
    return {};
}
