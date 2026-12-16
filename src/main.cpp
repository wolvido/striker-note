#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <richedit.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <uxtheme.h>

#include "navigation.h"
#include "directory_loader.h"
#include "note_io.h"
#include "editor_view.h"
#include "preview.h"
#include "search_panel.h"
#include "tabs.h"
#include "ui.h"
#include "updater.h"
#include "version.h"
#include "vault_tree_view.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {
constexpr wchar_t windowClass[] = L"StrikerNote.Main";
constexpr wchar_t settingsKey[] = L"Software\\Striker Note";
constexpr UINT openVaultId = 101;
constexpr UINT saveId = 102;
constexpr UINT previewId = 103;
constexpr UINT backId = 104;
constexpr UINT followLinkId = 105;
constexpr UINT themeId = 106;
constexpr UINT closeTabId = 107;
constexpr UINT nextTabId = 108;
constexpr UINT prevTabId = 109;
constexpr UINT sidebarId = 110;
constexpr UINT minimizeId = 111;
constexpr UINT maximizeId = 112;
constexpr UINT closeWindowId = 113;
constexpr UINT openNoteId = 114;
constexpr UINT titleId = 115;
constexpr UINT feedbackId = 116;
constexpr UINT searchId = 117;
constexpr UINT findId = 118;
constexpr UINT findPreviousId = 119;
constexpr UINT findNextId = 120;
constexpr UINT findCloseId = 121;
constexpr UINT settingsId = 122;
constexpr UINT updateCheckId = 123;
constexpr UINT updateInstallId = 124;
constexpr UINT updateAutoId = 125;
constexpr UINT switchVaultId = 126;
constexpr UINT treeSurfaceId = 127;
constexpr UINT appIconId = 201;
constexpr UINT_PTR refreshTimer = 1;
constexpr UINT_PTR frameTimer = 3;
constexpr UINT_PTR autosaveTimer = 4;
constexpr UINT_PTR updateTimer = 5;
constexpr UINT_PTR updateProgressTimer = 6;
constexpr int sidebarMinimum = 190;
constexpr int sidebarMaximum = 480;
constexpr UINT linkMessage = WM_APP + 2;
constexpr UINT scrollLayoutMessage = WM_APP + 5;
constexpr UINT searchMessage = WM_APP + 6;
constexpr UINT updateMessage = WM_APP + 7;
constexpr UINT directoryMessage = WM_APP + 8;
constexpr ULONG_PTR openPathRequest = 1;
constexpr DWORD launchPathLimit = 32768;

std::wstring instanceName() {
    std::wstring path(launchPathLimit, L'\0');
    const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return {};
    path.resize(length);
    CharUpperBuffW(path.data(), length);
    std::uint64_t hash = 14695981039346656037ull;
    for (const auto character : path) {
        hash ^= character;
        hash *= 1099511628211ull;
    }
    return L"Local\\Wolvido.StrikerNote." + std::to_wstring(hash);
}

struct InstanceLock {
    HANDLE handle;
    bool owns{};

    ~InstanceLock() {
        if (owns) ReleaseMutex(handle);
        if (handle) CloseHandle(handle);
    }
};

HWND runningWindow(const std::wstring& name) {
    for (HWND candidate = nullptr; (candidate = FindWindowExW(nullptr, candidate, windowClass, nullptr));)
        if (GetPropW(candidate, name.c_str())) return candidate;
    return nullptr;
}

bool forwardLaunch(HWND target, const fs::path& path) {
    if (path.native().size() >= launchPathLimit) return false;
    DWORD owner{};
    GetWindowThreadProcessId(target, &owner);
    if (!owner) return false;
    AllowSetForegroundWindow(owner);
    COPYDATASTRUCT request{openPathRequest,
        static_cast<DWORD>((path.native().size() + 1) * sizeof(wchar_t)),
        const_cast<wchar_t*>(path.c_str())};
    DWORD_PTR accepted{};
    return SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&request),
                               SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 3000, &accepted) && accepted;
}

std::wstring getSetting(const wchar_t* name) {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, settingsKey, name, RRF_RT_REG_SZ, nullptr,
                     nullptr, &bytes) != ERROR_SUCCESS) return {};
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, settingsKey, name, RRF_RT_REG_SZ, nullptr,
                     value.data(), &bytes) != ERROR_SUCCESS) return {};
    value.resize(wcslen(value.c_str()));
    return value;
}

