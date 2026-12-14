#include "vault_links.h"

#include <algorithm>
#include <string_view>

namespace fs = std::filesystem;

namespace {
bool equals(std::wstring_view left, std::wstring_view right) {
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
                                right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool inside(const fs::path& root, const fs::path& file) {
    auto child = file.begin();
    for (const auto& part : root) {
        if (child == file.end() || !equals(part.native(), child->native())) return false;
        ++child;
    }
    return child != file.end();
}

bool endsWithPath(const fs::path& file, const fs::path& target) {
    const auto& path = file.native();
    const auto& suffix = target.native();
    if (path.size() < suffix.size()) return false;
    const auto offset = path.size() - suffix.size();
    return (offset == 0 || path[offset - 1] == fs::path::preferred_separator) &&
           equals(std::wstring_view(path).substr(offset), suffix);
}

std::optional<fs::path> safeFile(const fs::path& vault, const fs::path& canonicalVault,
                                 const fs::path& candidate) {
    if (!inside(vault, candidate)) return std::nullopt;
    std::error_code error;
    if (!fs::is_regular_file(candidate, error)) return std::nullopt;
    const auto canonical = fs::canonical(candidate, error);
    if (error || !inside(canonicalVault, canonical)) return std::nullopt;
    return candidate;
}

ResolvedLink resolve(const fs::path& root, const fs::path& source,
                     const WikiTarget& link, std::stop_token stop) {
    const auto found = [&link](fs::path path) {
        return ResolvedLink{LinkStatus::found, std::move(path), link.heading};
    };
    if (link.file.empty()) return found(source);

    auto spelling = link.file;
    std::ranges::replace(spelling, L'/', L'\\');
    const bool vaultAbsolute = spelling.starts_with(L"\\") && !spelling.starts_with(L"\\\\");
    if (vaultAbsolute) spelling.erase(0, 1);
    fs::path target(spelling);

    if (target.empty() || target.has_root_path() || target.filename().empty() ||
        spelling.find_first_of(L":<>?*\"") != spelling.npos)
        return {LinkStatus::invalid, {}, {}};

    const bool relative = spelling.starts_with(L".\\") || spelling.starts_with(L"..\\");
    const bool bareName = !target.has_parent_path();
    if (!equals(target.extension().native(), L".md")) target += L".md";
    target = target.lexically_normal();
    if (!relative && target.begin()->native() == L"..") return {LinkStatus::invalid, {}, {}};

    std::error_code error;
    const auto canonicalVault = fs::canonical(root, error);
    if (error || stop.stop_requested()) return {};
    const auto tryPath = [&](const fs::path& base) {
        return safeFile(root, canonicalVault, (base / target).lexically_normal());
    };

    // An explicitly relative link is anchored to the current note's folder.
    if (relative) {
        if (const auto path = tryPath(source.parent_path())) return found(*path);
        return {};
    }
    if (bareName && !vaultAbsolute) {
        if (const auto path = tryPath(source.parent_path())) return found(*path);
    } else {
        if (const auto path = tryPath(root)) return found(*path);
        if (vaultAbsolute) return {};
    }

    std::optional<fs::path> match;
    fs::recursive_directory_iterator entry(root, fs::directory_options::skip_permission_denied, error);
    const fs::recursive_directory_iterator end;
    while (!error && entry != end && !stop.stop_requested()) {
        const auto& path = entry->path();
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            ((attributes & FILE_ATTRIBUTE_DIRECTORY) && path.filename().native().starts_with(L"."))) {
            entry.disable_recursion_pending();
        } else if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) && endsWithPath(path, target)) {
            if (match) return {LinkStatus::ambiguous, {}, {}};
            match = path;
        }
        entry.increment(error);
    }
    if (!error && match && !stop.stop_requested()) return found(std::move(*match));
    return {};
}
} // namespace

VaultLinks::~VaultLinks() {
    cancel();
}

void VaultLinks::request(HWND window, UINT message, const fs::path& root,
                         const fs::path& source, WikiTarget target) {
    {
        std::lock_guard lock(mutex_);
        inFlight_.request_stop();
        request_ = Request{window, message, root, source, std::move(target)};
        result_.reset();
        if (!worker_.joinable())
            worker_ = std::jthread([this](std::stop_token stop) { run(stop); });
    }
    pending_.notify_one();
}

void VaultLinks::cancel() {
    std::lock_guard lock(mutex_);
    inFlight_.request_stop();
    request_.reset();
    result_.reset();
}

std::optional<ResolvedLink> VaultLinks::takeResult() {
    std::lock_guard lock(mutex_);
    auto result = std::move(result_);
    result_.reset();
    return result;
}

void VaultLinks::run(std::stop_token stop) {
    while (!stop.stop_requested()) {
        std::unique_lock lock(mutex_);
        if (!pending_.wait(lock, stop, [this] { return request_.has_value(); })) break;
        auto request = std::move(*request_);
        request_.reset();
        inFlight_ = std::stop_source{};
        const auto lookup = inFlight_.get_token();
        lock.unlock();
        ResolvedLink result;
        try {
            result = resolve(request.root, request.source, request.target, lookup);
        } catch (const fs::filesystem_error&) {
            result.status = LinkStatus::invalid;
        }
        lock.lock();
        if (lookup.stop_requested() || stop.stop_requested()) continue;
        result_ = std::move(result);
        PostMessageW(request.window, request.message, 0, 0);
    }
}
