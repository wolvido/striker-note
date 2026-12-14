#include "updater.h"
#include "version.h"

#include <bcrypt.h>
#include <objbase.h>
#include <shellapi.h>
#include <winhttp.h>

#include <array>
#include <charconv>
#include <fstream>
#include <sstream>

namespace {
constexpr wchar_t releasePath[] = L"/wolvido/striker-note/releases/";
constexpr wchar_t installerName[] = L"StrikerNoteSetup.exe";
constexpr unsigned long maxDownload = 128 * 1024 * 1024;

struct InternetHandle {
    HINTERNET value;
    ~InternetHandle() { if (value) WinHttpCloseHandle(value); }
};

template<class Consume>
bool fetch(const std::wstring& path, std::stop_token stop, Consume consume) {
    const InternetHandle session{WinHttpOpen(L"Striker Note", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.value || !WinHttpSetTimeouts(session.value, 5000, 5000, 5000, 5000)) return false;
    const InternetHandle host{WinHttpConnect(session.value, L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!host.value || stop.stop_requested()) return false;
    const InternetHandle request{WinHttpOpenRequest(host.value, L"GET", path.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    if (!request.value || !WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY,
            &redirects, sizeof(redirects)) ||
        !WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr)) return false;
    DWORD status = 0, bytes = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &bytes, WINHTTP_NO_HEADER_INDEX) || status != 200)
        return false;
    const auto deadline = GetTickCount64() + 120000;
    std::array<unsigned char, 65536> buffer;
    while (!stop.stop_requested() && GetTickCount64() < deadline) {
        DWORD count = 0;
        if (!WinHttpReadData(request.value, buffer.data(), static_cast<DWORD>(buffer.size()), &count)) return false;
        if (!count) return true;
        if (!consume(buffer.data(), count)) return false;
    }
    return false;
}

std::optional<std::array<unsigned, 3>> parseVersion(std::string_view text) {
    std::array<unsigned, 3> parts{};
    for (auto& part : parts) {
        if (text.empty() || (text.size() > 1 && text[0] == '0' && text[1] != '.')) return {};
        const auto end = text.data() + text.size();
        const auto [next, error] = std::from_chars(text.data(), end, part);
        if (error != std::errc{} || part > 65535) return {};
        if (&part == &parts.back()) {
            if (next != end) return {};
        } else {
            if (next == end || *next != '.') return {};
            text.remove_prefix(static_cast<std::size_t>(next - text.data()) + 1);
        }
    }
    return parts;
}

std::optional<UpdateRelease> checkRelease(std::stop_token stop) {
    std::string manifest;
    if (!fetch(std::wstring(releasePath) + L"latest/download/StrikerNote-update.txt", stop,
        [&](const unsigned char* data, DWORD count) {
            if (manifest.size() + count > 512) return false;
            manifest.append(reinterpret_cast<const char*>(data), count);
            return true;
        })) return {};
    std::istringstream fields(manifest);
    std::string version, hash, sizeText, extra;
    if (!(fields >> version >> hash >> sizeText) || fields >> extra ||
        hash.size() != 64 || hash.find_first_not_of("0123456789abcdef") != hash.npos ||
        !parseVersion(version)) return {};
    unsigned long size = 0;
    const auto end = sizeText.data() + sizeText.size();
    const auto [next, error] = std::from_chars(sizeText.data(), end, size);
    if (error != std::errc{} || next != end || size == 0 || size > maxDownload) return {};
    return UpdateRelease{std::wstring(version.begin(), version.end()), std::move(hash), size};
}

struct Sha256 {
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    ~Sha256() {
        if (hash) BCryptDestroyHash(hash);
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    }
    bool open() {
        return BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
            BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0;
    }
    std::string finish() const {
        std::array<unsigned char, 32> digest{};
        if (BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) != 0) return {};
        std::string hex;
        for (const auto byte : digest) {
            constexpr std::string_view digits = "0123456789abcdef";
            hex += digits[byte >> 4];
            hex += digits[byte & 15];
        }
        return hex;
    }
};

std::filesystem::path downloadFolder() {
    wchar_t temp[MAX_PATH + 1]{}, name[40]{};
    GUID id{};
    if (const auto length = GetTempPathW(static_cast<DWORD>(std::size(temp)), temp);
        !length || length >= std::size(temp) || FAILED(CoCreateGuid(&id)) ||
        !StringFromGUID2(id, name, static_cast<int>(std::size(name)))) return {};
    auto folder = std::filesystem::path(temp) / (std::wstring(L"StrikerNote-Update-") + name);
    return CreateDirectoryW(folder.c_str(), nullptr) ? folder : std::filesystem::path{};
}

bool downloadRelease(const UpdateRelease& release, const std::filesystem::path& file,
                     std::atomic<int>& progress, std::stop_token stop) {
    Sha256 checksum;
    std::ofstream output(file, std::ios::binary);
    if (!output || !checksum.open()) return false;
    unsigned long total = 0;
    const auto path = releasePath + (L"download/v" + release.version + L"/" + installerName);
    const bool received = fetch(path, stop, [&](unsigned char* data, DWORD count) {
        if (count > release.size - total || BCryptHashData(checksum.hash, data, count, 0) != 0)
            return false;
        output.write(reinterpret_cast<const char*>(data), count);
        total += count;
        progress = static_cast<int>(100ULL * total / release.size);
        return static_cast<bool>(output);
    });
    output.close();
    return received && output && total == release.size && checksum.finish() == release.sha256;
}
}

Updater::~Updater() {
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
    clearInstaller();
}

void Updater::clearInstaller() {
    if (installer_.empty()) return;
    DeleteFileW(installer_.c_str());
    RemoveDirectoryW(installer_.parent_path().c_str());
    installer_.clear();
}

void Updater::check(HWND window, UINT message) {
    if (busy()) return;
    clearInstaller();
    state = State::checking;
    worker_ = std::jthread([this, window, message](std::stop_token stop) {
        try { checked_ = checkRelease(stop); } catch (const std::exception&) { checked_.reset(); }
        PostMessageW(window, message, checked_.has_value(), 0);
    });
}

void Updater::download(HWND window, UINT message) {
    if (busy() || !release) return;
    clearInstaller();
    progress = 0;
    state = State::downloading;
    worker_ = std::jthread([this, window, message, selected = *release](std::stop_token stop) {
        bool success = false;
        try {
            if (const auto folder = downloadFolder(); !folder.empty()) {
                installer_ = folder / installerName;
                success = downloadRelease(selected, installer_, progress, stop);
            }
        } catch (const std::exception&) {}
        if (!success) clearInstaller();
        PostMessageW(window, message, success, 0);
    });
}

void Updater::finish() {
    if (worker_.joinable()) worker_.join();
    if (state == State::downloading) {
        state = installer_.empty() ? State::downloadFailed : State::ready;
        return;
    }
    if (state != State::checking) return;
    if (!checked_) {
        state = State::checkFailed;
        return;
    }
    const auto ascii = [](std::wstring_view value) { return std::string(value.begin(), value.end()); };
    if (parseVersion(ascii(checked_->version)) > parseVersion(ascii(appVersion))) {
        release = std::move(checked_);
        state = State::available;
    } else {
        release.reset();
        state = State::current;
    }
}

bool Updater::launch(HWND owner) {
    if (state != State::ready || installer_.empty()) return false;
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    request.hwnd = owner;
    request.lpVerb = L"open";
    request.lpFile = installer_.c_str();
    request.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&request)) return false;
    installer_.clear();
    return true;
}