void setSetting(const wchar_t* name, const std::wstring& value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, settingsKey, name, REG_SZ, value.c_str(),
                    static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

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

struct FileStamp {
    FILETIME time{};
    DWORD sizeHigh{};
    DWORD sizeLow{};

    bool operator==(const FileStamp& rhs) const {
        return CompareFileTime(&time, &rhs.time) == 0 &&
               sizeHigh == rhs.sizeHigh && sizeLow == rhs.sizeLow;
    }
};

std::optional<FileStamp> fileStamp(const fs::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        return std::nullopt;
    return FileStamp{data.ftLastWriteTime, data.nFileSizeHigh, data.nFileSizeLow};
}

bool isMarkdown(const fs::path& path) {
    return _wcsicmp(path.extension().c_str(), L".md") == 0;
}

bool samePath(const fs::path& left, const fs::path& right) {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

fs::path pathInVault(const fs::path& file, const fs::path& vault) {
    if (vault.empty() || file.empty()) return {};
    auto part = file.begin();
    for (const auto& parent : vault) {
        if (part == file.end() || !samePath(*part, parent)) return {};
        ++part;
    }
    fs::path relative;
    for (; part != file.end(); ++part) relative /= *part;
    return relative;
}

const wchar_t* invalidTitle(std::wstring_view title, std::size_t extensionLength) {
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

LRESULT CALLBACK editorProc(HWND editor, UINT message, WPARAM wParam, LPARAM lParam,
                            UINT_PTR, DWORD_PTR data);
LRESULT CALLBACK treeProc(HWND sender, UINT message, WPARAM wParam, LPARAM lParam,
                          UINT_PTR, DWORD_PTR data);
LRESULT CALLBACK titleProc(HWND title, UINT message, WPARAM wParam, LPARAM lParam,
                           UINT_PTR, DWORD_PTR data);

class App;

struct Document {
    HWND editor{};
    fs::path path;
    std::string originalBytes;
    std::wstring originalText;
    std::wstring saveError;
    std::optional<FileStamp> stamp;
    MarkdownPreview preview;
    EditorView view;
    bool settingText = false;
    bool savePending = false;
    unsigned saveRetries = 0;

    ~Document() {
        if (editor) DestroyWindow(editor);
    }

    bool dirty() const {
        return !settingText && SendMessageW(editor, EM_GETMODIFY, 0, 0) != 0;
    }
};

class App {
public:
    HWND window{};
    const wchar_t* launchProperty{};
    HWND tree{};
    HWND treeSurface{};
    HWND vaultName{};
    HWND emptyState{};
    HWND status{};
    HWND openButton{};
    HWND searchButton{};
    HWND findInput{}, findPrevious{}, findNext{}, findClose{}, findStatus{};
    HWND settingsButton{}, settingsTitle{}, settingsVersion{}, updateCheck{}, updateInstall{},
        updateAuto{}, updateStatus{}, updateProgress{};
    HWND title{};
    HWND feedback{};
    HWND previewButton{};
    HWND themeButton{};
    HWND sidebarButton{};
    HWND minimizeButton{};
    HWND maximizeButton{};
    HWND closeWindowButton{};
    HINSTANCE instance{};
    HFONT uiFont{};
    HFONT headingFont{};
    HFONT editorFont{};
    HFONT titleFont{};
    fs::path root;
    struct TreeEntry {
        fs::path path;
        HTREEITEM item;
        std::wstring label;
        bool folder;
        bool loading = false;
        bool requested = false;
    };
    DirectoryLoader directories;
    std::optional<DirectoryLoader::Listing> inserting;
    std::vector<std::pair<fs::path, fs::path>> pendingRenames;
    unsigned scans = 0;
    std::vector<TreeEntry> treeEntries;
    struct Location {
        fs::path file;
        CHARRANGE selection;
        POINT scroll;
    };
    std::vector<Location> history;
    TabStrip tabStrip;
    SidebarSplitter splitter;
    SidebarLayout sidebar;
    std::optional<double> thumbGrab;
    VaultTreeView treeView;
    ScrollRail editorRail;
    WheelScroll wheel;
    HANDLE frameClock{};
    bool frameClockArmed = false;
    SidebarLayout::Time nextFrame{};
    SidebarLayout::Clock::duration framePeriod{};
    bool frameTimerArmed = false;
    std::vector<std::unique_ptr<Document>> tabs;
    Document* current{};
    VaultLinks links;
    SearchPanel searchPanel;
    Updater updater;
    bool settingsOpen = false;
    bool settingsSelected = false;
    bool automaticUpdates = getSetting(L"AutomaticUpdates") != L"off";
    VaultSearch searchIndex;
    std::vector<fs::path> recent;
    std::wstring sentSearch;
    unsigned searchGeneration = 0;
    bool finding = false;
    std::vector<std::pair<long, long>> findMatches;
    int findCurrent = -1;
    std::deque<fs::path> launchRequests;
    bool livePreview = getSetting(L"EditorMode") != L"source";
    bool sidebarVisible = true;
    int sidebarWidth = 242;
    std::optional<int> pendingSidebarWidth;
    bool draggingSidebar = false;
    bool scrollLayoutQueued = false;
    ULONGLONG autosaveDeadline = 0;
    std::wstring titleError;
    bool feedbackVisible = false;
    bool feedbackError = false;

    ~App() {
        if (frameClock) CloseHandle(frameClock);
        for (auto font : {uiFont, headingFont, editorFont, titleFont}) {
            if (font) DeleteObject(font);
        }
    }

    HWND editor() const { return current ? current->editor : nullptr; }
    HWND editorView() const { return current ? current->view.window() : nullptr; }

    const fs::path& note() const {
        static const fs::path empty;
        return current ? current->path : empty;
    }

    HWND control(const wchar_t* name, const wchar_t* text, DWORD style, UINT id = 0) const {
        return CreateWindowExW(0, name, text, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | style,
                               0, 0, 0, 0, window,
                               reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), instance, nullptr);
    }

    bool createControls() {
        ui::setDark(getSetting(L"Theme") == L"dark");
        const auto savedWidth = getSetting(L"SidebarWidth");
        if (!savedWidth.empty()) {
            wchar_t* end = nullptr;
            const auto value = wcstol(savedWidth.c_str(), &end, 10);
            if (!*end && value >= 154 && value <= sidebarMaximum)
                sidebarWidth = static_cast<int>(std::max<long>(value, sidebarMinimum));
        }
        openButton = control(L"BUTTON", L"Open vault", WS_TABSTOP | BS_OWNERDRAW, openVaultId);
        searchButton = control(L"BUTTON", L"Find a note (Ctrl+P)", WS_TABSTOP | BS_OWNERDRAW, searchId);
        settingsButton = control(L"BUTTON", L"Settings", WS_TABSTOP | BS_OWNERDRAW, settingsId);
        settingsTitle = control(L"STATIC", L"Updates", SS_NOPREFIX);
        settingsVersion = control(L"STATIC", (std::wstring(L"Striker Note ") + appVersion).c_str(), SS_NOPREFIX);
        updateAuto = control(L"BUTTON", L"Automatically check for updates once a day", WS_TABSTOP | BS_AUTOCHECKBOX, updateAutoId);
        updateCheck = control(L"BUTTON", L"Check for updates", WS_TABSTOP | BS_OWNERDRAW, updateCheckId);
        updateInstall = control(L"BUTTON", L"Download update", WS_TABSTOP | BS_OWNERDRAW, updateInstallId);
        updateStatus = control(L"STATIC", L"", SS_NOPREFIX);
        updateProgress = control(PROGRESS_CLASSW, L"", PBS_SMOOTH);
        for (const auto child : {settingsTitle, settingsVersion, updateAuto, updateCheck,
                                updateInstall, updateStatus, updateProgress})
            ShowWindow(child, SW_HIDE);
        SendMessageW(updateAuto, BM_SETCHECK, automaticUpdates ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(updateProgress, PBM_SETRANGE32, 0, 100);
        findInput = control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, findId);
        findPrevious = control(L"BUTTON", L"Previous match (Shift+Enter)", WS_TABSTOP | BS_OWNERDRAW, findPreviousId);
        findNext = control(L"BUTTON", L"Next match (Enter)", WS_TABSTOP | BS_OWNERDRAW, findNextId);
        findClose = control(L"BUTTON", L"Close Find (Esc)", WS_TABSTOP | BS_OWNERDRAW, findCloseId);
        findStatus = control(L"STATIC", L"", SS_CENTER | SS_CENTERIMAGE | SS_ENDELLIPSIS);
        for (auto child : {findInput, findPrevious, findNext, findClose, findStatus}) ShowWindow(child, SW_HIDE);
        SendMessageW(findInput, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Find in this note…"));
        SendMessageW(findInput, EM_SETLIMITTEXT, 512, 0);
        title = control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, titleId);
        feedback = control(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, feedbackId);
        ShowWindow(feedback, SW_HIDE);
        previewButton = control(L"BUTTON", L"", WS_TABSTOP | BS_OWNERDRAW, previewId);
        themeButton = control(L"BUTTON", L"", WS_TABSTOP | BS_OWNERDRAW, themeId);
        sidebarButton = control(L"BUTTON", L"Hide file sidebar", WS_TABSTOP | BS_OWNERDRAW, sidebarId);
        minimizeButton = control(L"BUTTON", L"Minimize", BS_OWNERDRAW, minimizeId);
        maximizeButton = control(L"BUTTON", L"Maximize", BS_OWNERDRAW, maximizeId);
        closeWindowButton = control(L"BUTTON", L"Close window", BS_OWNERDRAW, closeWindowId);
        vaultName = control(L"BUTTON", L"Switch vault", WS_TABSTOP | BS_OWNERDRAW, switchVaultId);
        // Keep the native hierarchy and keyboard focus behind a separate Direct2D
        // surface. TreeView scrolls its own pixels during expansion outside WM_PAINT.
        treeSurface = control(L"STATIC", L"", SS_NOTIFY, treeSurfaceId);
        tree = CreateWindowExW(0, WC_TREEVIEWW, L"Vault files", WS_CHILD | WS_VISIBLE |
            WS_TABSTOP | WS_CLIPSIBLINGS | TVS_HASBUTTONS | TVS_LINESATROOT |
            TVS_FULLROWSELECT | TVS_SHOWSELALWAYS | TVS_NOSCROLL | TVS_NOTOOLTIPS,
            0, 0, 0, 0, window, nullptr, instance, nullptr);
        emptyState = control(L"STATIC", L"", SS_CENTER | SS_CENTERIMAGE | SS_ENDELLIPSIS);
        status = control(L"STATIC", L"", SS_LEFTNOWORDWRAP | SS_CENTERIMAGE | SS_PATHELLIPSIS);
        if (!openButton || !title || !feedback || !previewButton || !themeButton || !sidebarButton ||
            !minimizeButton || !maximizeButton || !closeWindowButton || !vaultName ||
            !emptyState || !treeSurface || !tree || !status || !searchButton || !findInput ||
            !findPrevious || !findNext || !findClose || !findStatus || !settingsButton ||
            !settingsTitle || !settingsVersion || !updateCheck || !updateInstall || !updateAuto ||
            !updateStatus || !updateProgress)
            return false;
        if (!searchPanel.attach(window, instance, [this](std::wstring query) { requestSearch(std::move(query)); },
                [this](SearchHit hit) { openSearchHit(hit); }, [this] { closeSearch(); }))
            return false;
        if (!tabStrip.attach(window, instance, [this](std::size_t index, bool close) {
                if (settingsOpen && index == tabs.size()) {
                    if (close) closeSettings();
                    else showSettings();
                } else if (close) closeTab(index);
                else if (index < tabs.size()) visit(tabs[index]->path);
            }, [this] { chooseNote(); }))
            return false;
        if (!treeView.initialize() ||
            !splitter.attach(window, instance, [this](int x, bool commit) { resizeSidebar(x, commit); }) ||
            !editorRail.attach(window, instance) ||
            !SetWindowSubclass(treeSurface, treeProc, 1, reinterpret_cast<DWORD_PTR>(this)) ||
            !SetWindowSubclass(tree, treeProc, 1, reinterpret_cast<DWORD_PTR>(this)) ||
            !SetWindowSubclass(title, titleProc, 1, reinterpret_cast<DWORD_PTR>(this)))
            return false;
        setFonts();
        applyTheme(false);
        update();
        SetTimer(window, refreshTimer, 1000, nullptr);
        SetTimer(window, updateTimer, 60000, nullptr);
        syncUpdateControls();
        return true;
    }

    bool createEditor(Document& doc) {
        doc.editor = CreateWindowExW(0, MSFTEDIT_CLASS, L"", WS_CHILD | ES_MULTILINE |
                                    ES_AUTOVSCROLL | ES_WANTRETURN,
                                    0, 0, 800, 600, window, nullptr, instance, nullptr);
        if (!doc.editor ||
            !SetWindowSubclass(doc.editor, editorProc, 1, reinterpret_cast<DWORD_PTR>(&doc)))
            return false;
        doc.preview.attach(doc.editor);
        RevokeDragDrop(doc.editor);
        SendMessageW(doc.editor, EM_EXLIMITTEXT, 0, std::numeric_limits<int>::max() - 1);
        SendMessageW(doc.editor, EM_SETEVENTMASK, 0, ENM_CHANGE | ENM_SELCHANGE);
        if (!doc.view.attach(window, doc.editor, instance, doc.preview,
                [this, &doc](WPARAM input) { return current == &doc && scrollWheel(input); },
                [this, &doc] { if (current == &doc) stopWheel(); },
                [this, &doc](long position) { return current == &doc && followAt(position); },
                [this, &doc] { if (current == &doc) queueScrollbars(); }))
            return false;
        return true;
    }

    void setFonts() {
        const auto dpi = GetDpiForWindow(window);
        const auto makeFont = [dpi](int points, int weight, const wchar_t* face) {
            return CreateFontW(-MulDiv(points, dpi, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
        };
        const auto oldUi = uiFont;
        const auto oldHeading = headingFont;
        const auto oldEditor = editorFont;
        const auto oldTitle = titleFont;
        uiFont = makeFont(10, FW_NORMAL, L"Segoe UI");
        headingFont = makeFont(11, FW_SEMIBOLD, L"Segoe UI");
        editorFont = makeFont(13, FW_NORMAL, L"Segoe UI");
        titleFont = makeFont(29, FW_BOLD, L"Segoe UI");
        for (auto control : {openButton, previewButton, themeButton, tree, status, findInput, findStatus,
                             settingsVersion, updateAuto, updateStatus})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont), TRUE);
        tabStrip.setFont(uiFont);
        SendMessageW(vaultName, WM_SETFONT, reinterpret_cast<WPARAM>(headingFont), TRUE);
        SendMessageW(emptyState, WM_SETFONT, reinterpret_cast<WPARAM>(editorFont), TRUE);
        SendMessageW(title, WM_SETFONT, reinterpret_cast<WPARAM>(titleFont), TRUE);
        SendMessageW(settingsTitle, WM_SETFONT, reinterpret_cast<WPARAM>(titleFont), TRUE);
        SendMessageW(feedback, WM_SETFONT, reinterpret_cast<WPARAM>(headingFont), TRUE);
        SendMessageW(title, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        TreeView_SetItemHeight(tree, MulDiv(31, dpi, 96));
        TreeView_SetIndent(tree, MulDiv(20, dpi, 96));
        for (auto font : {oldUi, oldHeading, oldEditor, oldTitle}) if (font) DeleteObject(font);
    }

    struct Workspace {
        RECT area{};
        UINT dpi{};
        int sidebar{};
        int toolbar{};
        int footer{};
        int line{};

        int px(int dip) const { return MulDiv(dip, dpi, 96); }
    };

    Workspace workspace() const {
        RECT area{};
        GetClientRect(window, &area);
        const auto dpi = GetDpiForWindow(window);
        const auto minimum = MulDiv(sidebarMinimum, dpi, 96);
        const auto limit = std::max(minimum, std::min(MulDiv(sidebarMaximum, dpi, 96),
                             static_cast<int>(area.right) - MulDiv(366, dpi, 96)));
        const auto side = sidebarVisible ? std::clamp(MulDiv(sidebarWidth, dpi, 96), minimum, limit) : 0;
        return {area, dpi, side, MulDiv(48, dpi, 96), MulDiv(34, dpi, 96),
                std::max(1, MulDiv(1, dpi, 96))};
    }

    RECT findBounds(const Workspace& view) const {
        const int right = view.area.right - view.px(EditorView::sideInset);
        const int left = std::max(view.sidebar + view.line + view.px(12), right - view.px(370));
        const int top = view.toolbar + view.line;
        return {left, top + view.px(2), right, top + view.px(32)};
    }

    void layout(std::optional<int> previousSidebar = {}) {
        if (!draggingSidebar && wheel.active()) stopWheel();
        const auto view = workspace();
        const auto px = [&view](int dip) { return view.px(dip); };
        const int width = view.area.right;
        const int height = view.area.bottom;
        const int left = view.sidebar ? view.sidebar + view.line : view.line;
        const int top = view.toolbar + view.line;
        const int bodyWidth = std::max(0, width - left);
        const int bodyHeight = std::max(0, height - top - view.footer - view.line);
        const int captionWidth = px(36);
        const int captionLeft = width - px(5) - captionWidth * 3;
        const int tabLeft = view.sidebar ? left + px(3) : px(126);
        const int footer = height - view.footer;
        const int previewX = width - px(105);
        const int themeX = view.sidebar ? view.sidebar - px(42) : previewX - px(36);
        const int settingsX = themeX - px(32);
        const int treeWidth = std::max(0, view.sidebar - px(20));
        const int treeHeight = std::max(0, footer - top - px(8));
        const int railWidth = GetSystemMetricsForDpi(SM_CXVSCROLL, view.dpi);
        const int viewportWidth = std::max(0, treeWidth - railWidth - 1);
        // Move the sibling controls as one layout. Copying their previous pixels
        // during a drag can leave the old divider and scrollbar behind.
        auto positions = BeginDeferWindowPos(30);
        if (!positions) return;
        // During a sidebar gesture the rest of the chrome is already valid.
        // Include the strip where the workspace background changes color.
        const auto damage = previousSidebar ? CreateRectRgn(
            std::min(*previousSidebar, view.sidebar), 0,
            std::max(*previousSidebar, view.sidebar) + view.line, height) : nullptr;
        const auto include = [&](const RECT& rect) {
            if (!damage || IsRectEmpty(&rect)) return;
            if (const auto region = CreateRectRgnIndirect(&rect)) {
                CombineRgn(damage, damage, region, RGN_OR);
                DeleteObject(region);
            }
        };
        const auto place = [&](HWND child, int x, int y, int w, int h, UINT visibility = 0) {
            if (!positions) return;
            if (damage) {
                RECT oldArea{};
                GetWindowRect(child, &oldArea);
                MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&oldArea), 2);
                const RECT nextArea{x, y, x + w, y + h};
                const bool visible = (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) != 0;
                const bool show = (visibility & SWP_HIDEWINDOW) == 0 &&
                                  (visible || (visibility & SWP_SHOWWINDOW));
                if (visible == show && EqualRect(&oldArea, &nextArea)) return;
                if (visible) include(oldArea);
                if (show) include(nextArea);
            }
            positions = DeferWindowPos(positions, child, nullptr, x, y, w, h,
                SWP_NOACTIVATE | SWP_NOCOPYBITS | SWP_NOREDRAW | SWP_NOZORDER | visibility);
        };
        place(openButton, px(12), px(8), px(32), px(32));
        place(searchButton, px(view.sidebar ? 49 : 86), px(8), px(32), px(32));
        place(sidebarButton, view.sidebar ? view.sidebar - px(43) : px(49), px(8), px(32), px(32));
        place(minimizeButton, captionLeft, px(6), captionWidth, px(34));
        place(maximizeButton, captionLeft + captionWidth, px(6), captionWidth, px(34));
        place(closeWindowButton, captionLeft + 2 * captionWidth, px(6), captionWidth, px(34));
        place(tabStrip.window(), tabLeft, 0, std::max(0, captionLeft - tabLeft - px(8)), view.toolbar);
        if (view.sidebar) {
            place(vaultName, px(9), footer + px(2), settingsX - px(12), view.footer - px(4));
            place(treeSurface, px(10), top + px(3), treeWidth, treeHeight);
            place(tree, px(10), top + px(3), viewportWidth, treeHeight);
            place(splitter.window(), view.sidebar - px(4), top,
                  px(8) + view.line, std::max(0, footer - top), SWP_SHOWWINDOW);
        }
        place(themeButton, themeX, footer + px(2), px(32), view.footer - px(4));
        place(settingsButton, settingsX, footer + px(2), px(32), view.footer - px(4));
        place(previewButton, previewX, footer + px(4), px(94), view.footer - px(8));
        place(emptyState, left + px(20), top + bodyHeight / 2 - px(16),
              std::max(0, bodyWidth - px(40)), px(32),
              !current && !settingsSelected ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        place(status, left + px(20), footer,
              std::max(0, (view.sidebar ? previewX : settingsX) - left - px(28)), view.footer);
        const auto inset = px(EditorView::sideInset);
        const auto columnWidth = std::max(0, bodyWidth - 2 * inset);
        place(feedback, left + inset, top + px(current ? 89 : 32), columnWidth, px(48),
              feedbackVisible && !settingsSelected ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        const auto header = px(feedbackVisible ? 142 : 91);
        const bool showFind = finding && current && !settingsSelected;
        const auto find = findBounds(view);
        const int findX = find.left + px(10);
        const int findY = find.top + px(2);
        const int findHeight = find.bottom - px(2) - findY;
        const int closeX = find.right - px(30);
        const int nextX = closeX - px(30);
        const int previousX = nextX - px(28);
        const int countX = previousX - px(72);
        const int inputY = find.top + px(5);
        const UINT findVisibility = showFind ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        place(findInput, findX, inputY, std::max(0, countX - findX), find.bottom - px(3) - inputY, findVisibility);
        place(findStatus, countX, findY, px(72), findHeight, findVisibility);
        place(findPrevious, previousX, findY, px(28), findHeight, findVisibility);
        place(findNext, nextX, findY, px(28), findHeight, findVisibility);
        place(findClose, closeX, findY, px(28), findHeight, findVisibility);
        if (current) {
            place(title, left + inset, top + px(32), columnWidth, px(52),
                  settingsSelected ? SWP_HIDEWINDOW : SWP_SHOWWINDOW);
            // Keep enough surface for the widest viewport during the drag.
            // Only the logical width changes as the divider moves.
            const int editorWidth = draggingSidebar
                ? std::max(bodyWidth, width - px(sidebarMinimum) - view.line) : bodyWidth;
            current->view.setViewportWidth(draggingSidebar
                ? std::optional(std::max(1, bodyWidth - railWidth)) : std::nullopt);
            place(editorView(), left, top + header, editorWidth, std::max(0, bodyHeight - header),
                  settingsSelected ? SWP_HIDEWINDOW : 0);
        }
        const int settingsLeft = left + px(25);
        const int settingsWidth = std::max(0, bodyWidth - px(48));
        const UINT settingsVisibility = settingsSelected ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        place(settingsTitle, settingsLeft, top + px(26), settingsWidth, px(49), settingsVisibility);
        place(settingsVersion, settingsLeft, top + px(85), settingsWidth, px(24), settingsVisibility);
        place(updateAuto, settingsLeft, top + px(118), settingsWidth, px(28), settingsVisibility);
        place(updateCheck, settingsLeft, top + px(160), px(150), px(34), settingsVisibility);
        place(updateInstall, settingsLeft + px(158), top + px(160), px(140), px(34),
              settingsSelected && updater.release ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        place(updateStatus, settingsLeft, top + px(208), settingsWidth, px(42), settingsVisibility);
        place(updateProgress, settingsLeft, top + px(256), std::min(settingsWidth, px(430)), px(12),
              settingsSelected && updater.state == Updater::State::downloading ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        if (!positions || !EndDeferWindowPos(positions)) {
            if (damage) DeleteObject(damage);
            return;
        }
        if (!previousSidebar)
            SetWindowTextW(maximizeButton, IsZoomed(window) ? L"Restore window" : L"Maximize");
        syncScrollbars();
        if (!previousSidebar) searchPanel.fit();
        if (damage) {
            RedrawWindow(window, nullptr, damage, RDW_INVALIDATE | RDW_ALLCHILDREN);
            // Complete the lightweight tab-strip paint before the editor lays
            // out the note for the new width.
            UpdateWindow(tabStrip.window());
            DeleteObject(damage);
        } else {
            RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        }
    }

    void paint() const {
        PAINTSTRUCT state{};
        const HDC dc = BeginPaint(window, &state);
        const auto view = workspace();
        const int width = view.area.right;
        const int height = view.area.bottom;
        const auto& theme = ui::colors();
        ui::fill(dc, state.rcPaint, theme.paper);
        ui::fill(dc, {0, 0, width, view.toolbar}, theme.toolbar);
        if (view.sidebar) {
            ui::fill(dc, {0, 0, view.sidebar, height}, theme.sidebar);
            ui::fill(dc, {view.sidebar, 0, view.sidebar + view.line, height}, theme.rule);
        }
        const int footer = height - view.footer;
        ui::fill(dc, {0, footer - view.line, width, footer}, theme.rule);
        if (finding && current && !settingsSelected) {
            auto find = findBounds(view);
            ui::rounded(dc, find, theme.rule, view.px(7));
            InflateRect(&find, -view.line, -view.line);
            ui::rounded(dc, find, theme.toolbar, view.px(6));
        }
        EndPaint(window, &state);
    }

    LRESULT hitFrame(POINT screen) const {
        RECT frame{};
        GetWindowRect(window, &frame);
        const auto view = workspace();
        const int edge = view.px(6);
        if (!IsZoomed(window)) {
            const bool left = screen.x < frame.left + edge;
            const bool right = screen.x >= frame.right - edge;
            if (screen.y < frame.top + edge)
                return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
            if (screen.y >= frame.bottom - edge)
                return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
            if (left || right) return left ? HTLEFT : HTRIGHT;
        }
        ScreenToClient(window, &screen);
        return screen.y >= 0 && screen.y < view.toolbar ? HTCAPTION : HTCLIENT;
    }

    void toggleSidebar() {
        stopTreeWheel();
        sidebarVisible = !sidebarVisible;
        const auto show = sidebarVisible ? SW_SHOWNA : SW_HIDE;
        ShowWindow(treeSurface, show);
        ShowWindow(tree, show);
        ShowWindow(vaultName, show);
        ShowWindow(splitter.window(), show);
        SetWindowTextW(sidebarButton, sidebarVisible ? L"Hide file sidebar" : L"Show file sidebar");
        layout();
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        if (current) SetFocus(editorView());
    }

    void resizeSidebar(int x, bool commit) {
        stopTreeWheel();
        const auto view = workspace();
        if (!view.dpi) return;
        const auto available = MulDiv(view.area.right, 96, view.dpi);
        const auto maximum = std::clamp(available - 366, sidebarMinimum, sidebarMaximum);
        const auto next = std::clamp(MulDiv(x, 96, view.dpi), sidebarMinimum, maximum);
        if (!commit) {
            if (!draggingSidebar && next == sidebarWidth) return;
            draggingSidebar = true;
            pendingSidebarWidth = next;
            wheel.cancel();
            armFrameClock();
            return;
        }
        const bool refitEditor = draggingSidebar || sidebarWidth != next;
        draggingSidebar = false;
        pendingSidebarWidth.reset();
        sidebarWidth = next;
        if (refitEditor) layout(view.sidebar);
        setSetting(L"SidebarWidth", std::to_wstring(sidebarWidth));
        stopFrameClockIfIdle();
    }

    void syncScrollbars() {
        syncTreeSize();
        const auto edge = draggingSidebar ? std::optional<int>(workspace().area.right) : std::nullopt;
        editorRail.update(settingsSelected ? nullptr : editorView(), edge);
    }

    void queueScrollbars() {
        if (!scrollLayoutQueued)
            scrollLayoutQueued = PostMessageW(window, scrollLayoutMessage, 0, 0) != FALSE;
    }

    void stopWheel() {
        wheel.cancel();
        stopFrameClockIfIdle();
    }

    void stopFrameClockIfIdle() {
        if (pendingSidebarWidth || wheel.active() || sidebar.active()) return;
        if (frameClockArmed) {
            CancelWaitableTimer(frameClock);
            frameClockArmed = false;
        }
        if (frameTimerArmed) {
            KillTimer(window, frameTimer);
            frameTimerArmed = false;
        }
    }

    void stepFrame() {
        if (pendingSidebarWidth) {
            const auto width = *pendingSidebarWidth;
            pendingSidebarWidth.reset();
            if (sidebarWidth != width) {
                const auto previousSidebar = workspace().sidebar;
                sidebarWidth = width;
                layout(previousSidebar);
            }
        }
        const auto now = SidebarLayout::Clock::now();
        const bool drawTree = sidebar.active();
        const bool drawEditor = current && wheel.active();
        if (drawTree) sidebar.advance(now);
        if (drawEditor) {
            double offset = 0;
            wheel.advanceView(offset, now);
            current->view.setOffset(offset);
        }
        // All motion is sampled before any surface presents this frame.
        if (drawTree) InvalidateRect(treeSurface, nullptr, FALSE);
        if (drawTree) UpdateWindow(treeSurface);
        if (drawEditor) UpdateWindow(editorView());
        stopFrameClockIfIdle();
    }

    int railWidth() const {
        return GetSystemMetricsForDpi(SM_CXVSCROLL, GetDpiForWindow(treeSurface)) + 1;
    }

    void syncTreeSize() {
        RECT area{};
        GetClientRect(treeSurface, &area);
        sidebar.resize(TreeView_GetItemHeight(tree), area.bottom);
    }

    static bool animateTree() {
        BOOL enabled = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
        return enabled != FALSE;
    }

    void redrawTree() {
        // During motion the next scheduled frame also includes any change
        // in hover, selection or loading state. Do not present an older
        // position between two samples just to repaint those details.
        if (sidebar.active()) armFrameClock();
        else {
            InvalidateRect(treeSurface, nullptr, FALSE);
            stopFrameClockIfIdle();
        }
    }

    void stopTreeWheel() {
        sidebar.jump(sidebar.offset());
        stopFrameClockIfIdle();
    }

    void revealTreeSelection() {
        sidebar.reveal(TreeView_GetSelection(tree));
        redrawTree();
    }

    std::vector<SidebarLayout::Row> visibleRows(HTREEITEM parent = nullptr) const {
        std::vector<SidebarLayout::Row> rows;
        int parentDepth = -1;
        for (auto ancestor = parent; ancestor; ancestor = TreeView_GetParent(tree, ancestor))
            ++parentDepth;
        auto item = parent ? TreeView_GetChild(tree, parent) : TreeView_GetRoot(tree);
        for (; item; item = TreeView_GetNextVisible(tree, item)) {
            int depth = 0;
            for (auto ancestor = TreeView_GetParent(tree, item); ancestor; ancestor = TreeView_GetParent(tree, ancestor))
                ++depth;
            if (depth <= parentDepth) break;
            TVITEMW native{};
            native.mask = TVIF_PARAM | TVIF_CHILDREN | TVIF_STATE;
            native.stateMask = TVIS_EXPANDED;
            native.hItem = item;
            if (!TreeView_GetItem(tree, &native) || native.lParam < 1 ||
                static_cast<std::size_t>(native.lParam) > treeEntries.size()) continue;
            rows.push_back({item, treeEntries[native.lParam - 1].label, depth,
                            native.cChildren != 0, (native.state & TVIS_EXPANDED) != 0});
        }
        return rows;
    }

    void folderChanged(HTREEITEM item) {
        const bool expanded = (TreeView_GetItemState(tree, item, TVIS_EXPANDED) & TVIS_EXPANDED) != 0;
        if (!expanded && scans) {
            // A pending child can finish loading into the cache, but must
            // not reopen itself when its parent is expanded again.
            for (auto& entry : treeEntries) {
                if (!entry.requested) continue;
                for (auto p = TreeView_GetParent(tree, entry.item); p; p = TreeView_GetParent(tree, p)) {
                    if (p != item) continue;
                    entry.requested = false;
                    sidebar.pending(entry.item, false);
                    break;
                }
            }
        }
        std::vector<SidebarLayout::Row> children;
        if (expanded && !sidebar.transitioning(item)) children = visibleRows(item);
        sidebar.expand(item, expanded, std::move(children), SidebarLayout::Clock::now(), animateTree());
        redrawTree();
    }

    void rebuildTreeRows() {
        sidebar.reset(visibleRows());
        redrawTree();
    }

    bool scrollTreeWheel(WPARAM movement) {
        if (!sidebarVisible || (GET_KEYSTATE_WPARAM(movement) & (MK_CONTROL | MK_SHIFT))) return false;
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        const double page = double(sidebar.pagePixels()) / sidebar.rowPixels();
        const double step = lines == WHEEL_PAGESCROLL ? std::max(1.0, page - 1) : lines;
        sidebar.wheel(-GET_WHEEL_DELTA_WPARAM(movement) * step / WHEEL_DELTA,
                      SidebarLayout::Clock::now(), animateTree());
        redrawTree();
        return true;
    }

    void clickTree(int x, int y) {
        if (y < 0) return;
        SetFocus(tree);
        RECT bounds{};
        GetClientRect(treeSurface, &bounds);
        if (x >= bounds.right - railWidth()) {
            const auto thumb = sidebar.thumb();
            if (!thumb.size) return;
            if (y >= thumb.top && y < thumb.top + thumb.size) {
                stopTreeWheel();
                thumbGrab = y - thumb.top;
                SetCapture(treeSurface);
            } else {
                const double page = double(sidebar.pagePixels()) / sidebar.rowPixels();
                sidebar.jump(sidebar.offset() + (y < thumb.top ? -page : page));
                redrawTree();
            }
            return;
        }
        if (const auto item = sidebar.itemAt(y)) {
            TreeView_SelectItem(tree, item);
            openSelected(item);
            redrawTree();
        }
    }

    bool scrollWheel(WPARAM movement) {
        if (!current || (GET_KEYSTATE_WPARAM(movement) & (MK_CONTROL | MK_SHIFT))) return false;
        const auto delta = GET_WHEEL_DELTA_WPARAM(movement);
        if (!delta) return true;
        current->view.ensureLayout();
        if (!wheel.start(editorView(), delta, MulDiv(24, GetDpiForWindow(editorView()), 96),
                         current->view.offset())) {
            stopWheel();
            return false;
        }
        armFrameClock();
        return true;
    }

    void armFrameClock() {
        if (pendingSidebarWidth || wheel.active() || sidebar.active()) {
            if (frameClockArmed || frameTimerArmed) return;
            if (frameClock) {
                DWM_TIMING_INFO timing{};
                timing.cbSize = sizeof(timing);
                double refresh = 60;
                if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) &&
                    timing.rateRefresh.uiNumerator && timing.rateRefresh.uiDenominator)
                    refresh = static_cast<double>(timing.rateRefresh.uiNumerator) /
                              timing.rateRefresh.uiDenominator;
                framePeriod = std::chrono::duration_cast<SidebarLayout::Clock::duration>(
                    std::chrono::duration<double>(1.0 / std::clamp(refresh, 30.0, 240.0)));
                nextFrame = SidebarLayout::Clock::now();
                scheduleNextFrame();
            } else armFrameTimer();
        }
    }

    void scheduleNextFrame() {
        const auto now = SidebarLayout::Clock::now();
        // Follow the original deadline, skipping missed refreshes without
        // accumulating the rounding error of a whole-millisecond period.
        if (now >= nextFrame) nextFrame += framePeriod * (1 + (now - nextFrame) / framePeriod);
        LARGE_INTEGER due{};
        using Tick = std::chrono::duration<LONGLONG, std::ratio<1, 10000000>>;
        due.QuadPart = -std::chrono::ceil<Tick>(nextFrame - now).count();
        frameClockArmed = SetWaitableTimer(frameClock, &due, 0, nullptr, nullptr, FALSE) != FALSE;
        if (!frameClockArmed) armFrameTimer();
    }

    void armFrameTimer() {
        frameTimerArmed = SetTimer(window, frameTimer, 12, nullptr) != 0;
    }

    bool drawIconButton(const DRAWITEMSTRUCT& item) const {
        const auto& theme = ui::colors();
        auto color = theme.toolbar;
        ui::Icon glyph{};
        switch (item.CtlID) {
            case openVaultId: glyph = ui::Icon::folder; color = sidebarVisible ? theme.sidebar : theme.toolbar; break;
            case searchId: glyph = ui::Icon::search; color = sidebarVisible ? theme.sidebar : theme.toolbar; break;
            case sidebarId: glyph = ui::Icon::sidebar; color = sidebarVisible ? theme.sidebar : theme.toolbar; break;
            case themeId: glyph = theme.dark ? ui::Icon::sun : ui::Icon::moon;
                          color = sidebarVisible ? theme.sidebar : theme.paper; break;
            case settingsId: glyph = ui::Icon::settings; color = sidebarVisible ? theme.sidebar : theme.paper; break;
            case switchVaultId: {
                const auto dpi = GetDpiForWindow(window);
                const int iconWidth = MulDiv(23, dpi, 96);
                const auto& rect = item.rcItem;
                ui::paintIconButton(item, dpi, ui::Icon::switchVault, theme.sidebar, iconWidth);
                auto label = rect;
                label.left += iconWidth;
                label.right -= MulDiv(5, dpi, 96);
                const auto saved = SaveDC(item.hDC);
                SelectObject(item.hDC, headingFont);
                SetTextColor(item.hDC, theme.text);
                SetBkMode(item.hDC, TRANSPARENT);
                const auto name = root.empty() ? L"Open vault" : root.filename().wstring().empty()
                                  ? root.wstring() : root.filename().wstring();
                DrawTextW(item.hDC, name.c_str(), -1, &label,
                          DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
                RestoreDC(item.hDC, saved);
                return true;
            }
            case minimizeId: glyph = ui::Icon::minimize; break;
            case maximizeId: glyph = IsZoomed(window) ? ui::Icon::restore : ui::Icon::maximize; break;
            case closeWindowId: glyph = ui::Icon::close; break;
            case findPreviousId: glyph = ui::Icon::up; break;
            case findNextId: glyph = ui::Icon::down; break;
            case findCloseId: glyph = ui::Icon::close; break;
            default: return false;
        }
        const auto dpi = GetDpiForWindow(window);
        ui::paintIconButton(item, dpi, glyph, color, 0, item.CtlID == closeWindowId);
        if (item.CtlID == settingsId && updater.release) {
            const int x = (item.rcItem.left + item.rcItem.right) / 2 + MulDiv(9, dpi, 96);
            const int y = (item.rcItem.top + item.rcItem.bottom) / 2 - MulDiv(8, dpi, 96);
            const int radius = std::max(1, MulDiv(2, dpi, 96));
            ui::rounded(item.hDC, {x - radius, y - radius, x + radius + 1, y + radius + 1},
                        theme.accent, radius);
        }
        return true;
    }

    bool dirty() const {
        return current && current->dirty();
    }

    std::size_t tabIndex() const {
        const auto it = std::ranges::find_if(tabs, [this](const auto& tab) { return tab.get() == current; });
        return it == tabs.end() ? TabStrip::noTab : static_cast<std::size_t>(it - tabs.begin());
    }

    void update(std::wstring message = {}, bool error = false) {
        const auto filename = current ? note().stem().wstring() : L"";
        const auto heading = filename + (dirty() ? L" *" : L"");
        const auto caption = settingsSelected ? L"Settings | Striker Note" :
            current ? heading + L" | Striker Note" : L"Striker Note";
        SetWindowTextW(window, caption.c_str());
        std::vector<TabStrip::Item> labels;
        labels.reserve(tabs.size());
        for (const auto& tab : tabs)
            labels.push_back({tab->path.stem().wstring(), tab->dirty()});
        if (settingsOpen) labels.push_back({L"Settings", false});
        tabStrip.update(std::move(labels), settingsSelected ? tabs.size() : tabIndex());
        const auto vaultTitle = root.filename().wstring();
        SetWindowTextW(vaultName, root.empty() ? L"Open vault" :
            (L"Switch vault. Current vault: " + (vaultTitle.empty() ? root.wstring() : vaultTitle)).c_str());
        EnableWindow(previewButton, current && !settingsSelected);
        if (!current) {
            SetWindowTextW(emptyState, root.empty() ? L"Open a vault to start writing."
                                                    : L"Choose a note from the file list.");
        }
        ShowWindow(emptyState, !current && !settingsSelected ? SW_SHOWNA : SW_HIDE);
        ShowWindow(title, current && !settingsSelected ? SW_SHOWNA : SW_HIDE);
        SetWindowTextW(previewButton, livePreview ? L"Source mode" : L"Live Preview");
        if (!titleError.empty()) {
            message = titleError;
            error = true;
        } else if (current && !current->saveError.empty()) {
            message = current->saveError;
            error = true;
        }
        feedbackError = error;
        SetWindowTextW(feedback, message.c_str());
        const auto showFeedback = !message.empty();
        if (feedbackVisible != showFeedback) {
            feedbackVisible = showFeedback;
            layout();
        }
        const auto relative = pathInVault(note(), root);
        const auto footer = current ? (relative.empty() ? note() : relative).wstring() +
            (livePreview ? L"    Live Preview" : L"    Source") +
            (dirty() ? (current->saveError.empty() ? L"  ·  Saving…" : L"  ·  Unsaved") : L"  ·  UTF-8") :
            root.empty() ? L"Open a vault to start writing.  Ctrl+O" : L"Choose a Markdown file in " + root.wstring();
        SetWindowTextW(status, settingsSelected ? L"" : footer.c_str());
    }

    void showSettings() {
        searchPanel.hide();
        stopWheel();
        commitTitle(false);
        settingsOpen = settingsSelected = true;
        update();
        layout();
        SetFocus(automaticUpdates ? updateAuto : updateCheck);
    }

    void leaveSettings() {
        if (!settingsSelected) return;
        settingsSelected = false;
        if (current) ShowWindow(editorView(), SW_SHOWNA);
        update();
        layout();
        SetFocus(current ? editorView() : tree);
    }

    void closeSettings() {
        settingsOpen = false;
        if (settingsSelected) leaveSettings();
        else update();
    }

    void syncUpdateControls() {
        using State = Updater::State;
        std::wstring message;
        switch (updater.state) {
            case State::idle: break;
            case State::checking: message = L"Checking GitHub Releases…"; break;
            case State::current: message = L"You're running the latest version."; break;
            case State::available: message = L"Striker Note " + updater.release->version + L" is available."; break;
            case State::checkFailed: message = L"Couldn't check GitHub Releases. Check your connection and try again."; break;
            case State::downloading: message = L"Downloading Striker Note " + updater.release->version + L"…"; break;
            case State::ready: message = L"Choose Install update to close Striker Note and open the setup wizard."; break;
            case State::downloadFailed: message = L"Couldn't download or verify the installer. Try again."; break;
        }
        SetWindowTextW(updateStatus, message.c_str());
        SetWindowTextW(settingsButton, updater.release ? L"Settings (update available)" : L"Settings");
        InvalidateRect(settingsButton, nullptr, FALSE);
        SetWindowTextW(updateInstall, updater.state == State::ready ? L"Install update" : L"Download and install");
        EnableWindow(updateCheck, !updater.busy());
        EnableWindow(updateInstall, updater.release && !updater.busy());
        SendMessageW(updateProgress, PBM_SETPOS, updater.progress.load(), 0);
        if (settingsSelected) layout();
    }

    void checkUpdates(bool manual) {
        if (updater.busy() || (!manual && (!automaticUpdates || updater.state == Updater::State::ready)))
            return;
        FILETIME instant{};
        GetSystemTimeAsFileTime(&instant);
        const auto now = ((static_cast<ULONGLONG>(instant.dwHighDateTime) << 32)
                          | instant.dwLowDateTime) / 10000000;
        const auto value = getSetting(L"LastUpdateCheck");
        const auto last = wcstoull(value.c_str(), nullptr, 10);
        if (!manual && last <= now && now - last < 86400) return;
        setSetting(L"LastUpdateCheck", std::to_wstring(now));
        updater.check(window, updateMessage);
        syncUpdateControls();
    }

    void toggleAutomaticUpdates() {
        automaticUpdates = SendMessageW(updateAuto, BM_GETCHECK, 0, 0) == BST_CHECKED;
        setSetting(L"AutomaticUpdates", automaticUpdates ? L"on" : L"off");
        if (automaticUpdates) checkUpdates(false);
    }

    void installUpdate() {
        stopWheel();
        stopTreeWheel();
        commitTitle(false);
        if (!confirmCloseAll()) return;
        if (updater.launch(window)) DestroyWindow(window);
        else {
            showSettings();
            SetWindowTextW(updateStatus, L"Windows couldn't open the setup wizard. Choose Install update to retry.");
        }
    }

    void downloadOrInstall() {
        if (updater.busy() || !updater.release) return;
        if (updater.state == Updater::State::ready) {
            installUpdate();
            return;
        }
        updater.download(window, updateMessage);
        SetTimer(window, updateProgressTimer, 100, nullptr);
        syncUpdateControls();
    }

    void applyTheme(bool repaint) {
        const auto& theme = ui::colors();
        const BOOL dark = theme.dark;
        DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &theme.toolbar, sizeof(COLORREF));
        DwmSetWindowAttribute(window, DWMWA_TEXT_COLOR, &theme.text, sizeof(COLORREF));
        TreeView_SetBkColor(tree, theme.sidebar);
        TreeView_SetTextColor(tree, theme.text);
        SetWindowTextW(themeButton, theme.dark ? L"Switch to light theme" : L"Switch to dark theme");
        if (!repaint) return;
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    void toggleTheme() {
        stopWheel();
        ui::setDark(!ui::colors().dark);
        setSetting(L"Theme", ui::colors().dark ? L"dark" : L"light");
        applyTheme(true);
        if (current && !settingsSelected) SetFocus(editorView());
    }

    void showError(const wchar_t* message) const {
        MessageBoxW(window, message, L"Striker Note", MB_OK | MB_ICONWARNING);
    }

    void togglePreview() {
        stopWheel();
        livePreview = !livePreview;
        setSetting(L"EditorMode", livePreview ? L"live" : L"source");
        if (current) {
            current->view.setLivePreview(livePreview);
            if (!settingsSelected) SetFocus(editorView());
        }
        update();
    }

    bool loadDocument(Document& doc, bool preserveSelection = false) {
        if (current == &doc) stopWheel();
        const auto& path = doc.path;
        try {
            const auto before = fileStamp(path);
            auto bytes = readBytes(path);
            auto text = decode(bytes);
            const auto after = fileStamp(path);
            if (!before || before != after) {
                update(L"The note changed while it was opening. Try opening it again.", true);
                return false;
            }
            CHARRANGE selection{};
            POINT scroll{};
            if (preserveSelection) {
                SendMessageW(doc.editor, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
                SendMessageW(current == &doc ? editorView() : doc.editor,
                             EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
            }
            doc.settingText = true;
            const BOOL loaded = SetWindowTextW(doc.editor, text.c_str());
            doc.settingText = false;
            if (!loaded) {
                showError(L"The editor could not display this note.");
                return false;
            }
            SendMessageW(doc.editor, EM_SETMODIFY, FALSE, 0);
            SendMessageW(doc.editor, EM_EMPTYUNDOBUFFER, 0, 0);
            doc.view.textChanged();
            doc.preview.reset();
            if (preserveSelection) {
                SendMessageW(doc.editor, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));
                SendMessageW(current == &doc ? editorView() : doc.editor,
                             EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
            }
            doc.originalBytes = std::move(bytes);
            doc.originalText = std::move(text);
            doc.stamp = after;
            return true;
        } catch (const std::runtime_error&) {
            if (preserveSelection) update(L"Could not reload the externally changed note.", true);
            else showError(L"Could not open this note. Check that it is readable UTF-8 Markdown.");
            return false;
        }
    }

    bool save(Document& doc, bool background = false) {
        doc.savePending = false;
        if (!doc.dirty()) return true;
        const auto fail = [&](std::wstring_view error) {
            doc.saveError = L"Autosave failed. ";
            doc.saveError.append(error);
            update();
            return false;
        };
        try {
            auto text = preserveEndings(doc.originalText, richEditText(doc.editor, true));
            auto bytes = encode(text, doc.originalBytes.starts_with(utf8Bom));
            if (bytes != doc.originalBytes) {
                const auto result = writeNote(doc.path, bytes, doc.originalBytes);
                if (result.status == SaveStatus::conflict)
                    return fail(L"The file changed on disk. Your edits are still in the editor.");
                if (result.status == SaveStatus::blocked) {
                    if (background && doc.saveRetries++ < 4) {
                        doc.savePending = true;
                        return false;
                    }
                    return fail(L"Another process has locked the file. Your edits are still in the editor.");
                }
                if (result.status == SaveStatus::recovery) {
                    std::wstring message = L"Windows could not complete or restore the write. Your edits are still in the editor.";
                    if (!result.recoveryFile.empty())
                        message += L" Recovery copy in the note's folder: " + result.recoveryFile.filename().wstring();
                    return fail(message);
                }
                if (result.status == SaveStatus::failed) {
                    wchar_t systemMessage[256]{};
                    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                        nullptr, result.error, 0, systemMessage, static_cast<DWORD>(std::size(systemMessage)), nullptr);
                    std::wstring message(systemMessage);
                    while (!message.empty() && std::iswspace(message.back())) message.pop_back();
                    if (!message.empty()) message += L" ";
                    message += L"(Windows error " + std::to_wstring(result.error) + L"). Your edits are still in the editor.";
                    return fail(message);
                }
                doc.stamp = fileStamp(doc.path);
                searchIndex.changed(doc.path);
            }
            doc.originalBytes = std::move(bytes);
            doc.originalText = std::move(text);
            doc.saveError.clear();
            doc.saveRetries = 0;
            SendMessageW(doc.editor, EM_SETMODIFY, FALSE, 0);
            update();
            return true;
        } catch (const std::runtime_error&) {
            return fail(L"Your edits are still in the editor.");
        }
    }

    void autosave() {
        const auto now = GetTickCount64();
        if ((wheel.active() || sidebar.active() || draggingSidebar) && now < autosaveDeadline) {
            // Keep synchronous file flushing out of short interactive gestures.
            // The existing deadline still bounds how long edits can wait.
            const auto delay = std::min<ULONGLONG>(150, autosaveDeadline - now);
            SetTimer(window, autosaveTimer, static_cast<UINT>(delay), nullptr);
            return;
        }
        KillTimer(window, autosaveTimer);
        autosaveDeadline = 0;
        for (const auto& doc : tabs)
            if (doc->savePending) save(*doc, true);
        if (std::ranges::any_of(tabs, [](const auto& doc) { return doc->savePending; })) {
            autosaveDeadline = now + 300;
            SetTimer(window, autosaveTimer, 300, nullptr);
        }
    }

    void scheduleAutosave() {
        current->savePending = true;
        current->saveRetries = 0;
        const auto now = GetTickCount64();
        if (!autosaveDeadline) autosaveDeadline = now + 2000;
        const auto remaining = autosaveDeadline > now ? autosaveDeadline - now : 1;
        SetTimer(window, autosaveTimer, static_cast<UINT>(std::min<ULONGLONG>(650, remaining)), nullptr);
    }

    bool confirmClose(Document& doc) {
        if (save(doc)) return true;
        const auto question = doc.path.filename().wstring() + L"\n\n" + doc.saveError +
                              L"\n\nDiscard the unsaved edits?";
        const int answer = MessageBoxW(window, question.c_str(), L"Striker Note",
                                       MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING);
        return answer == IDYES;
    }

    bool confirmCloseAll() {
        for (const auto& doc : tabs) {
            if (!confirmClose(*doc)) return false;
        }
        return true;
    }

    void refresh() {
        if (!current) return;
        const auto disk = fileStamp(note());
        if (disk == current->stamp) return;
        if (dirty() || !disk) {
            if (!current->saveError.empty()) return;
            update(disk ? L"The file changed on disk. Your edits are still in the editor."
                           : L"The note is missing or unavailable on disk.", true);
            return;
        }
        if (loadDocument(*current, true)) {
            searchIndex.changed(note());
            refreshFind(false);
            update(L"Reloaded the note after an external edit.");
        }
    }

    void closeSearch() {
        searchPanel.hide();
        SetFocus(current ? editorView() : tree);
    }

    void toggleSearch() {
        if (searchPanel.visible()) {
            closeSearch();
            return;
        }
        if (root.empty()) {
            update(L"Open a vault to search for notes.");
            return;
        }
        stopWheel();
        searchIndex.refresh();
        searchPanel.show();
    }

    void requestSearch(std::wstring query) {
        sentSearch = query;
        searchGeneration = 0;
        if (query.find_first_not_of(L" \t") == std::wstring::npos) {
            std::vector<SearchHit> hits;
            for (const auto& path : recent) {
                std::error_code error;
                if (!fs::is_regular_file(path, error)) continue;
                const auto relative = pathInVault(path, root);
                const auto folder = (relative.empty() ? path : relative).parent_path();
                hits.push_back({path, path.stem().wstring(), folder.wstring(),
                                {}, L"Recently opened", {}, {}, -1});
            }
            searchPanel.setHits(std::move(hits), L"Type a title or words from a note.");
            return;
        }
        std::vector<SearchDraft> drafts;
        try {
            for (const auto& doc : tabs)
                if (doc->dirty()) drafts.push_back({doc->path, richEditText(doc->editor, false)});
        } catch (const std::runtime_error&) {
            searchPanel.setHits({}, L"Could not read the open note for search.");
            return;
        }
        searchGeneration = searchIndex.query(std::move(query), std::move(drafts));
    }

    void finishSearch() {
        auto result = searchIndex.takeResults();
        if (result && searchPanel.visible() && result->generation == searchGeneration &&
            sentSearch == searchPanel.queryText())
            searchPanel.setHits(std::move(result->hits), L"No matching notes.");
    }

    void selectText(long from, long to) {
        CHARRANGE selection{from, to};
        SendMessageW(editorView(), EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));
        SendMessageW(editorView(), EM_SCROLLCARET, 0, 0);
    }

    void openSearchHit(const SearchHit& hit) {
        searchPanel.hide();
        const auto previous = location();
        visit(hit.path);
        if (!current || !samePath(note(), hit.path) || hit.position < 0) return;
        try {
            const auto raw = richEditText(editor(), false);
            auto from = hit.position;
            auto to = from + static_cast<long>(hit.matched.size());
            if (static_cast<std::size_t>(from) > raw.size() ||
                std::wstring_view(raw).substr(from, hit.matched.size()) != hit.matched) {
                const auto matches = findNoteText(raw, hit.matched);
                if (matches.empty()) {
                    update(L"The matching passage changed. Search again to find it.", true);
                    return;
                }
                const auto closest = std::ranges::min_element(matches, {}, [from](const auto& match) {
                    return std::abs(match.first - from);
                });
                std::tie(from, to) = *closest;
            }
            if (samePath(previous.file, note()) && previous.selection.cpMin != from)
                history.push_back(previous);
            selectText(from, to);
        } catch (const std::runtime_error&) {
            update(L"Could not jump to the matching passage.", true);
        }
    }

    void updateFindStatus() const {
        const auto label = findMatches.empty() ? std::wstring(L"No matches") :
            std::to_wstring(findCurrent + 1) + L" / " + std::to_wstring(findMatches.size());
        SetWindowTextW(findStatus, GetWindowTextLengthW(findInput) ? label.c_str() : L"");
        EnableWindow(findPrevious, !findMatches.empty());
        EnableWindow(findNext, !findMatches.empty());
    }

    void refreshFind(bool jump) {
        if (!finding || !current) return;
        std::wstring query(static_cast<std::size_t>(GetWindowTextLengthW(findInput)) + 1, L'\0');
        query.resize(GetWindowTextW(findInput, query.data(), static_cast<int>(query.size())));
        findMatches.clear();
        findCurrent = -1;
        if (!query.empty()) {
            try {
                findMatches = findNoteText(richEditText(editor(), false), query);
            } catch (const std::runtime_error&) {
                update(L"Could not search this note.", true);
            }
        }
        if (!findMatches.empty()) {
            const auto cursor = location().selection.cpMin;
            const auto nearest = std::ranges::lower_bound(findMatches, cursor, {},
                                                            &std::pair<long, long>::first);
            findCurrent = nearest == findMatches.end() ? 0 : static_cast<int>(nearest - findMatches.begin());
            if (jump) selectText(findMatches[findCurrent].first, findMatches[findCurrent].second);
        }
        updateFindStatus();
    }

    void showFind() {
        if (!current) return;
        leaveSettings();
        searchPanel.hide();
        const bool opening = !finding;
        finding = true;
        if (opening) {
            layout();
            refreshFind(true);
        }
        SetFocus(findInput);
        SendMessageW(findInput, EM_SETSEL, 0, -1);
    }

    void closeFind() {
        if (!finding) return;
        finding = false;
        findMatches.clear();
        layout();
        SetFocus(editorView());
    }

    void stepFind(bool backwards) {
        if (findMatches.empty()) return;
        const int count = static_cast<int>(findMatches.size());
        findCurrent = (findCurrent + (backwards ? count - 1 : 1)) % count;
        selectText(findMatches[findCurrent].first, findMatches[findCurrent].second);
        SetFocus(findInput);
        updateFindStatus();
    }

    bool searchKeys(const MSG& message) {
        if (searchPanel.keyboard(message)) return true;
        if (searchPanel.visible() && message.message == WM_LBUTTONDOWN &&
            message.hwnd != searchButton && !searchPanel.contains(message.hwnd))
            searchPanel.hide();
        if (!finding || message.message != WM_KEYDOWN) return false;
        if (message.wParam == VK_F3 || (message.hwnd == findInput && message.wParam == VK_RETURN)) {
            stepFind(GetKeyState(VK_SHIFT) < 0);
            return true;
        }
        const bool findFocus = message.hwnd == findInput || message.hwnd == findPrevious ||
                               message.hwnd == findNext || message.hwnd == findClose;
        if (message.wParam == VK_ESCAPE && (findFocus || message.hwnd == editorView())) {
            closeFind();
            return true;
        }
        return false;
    }

    Location location() const {
        Location result{note(), {}, {}};
        if (current) {
            SendMessageW(editor(), EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&result.selection));
            SendMessageW(editorView(), EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&result.scroll));
        }
        return result;
    }

    void selectNoteInTree() {
        const auto entry = std::ranges::find_if(treeEntries, [this](const TreeEntry& item) {
            return samePath(item.path, note());
        });
        TreeView_SelectItem(tree, entry == treeEntries.end() ? nullptr : entry->item);
        revealTreeSelection();
    }

    void resetTitle() {
        titleError.clear();
        SetWindowTextW(title, current ? note().stem().c_str() : L"");
    }

    bool commitTitle(bool retainDraft) {
        if (!current) return true;
        std::wstring value(static_cast<std::size_t>(GetWindowTextLengthW(title)) + 1, L'\0');
        value.resize(GetWindowTextW(title, value.data(), static_cast<int>(value.size())));
        if (value == note().stem().native()) {
            if (!titleError.empty() && retainDraft) {
                titleError.clear();
                update();
            }
            return true;
        }
        const auto reject = [&](std::wstring message) {
            if (!retainDraft) resetTitle();
            titleError = std::move(message);
            update();
            return false;
        };
        const auto extension = note().extension().native();
        if (const auto* error = invalidTitle(value, extension.size())) return reject(error);
        const auto previous = note();
        const auto renamed = previous.parent_path() / (value + extension);
        if (current->dirty() && !save(*current)) return reject(current->saveError);
        if (!MoveFileExW(previous.c_str(), renamed.c_str(), 0)) {
            const auto error = GetLastError();
            return reject(error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS
                ? L"A file with that name already exists in this folder."
                : L"Windows could not rename the note. Check the name and folder permissions.");
        }
        links.cancel();
        current->path = renamed;
        if (scans) pendingRenames.emplace_back(previous, renamed);
        searchIndex.refresh();
        for (auto& path : recent)
            if (samePath(path, previous)) path = renamed;
        for (auto& location : history)
            if (samePath(location.file, previous)) location.file = renamed;
        for (auto& entry : treeEntries) {
            if (!samePath(entry.path, previous)) continue;
            entry.path = renamed;
            entry.label = value;
            TVITEMW item{};
            item.mask = TVIF_TEXT;
            item.hItem = entry.item;
            item.pszText = entry.label.data();
            TreeView_SetItem(tree, &item);
            TVSORTCB order{TreeView_GetParent(tree, entry.item), compareTreeItems,
                           reinterpret_cast<LPARAM>(this)};
            TreeView_SortChildrenCB(tree, &order, FALSE);
            rebuildTreeRows();
            break;
        }
        if (!pathInVault(renamed, root).empty()) setSetting(L"LastNote", renamed.native());
        resetTitle();
        update();
        return true;
    }

    void activate(Document* doc, bool selectNote = true) {
        if (current == doc) {
            if (selectNote) leaveSettings();
            return;
        }
        stopWheel();
        if (current) {
            commitTitle(false);
            if (current->saveError.empty()) save(*current);
            ShowWindow(editorView(), SW_HIDE);
        }
        current = doc;
        if (selectNote) settingsSelected = false;
        finding = false;
        findMatches.clear();
        if (current) {
            std::erase_if(recent, [this](const auto& path) { return samePath(path, note()); });
            recent.insert(recent.begin(), note());
            if (recent.size() > 12) recent.pop_back();
        }
        resetTitle();
        if (current) current->view.setLivePreview(livePreview);
        layout();
        selectNoteInTree();
        if (!current || !pathInVault(note(), root).empty()) setSetting(L"LastNote", note().native());
        update();
        if (!current) {
            if (!settingsSelected) SetFocus(tree);
            return;
        }
        if (settingsSelected) return;
        ShowWindow(editorView(), SW_SHOWNA);
        current->view.ensureLayout();
        editorRail.update(editorView());
        SetFocus(editorView());
        refresh();
    }

    bool openNote(const fs::path& path) {
        const auto found = std::ranges::find_if(tabs, [&](const auto& tab) { return samePath(tab->path, path); });
        if (found != tabs.end()) {
            activate(found->get());
            return true;
        }
        auto doc = std::make_unique<Document>();
        doc->path = path;
        if (!createEditor(*doc)) {
            showError(L"Could not start the note editor.");
            return false;
        }
        if (!loadDocument(*doc)) return false;
        tabs.push_back(std::move(doc));
        activate(tabs.back().get());
        return true;
    }

    void closeTab(std::size_t index) {
        if (index >= tabs.size()) return;
        links.cancel();
        const auto active = tabs[index].get() == current;
        if (active) commitTitle(false);
        if (!confirmClose(*tabs[index])) return;
        if (active && tabs.size() == 1) activate(nullptr, !settingsSelected);
        else if (active) {
            const auto adjacent = index + 1 < tabs.size() ? index + 1 : index - 1;
            activate(tabs[adjacent].get(), !settingsSelected);
        }
        tabs.erase(tabs.begin() + index);
        update();
    }

    void cycleTab(bool backwards) {
        const auto count = tabs.size() + (settingsOpen ? 1 : 0);
        if (count < 2) return;
        const auto index = settingsSelected ? tabs.size() : tabIndex();
        const auto next = backwards ? (index + count - 1) % count : (index + 1) % count;
        if (next == tabs.size()) showSettings();
        else visit(tabs[next]->path);
    }

    void visit(const fs::path& path, std::wstring_view heading = {}) {
        leaveSettings();
        commitTitle(false);
        links.cancel();
        const bool changedNote = !samePath(path, note());
        const auto from = location();
        if (changedNote && !openNote(path)) {
            selectNoteInTree();
            update();
            return;
        }
        if (changedNote) selectNoteInTree();
        else update();
        bool jumped = false;
        if (!heading.empty()) {
            std::optional<long> position;
            try {
                position = current->preview.headingPosition(heading);
            } catch (const std::runtime_error&) {
                update(L"Could not read the heading from this note.", true);
                if (changedNote && !from.file.empty()) history.push_back(from);
                SetFocus(editorView());
                return;
            }
            if (position) {
                CHARRANGE caret{*position, *position};
                SendMessageW(editor(), EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&caret));
                SendMessageW(editorView(), EM_SCROLLCARET, 0, 0);
                update();
                jumped = true;
            } else {
                update(L"Heading not found: " + std::wstring(heading), true);
            }
        }
        if ((changedNote || jumped) && !from.file.empty()) history.push_back(from);
        SetFocus(editorView());
    }

    static int CALLBACK compareTreeItems(LPARAM first, LPARAM second, LPARAM state) {
        const auto& entries = reinterpret_cast<const App*>(state)->treeEntries;
        const auto& left = entries[static_cast<std::size_t>(first - 1)];
        const auto& right = entries[static_cast<std::size_t>(second - 1)];
        if (left.folder != right.folder) return left.folder ? -1 : 1;
        return _wcsicmp(left.label.c_str(), right.label.c_str());
    }

    void goBack() {
        links.cancel();
        if (history.empty()) return;
        const auto previous = history.back();
        if (!samePath(previous.file, note()) && !openNote(previous.file)) return;
        history.pop_back();
        SendMessageW(editor(), EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&previous.selection));
        SendMessageW(editorView(), EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&previous.scroll));
        SetFocus(editorView());
        update();
    }

    bool followAt(long position) {
        if (position < 0 || !current) return false;
        try {
            auto target = current->preview.wikiLinkAt(position);
            if (!target) return false;
            if (target->file.empty()) {
                visit(note(), target->heading);
            } else {
                links.request(window, linkMessage, root, note(), std::move(*target));
                update(L"Finding linked note…");
            }
            return true;
        } catch (const std::runtime_error&) {
            update(L"Could not read the wikilink.", true);
            return false;
        }
    }

    void followAtCaret() {
        const auto current = location();
        followAt(current.selection.cpMin);
    }

    void finishLink() {
        const auto result = links.takeResult();
        if (!result) return;
        switch (result->status) {
            case LinkStatus::found: visit(result->file, result->heading); break;
            case LinkStatus::missing: update(L"Linked note not found in this vault.", true); break;
            case LinkStatus::ambiguous:
                update(L"More than one note matches this link. Include a folder path.", true);
                break;
            case LinkStatus::invalid: update(L"This link does not name a Markdown note in this vault.", true); break;
        }
    }

    void addItem(HTREEITEM parent, const fs::path& path, bool folder) {
        auto label = folder ? path.filename().wstring() : path.stem().wstring();
        if (label.empty()) label = path.wstring();
        TVINSERTSTRUCTW entry{};
        entry.hParent = parent;
        entry.hInsertAfter = TVI_FIRST;
        entry.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN;
        entry.item.pszText = label.data();
        entry.item.lParam = static_cast<LPARAM>(treeEntries.size() + 1);
        entry.item.cChildren = folder ? 1 : 0;
        const auto item = TreeView_InsertItem(tree, &entry);
        if (!item) return;
        treeEntries.push_back({path, item, std::move(label), folder});
    }

    void loadDirectory(std::size_t parent, const fs::path& folder) {
        ++scans;
        directories.request(window, directoryMessage, parent, folder);
    }

    // Defer the native expansion until all children exist. A second press
    // changes intent immediately and can reuse the same in-flight listing.
    bool deferExpansion(const TVITEMW& item) {
        if (!item.lParam) return false;
        const auto id = static_cast<std::size_t>(item.lParam);
        auto& entry = treeEntries.at(id - 1);
        if (!entry.loading) {
            if (TreeView_GetChild(tree, item.hItem)) return false;
            entry.loading = true;
            loadDirectory(id, entry.path);
        }
        entry.requested = !entry.requested;
        sidebar.pending(entry.item, entry.requested);
        redrawTree();
        return true;
    }

    void insertDirectory() {
        if (!inserting) inserting = directories.take();
        if (!inserting) return;
        const auto id = inserting->parent;
        const auto parent = id ? treeEntries.at(id - 1).item : TVI_ROOT;
        auto& entries = inserting->entries;
        const auto until = SidebarLayout::Clock::now() + std::chrono::milliseconds(3);
        // This tree supplies keyboard navigation. Its native layout only needs
        // to catch up once per batch, after the sibling list is consistent.
        const bool redraw = (GetWindowLongPtrW(tree, GWL_STYLE) & WS_VISIBLE) != 0;
        if (redraw) SendMessageW(tree, WM_SETREDRAW, FALSE, 0);
        // Reverse insertion keeps the already sorted order without repeated
        // native sibling scans. Yield to input between large batches.
        while (!entries.empty()) {
            auto& entry = entries.back();
            for (const auto& [previous, renamed] : pendingRenames)
                if (samePath(entry.path, previous)) entry.path = renamed;
            addItem(parent, entry.path, entry.folder);
            entries.pop_back();
            if (SidebarLayout::Clock::now() >= until) break;
        }
        if (redraw) SendMessageW(tree, WM_SETREDRAW, TRUE, 0);
        if (!entries.empty()) return;
        const bool failed = bool(inserting->error);
        inserting.reset();
        if (!pendingRenames.empty()) {
            TVSORTCB order{parent, compareTreeItems, reinterpret_cast<LPARAM>(this)};
            TreeView_SortChildrenCB(tree, &order, FALSE);
        }
        if (!--scans) pendingRenames.clear();
        if (!id) {
            rebuildTreeRows();
            selectNoteInTree();
        } else {
            auto& entry = treeEntries.at(id - 1);
            entry.loading = false;
            bool open = std::exchange(entry.requested, false);
            for (auto ancestor = TreeView_GetParent(tree, parent); ancestor; ancestor = TreeView_GetParent(tree, ancestor))
                if (!TreeView_GetItemState(tree, ancestor, TVIS_EXPANDED)) open = false;
            if (TreeView_GetChild(tree, parent)) {
                if (open) TreeView_Expand(tree, parent, TVE_EXPAND);
            } else if (!failed) {
                TVITEMW item{};
                item.mask = TVIF_CHILDREN;
                item.hItem = parent;
                TreeView_SetItem(tree, &item);
                sidebar.emptyFolder(parent);
            }
            sidebar.pending(parent, false);
            redrawTree();
        }
        if (failed) update(L"Could not list every file in this folder.", true);
        if (scans) PostMessageW(window, directoryMessage, 0, 0);
    }

    void openRoot(const fs::path& path, const fs::path& restore = {}) {
        searchPanel.hide();
        finding = false;
        findMatches.clear();
        recent.clear();
        links.cancel();
        history.clear();
        stopWheel();
        stopTreeWheel();
        sidebar.jump(0);
        current = nullptr;
        resetTitle();
        tabs.clear();
        root = path.lexically_normal();
        if (root != root.root_path() && !root.has_filename()) root = root.parent_path();
        searchIndex.setVault(window, searchMessage, root);
        TreeView_DeleteAllItems(tree);
        treeEntries.clear();
        directories.reset();
        inserting.reset();
        scans = 0;
        pendingRenames.clear();
        sidebar.reset({});
        stopFrameClockIfIdle();
        setSetting(L"LastVault", root.native());
        setSetting(L"LastNote", {});
        if (restore.empty() || !openNote(restore)) {
            update();
            layout();
        }
        loadDirectory(0, root);
    }

    fs::path pickPath(bool folder) {
        links.cancel();
        IFileOpenDialog* picker = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&picker)))) {
            showError(L"Could not open the Windows picker.");
            return {};
        }
        picker->SetOptions(FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
                           (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
        picker->SetTitle(folder ? L"Open a vault in Striker Note" : L"Open a note in a new tab");
        if (folder && !root.empty()) {
            IShellItem* currentFolder = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(root.c_str(), nullptr, IID_PPV_ARGS(&currentFolder)))) {
                picker->SetFolder(currentFolder);
                currentFolder->Release();
            }
        }
        if (!folder) {
            const COMDLG_FILTERSPEC filters[] = {{L"Markdown notes", L"*.md"}};
            picker->SetFileTypes(1, filters);
            IShellItem* startingFolder = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(root.c_str(), nullptr,
                                                       IID_PPV_ARGS(&startingFolder)))) {
                picker->SetFolder(startingFolder);
                startingFolder->Release();
            }
        }
        fs::path selected;
        if (SUCCEEDED(picker->Show(window))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(picker->GetResult(&item))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    selected = path;
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        picker->Release();
        return selected;
    }

    void chooseVault() {
        const auto selected = pickPath(true);
        if (!selected.empty() && !samePath(selected, root) && confirmCloseAll()) openRoot(selected);
    }

    void chooseNote() {
        if (root.empty()) {
            chooseVault();
            return;
        }
        const auto selected = pickPath(false);
        if (selected.empty()) return;
        std::error_code error;
        const auto canonicalVault = fs::canonical(root, error);
        if (error) return;
        const auto canonicalNote = fs::canonical(selected, error);
        if (error) return;
        const auto relative = canonicalNote.lexically_relative(canonicalVault);
        if (relative.empty() || *relative.begin() == L".." || !isMarkdown(selected)) {
            update(L"Choose a Markdown note inside this vault.", true);
            return;
        }
        visit(root / relative);
    }

    void openSelected(HTREEITEM selected = nullptr) {
        TVITEMW item{};
        item.mask = TVIF_PARAM;
        item.hItem = selected ? selected : TreeView_GetSelection(tree);
        if (!item.hItem || !TreeView_GetItem(tree, &item) || item.lParam <= 0 ||
            static_cast<std::size_t>(item.lParam) > treeEntries.size())
            return;
        const auto& entry = treeEntries[static_cast<std::size_t>(item.lParam - 1)];
        if (entry.folder) {
            const auto state = TreeView_GetItemState(tree, item.hItem, TVIS_EXPANDED | TVIS_EXPANDEDONCE);
            const auto action = (state & TVIS_EXPANDED) ? TVE_COLLAPSE : TVE_EXPAND;
            // Win32 only emits the expand notifications for the first programmatic expansion.
            if (TreeView_Expand(tree, item.hItem, action) && (state & TVIS_EXPANDEDONCE))
                folderChanged(item.hItem);
        } else if (isMarkdown(entry.path)) visit(entry.path);
    }

    void openLaunchPath(const fs::path& path) {
        std::error_code error;
        if (fs::is_directory(path, error)) {
            if (!samePath(path, root) && confirmCloseAll()) openRoot(path);
        } else if (isMarkdown(path) && fs::is_regular_file(path, error)) {
            if (root.empty()) openRoot(path.parent_path(), path);
            else visit(path);
            if (current) SetFocus(editorView());
        } else {
            showError(L"Choose an existing Markdown file or vault folder.");
        }
    }

    void acceptLaunches() {
        while (!launchRequests.empty()) {
            auto path = std::move(launchRequests.front());
            launchRequests.pop_front();
            if (IsIconic(window)) ShowWindow(window, SW_RESTORE);
            SetForegroundWindow(window);
            if (!path.empty()) openLaunchPath(path);
        }
    }

    void restore() {
        std::error_code error;
        const fs::path lastVault = getSetting(L"LastVault");
        const fs::path lastNote = getSetting(L"LastNote");
        if (!lastVault.empty() && fs::is_directory(lastVault, error)) {
            const bool restoreNote = !pathInVault(lastNote, lastVault).empty() &&
                                     fs::is_regular_file(lastNote, error);
            openRoot(lastVault, restoreNote ? lastNote : fs::path{});
            if (restoreNote && current) SetFocus(editorView());
        }
    }
};

void copyMarkdown(HWND editor, bool cut) {
    CHARRANGE selection{};
    SendMessageW(editor, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    if (selection.cpMin == selection.cpMax) return;
    try {
        const auto source = richEditText(editor, false);
        const auto start = std::min(static_cast<std::size_t>(selection.cpMin), source.size());
        const auto text = std::wstring_view(source).substr(start, selection.cpMax - selection.cpMin);
        std::wstring windowsText;
        windowsText.reserve(text.size());
        for (auto ch : text) {
            windowsText.push_back(ch);
            if (ch == L'\r') windowsText.push_back(L'\n');
        }
        const auto size = (windowsText.size() + 1) * sizeof(wchar_t);
        const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
        if (!memory) return;
        void* target = GlobalLock(memory);
        if (target) {
            CopyMemory(target, windowsText.c_str(), size);
            GlobalUnlock(memory);
        }
        bool copied = false;
        if (target && OpenClipboard(editor)) {
            copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
            CloseClipboard();
        }
        if (!copied) GlobalFree(memory);
        else if (cut) SendMessageW(editor, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L""));
    } catch (const std::runtime_error&) {
        MessageBeep(MB_ICONWARNING);
    }
}

bool markdownShortcut(const MSG& message, HWND editor) {
    if (message.hwnd != editor || message.message != WM_KEYDOWN || GetKeyState(VK_MENU) < 0)
        return false;
    const bool control = GetKeyState(VK_CONTROL) < 0;
    const bool shift = GetKeyState(VK_SHIFT) < 0;
    UINT action = 0;
    switch (message.wParam) {
        case 'C': if (control) action = WM_COPY; break;
        case 'X': if (control) action = WM_CUT; break;
        case 'V': if (control) action = WM_PASTE; break;
        case VK_INSERT:
            if (control) action = WM_COPY;
            else if (shift) action = WM_PASTE;
            break;
        case VK_DELETE: if (shift) action = WM_CUT; break;
        case 'B':
        case 'I':
        case 'U': return control;
    }
    if (!action) return false;
    SendMessageW(editor, action, 0, 0);
    return true;
}

LRESULT CALLBACK editorProc(HWND editor, UINT message, WPARAM wParam, LPARAM lParam,
                            UINT_PTR, DWORD_PTR data) {
    auto& doc = *reinterpret_cast<Document*>(data);
    switch (message) {
        case WM_COPY:
        case WM_CUT:
            copyMarkdown(editor, message == WM_CUT);
            return 0;
        case WM_PASTE:
            return DefSubclassProc(editor, EM_PASTESPECIAL, CF_UNICODETEXT, 0);
        case WM_NCDESTROY:
            doc.editor = nullptr;
            RemoveWindowSubclass(editor, editorProc, 1);
            break;
    }
    return DefSubclassProc(editor, message, wParam, lParam);
}

LRESULT CALLBACK treeProc(HWND sender, UINT message, WPARAM wParam, LPARAM lParam,
                          UINT_PTR, DWORD_PTR data) {
    auto& app = *reinterpret_cast<App*>(data);
    if (message == WM_NCDESTROY) RemoveWindowSubclass(sender, treeProc, 1);
    if (sender == app.treeSurface) {
        if (message == WM_ERASEBKGND) return 1;
        if (message == WM_PAINT) {
            RECT viewport{};
            GetClientRect(sender, &viewport);
            app.treeView.paint(sender, viewport.right, app.railWidth(), app.sidebar,
                               TreeView_GetSelection(app.tree));
            return 0;
        }
    }
    if (message == WM_MOUSEWHEEL && app.scrollTreeWheel(wParam)) return 0;
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
        app.clickTree(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    }
    if (message == WM_CAPTURECHANGED) app.thumbGrab.reset();
    if (message == WM_LBUTTONUP && app.thumbGrab && GetCapture() == sender) ReleaseCapture();
    if (message == WM_MOUSEMOVE && app.thumbGrab && GetCapture() == sender) {
        const auto& model = app.sidebar;
        const auto track = model.pagePixels() - model.thumb().size;
        if (track > 0) {
            app.sidebar.jump(model.maximum() * (GET_Y_LPARAM(lParam) - *app.thumbGrab) / track);
            app.redrawTree();
        }
    }
    if (message == WM_KEYDOWN) app.stopTreeWheel();
    const auto result = DefSubclassProc(sender, message, wParam, lParam);
    if (message == WM_KEYDOWN || message == TVM_ENSUREVISIBLE) app.revealTreeSelection();
    if (message == WM_SIZE && sender == app.treeSurface) {
        app.treeView.resize(sender);
        app.syncTreeSize();
        app.queueScrollbars();
    }
    if (message == WM_MOUSEMOVE || message == WM_MOUSELEAVE ||
        message == WM_SETFOCUS || message == WM_KILLFOCUS) {
        if (message == WM_MOUSEMOVE) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, sender, 0};
            TrackMouseEvent(&track);
        }
        app.redrawTree();
    }
    return result;
}

LRESULT CALLBACK titleProc(HWND title, UINT message, WPARAM wParam, LPARAM lParam,
                           UINT_PTR, DWORD_PTR data) {
    auto& app = *reinterpret_cast<App*>(data);
    if (message == WM_KEYDOWN && (wParam == VK_RETURN || wParam == VK_ESCAPE)) {
        if (wParam == VK_ESCAPE) {
            app.resetTitle();
            app.update();
        }
        if (wParam == VK_ESCAPE || app.commitTitle(true)) SetFocus(app.editorView());
        return 0;
    }
    if (message == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE)) return 0;
    if (message == WM_KILLFOCUS) app.commitTitle(false);
    if (message == WM_NCDESTROY) RemoveWindowSubclass(title, titleProc, 1);
    return DefSubclassProc(title, message, wParam, lParam);
}

LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto* creation = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* app = static_cast<App*>(creation->lpCreateParams);
        app->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!app) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
        case WM_NCCALCSIZE: {
            auto* area = wParam ? &reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0]
                                : reinterpret_cast<RECT*>(lParam);
            if (IsZoomed(window)) {
                MONITORINFO monitor{sizeof(MONITORINFO), {}, {}, 0};
                if (GetMonitorInfoW(MonitorFromRect(area, MONITOR_DEFAULTTONEAREST), &monitor))
                    IntersectRect(area, area, &monitor.rcWork);
            }
            return 0;
        }
        case WM_NCHITTEST: return app->hitFrame({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        case WM_CREATE:
            return app->createControls() ? 0 : -1;
        case WM_SIZE:
            app->layout();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            app->paint();
            return 0;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLORSTATIC: {
            const HWND child = reinterpret_cast<HWND>(lParam);
            const HDC dc = reinterpret_cast<HDC>(wParam);
            const auto& theme = ui::colors();
            const auto error = theme.dark ? RGB(255, 124, 133) : RGB(170, 29, 43);
            SetTextColor(dc, child == app->feedback ? (app->feedbackError ? error : theme.accent) :
                         child == app->updateStatus && (app->updater.state == Updater::State::checkFailed ||
                             app->updater.state == Updater::State::downloadFailed) ? error :
                         child == app->title ? theme.accent :
                         child == app->status || child == app->emptyState || child == app->findStatus
                             ? theme.secondary : theme.text);
            const COLORREF surface = child == app->vaultName
                ? theme.sidebar : child == app->findInput || child == app->findStatus
                ? theme.toolbar : theme.paper;
            SetBkColor(dc, surface);
            SetDCBrushColor(dc, surface);
            return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        case WM_DRAWITEM: {
            const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            if (item->CtlType == ODT_BUTTON) {
                if (!app->drawIconButton(*item))
                    ui::paintButton(*item, app->uiFont, GetDpiForWindow(window),
                                    false, ui::colors().paper);
                return TRUE;
            }
            break;
        }
        case WM_DPICHANGED: {
            const auto* rectangle = reinterpret_cast<const RECT*>(lParam);
            app->setFonts();
            SetWindowPos(window, nullptr, rectangle->left, rectangle->top,
                         rectangle->right - rectangle->left, rectangle->bottom - rectangle->top,
                         SWP_NOACTIVATE | SWP_NOZORDER);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
            limits->ptMinTrackSize = {MulDiv(640, GetDpiForWindow(window), 96),
                                      MulDiv(400, GetDpiForWindow(window), 96)};
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == openVaultId || LOWORD(wParam) == switchVaultId) app->chooseVault();
            else if (LOWORD(wParam) == searchId) app->toggleSearch();
            else if (LOWORD(wParam) == findId && !lParam) app->showFind();
            else if (LOWORD(wParam) == findId && HIWORD(wParam) == EN_CHANGE) app->refreshFind(true);
            else if (LOWORD(wParam) == findPreviousId || LOWORD(wParam) == findNextId)
                app->stepFind(LOWORD(wParam) == findPreviousId);
            else if (LOWORD(wParam) == findCloseId) app->closeFind();
            else if (LOWORD(wParam) == titleId && HIWORD(wParam) == EN_CHANGE && !app->titleError.empty()) {
                app->titleError.clear();
                app->update();
            }
            else if (LOWORD(wParam) == saveId && app->current) {
                app->commitTitle(true);
                app->save(*app->current);
            }
            else if (LOWORD(wParam) == previewId) app->togglePreview();
            else if (LOWORD(wParam) == backId) app->goBack();
            else if (LOWORD(wParam) == followLinkId) app->followAtCaret();
            else if (LOWORD(wParam) == themeId) app->toggleTheme();
            else if (LOWORD(wParam) == settingsId) app->showSettings();
            else if (LOWORD(wParam) == updateCheckId) app->checkUpdates(true);
            else if (LOWORD(wParam) == updateInstallId) app->downloadOrInstall();
            else if (LOWORD(wParam) == updateAutoId && HIWORD(wParam) == BN_CLICKED)
                app->toggleAutomaticUpdates();
            else if (LOWORD(wParam) == sidebarId) app->toggleSidebar();
            else if (LOWORD(wParam) == openNoteId) app->chooseNote();
            else if (LOWORD(wParam) == minimizeId) ShowWindow(window, SW_MINIMIZE);
            else if (LOWORD(wParam) == maximizeId)
                ShowWindow(window, IsZoomed(window) ? SW_RESTORE : SW_MAXIMIZE);
            else if (LOWORD(wParam) == closeWindowId) PostMessageW(window, WM_CLOSE, 0, 0);
            else if (LOWORD(wParam) == closeTabId) {
                if (app->settingsSelected) app->closeSettings();
                else app->closeTab(app->tabIndex());
            }
            else if (LOWORD(wParam) == nextTabId || LOWORD(wParam) == prevTabId)
                app->cycleTab(LOWORD(wParam) == prevTabId);
            else if (app->current && reinterpret_cast<HWND>(lParam) == app->editor() &&
                     HIWORD(wParam) == EN_CHANGE && !app->current->settingText) {
                app->current->view.textChanged();
                app->scheduleAutosave();
                app->refreshFind(false);
                app->update();
            }
            return 0;
        case WM_NOTIFY: {
            const auto* notification = reinterpret_cast<const NMHDR*>(lParam);
            if (app->current && notification->hwndFrom == app->editor() &&
                notification->code == EN_SELCHANGE && !app->current->settingText) {
                app->current->view.selectionChanged();
                return 0;
            }
            if (notification->hwndFrom != app->tree) break;
            if (notification->code == TVN_ITEMEXPANDINGW) {
                const auto* detail = reinterpret_cast<const NMTREEVIEWW*>(lParam);
                if (detail->action == TVE_EXPAND && app->deferExpansion(detail->itemNew)) return TRUE;
            } else if (notification->code == TVN_ITEMEXPANDEDW) {
                app->folderChanged(reinterpret_cast<const NMTREEVIEWW*>(lParam)->itemNew.hItem);
            } else if (notification->code == TVN_KEYDOWN &&
                       reinterpret_cast<const NMTVKEYDOWN*>(lParam)->wVKey == VK_RETURN) {
                app->openSelected();
            }
            return 0;
        }
        case WM_TIMER:
            if (wParam == refreshTimer) app->refresh();
            else if (wParam == frameTimer) app->stepFrame();
            else if (wParam == autosaveTimer) app->autosave();
            else if (wParam == updateTimer) app->checkUpdates(false);
            else if (wParam == updateProgressTimer)
                SendMessageW(app->updateProgress, PBM_SETPOS, app->updater.progress.load(), 0);
            return 0;
        case directoryMessage:
            if (!app->inserting) app->insertDirectory();
            return 0;
        case linkMessage:
            app->finishLink();
            return 0;
        case searchMessage:
            app->finishSearch();
            return 0;
        case updateMessage:
            KillTimer(window, updateProgressTimer);
            app->updater.finish();
            app->syncUpdateControls();
            if (app->updater.state == Updater::State::ready) app->installUpdate();
            return 0;
        case scrollLayoutMessage:
            app->scrollLayoutQueued = false;
            app->syncScrollbars();
            return 0;
        case WM_COPYDATA: {
            const auto* request = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
            if (!request || request->dwData != openPathRequest || !request->lpData ||
                request->cbData < sizeof(wchar_t) || request->cbData % sizeof(wchar_t) ||
                request->cbData > launchPathLimit * sizeof(wchar_t))
                return FALSE;
            const auto length = request->cbData / sizeof(wchar_t) - 1;
            const auto* data = static_cast<const wchar_t*>(request->lpData);
            const std::wstring_view path(data, length);
            if (data[length] != L'\0' || path.find(L'\0') != path.npos) return FALSE;
            fs::path file(path);
            if (!file.empty() && !file.is_absolute()) return FALSE;
            // Consume the copied path in the main loop, outside any nested modal dialog.
            if (!PostMessageW(window, WM_NULL, 0, 0)) return FALSE;
            app->launchRequests.push_back(std::move(file));
            return TRUE;
        }
        case WM_CLOSE:
            app->stopWheel();
            app->stopTreeWheel();
            app->links.cancel();
            app->commitTitle(false);
            if (app->confirmCloseAll()) DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            app->directories.reset();
            PostQuitMessage(0);
            return 0;
        case WM_NCDESTROY:
            RemovePropW(window, app->launchProperty);
            break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc = 0;
    auto** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::error_code pathError;
    const auto path = argc > 1 ? fs::absolute(argv[1], pathError).lexically_normal() : fs::path{};
    LocalFree(argv);
    if (pathError) {
        MessageBoxW(nullptr, L"Could not resolve the path to open.", L"Striker Note", MB_OK | MB_ICONERROR);
        return 1;
    }
    const auto name = instanceName();
    InstanceLock lock{name.empty() ? nullptr : CreateMutexW(nullptr, FALSE, name.c_str())};
    if (lock.handle) {
        const auto deadline = GetTickCount64() + 5000;
        DWORD delay = 0;
        do {
            const auto result = WaitForSingleObject(lock.handle, delay);
            if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED) {
                lock.owns = true;
                break;
            }
            if (result != WAIT_TIMEOUT) break;
            if (const auto target = runningWindow(name)) {
                if (forwardLaunch(target, path)) return 0;
                if (IsWindow(target)) break;
            }
            delay = 50;
        } while (GetTickCount64() < deadline);
    }
    if (!lock.owns) {
        MessageBoxW(nullptr, L"Could not open the request in Striker Note. Try again when its window is ready.",
                    L"Striker Note", MB_OK | MB_ICONERROR);
        return 1;
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(com)) return 1;
    const HMODULE richEdit = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_TREEVIEW_CLASSES | ICC_PROGRESS_CLASS};
    if (!richEdit || !InitCommonControlsEx(&controls)) {
        MessageBoxW(nullptr, L"Could not start the Windows editing controls.",
                    L"Striker Note", MB_OK | MB_ICONERROR);
        if (richEdit) FreeLibrary(richEdit);
        CoUninitialize();
        return 1;
    }

    App app;
    app.launchProperty = name.c_str();
    app.frameClock = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                            TIMER_MODIFY_STATE | SYNCHRONIZE);
    app.instance = instance;
    WNDCLASSW type{};
    type.lpfnWndProc = windowProc;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(appIconId));
    type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    type.lpszClassName = windowClass;
    RegisterClassW(&type);
    const HWND window = CreateWindowExW(0, windowClass, L"Striker Note", WS_OVERLAPPEDWINDOW |
                                       WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 1080, 740,
                                       nullptr, nullptr, instance, &app);
    if (!window || !SetPropW(window, name.c_str(), reinterpret_cast<HANDLE>(1))) {
        if (window) DestroyWindow(window);
        FreeLibrary(richEdit);
        CoUninitialize();
        return 1;
    }
    ACCEL shortcuts[] = {
        {FVIRTKEY | FCONTROL, 'O', openVaultId},
        {FVIRTKEY | FCONTROL, 'P', searchId},
        {FVIRTKEY | FCONTROL, 'F', findId},
        {FVIRTKEY | FCONTROL | FSHIFT, 'O', openNoteId},
        {FVIRTKEY | FCONTROL | FSHIFT, 'B', sidebarId},
        {FVIRTKEY | FCONTROL, 'S', saveId},
        {FVIRTKEY | FCONTROL, 'E', previewId},
        {FVIRTKEY | FCONTROL, 'W', closeTabId},
        {FVIRTKEY | FCONTROL, VK_TAB, nextTabId},
        {FVIRTKEY | FCONTROL | FSHIFT, VK_TAB, prevTabId},
        {FVIRTKEY | FCONTROL, VK_RETURN, followLinkId},
        {FVIRTKEY | FALT, VK_LEFT, backId}
    };
    const HACCEL accelerator = CreateAcceleratorTableW(shortcuts, static_cast<int>(std::size(shortcuts)));
    SetWindowPos(window, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    ShowWindow(window, SW_SHOWMAXIMIZED);
    if (path.empty()) app.restore();
    else app.openLaunchPath(path);
    PostMessageW(window, WM_TIMER, updateTimer, 0);

    MSG message{};
    const auto dispatch = [&] {
        if (!app.searchKeys(message) && !markdownShortcut(message, app.editorView()) &&
            !TranslateAcceleratorW(window, accelerator, &message) &&
            !(message.message == WM_KEYDOWN && message.wParam == VK_TAB &&
              message.hwnd != app.editorView() && IsDialogMessageW(window, &message))) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    };
    bool quitting = false;
    while (!quitting) {
        if (!app.launchRequests.empty() && IsWindow(window)) app.acceptLaunches();
        // A synchronous window message can start motion while we are idle.
        // Always include the clock in the wait, even before it is armed.
        // Populate large folders in idle slices. Pending input, paint and
        // the next animation deadline all take priority over more inserts.
        const auto ready = MsgWaitForMultipleObjectsEx(app.frameClock ? 1 : 0, &app.frameClock,
            app.inserting ? 0 : INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (ready == WAIT_TIMEOUT) {
            app.insertDirectory();
            continue;
        }
        if (ready == WAIT_FAILED) {
            if (!app.frameClock) break;
            CloseHandle(app.frameClock);
            app.frameClock = nullptr;
            app.frameClockArmed = false;
            app.armFrameClock();
            continue;
        }
        const bool tick = app.frameClock && ready == WAIT_OBJECT_0;
        const auto limit = SidebarLayout::Clock::now() + std::chrono::milliseconds(2);
        do {
            if (!PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) break;
            if (message.message == WM_QUIT) {
                quitting = true;
                break;
            }
            dispatch();
        } while (tick && SidebarLayout::Clock::now() < limit);
        if (tick && !quitting && app.frameClockArmed && IsWindow(window)) {
            app.scheduleNextFrame();
            app.stepFrame();
        }
    }
    DestroyAcceleratorTable(accelerator);
    FreeLibrary(richEdit);
    CoUninitialize();
    return static_cast<int>(message.wParam);
}
