#include "dialog.h"
#include "appearance.h"
#include "glass_panel.h"
#include "sidebar_drag.h"
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <richedit.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <uxtheme.h>

#include "navigation.h"
#include "explorer.h"
#include "vault_tree.h"
#include "vault_links.h"
#include "link_edit.h"
#include "metadata.h"
#include "workspace.h"
#include "vault_paths.h"
#include "note_io.h"
#include "editor_view.h"
#include "preview.h"
#include "search_panel.h"
#include "tabs.h"
#include "ui.h"
#include "updater.h"
#include "version.h"
#include "sidebar_view.h"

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
constexpr UINT backId = 104, forwardId=153;
constexpr UINT followLinkId = 105;
constexpr UINT themeId = 106;
constexpr UINT closeTabId = 107;
constexpr UINT nextTabId = 108;
constexpr UINT prevTabId = 109;
constexpr UINT sidebarId = 110;
constexpr UINT outlineId=154, outlineListId=155;
constexpr UINT_PTR outlineTimer=27;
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
constexpr UINT newTabId = 128;
constexpr UINT newNoteId = 129;
constexpr UINT goToId = 130;
constexpr UINT loadingId = 131;
constexpr UINT undoMoveId=146;
constexpr UINT_PTR undoMoveTimer=7;
constexpr UINT hotkeysPageId = 139, updatesPageId = 140, filterId = 141, bindingsId = 142,
               changeKeyId = 143, resetKeyId = 144, keyHintId = 145;
constexpr UINT paletteId = 132, insertLinkId = 138;
constexpr UINT boldId = 133, italicId = 134, strikeId = 135, highlightId = 136, inlineCodeId = 137;

struct Command {
    WORD id;
    const wchar_t* label;
    WORD key = 0;
    BYTE modifiers = FCONTROL;
    std::wstring_view marker{};
    std::wstring shortcut() const {
        if (!key) return {};
        std::wstring name = modifiers & FALT ? L"Alt+" : L"Ctrl+";
        if (modifiers & FSHIFT) name += L"Shift+";
        switch (key) {
            case VK_TAB: return name + L"Tab";
            case VK_RETURN: return name + L"Enter";
            case VK_LEFT: return name + L"Left";
            case VK_OEM_COMMA: return name + L",";
            default: return name + static_cast<wchar_t>(key);
        }
    }
};
constexpr UINT tagExplorerId=151, addPropertyId=152;
constexpr Command defaultCommands[]{
    {tagExplorerId,L"Explore tags"}, {addPropertyId,L"Add property"},
    {searchId, L"Go to file", 'O'}, {newNoteId, L"New note", 'N'}, {newTabId, L"New tab", 'T'},
    {findId, L"Find in note", 'F'}, {openVaultId, L"Open vault"},
    {openNoteId, L"Open file from disk", 'O', FCONTROL | FSHIFT},
    {insertLinkId, L"Insert Markdown link", 'K'},
    {boldId, L"Toggle bold", 'B', FCONTROL, L"**"},
    {italicId, L"Toggle italic", 'I', FCONTROL, L"*"},
    {strikeId, L"Toggle strikethrough", 0, 0, L"~~"},
    {highlightId, L"Toggle highlight", 0, 0, L"=="},
    {inlineCodeId, L"Toggle inline code", 0, 0, L"\x60"},
    {previewId, L"Toggle Live Preview / Source", 'E'},
    {sidebarId, L"Toggle sidebar", 'B', FCONTROL | FSHIFT},
    {themeId, L"Toggle light / dark theme"}, {settingsId, L"Open settings", VK_OEM_COMMA},
    {saveId, L"Save note", 'S'}, {closeTabId, L"Close tab", 'W'},
    {nextTabId, L"Next tab", VK_TAB}, {prevTabId, L"Previous tab", VK_TAB, FCONTROL | FSHIFT},
    {followLinkId, L"Follow link", VK_RETURN}, {backId, L"Go back", VK_LEFT, FALT},
    {paletteId, L"Command palette", 'P'}, {forwardId,L"Go forward",VK_RIGHT,FALT}
};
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
constexpr UINT savedMessage = WM_APP + 9;
constexpr UINT renameMessage = WM_APP + 10;
constexpr UINT suggestMessage = WM_APP + 11;
constexpr UINT embedsMessage = WM_APP + 12, anchorsMessage=WM_APP+13;
constexpr ULONG_PTR openPathRequest = 1;
constexpr DWORD launchPathLimit = 32768;

// Ephemeral sessions support isolated automation without opening the user's
// vault, writing preferences, contacting GitHub or forwarding to another app.
const bool ephemeral = GetEnvironmentVariableW(L"STRIKER_NOTE_EPHEMERAL", nullptr, 0) != 0;

std::wstring instanceName() {
    if (ephemeral) return L"Local\\Wolvido.StrikerNote.Test." + std::to_wstring(GetCurrentProcessId());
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
    if (ephemeral) return {};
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
    if (ephemeral) return;
    RegSetKeyValueW(HKEY_CURRENT_USER, settingsKey, name, REG_SZ, value.c_str(),
                    static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

LRESULT CALLBACK treeProc(HWND sender, UINT message, WPARAM wParam, LPARAM lParam,
                          UINT_PTR, DWORD_PTR data);
LRESULT CALLBACK titleProc(HWND title, UINT message, WPARAM wParam, LPARAM lParam,
                           UINT_PTR, DWORD_PTR data);

class App {
public:
    std::vector<Command> commands{std::begin(defaultCommands), std::end(defaultCommands)};
    HACCEL accelerator{};
    UINT editingShortcut{};

    void buildShortcuts() {
        std::vector<ACCEL> keys;
        for (const auto& cmd : commands)
            if (cmd.key) keys.push_back({static_cast<BYTE>(FVIRTKEY | cmd.modifiers), cmd.key, cmd.id});
        const auto next = CreateAcceleratorTableW(keys.data(), static_cast<int>(keys.size()));
        if (next) {
            if (accelerator) DestroyAcceleratorTable(accelerator);
            accelerator = next;
        }
    }

    static bool assignable(WORD key, BYTE flags) {
        if (flags != FCONTROL && flags != (FCONTROL | FSHIFT)) return false;
        if (key >= '0' && key <= '9') return true;
        return key >= 'A' && key <= 'Z' && !wcschr(L"ACVXYZ", key);
    }

    void loadShortcuts() {
        for (auto& cmd : commands) {
            if (cmd.id == paletteId) continue;
            const auto value = getSetting((L"Shortcut" + std::to_wstring(cmd.id)).c_str());
            if (value.size() == 2 && assignable(value[1], static_cast<BYTE>(value[0]))) {
                cmd.modifiers = static_cast<BYTE>(value[0]);
                cmd.key = value[1];
            }
        }
        buildShortcuts();
    }

    HWND hotkeysPage{}, updatesPage{}, keyFilter{}, keyList{}, keyHint{}, changeKey{}, resetKey{};
    ScrollRail keyRail;
    SidebarView outlineView;
    SidebarLayout outlineRows;
    std::size_t outlineSelection=SidebarLayout::none;
    std::optional<double> outlineGrip;
    NoteRef outlineNote;
    HWND outlineButton{}, outlineList{};
    bool outlineOpen=false;
    std::vector<long> headingStarts;
    Appearance appearance;
    GlassPanel material;
    HWND appearancePage{};
    UINT settingsPage=hotkeysPageId;
    bool keyError=false;
    UINT recording{};

    Command* selectedBinding() {
        const auto row = SendMessageW(keyList, LB_GETCURSEL, 0, 0);
        if (row == LB_ERR) return nullptr;
        const auto index = SendMessageW(keyList, LB_GETITEMDATA, row, 0);
        return static_cast<size_t>(index) < commands.size() ? &commands[index] : nullptr;
    }

    void hint(const std::wstring& message, bool error = false) {
        keyError = error;
        SetWindowTextW(keyHint, message.c_str());
    }

    void bindingSelected() {
        recording = 0;
        const auto* cmd = selectedBinding();
        EnableWindow(changeKey, cmd != nullptr);
        EnableWindow(resetKey, cmd && cmd->shortcut() != defaultCommands[cmd-commands.data()].shortcut());
        hint(cmd ? L"Double-click a command or press F2 to change its shortcut." :
                   L"No matching commands. Try another name or key.");
        keyRail.update(settingsPage==hotkeysPageId && settingsSelected() ? keyList : nullptr);
    }

    void filterBindings(UINT keep = 0) {
        wchar_t query[128]{};
        GetWindowTextW(keyFilter, query, 128);
        SendMessageW(keyList, WM_SETREDRAW, FALSE, 0);
        SendMessageW(keyList, LB_RESETCONTENT, 0, 0);
        LRESULT selected = 0;
        for (auto& cmd : commands) {
            if (cmd.id == paletteId) continue;
            const auto name = std::wstring(cmd.label) + L" " + cmd.shortcut();
            if (*query && FindStringOrdinal(FIND_FROMSTART, name.c_str(), -1, query, -1, TRUE) < 0) continue;
            const auto row = SendMessageW(keyList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
            SendMessageW(keyList, LB_SETITEMDATA, row, &cmd - commands.data());
            if (cmd.id == keep) selected = row;
        }
        SendMessageW(keyList, LB_SETCURSEL, selected, 0);
        SendMessageW(keyList, WM_SETREDRAW, TRUE, 0);
        bindingSelected();
        InvalidateRect(keyList, nullptr, FALSE);
    }

    void drawBinding(const DRAWITEMSTRUCT& item) const {
        const auto& theme = ui::colors();
        const auto dc = item.hDC;
        const auto dpi = GetDpiForWindow(window);
        const auto px = [dpi](int value) { return MulDiv(value,dpi,96); };
        RECT row = item.rcItem;
        ui::fill(dc, row, theme.paper);
        if (item.itemID == UINT(-1) || item.itemData >= commands.size()) return;
        const auto& cmd = commands[item.itemData];
        const auto selected = item.itemState & ODS_SELECTED;
        InflateRect(&row, -px(2), -px(2));
        if (selected) ui::rounded(dc, row, theme.selection, px(6));
        const auto saved = SaveDC(dc);
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, uiFont);
        auto key = cmd.shortcut();
        const bool listening = recording == cmd.id;
        if (listening) key = L"Press keys…";
        else if (key.empty()) key = L"Unassigned";
        SIZE size{};
        GetTextExtentPoint32W(dc,key.data(),static_cast<int>(key.size()),&size);
        RECT pill = row;
        pill.right -= px(12);
        pill.left = pill.right - size.cx - px(20);
        InflateRect(&pill, 0, -px(6));
        ui::rounded(dc,pill,listening ? theme.action : theme.toolbar,px(5));
        SetTextColor(dc,listening ? theme.actionText : cmd.key ? theme.text : theme.secondary);
        constexpr UINT flags = DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;
        DrawTextW(dc,key.c_str(),-1,&pill,flags | DT_CENTER);
        row.left += px(12);
        row.right = pill.left - px(8);
        SetTextColor(dc,theme.text);
        DrawTextW(dc,cmd.label,-1,&row,flags);
        RestoreDC(dc,saved);
    }

    std::wstring assignShortcut(UINT id, WPARAM key) {
        auto it = std::ranges::find(commands, id, &Command::id);
        if (it == commands.end()) return L"Command unavailable.";
        auto next = defaultCommands[it - commands.begin()];
        const bool reset = key == VK_BACK;
        if (!reset) {
            next.key = static_cast<WORD>(key);
            next.modifiers = (GetKeyState(VK_CONTROL) < 0 ? FCONTROL : 0) |
                             (GetKeyState(VK_SHIFT) < 0 ? FSHIFT : 0);
            if (!assignable(next.key, next.modifiers))
                return L"Use Ctrl or Ctrl+Shift with a non-reserved letter or digit.";
        }
        for (const auto& other : commands)
            if (next.key && next.id != other.id && next.key == other.key && next.modifiers == other.modifiers)
                return next.shortcut() + L" is assigned to " + other.label + L". Choose another shortcut.";
        *it = next;
        setSetting((L"Shortcut" + std::to_wstring(it->id)).c_str(), reset ? std::wstring{} :
            std::wstring{static_cast<wchar_t>(it->modifiers),static_cast<wchar_t>(it->key)});
        buildShortcuts();
        return {};
    }

    void startRecording() {
        if (const auto* cmd = selectedBinding()) {
            SetFocus(keyList);
            recording = cmd->id;
            hint(L"Press Ctrl or Ctrl+Shift with a letter or digit. Esc cancels.");
            InvalidateRect(keyList,nullptr,FALSE);
        }
    }

    void applyBinding(WPARAM key) {
        const auto* cmd = selectedBinding();
        if (!cmd) return;
        const UINT id = cmd->id;
        const auto error = assignShortcut(id,key);
        if (!error.empty()) { hint(error,true); return; }
        SetFocus(keyList);
        filterBindings(id);
        if (selectedBinding() != cmd) {
            SetWindowTextW(keyFilter, L"");
            filterBindings(id);
        }
        hint(std::wstring(cmd->label) + (key == VK_BACK ? L" restored to default." : L" shortcut saved."));
    }

    bool editShortcut(const MSG& msg) {
        if (settingsSelected() && settingsPage==hotkeysPageId && !searchPanel.visible()) {
            if (recording && msg.message == WM_LBUTTONDOWN) bindingSelected();
            if (msg.message == WM_KEYDOWN && msg.hwnd == keyList) {
                if (recording) {
                    if (msg.wParam == VK_ESCAPE) bindingSelected();
                    else if (msg.wParam != VK_CONTROL && msg.wParam != VK_SHIFT) applyBinding(msg.wParam);
                    InvalidateRect(keyList,nullptr,FALSE);
                    return true;
                }
                if (msg.wParam == VK_F2 || msg.wParam == VK_RETURN) { startRecording(); return true; }
            }
            if (msg.message == WM_KEYDOWN && msg.hwnd == keyFilter &&
                (msg.wParam == VK_DOWN || msg.wParam == VK_RETURN)) {
                SetFocus(keyList);
                if (msg.wParam == VK_RETURN) startRecording();
                return true;
            }
        }
        if (!searchPanel.visible() || !searchPanel.commands()) {
            editingShortcut = 0;
            return false;
        }
        if (msg.message == WM_LBUTTONDOWN && editingShortcut) {
            editingShortcut = 0;
            searchPanel.show(true);
        }
        if (msg.message != WM_KEYDOWN) return false;
        if (!editingShortcut) {
            if (msg.wParam != VK_F2) return false;
            editingShortcut = searchPanel.selectedCommand();
            if (!editingShortcut) return true;
            const auto it = std::ranges::find(commands, editingShortcut, &Command::id);
            searchPanel.show(true);
            searchPanel.setHits({}, (std::wstring(it->label) +
                L"\nPress Ctrl or Ctrl+Shift and a letter or digit.\nBackspace resets. Esc cancels.").c_str());
            searchPanel.shortcutPrompt(L"Waiting for shortcut…");
            return true;
        }
        if (msg.wParam == VK_CONTROL || msg.wParam == VK_SHIFT) return true;
        if (msg.wParam != VK_ESCAPE) {
            const auto error = assignShortcut(editingShortcut, msg.wParam);
            if (!error.empty()) { searchPanel.shortcutPrompt(error); return true; }
        }
        editingShortcut = 0;
        searchPanel.show(true);
        return true;
    }

    HWND window{};
    const wchar_t* launchProperty{};
    HWND tree{};
    HWND treeSurface{};
    HWND vaultName{};
    HWND emptyState{}, newNoteButton{}, goToButton{}, loading{};
    HWND status{},undoMoveButton{};
    struct MoveRecord {
        fs::path original,current;
        DWORD volume,high,low;
        FILETIME created;
        bool matches(const BY_HANDLE_FILE_INFORMATION& info) const {
            return volume==info.dwVolumeSerialNumber && high==info.nFileIndexHigh &&
                   low==info.nFileIndexLow && CompareFileTime(&created,&info.ftCreationTime)==0;
        }
    };
    std::optional<MoveRecord> recentMove;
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
    VaultCatalog catalog;
    VaultRevision snapshot;
    VaultTree hierarchy;
    std::optional<WikiTarget> waitingLink;
    EditorSurface editorSurface;
    Workspace documents;
    bool confirmingDiscard = false;
    Document* current() const { return documents.current(); }
    bool settingsOpen() const { return documents.settingsOpen(); }
    bool settingsSelected() const { return documents.settingsSelected(); }
    const auto& tabs() const { return documents.tabs(); }
    TabStrip tabStrip;
    SidebarSplitter splitter;
    SidebarLayout sidebar;
    std::optional<double> thumbGrab;
    SidebarView treeView;
    ScrollRail editorRail;
    WheelScroll wheel;
    HANDLE frameClock{};
    bool frameClockArmed = false;
    SidebarLayout::Time nextFrame{};
    SidebarLayout::Clock::duration framePeriod{};
    bool frameTimerArmed = false;
    VaultLinks links;
    std::future<EmbedMap> embedJob;
    NoteRef embedHost;
    RenameAccess* activeRename() const { return renameJob.valid() ? renameAccess.get() : nullptr; }
    std::shared_ptr<RenameAccess> renameAccess;
    std::future<RenameLinks> renameJob;
    HWND suggestions{};
    std::vector<LinkSuggestion> matches;
    int highlighted = 0, matchHeight = 0;
    long linkFrom = 0, linkCaret = 0;
    bool suggestionQueued = false;
    std::future<std::vector<LinkSuggestion>> anchorJob;
    NoteRef anchorHost;
    TextBuffer::Snapshot anchorSource;
    long anchorFrom=0,anchorCaret=0;
    bool retryAnchors=false;
    unsigned tagGeneration = 0;
    bool completingTag = false;
    bool insertingTag = false;
    SearchPanel searchPanel;
    Updater updater;
    bool automaticUpdates = !ephemeral && getSetting(L"AutomaticUpdates") != L"off";
    VaultSearch searchIndex;
    std::wstring sentSearch;
    unsigned searchGeneration = 0;
    bool finding = false;
    std::vector<std::pair<long, long>> findMatches;
    int findCurrent = -1;
    std::deque<fs::path> launchRequests;
    bool livePreview = getSetting(L"EditorMode") != L"source";
    bool sidebarVisible = true;
    double sidebarPhase = 1;
    std::optional<SidebarLayout::Time> slideTick;
    int sidebarWidth = 242, dragStartWidth = 242;
    std::optional<int> pendingSidebarWidth;
    bool draggingSidebar = false;
    bool scrollLayoutQueued = false;
    std::wstring titleError;
    bool feedbackVisible = false;
    bool feedbackError = false;

    ~App() {
        if (frameClock) CloseHandle(frameClock);
        for (auto font : {uiFont, headingFont, editorFont, titleFont}) {
            if (font) DeleteObject(font);
        }
    }

    HWND editorView() const { return current() ? current()->view.window() : nullptr; }

    const fs::path& note() const {
        static const fs::path empty;
        return current() ? current()->path() : empty;
    }

    HWND control(const wchar_t* name, const wchar_t* text, DWORD style, UINT id = 0) const {
        return CreateWindowExW(0, name, text, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | style,
                               0, 0, 0, 0, window,
                               reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), instance, nullptr);
    }

    bool createControls() {
        loading = control(L"STATIC", L"", SS_OWNERDRAW, loadingId);
        newNoteButton = control(L"BUTTON", L"New note", WS_TABSTOP | BS_OWNERDRAW, newNoteId);
        goToButton = control(L"BUTTON", L"Go to file", WS_TABSTOP | BS_OWNERDRAW, goToId);
        const auto savedWidth = getSetting(L"SidebarWidth");
        if (!savedWidth.empty()) {
            wchar_t* end = nullptr;
            const auto value = wcstol(savedWidth.c_str(), &end, 10);
            if (!*end && value >= 154 && value <= sidebarMaximum)
                sidebarWidth = static_cast<int>(std::max<long>(value, sidebarMinimum));
        }
        searchButton = control(L"BUTTON", L"Find a note", WS_TABSTOP | BS_OWNERDRAW, searchId);
        settingsButton = control(L"BUTTON", L"Settings", WS_TABSTOP | BS_OWNERDRAW, settingsId);
        settingsTitle = control(L"STATIC", L"Settings", SS_NOPREFIX);
        appearance.create(window);
        material.create(window,instance);
        appearancePage=control(L"BUTTON",L"Appearance",WS_TABSTOP|BS_OWNERDRAW,Appearance::pageId);
        hotkeysPage = control(L"BUTTON", L"Keyboard shortcuts", WS_TABSTOP | BS_OWNERDRAW, hotkeysPageId);
        updatesPage = control(L"BUTTON", L"Updates", WS_TABSTOP | BS_OWNERDRAW, updatesPageId);
        keyFilter = control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, filterId);
        SendMessageW(keyFilter, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search commands or shortcuts…"));
        SendMessageW(keyFilter, EM_SETLIMITTEXT, 127, 0);
        SendMessageW(keyFilter, EM_SETMARGINS, EC_LEFTMARGIN, 10);
        outlineButton=control(L"BUTTON",L"Show outline",WS_TABSTOP|BS_OWNERDRAW,outlineId);
        outlineList=control(L"STATIC",L"Outline",SS_NOTIFY|WS_TABSTOP,outlineListId);
        if(!outlineButton || !outlineList || !outlineView.initialize() ||
           !SetWindowSubclass(outlineList,outlineProc,1,reinterpret_cast<DWORD_PTR>(this))) return false;
        ShowWindow(outlineList,SW_HIDE);
        keyList = control(L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOINTEGRALHEIGHT |
            LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOTIFY, bindingsId);
        keyHint = control(L"STATIC", L"", SS_NOPREFIX, keyHintId);
        changeKey = control(L"BUTTON", L"Change shortcut", WS_TABSTOP | BS_OWNERDRAW, changeKeyId);
        resetKey = control(L"BUTTON", L"Restore default", WS_TABSTOP | BS_OWNERDRAW, resetKeyId);
        if (!keyList || !keyFilter || !keyHint || !changeKey || !resetKey || !appearancePage || !hotkeysPage || !updatesPage ||
            !keyRail.attach(window, instance)) return false;
        SetWindowSubclass(keyList, [](HWND hwnd, UINT event, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) -> LRESULT {
            if (event == WM_NCPAINT) return 0;
            const auto result = DefSubclassProc(hwnd,event,wp,lp);
            if (event == WM_VSCROLL || event == WM_MOUSEWHEEL || event == WM_KEYDOWN) {
                auto app=reinterpret_cast<App*>(data);
                app->keyRail.update(hwnd);
            }
            return result;
        }, 1, reinterpret_cast<DWORD_PTR>(this));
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
        ui::themeHint(findInput);
        SendMessageW(findInput, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Find in this note…"));
        SendMessageW(findInput, EM_SETLIMITTEXT, 512, 0);
        title = control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, titleId);
        suggestions = control(L"STATIC", L"Link suggestions", SS_OWNERDRAW | SS_NOTIFY, 150);
        ShowWindow(suggestions, SW_HIDE);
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
        undoMoveButton=control(L"BUTTON",L"Undo",WS_TABSTOP|BS_OWNERDRAW,undoMoveId);
        status = control(L"STATIC", L"", SS_LEFTNOWORDWRAP | SS_CENTERIMAGE | SS_PATHELLIPSIS);
        if (!loading || !newNoteButton || !goToButton || !title || !feedback || !previewButton || !themeButton || !sidebarButton ||
            !minimizeButton || !maximizeButton || !closeWindowButton || !vaultName ||
            !emptyState || !treeSurface || !tree || !undoMoveButton || !status || !searchButton || !findInput ||
            !findPrevious || !findNext || !findClose || !findStatus || !settingsButton ||
            !settingsTitle || !settingsVersion || !updateCheck || !updateInstall || !updateAuto ||
            !updateStatus || !updateProgress)
            return false;
        if (!searchPanel.attach(window, instance, [this](std::wstring query) { requestSearch(std::move(query)); },
                [this](SearchHit hit) { openSearchHit(hit); }, [this] { closeSearch(); }))
            return false;
        if (!tabStrip.attach(window, instance, [this](std::size_t index, bool close) {
                if (settingsOpen() && index == tabs().size()) {
                    if (close) closeSettings();
                    else showSettings();
                } else if (close) closeTab(index);
                else if (index < tabs().size()) selectTab(index);
            }, [this] { newTab(); }, [this](std::size_t index) {
                if(index>=tabs().size() || tabs()[index]->path().empty()) return;
                auto& pinned=tabs()[index]->pinned;
                pinned=!pinned;
                update();
            }))
            return false;
        if (!treeView.initialize() ||
            !splitter.attach(window, instance, [this](int x, bool commit) { resizeSidebar(x, commit); }) ||
            !editorSurface.create(window, instance) ||
            !editorRail.attach(window, instance) ||
            !SetWindowSubclass(treeSurface, treeProc, 1, reinterpret_cast<DWORD_PTR>(this)) ||
            !SetWindowSubclass(tree, treeProc, 1, reinterpret_cast<DWORD_PTR>(this)) ||
            !SetWindowSubclass(title, titleProc, 1, reinterpret_cast<DWORD_PTR>(this)))
            return false;
        SetWindowPos(loading, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        setFonts();
        applyTheme(false);
        material.load(getSetting(L"WindowMaterial"));
        update();
        SetTimer(window, refreshTimer, 1000, nullptr);
        SetTimer(window, updateTimer, 60000, nullptr);
        syncUpdateControls();
        return true;
    }

    void bindEditor(Document& doc) {
        doc.view.imageLocation(root, doc.path().parent_path());
        doc.view.attachmentWidth([](std::optional<unsigned> value) {
            if (value) setSetting(L"ImageWidth",std::to_wstring(*value));
            return static_cast<unsigned>(std::clamp(_wtoi(getSetting(L"ImageWidth").c_str()),0,4096));
        });
        doc.view.bind(doc.preview,
            [this, &doc](WPARAM input) { return current() == &doc && scrollWheel(input); },
            [this, &doc] { if (current() == &doc) stopWheel(); },
            [this, &doc](long position) { return current() == &doc && followAt(position); },
            [this, &doc] { if (current() == &doc) queueScrollbars(); },
            [this, &doc] {
                doc.session.edited(GetTickCount64());
                if(outlineOpen && current()==&doc) SetTimer(window,outlineTimer,120,nullptr);
                scheduleAutosave();
                if (current() == &doc) refreshFind(false);
                if (current() == &doc && !insertingTag && !suggestionQueued && GetFocus() == editorView()) {
                    suggestionQueued = PostMessageW(window, suggestMessage, 0, 0) != 0;
                }
                update();
            }, [&doc] { return doc.dirty(); });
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
        for (auto control : {sidebarButton, previewButton, themeButton, tree, status, findInput, findStatus,
                             settingsVersion, updateAuto, updateStatus, keyFilter, keyHint, keyList})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont), TRUE);
        SendMessageW(keyList, LB_SETITEMHEIGHT, 0, MulDiv(42,dpi,96));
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

    struct WorkspaceBounds {
        RECT area{};
        UINT dpi{};
        int sidebar{}, expandedWidth{};
        int toolbar{};
        int footer{};
        int line{};

        int px(int dip) const { return MulDiv(dip, dpi, 96); }
    };

    int minContentWidth() const {
        return outlineOpen && current() && !settingsSelected() ? 468 : 366;
    }

    WorkspaceBounds workspace() const {
        RECT area{};
        GetClientRect(window, &area);
        const auto dpi = GetDpiForWindow(window);
        const auto minimum = MulDiv(sidebarMinimum, dpi, 96);
        const auto limit = std::max(minimum, std::min(MulDiv(sidebarMaximum, dpi, 96),
                             static_cast<int>(area.right) - MulDiv(minContentWidth(), dpi, 96)));
        const int expanded = std::clamp(MulDiv(sidebarWidth, dpi, 96), minimum, limit);
        const double t = sidebarPhase;
        const int side = static_cast<int>(expanded*t*t*(3-2*t)+0.5);
        return {area, dpi, side, expanded, MulDiv(48, dpi, 96), MulDiv(34, dpi, 96),
                std::max(1, MulDiv(1, dpi, 96))};
    }

    int outlineWidth(const WorkspaceBounds& view) const {
        if(!outlineOpen || !current() || settingsSelected()) return 0;
        return std::clamp(int(view.area.right)-view.sidebar-view.px(300),view.px(150),view.px(238));
    }

    void refreshOutline() {
        KillTimer(window,outlineTimer);
        auto doc=outlineOpen && !settingsSelected()?current():nullptr;
        auto ref=doc?doc->reference():NoteRef{};
        std::vector<SidebarLayout::Row> rows;
        std::vector<long> starts;
        if(doc) {
            auto& preview=doc->preview;
            preview.updateSnapshot(doc->view.content());
            const auto& lines=preview.lines();
            for(size_t i=0;i<lines.size();++i) {
                const int level=MarkdownPreview::headingLevel(lines,i);
                if(!level) continue;
                auto label=preview.formatLine(lines[i]).text;
                if(label.empty()) continue;
                rows.push_back({nullptr,std::move(label),level-1,false,false});
                starts.push_back(lines[i].start);
            }
        }
        headingStarts=std::move(starts);
        if(ref==outlineNote && outlineRows.matches(rows)) return;
        if(ref!=outlineNote) outlineRows.jump(0);
        outlineNote=ref;
        outlineSelection=SidebarLayout::none;
        outlineRows.reset(std::move(rows));
        SetWindowTextW(outlineList,(L"Outline ("+std::to_wstring(headingStarts.size())+L")").c_str());
        InvalidateRect(outlineList,nullptr,FALSE);
    }

    void jumpHeading(size_t index) {
        if(!current() || index>=headingStarts.size()) return;
        auto from=location();
        auto pos=headingStarts[index];
        stopWheel();
        outlineSelection=index;
        InvalidateRect(outlineList,nullptr,FALSE);
        selectText(pos,pos);
        documents.remember(from,true);
        SetFocus(editorView());
    }

    static LRESULT CALLBACK outlineProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR data) {
        auto& app=*reinterpret_cast<App*>(data);
        auto& rows=app.outlineRows;
        auto& grip=app.outlineGrip;
        RECT r{};
        GetClientRect(hwnd,&r);
        const auto y=GET_Y_LPARAM(l);
        switch(msg) {
        case WM_ERASEBKGND: return 1;
        case WM_SIZE:
            app.outlineView.resize(hwnd);
            rows.resize(MulDiv(30,GetDpiForWindow(hwnd),96),r.bottom);
            InvalidateRect(hwnd,nullptr,FALSE);
            return 0;
        case WM_PAINT: {
            const auto& t=ui::colors();
            app.outlineView.paint(hwnd,r.right,app.railWidth(),rows,
                {glass::Area::panel,t.paper,t.text,8,12,L"No headings"},
                [&](size_t i){ return SidebarView::RowState{i==app.outlineSelection}; });
            return 0;
        }
        case WM_MOUSEWHEEL:
            if(app.scrollSidebar(rows,hwnd,w)) return 0;
            break;
        case WM_LBUTTONDOWN: {
            auto thumb=rows.thumb();
            if(thumb.size && GET_X_LPARAM(l)>=r.right-app.railWidth()) {
                rows.jump(rows.offset());
                if(y>=thumb.top && y<thumb.top+thumb.size) {
                    grip=y-thumb.top;
                    SetCapture(hwnd);
                } else rows.jump(rows.offset()+(y<thumb.top?-1:1)*double(r.bottom)/rows.rowPixels());
                InvalidateRect(hwnd,nullptr,FALSE);
            } else app.jumpHeading(rows.indexAt(y));
            return 0;
        }
        case WM_MOUSEMOVE: {
            if(grip) {
                auto travel=r.bottom-rows.thumb().size;
                if(travel>0) rows.jump((y-*grip)*rows.maximum()/travel);
            }
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
            TrackMouseEvent(&track);
            InvalidateRect(hwnd,nullptr,FALSE);
            return 0;
        }
        case WM_MOUSELEAVE: InvalidateRect(hwnd,nullptr,FALSE); return 0;
        case WM_LBUTTONUP: if(GetCapture()==hwnd) ReleaseCapture(); return 0;
        case WM_CAPTURECHANGED: grip.reset(); return 0;
        case WM_GETDLGCODE: return DLGC_WANTARROWS;
        case WM_KEYDOWN: {
            if(!rows.size()) break;
            auto& i=app.outlineSelection;
            if(w==VK_RETURN) {app.jumpHeading(i); return 0;}
            if(w==VK_HOME) i=0;
            else if(w==VK_END) i=rows.size()-1;
            else if(w==VK_DOWN) i=std::min(i+1,rows.size()-1);
            else if(w==VK_UP) i=i==SidebarLayout::none?0:i?i-1:0;
            else break;
            const double page=double(r.bottom)/rows.rowPixels();
            if(i<rows.offset()) rows.jump(double(i));
            else if(i+1>rows.offset()+page) rows.jump(i+1-page);
            InvalidateRect(hwnd,nullptr,FALSE);
            return 0;
        }
        }
        return DefSubclassProc(hwnd,msg,w,l);
    }

    RECT findBounds(const WorkspaceBounds& view) const {
        const int right = view.area.right - outlineWidth(view) - view.px(EditorView::sideInset);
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
        const int outline=outlineWidth(view);
        const int bodyWidth = std::max(0, width - left - outline);
        const int bodyHeight = std::max(0, height - top - view.footer - view.line);
        const int captionWidth = px(36);
        const int captionLeft = width - px(5) - captionWidth * 3;
        const int tabLeft = std::max(left + px(3), px(89));
        const int footer = height - view.footer;
        const int previewX = width - px(105);
        const int themeX = view.sidebar ? view.sidebar - px(42) : previewX - px(36);
        const int settingsX = themeX - px(32);
        // Slide the full tree offscreen without rewrapping or truncating its rows.
        const int slideX = view.sidebar - view.expandedWidth;
        const int treeWidth = view.expandedWidth - px(20);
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
        if (loading) place(loading, 0, 0, width, height);
        place(sidebarButton, px(12), px(8), px(32), px(32));
        place(searchButton, px(49), px(8), px(32), px(32));
        place(minimizeButton, captionLeft, px(6), captionWidth, px(34));
        place(maximizeButton, captionLeft + captionWidth, px(6), captionWidth, px(34));
        place(closeWindowButton, captionLeft + 2 * captionWidth, px(6), captionWidth, px(34));
        place(outlineButton,captionLeft-px(38),px(8),px(32),px(32));
        place(tabStrip.window(), tabLeft, 0, std::max(0, captionLeft - tabLeft - px(42)), view.toolbar);
        place(outlineList,width-outline+px(8),top+px(43),std::max(0,outline-px(10)),
              std::max(0,bodyHeight-px(51)),outline?SWP_SHOWWINDOW:SWP_HIDEWINDOW);
        const UINT sideShow = view.sidebar ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        place(vaultName, slideX + px(9), footer + px(2), view.expandedWidth - px(74) - px(12), view.footer - px(4), sideShow);
        place(treeSurface, slideX + px(10), top + px(3), treeWidth, treeHeight, sideShow);
        place(tree, slideX + px(10), top + px(3), viewportWidth, treeHeight, sideShow);
        place(splitter.window(), view.sidebar - px(4), top, px(8) + view.line,
              std::max(0, footer - top), slideTick ? SWP_HIDEWINDOW : sideShow);
        place(themeButton, themeX, footer + px(2), px(32), view.footer - px(4));
        place(settingsButton, settingsX, footer + px(2), px(32), view.footer - px(4));
        place(previewButton, previewX, footer + px(4), px(94), view.footer - px(8));
        const bool welcome = !current() && !settingsSelected();
        const int center = left + bodyWidth / 2;
        const int actionY = top + bodyHeight / 2;
        const int button = std::min(px(132), std::max(1, bodyWidth / 2 - px(16)));
        place(newNoteButton, center - (root.empty() ? button / 2 : button + px(5)), actionY,
              button, px(38), welcome ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        place(goToButton, center + px(5), actionY, button, px(38),
              welcome && !root.empty() ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        place(emptyState, left + px(20), actionY - px(54),
              std::max(0, bodyWidth - px(40)), px(32),
              !current() && !settingsSelected() ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        const int statusRight=(view.sidebar ? previewX : settingsX)-px(8);
        place(status,left+px(20),footer,std::max(0,statusRight-left-px(recentMove?92:20)),view.footer);
        place(undoMoveButton,statusRight-px(65),footer+px(3),px(65),view.footer-px(6),
              recentMove?SWP_SHOWWINDOW:SWP_HIDEWINDOW);
        const auto inset = px(EditorView::sideInset);
        const auto columnWidth = std::max(0, bodyWidth - 2 * inset);
        place(feedback, left + inset, top + px(current() ? 89 : 32), columnWidth, px(48),
              feedbackVisible && !settingsSelected() ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        const auto header = px(feedbackVisible ? 142 : 91);
        const bool showFind = finding && current() && !settingsSelected();
        const auto find = findBounds(view);
        const int findX = find.left + px(32);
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
        if (current()) {
            place(title, left + inset, top + px(32), columnWidth, px(52),
                  settingsSelected() ? SWP_HIDEWINDOW : SWP_SHOWWINDOW);
            // Keep enough surface for the widest viewport during the drag.
            // Only the logical width changes as the divider moves.
            const int editorWidth = outline ? bodyWidth : slideTick ? width - view.line : draggingSidebar
                ? std::max(bodyWidth, width - px(sidebarMinimum) - view.line) : bodyWidth;
            current()->view.setViewportWidth(draggingSidebar || slideTick
                ? std::optional(std::max(1, bodyWidth - railWidth)) : std::nullopt);
            place(editorView(), left, top + header, editorWidth, std::max(0, bodyHeight - header),
                  settingsSelected() ? SWP_HIDEWINDOW : 0);
        }
        const int settingsWidth = std::clamp(bodyWidth - px(48), 0, px(750));
        const int settingsLeft = left + (bodyWidth - settingsWidth) / 2;
        const UINT page = settingsSelected() ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        const UINT keys = settingsSelected() && settingsPage==hotkeysPageId ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        const UINT updates = settingsSelected() && settingsPage==updatesPageId ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        const bool smallPanel=settingsPage==GlassPanel::page && (bodyHeight<px(370) || settingsWidth<px(355));
        const int navTop=top+px(smallPanel?8:71);
        const int y=navTop+px(smallPanel?42:57);
        const int bottom = top + bodyHeight - px(16);
        if(settingsSelected()) SetWindowTextW(settingsTitle,settingsPage==GlassPanel::page?L"Window material":L"Settings");
        place(settingsTitle, settingsLeft, top + px(12), settingsWidth, px(50), smallPanel?SWP_HIDEWINDOW:page);
        int nav=std::min(px(132),settingsWidth/3);
        SetWindowTextW(hotkeysPage,nav<px(125)?L"Shortcuts":L"Keyboard shortcuts");
        int keysWidth=std::min(px(170),settingsWidth-nav*2);
        place(hotkeysPage,settingsLeft,navTop,keysWidth-px(5),px(34),page);
        place(appearancePage,settingsLeft+keysWidth,navTop,nav-px(5),px(34),page);
        place(updatesPage,settingsLeft+keysWidth+nav,navTop,nav-px(5),px(34),page);
        place(keyFilter, settingsLeft, y, settingsWidth, px(26), keys);
        place(keyList, settingsLeft, y + px(36), settingsWidth, std::max(0,bottom-y-px(120)), keys);
        place(keyHint, settingsLeft, bottom-px(78), settingsWidth, px(38), keys);
        place(changeKey, settingsLeft, bottom-px(34), px(146), px(34), keys);
        place(resetKey, settingsLeft + px(154), bottom-px(34), px(136), px(34), keys);
        place(settingsVersion, settingsLeft, y, settingsWidth, px(26), updates);
        place(updateAuto, settingsLeft, y + px(34), settingsWidth, px(36), updates);
        place(updateCheck, settingsLeft, y + px(84), px(150), px(34), updates);
        place(updateInstall, settingsLeft + px(158), y + px(84), px(140), px(34),
              updater.release ? updates : SWP_HIDEWINDOW);
        place(updateStatus, settingsLeft, y + px(130), settingsWidth, px(46), updates);
        place(updateProgress, settingsLeft, y + px(180), std::min(settingsWidth, px(430)), px(12),
              updater.state == Updater::State::downloading ? updates : SWP_HIDEWINDOW);
        if (!positions || !EndDeferWindowPos(positions)) {
            if (damage) DeleteObject(damage);
            return;
        }
        material.layout(settingsLeft,y,settingsWidth,bottom-y,
                        settingsSelected() && settingsPage==GlassPanel::page,uiFont,headingFont);
        appearance.layout(settingsLeft,y,settingsWidth,bottom-y,
                          settingsSelected() && settingsPage==Appearance::pageId,GetDpiForWindow(window));
        if (!previousSidebar)
            SetWindowTextW(maximizeButton, IsZoomed(window) ? L"Restore window" : L"Maximize");
        syncScrollbars();
        if (!previousSidebar) searchPanel.fit();
        if (damage) {
            RedrawWindow(window, nullptr, damage, RDW_INVALIDATE | RDW_ALLCHILDREN);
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
        glass::paint(dc,state.rcPaint,settingsSelected()?glass::Area::panel:glass::Area::editor,theme.paper,window);
        glass::paint(dc,{0,0,width,view.toolbar},glass::Area::tabs,theme.toolbar,window);
        if (view.sidebar) {
            glass::paint(dc,{0,0,view.sidebar,height},glass::Area::sidebar,theme.sidebar,window);
            ui::fill(dc, {view.sidebar, 0, view.sidebar + view.line, height}, theme.rule);
        }
        const int footer = height - view.footer;
        if(int outline=outlineWidth(view)) {
            const int x=width-outline;
            glass::paint(dc,{x,view.toolbar,width,footer},glass::Area::panel,theme.paper,window);
            ui::fill(dc,{x,view.toolbar,x+1,footer},theme.rule);
            RECT r{x+view.px(16),view.toolbar,width,view.toolbar+view.px(44)};
            const int saved=SaveDC(dc);
            SelectObject(dc,headingFont);
            SetTextColor(dc,theme.text);
            SetBkMode(dc,TRANSPARENT);
            DrawTextW(dc,L"Outline",-1,&r,DT_SINGLELINE|DT_VCENTER);
            RestoreDC(dc,saved);
        }
        ui::fill(dc, {0, footer - view.line, width, footer}, theme.rule);
        if (finding && current() && !settingsSelected()) {
            auto find = findBounds(view);
            ui::rounded(dc, find, theme.rule, view.px(7));
            InflateRect(&find, -view.line, -view.line);
            ui::rounded(dc, find, theme.toolbar, view.px(6));
            find.right = find.left + view.px(30);
            ui::drawIcon(dc,find,view.dpi,ui::Icon::search,theme.secondary);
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
        if (animateTree() && !IsIconic(window)) {
            slideTick = SidebarLayout::Clock::now();
            armFrameClock();
        } else {
            slideTick.reset();
            sidebarPhase = sidebarVisible ? 1 : 0;
            layout();
        }
        SetWindowTextW(sidebarButton, sidebarVisible ? L"Hide file sidebar" : L"Show file sidebar");
        InvalidateRect(sidebarButton,nullptr,FALSE);
        InvalidateRect(searchButton,nullptr,FALSE);
        if (current() && !settingsSelected()) SetFocus(editorView());
    }

    void resizeSidebar(int x, bool commit) {
        stopTreeWheel();
        const auto view = workspace();
        if (!view.dpi) return;
        const auto available = MulDiv(view.area.right, 96, view.dpi);
        const auto maximum = std::clamp(available - minContentWidth(), sidebarMinimum, sidebarMaximum);
        const auto next = std::clamp(MulDiv(x, 96, view.dpi), sidebarMinimum, maximum);
        if (!commit) {
            if (!draggingSidebar && next == sidebarWidth) return;
            if (!draggingSidebar) dragStartWidth = sidebarWidth;
            draggingSidebar = true;
            if (next == sidebarMinimum) {
                ReleaseCapture(); // WM_CAPTURECHANGED commits this same pointer position.
                return;
            }
            pendingSidebarWidth = next;
            wheel.cancel();
            armFrameClock();
            return;
        }
        const bool refitEditor = draggingSidebar || sidebarWidth != next;
        draggingSidebar = false;
        pendingSidebarWidth.reset();
        if (next == sidebarMinimum && sidebarVisible) {
            sidebarWidth = std::max(dragStartWidth, sidebarMinimum + 1);
            toggleSidebar();
            stopFrameClockIfIdle();
            return;
        }
        sidebarWidth = next;
        if (refitEditor) layout(view.sidebar);
        setSetting(L"SidebarWidth", std::to_wstring(sidebarWidth));
        stopFrameClockIfIdle();
    }

    void syncScrollbars() {
        syncTreeSize();
        keyRail.update(settingsSelected() && settingsPage==hotkeysPageId ? keyList : nullptr);
        const auto bounds=workspace();
        const auto edge = !outlineWidth(bounds) && (draggingSidebar || slideTick) ? std::optional<int>(workspace().area.right) : std::nullopt;
        editorRail.update(settingsSelected() ? nullptr : editorView(), edge);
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
        if (slideTick || pendingSidebarWidth || wheel.active() || sidebar.active() || outlineRows.active() || draggingTree()) return;
        if (frameClockArmed) {
            CancelWaitableTimer(frameClock);
            frameClockArmed = false;
        }
        if (frameTimerArmed) {
            KillTimer(window, frameTimer);
            frameTimerArmed = false;
        }
    }

    EditorView* pendingLayout() {
        if (auto* excerpt = searchPanel.pendingLayout()) return excerpt;
        if (!current() || settingsSelected() || draggingSidebar || wheel.active() || IsIconic(window))
            return nullptr;
        return current()->view.hasLayoutWork() ? &current()->view : nullptr;
    }

    void stepFrame() {
        bool resized = false;
        if (pendingSidebarWidth) {
            const auto width = *pendingSidebarWidth;
            pendingSidebarWidth.reset();
            if (sidebarWidth != width) {
                const auto previousSidebar = workspace().sidebar;
                sidebarWidth = width;
                layout(previousSidebar);
                resized = true;
            }
        }
        const auto now = SidebarLayout::Clock::now();
        if (slideTick) {
            const int previous = workspace().sidebar;
            const double elapsed = std::chrono::duration<double>(now - *slideTick).count();
            sidebarPhase = std::clamp(sidebarPhase + (sidebarVisible ? elapsed : -elapsed) / 0.18, 0.0, 1.0);
            if (sidebarPhase == (sidebarVisible ? 1.0 : 0.0)) slideTick.reset();
            else slideTick = now;
            if (!slideTick || previous != workspace().sidebar) {
                layout(previous);
                resized = true;
            }
        }
        if(outlineRows.active()) {
            outlineRows.advance(now);
            InvalidateRect(outlineList,nullptr,FALSE);
            UpdateWindow(outlineList);
        }
        bool drawTree = sidebar.active();
        const bool drawEditor = current() && wheel.active();
        if (drawTree) sidebar.advance(now);
        if (draggingTree()) drawTree=dragFrame(now,drawTree);
        if (drawEditor) {
            double offset = 0;
            wheel.advanceView(offset, now);
            current()->view.setOffset(offset);
        }
        // Finish the geometry for this sample before flushing dirty surfaces.
        if ((resized || drawEditor) && current() && !settingsSelected()) {
            current()->view.ensureLayout();
            syncScrollbars();
        }
        if (drawTree) InvalidateRect(treeSurface, nullptr, FALSE);
        if (resized || drawEditor)
            RedrawWindow(window, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
        else if (drawTree) UpdateWindow(treeSurface);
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
            if (!TreeView_GetItem(tree, &native) || !native.lParam) continue;
            const auto& node = *reinterpret_cast<const VaultTree::Node*>(native.lParam);
            rows.push_back({item, node.label, depth, native.cChildren != 0,
                            (native.state & TVIS_EXPANDED) != 0, node.requested});
        }
        return rows;
    }

    void folderChanged(HTREEITEM item) {
        const bool expanded = (TreeView_GetItemState(tree, item, TVIS_EXPANDED) & TVIS_EXPANDED) != 0;
        if (!expanded) hierarchy.cancelDescendants(item, sidebar);
        else catalog.poll(true);
        std::vector<SidebarLayout::Row> children;
        if (expanded && !sidebar.transitioning(item)) children = visibleRows(item);
        sidebar.expand(item, expanded, std::move(children), SidebarLayout::Clock::now(), animateTree());
        redrawTree();
    }

    void rebuildTreeRows() {
        sidebar.reset(visibleRows());
        redrawTree();
    }

    bool scrollSidebar(SidebarLayout& rows,HWND surface,WPARAM movement) {
        if ((GET_KEYSTATE_WPARAM(movement) & (MK_CONTROL | MK_SHIFT))) return false;
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        const double page = double(rows.pagePixels()) / rows.rowPixels();
        const double step = lines == WHEEL_PAGESCROLL ? std::max(1.0, page - 1) : lines;
        rows.wheel(-GET_WHEEL_DELTA_WPARAM(movement) * step / WHEEL_DELTA,
                      SidebarLayout::Clock::now(), animateTree());
        InvalidateRect(surface,nullptr,FALSE);
        if(rows.active()) armFrameClock();
        return true;
    }

    std::optional<SidebarDrag> gesture;
    bool draggingTree() const { return gesture && gesture->active; }

    const VaultTree::Node* treeNode(HTREEITEM handle) const {
        TVITEMW item{};
        item.mask=TVIF_PARAM;
        item.hItem=handle;
        if (!handle || !TreeView_GetItem(tree,&item)) return nullptr;
        return reinterpret_cast<const VaultTree::Node*>(item.lParam);
    }

    void dragTree(POINT pt) {
        const bool started=draggingTree();
        gesture->move(pt,sidebar,treeNode(sidebar.itemAt(pt.y)),SidebarLayout::Clock::now());
        if (!draggingTree()) return;
        if (!started) {
            stopTreeWheel();
            armFrameClock();
        }
        redrawTree();
    }

    bool dragFrame(SidebarLayout::Time now,bool changed) {
        auto& drag=*gesture;
        changed=drag.scroll(sidebar,now) || changed;
        auto node=treeNode(sidebar.itemAt(drag.pointer.y));
        if (changed) drag.move(drag.pointer,sidebar,node,now);
        if (drag.shouldExpand(node,now) && !(TreeView_GetItemState(tree,node->item,TVIS_EXPANDED)&TVIS_EXPANDED)) {
            drag.opened.push_back(node->path);
            openSelected(node->item);
        }
        return changed;
    }

    void cancelTreeDrag() {
        if (!gesture) return;
        auto opened=std::move(gesture->opened);
        gesture.reset();
        for (auto it=opened.rbegin();it!=opened.rend();++it) {
            auto item=hierarchy.find(*it);
            auto node=treeNode(item);
            if (node && node->folder && (node->requested || (TreeView_GetItemState(tree,item,TVIS_EXPANDED)&TVIS_EXPANDED)))
                openSelected(item);
        }
    }

    void endTreeClick(POINT pt) {
        bool dragged=draggingTree();
        if (dragged) gesture->move(pt,sidebar,treeNode(sidebar.itemAt(pt.y)),SidebarLayout::Clock::now());
        auto source=gesture->source;
        auto target=gesture->target;
        if (target.empty()) cancelTreeDrag();
        else gesture.reset();
        ReleaseCapture();
        redrawTree();
        if (!dragged) {
            auto item=hierarchy.find(source);
            if (item && item==sidebar.itemAt(pt.y)) {
                TreeView_SelectItem(tree,item);
                openSelected(item);
                redrawTree();
            }
        } else if (!target.empty()) treeAction(explorer::move,source,target);
    }

    HTREEITEM contextItem{};
    void treeMenu(POINT screen,bool keyboard,int shortcut=0) {
        if (root.empty()) return;
        auto point=screen;
        ScreenToClient(treeSurface,&point);
        auto item=keyboard?TreeView_GetSelection(tree):sidebar.itemAt(point.y);
        auto node=treeNode(item);
        if (keyboard) {
            screen={24,24};
            ClientToScreen(treeSurface,&screen);
        }
        if (!node && shortcut) return;
        auto path=node?node->path:root;
        contextItem=item;
        redrawTree();
        auto action=shortcut?shortcut:explorer::menu(window,screen,!node,!node || node->folder);
        contextItem=nullptr;
        redrawTree();
        if (action) treeAction(action,path);
    }

    static std::optional<BY_HANDLE_FILE_INFORMATION> identity(const fs::path& path) {
        HANDLE file=CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if (file==INVALID_HANDLE_VALUE) return {};
        BY_HANDLE_FILE_INFORMATION info{};
        auto ok=GetFileInformationByHandle(file,&info);
        CloseHandle(file);
        if (!ok) return {};
        return info;
    }

    void dismissMove() {
        KillTimer(window,undoMoveTimer);
        recentMove.reset();
        layout();
        refreshFooter();
    }

    void undoMove() {
        if (!recentMove) return;
        auto record=*recentMove;
        dismissMove();
        treeAction(explorer::move,record.current,record.original.parent_path(),&record);
    }

    void treeAction(int action,fs::path path,fs::path destination={},const MoveRecord* undo=nullptr) try {
        using namespace explorer;
        if (!valid(path,root)) return update(L"Choose a visible item inside this vault.",true);
        const bool folder=fs::is_directory(path);
        if (action==explorer::open) return visit(path);
        if (action==createNote) return newNote(path);
        if (action==search) return searchPanel.filter(L"path:\""+pathInVault(path,root).generic_wstring()+L"\" ");
        if (action>=copyAbsolute && action<=copyUri) {
            if (!explorer::copy(window,action,path,root)) update(L"Could not copy the path.",true);
            return;
        }
        if (action==external || action==reveal) {
            const auto args=L"/select,\""+path.native()+L"\"";
            auto result=action==external?ShellExecuteW(window,L"open",path.c_str(),nullptr,nullptr,SW_SHOW):
                ShellExecuteW(window,L"open",L"explorer.exe",args.c_str(),nullptr,SW_SHOW);
            if (reinterpret_cast<INT_PTR>(result)<=32) update(L"Could not open this item.",true);
            return;
        }
        if (action==createFolder) {
            auto name=prompt(window,L"Untitled",true,true);
            if (!name) return;
            if (!valid(path,root) || !fs::create_directory(path / *name)) return update(L"Folder already exists.",true);
            catalog.refresh();
            return;
        }
        if (samePath(path,root)) return;
        fs::path target;
        if (action==renameItem) {
            auto name=prompt(window,(folder?path.filename():path.stem()).wstring(),folder,false);
            if (!name) return;
            target=path.parent_path()/(*name+(folder?std::wstring{}:path.extension().wstring()));
        } else if (action==explorer::move) {
            if (destination.empty()) {
                if (!snapshot || !samePath(snapshot->root,root)) return update(L"Vault folders are still loading.",true);
                std::vector<fs::path> choices;
                std::vector<std::wstring> labels;
                for (const auto& [dir,listing]:snapshot->folders) {
                    if (withinPath(dir,path) || samePath(dir,path.parent_path())) continue;
                    choices.push_back(dir);
                    labels.push_back(samePath(dir,root)?L"/  Vault root":pathInVault(dir,root).generic_wstring());
                }
                if (choices.empty()) return ui::notice(window,L"No other folders are available. Create a destination folder first.");
                auto index=ui::chooseFolder(window,L"Move “"+path.filename().wstring()+L"” to…",std::move(labels));
                if (index<0) return;
                destination=choices.at(index);
            }
            if (destination.empty()) return;
            if (!valid(destination,root) || !fs::is_directory(destination) || withinPath(destination,path))
                return update(L"Choose another folder inside this vault, outside the item being moved.",true);
            if (samePath(destination,path.parent_path())) return;
            target=undo?undo->original:destination/path.filename();
            if (fs::exists(target)) {
                if (undo) return update(L"Cannot undo. The original name is already in use.",true);
                auto base=folder?path.filename():path.stem();
                auto suffix=folder?std::wstring{}:path.extension().wstring();
                for (int i=2;fs::exists(target);++i)
                    target=destination/(base.wstring()+L" ("+std::to_wstring(i)+L")"+suffix);
                if (!ui::confirm(window,L"Name already in use",
                    L"Keep the existing item and move this one as “"+target.filename().wstring()+L"”?",L"Keep both")) return;
            }
        } else if (action==recycle) {
            const auto question=L"Delete “"+path.filename().wstring()+(folder?L"” and everything inside it?":L"”?");
            if (!ui::confirm(window,folder?L"Delete folder":L"Delete note",question,L"Delete",true)) return;
        }
        if (!valid(path,root) || path==target || !commitTitle(true)) return;
        finishRename();
        cancelLink();
        for (auto& doc:tabs()) if (withinPath(doc->path(),path) && !saveBeforeTransition(*doc)) return;
        if (action==duplicate && !folder) {
            for (int i=1;;++i) {
                target=path.parent_path()/(path.stem().wstring()+L" "+std::to_wstring(i)+path.extension().wstring());
                if (!fs::exists(target) && !documents.find(target)) break;
            }
            fs::copy_file(path,target);
            catalog.refresh();
            visit(target);
            return;
        }
        if (action==recycle) {
            if (!trash(window,path)) return update(L"Delete cancelled or unavailable.",true);
            for (auto i=tabs().size();i>0;--i)
                if (withinPath(tabs()[i-1]->path(),path)) closeTab(i-1);
            documents.forget(path);
        } else {
            if (target.empty()) return;
            auto info=identity(path);
            if (undo && (!info || !undo->matches(*info)))
                return update(L"Cannot undo. The moved item has changed.",true);
            auto error=documents.relocate(path,target);
            if (!error.empty()) return update(error,true);
            for (auto& doc:tabs()) if (withinPath(doc->path(),target))
                doc->view.imageLocation(root,doc->path().parent_path());
            resetTitle();
            startRename(path,target,false);
            if (action==explorer::move && !undo && info) {
                recentMove=MoveRecord{path,target,info->dwVolumeSerialNumber,info->nFileIndexHigh,
                                      info->nFileIndexLow,info->ftCreationTime};
                SetTimer(window,undoMoveTimer,9000,nullptr);
                layout();
            }
        }
        setSetting(L"LastNote",current()?note().native():L"");
        catalog.refresh();
        update();
    } catch (const std::exception&) {
        update(L"File operation failed. Check the name, destination and folder permissions.",true);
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
        if (auto node=treeNode(sidebar.itemAt(y))) {
            SetCapture(treeSurface);
            gesture.emplace(treeSurface,vaultName,root,*node,POINT{x,y},railWidth());
        }
    }

    bool scrollWheel(WPARAM movement) {
        if (!current() || (GET_KEYSTATE_WPARAM(movement) & (MK_CONTROL | MK_SHIFT))) return false;
        const auto delta = GET_WHEEL_DELTA_WPARAM(movement);
        if (!delta) return true;
        current()->view.ensureLayout();
        if (!wheel.start(editorView(), delta, MulDiv(24, GetDpiForWindow(editorView()), 96),
                         current()->view.offset())) {
            stopWheel();
            return false;
        }
        armFrameClock();
        return true;
    }

    void armFrameClock() {
        if (slideTick || pendingSidebarWidth || wheel.active() || sidebar.active() || outlineRows.active() || draggingTree()) {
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
            case searchId: glyph = ui::Icon::search; color = sidebarVisible ? theme.sidebar : theme.toolbar; break;
            case outlineId: glyph=ui::Icon::outline; break;
            case sidebarId: glyph = sidebarVisible ? ui::Icon::collapseSidebar : ui::Icon::expandSidebar; color = sidebarVisible ? theme.sidebar : theme.toolbar; break;
            case themeId: glyph = theme.dark ? ui::Icon::sun : ui::Icon::moon;
                          color = sidebarVisible ? theme.sidebar : theme.paper; break;
            case settingsId: glyph = ui::Icon::settings; color = sidebarVisible ? theme.sidebar : theme.paper; break;
            case switchVaultId: {
                const auto dpi = GetDpiForWindow(window);
                const int iconWidth = MulDiv(23, dpi, 96);
                const auto& rect = item.rcItem;
                const bool dropRoot=draggingTree() && gesture->target==root;
                if(!dropRoot) glass::paint(item.hDC,rect,glass::Area::sidebar,theme.sidebar,vaultName);
                ui::paintIconButton(item,dpi,ui::Icon::switchVault,dropRoot?theme.selection:CLR_NONE,iconWidth);
                auto label = rect;
                label.left += iconWidth;
                label.right -= MulDiv(5, dpi, 96);
                const auto saved = SaveDC(item.hDC);
                SelectObject(item.hDC, headingFont);
                SetTextColor(item.hDC, theme.text);
                SetBkMode(item.hDC, TRANSPARENT);
                const auto name = dropRoot ? L"Move to vault root" : root.empty() ? L"Open vault" : root.filename().wstring().empty()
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
        const bool inFind = item.CtlID==findPreviousId || item.CtlID==findNextId || item.CtlID==findCloseId;
        if(glass::enabled() && !inFind) {
            auto area=(item.CtlID==searchId || item.CtlID==sidebarId || item.CtlID==themeId || item.CtlID==settingsId) &&
                      sidebarVisible?glass::Area::sidebar:color==theme.paper?glass::Area::editor:glass::Area::tabs;
            glass::paint(item.hDC,item.rcItem,area,color,item.hwndItem);
            color=CLR_NONE;
        }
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
        return current() && current()->dirty();
    }

    std::size_t tabIndex() const {
        const auto it = std::ranges::find_if(tabs(), [this](const auto& tab) { return tab.get() == documents.selected(); });
        return it == tabs().end() ? TabStrip::noTab : static_cast<std::size_t>(it - tabs().begin());
    }

    void update(std::wstring message = {}, bool error = false) {
        const auto filename = current() ? note().stem().wstring() : L"";
        const auto heading = filename + (dirty() ? L" *" : L"");
        const auto caption = settingsSelected() ? L"Settings | Striker Note" :
            current() ? heading + L" | Striker Note" : L"Striker Note";
        SetWindowTextW(window, caption.c_str());
        std::vector<TabStrip::Item> labels;
        labels.reserve(tabs().size());
        for (const auto& tab : tabs())
            labels.push_back({tab->path().empty() ? L"New tab" : tab->path().stem().wstring(), tab->dirty(), !tab->session.error().empty(),
                              tab->path().empty()?std::nullopt:std::optional(tab->pinned)});
        if (settingsOpen()) labels.push_back({L"Settings", false});
        tabStrip.update(std::move(labels), settingsSelected() ? tabs().size() : tabIndex());
        const auto vaultTitle = root.filename().wstring();
        SetWindowTextW(vaultName, root.empty() ? L"Open vault" :
            (L"Switch vault. Current vault: " + (vaultTitle.empty() ? root.wstring() : vaultTitle)).c_str());
        EnableWindow(outlineButton, current() && !settingsSelected());
        EnableWindow(previewButton, current() && !settingsSelected());
        if (!current()) {
            SetWindowTextW(emptyState, root.empty() ? L"Striker Note" : L"New tab");
            SetWindowTextW(newNoteButton, root.empty() ? L"Open vault" : L"New note");
        }
        ShowWindow(emptyState, !current() && !settingsSelected() ? SW_SHOWNA : SW_HIDE);
        ShowWindow(title, current() && !settingsSelected() ? SW_SHOWNA : SW_HIDE);
        SetWindowTextW(previewButton, livePreview ? L"Source mode" : L"Live Preview");
        if (!titleError.empty()) {
            message = titleError;
            error = true;
        } else if (current() && !current()->session.error().empty()) {
            message = current()->session.error();
            error = true;
        }
        feedbackError = error;
        SetWindowTextW(feedback, message.c_str());
        const auto showFeedback = !message.empty();
        if (feedbackVisible != showFeedback) {
            feedbackVisible = showFeedback;
            layout();
        }
        refreshFooter();
    }

    void refreshFooter() {
        const auto relative = pathInVault(note(), root);
        auto footer = current() ? (relative.empty() ? note() : relative).wstring() +
            (livePreview ? L"    Live Preview" : L"    Source") +
            (dirty() ? (current()->session.error().empty() ? L"  ·  Saving…" : L"  ·  Unsaved") : L"  ·  UTF-8") :
            root.empty() ? L"Open a vault to start writing." : L"Ctrl+P   Command palette";
        if (recentMove) {
            auto parent=recentMove->current.parent_path();
            footer=L"Moved "+recentMove->original.filename().wstring()+L" to "+
                (parent==root?L"vault root":pathInVault(parent,root).generic_wstring());
        }
        SetWindowTextW(status,settingsSelected() && !recentMove?L"":footer.c_str());
    }

    void showSettings() {
        cancelLink();
        searchPanel.hide();
        stopWheel();
        commitTitle(false);
        documents.showSettings();
        update();
        layout();
        focusSettings();
    }

    void focusSettings() {
        if (settingsPage==GlassPanel::page) return material.focus();
        if (settingsPage==Appearance::pageId) return appearance.focus();
        if (settingsPage==hotkeysPageId) {
            filterBindings();
            SetFocus(keyFilter);
            SendMessageW(keyFilter, EM_SETSEL, 0, -1);
        } else SetFocus(updateCheck);
    }

    void leaveSettings() {
        if (!settingsSelected()) return;
        documents.leaveSettings();
        restoreNoteView();
    }

    void restoreNoteView() {
        refreshOutline();
        if (current()) ShowWindow(editorView(), SW_SHOWNA);
        update();
        layout();
        SetFocus(current() ? editorView() : tree);
    }

    void closeSettings() {
        const bool restore = settingsSelected();
        documents.closeSettings();
        if (restore) restoreNoteView();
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
        if (settingsSelected()) layout();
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
            settingsPage=updatesPageId;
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

    void chooseTheme(UINT id) {
        stopWheel();
        if (id==themeId) appearance.toggle();
        else appearance.click(id);
        setSetting(L"Theme",ui::colors().dark?L"dark":L"light");
        setSetting(L"LightTheme",appearance.preferred(false));
        setSetting(L"DarkTheme",appearance.preferred(true));
        if (id!=themeId) setSetting(L"CustomThemes",appearance.saved());
        if (settingsSelected()) layout();
        applyTheme(true);
    }

    void toggleTheme() {
        chooseTheme(themeId);
        if (current() && !settingsSelected()) SetFocus(editorView());
    }

    void showError(const wchar_t* message) const {
        ui::notice(window,message);
    }

    void togglePreview() {
        stopWheel();
        livePreview = !livePreview;
        setSetting(L"EditorMode", livePreview ? L"live" : L"source");
        if (current()) {
            current()->view.setLivePreview(livePreview);
            if (livePreview) refreshEmbeds();
            if (!settingsSelected()) SetFocus(editorView());
        }
        update();
    }

    bool loadDocument(Document& doc, bool preserveSelection = false) {
        if (auto* access = activeRename()) access->claim(doc.path());
        if (current() == &doc) stopWheel();
        const auto& path = doc.path();
        try {
            const auto before = fileStamp(path);
            auto bytes = readBytes(path);
            auto text = decode(bytes);
            const auto after = fileStamp(path);
            if (!before || before != after) {
                update(L"The note changed while it was opening. Try opening it again.", true);
                return false;
            }
            EditorView::Selection selection{};
            POINT scroll{};
            if (preserveSelection) {
                selection = doc.view.saveSelection();
                SendMessageW(doc.view.window(),
                             EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
            }
            doc.view.load(text);
            if(outlineOpen && current()==&doc) refreshOutline();
            if (livePreview && !preserveSelection && text.starts_with(L"---")) {
                const auto body=static_cast<long>(frontmatterEnd(*doc.view.content()));
                doc.view.restoreSelection({body,body});
            }
            if (preserveSelection) {
                doc.view.restoreSelection(selection);
                SendMessageW(doc.view.window(),
                             EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
            }
            doc.session.loaded(std::move(bytes), std::move(text), *after);
            return true;
        } catch (const std::runtime_error&) {
            if (preserveSelection) update(L"Could not reload the externally changed note.", true);
            else showError(L"Could not open this note. Check that it is readable UTF-8 Markdown.");
            return false;
        }
    }

    void scheduleAutosave() {
        KillTimer(window, autosaveTimer);
        if (confirmingDiscard) return;
        std::optional<DocumentSession::Tick> next;
        for (const auto& doc : tabs()) {
            const auto due = doc->session.due();
            if (due && (!next || *due < *next)) next = due;
        }
        if (next) {
            const auto now = GetTickCount64();
            SetTimer(window, autosaveTimer, static_cast<UINT>(*next > now ? *next - now : 1), nullptr);
        }
    }

    void requestSave(Document& doc) {
        doc.session.startSave(doc.path(), doc.view.content(), window, savedMessage);
    }

    bool finishSave(Document& doc, bool wait) {
        const auto result = doc.session.finishSave(GetTickCount64(), wait);
        if (result == DocumentSession::Outcome::written) searchIndex.changed(doc.path());
        return result.has_value();
    }

    // Renames and closing a tab require a definitive result before changing
    // file identity or releasing the editor. Workers never wait on the UI.
    bool saveBeforeTransition(Document& doc) {
        if (!doc.dirty()) return true;
        finishSave(doc, true);
        if (doc.dirty()) {
            requestSave(doc);
            finishSave(doc, true);
        }
        scheduleAutosave();
        update();
        return !doc.dirty();
    }

    void autosave() {
        const auto now = GetTickCount64();
        bool changed = false;
        for (const auto& doc : tabs()) {
            if (finishSave(*doc, false)) changed = true;
            const auto due = doc->session.due();
            if (!confirmingDiscard && due && *due <= now) {
                requestSave(*doc);
                changed = true;
            }
        }
        scheduleAutosave();
        if (changed) update();
    }

    bool confirmClose(Document& doc) {
        finishRename();
        if (saveBeforeTransition(doc)) return true;
        const auto question = doc.path().filename().wstring() + L"\n\n" + doc.session.error() +
                              L"\n\nDiscard the unsaved edits?";
        KillTimer(window, autosaveTimer);
        confirmingDiscard = true;
        const bool answer=ui::confirm(window,L"Unsaved changes",question,L"Discard",true);
        confirmingDiscard = false;
        scheduleAutosave();
        return answer;
    }

    bool confirmCloseAll() {
        finishRename();
        for (const auto& doc : tabs()) {
            if (!confirmClose(*doc)) return false;
        }
        return true;
    }

    void refreshEmbeds() {
        if (!livePreview || !current() || !snapshot || settingsSelected() ||
            current()->view.composing() || embedJob.valid()) return;
        auto& view=current()->view;
        view.ensureLayout();
        const auto& refs=current()->preview.embeds();
        if (refs.empty()) {
            view.setEmbeds({});
            return;
        }
        EmbedDrafts drafts;
        for (const auto& doc:tabs())
            if (doc->dirty()) drafts.emplace(doc->path(),doc->view.content());
        embedHost=current()->reference();
        try {
            embedJob=std::async(std::launch::async,
                [hwnd=window,vault=snapshot,host=note(),refs,drafts=std::move(drafts),old=view.embeds()] {
                    try {
                        auto result=loadEmbeds(*vault,host,refs,drafts,old);
                        PostMessageW(hwnd,embedsMessage,0,0);
                        return result;
                    } catch (...) {
                        PostMessageW(hwnd,embedsMessage,0,0);
                        throw;
                    }
                });
        } catch (const std::exception&) { update(L"Could not start embedded note previews.",true); }
    }

    void finishEmbeds() {
        if (!embedJob.valid()) return;
        try {
            auto result=embedJob.get();
            if (!current() || current()->reference()!=embedHost) {
                refreshEmbeds();
                return;
            }
            if (livePreview && GetCapture()!=editorView() && !current()->view.composing())
                current()->view.setEmbeds(std::move(result));
        } catch (const std::exception&) { update(L"Could not load embedded notes.",true); }
    }

    void refresh() {
        catalog.poll();
        refreshEmbeds();
        if (!current() || current()->view.composing() || current()->session.saving()) return;
        const auto disk = fileStamp(note());
        if (disk == current()->session.stamp()) return;
        if (dirty() || !disk) {
            if (!current()->session.error().empty()) return;
            update(disk ? L"The file changed on disk. Your edits are still in the editor."
                           : L"The note is missing or unavailable on disk.", true);
            return;
        }
        if (loadDocument(*current(), true)) {
            searchIndex.changed(note());
            refreshFind(false);
            update(L"Reloaded the note after an external edit.");
        }
    }

    void closeSearch() {
        searchPanel.hide();
        if (settingsSelected()) focusSettings();
        else SetFocus(current() ? editorView() : tree);
    }

    void toggleSearch(bool palette = false) {
        editingShortcut = 0;
        if (searchPanel.visible() && searchPanel.commands() == palette) {
            closeSearch();
            return;
        }
        if (!palette && root.empty()) {
            update(L"Open a vault to search for notes.");
            return;
        }
        stopWheel();
        cancelLink();
        if (!palette) catalog.refresh();
        searchPanel.show(palette);
    }

    void requestSearch(std::wstring query) {
        sentSearch = query;
        searchGeneration = 0;
        if (searchPanel.commands()) {
            std::vector<SearchHit> hits;
            for (const auto& cmd : commands) {
                if (cmd.id == paletteId || ((cmd.id == insertLinkId || !cmd.marker.empty()) && (!current() || settingsSelected()))) continue;
                const std::wstring label = cmd.label;
                const auto name = label + L" " + cmd.shortcut();
                if (!query.empty() && FindStringOrdinal(FIND_FROMSTART, name.c_str(), -1, query.c_str(), -1, TRUE) < 0) continue;
                SearchHit item;
                item.title = label;
                item.snippet = cmd.shortcut();
                item.command = cmd.id;
                hits.push_back(std::move(item));
            }
            searchPanel.setHits(std::move(hits), L"No matching commands.");
            return;
        }
        if (query.find_first_not_of(L" \t") == std::wstring::npos) {
            std::vector<SearchHit> hits;
            for (const auto& ref : documents.recent()) {
                const auto& path = *ref;
                std::error_code error;
                if (!fs::is_regular_file(path, error)) continue;
                const auto relative = pathInVault(path, root);
                const auto folder = (relative.empty() ? path : relative).parent_path();
                hits.push_back({path, path.stem().wstring(), folder.wstring(),
                                {}, L"Closed tab", {}, {}, -1});
                if(auto* doc=documents.find(path))
                    hits.back().previewStart(*doc->view.content());
            }
            searchPanel.setHits(std::move(hits), L"Type a title or words from a note.");
            return;
        }
        if (query.starts_with(L"#") && query.find(L" -> #")!=query.npos) {
            const auto split=query.find(L" -> #");
            const auto old=query.substr(1,split-1), next=query.substr(split+5);
            if (!validTag(old) || !validTag(next) || old==next) {
                searchPanel.setHits({},L"Enter a new tag name after the arrow.");
            } else {
                SearchHit hit;
                hit.title=query;
                hit.snippet=L"Rename across this vault…";
                hit.excerpt=L"Includes nested tags and tags in properties.";
                searchPanel.setHits({hit},L"");
            }
            return;
        }
        if (catalog.waiting()) return;
        std::vector<SearchDraft> drafts;
        try {
            for (const auto& doc : tabs())
                if (doc->dirty()) drafts.push_back({doc->path(), doc->view.content()});
        } catch (const std::runtime_error&) {
            searchPanel.setHits({}, L"Could not read the open note for search.");
            return;
        }
        searchGeneration = searchIndex.query(std::move(query), std::move(drafts));
    }

    void finishSearch() {
        auto result = searchIndex.takeResults();
        if (result && tagGeneration && result->generation==tagGeneration) {
            tagGeneration=0;
            if (!current() || GetFocus()!=editorView() || current()->view.saveSelection().caret!=linkCaret) return;
            std::vector<LinkSuggestion> items;
            for (const auto& hit : result->hits) {
                items.push_back({hit.title+L"    "+hit.folder,hit.title});
                if (items.size()==7) break;
            }
            presentMatches(std::move(items),linkFrom,linkCaret,true);
            return;
        }
        if (result && searchPanel.visible() && !searchPanel.commands() && result->generation == searchGeneration &&
            sentSearch == searchPanel.queryText())
            searchPanel.setHits(std::move(result->hits), L"No matching notes.");
    }

    void selectText(long from, long to) {
        current()->view.restoreSelection({from, to});
        SendMessageW(editorView(), EM_SCROLLCARET, 0, 0);
    }

    void openSearchHit(const SearchHit& hit) {
        if (hit.path.empty() && hit.title.starts_with(L"#") && !hit.command) {
            const auto query=hit.title;
            const auto split=query.find(L" -> #");
            if (split==query.npos) { searchPanel.filter(query); return; }
            if (query!=searchPanel.queryText()) return;
            const auto old=query.substr(1,split-1), next=query.substr(split+5);
            if (!validTag(old) || !validTag(next)) return;
            if (!ui::confirm(window,L"Rename tag",L"Rename #"+old+L" to #"+next+
                L" throughout this vault?\n\nThis also updates nested tags and properties. Closed files are saved individually and cannot be undone together.",L"Rename")) return;
            closeSearch();
            finishRename();
            startRename(old,next,true);
            return;
        }
        if (const auto action = hit.command) {
            closeSearch();
            SendMessageW(window, WM_COMMAND, action, 0);
            return;
        }
        searchPanel.hide();
        const auto previous = location();
        visit(hit.path);
        if (!current() || !samePath(note(), hit.path) || hit.position < 0) return;
        try {
            const auto raw = current()->view.snapshot();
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
            if (previous.file == current()->reference() && previous.selection.caret != from)
                documents.remember(previous, true);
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
        if (!finding || !current()) return;
        std::wstring query(static_cast<std::size_t>(GetWindowTextLengthW(findInput)) + 1, L'\0');
        query.resize(GetWindowTextW(findInput, query.data(), static_cast<int>(query.size())));
        findMatches.clear();
        findCurrent = -1;
        if (!query.empty()) {
            try {
                findMatches = findNoteText(current()->view.snapshot(), query);
            } catch (const std::runtime_error&) {
                update(L"Could not search this note.", true);
            }
        }
        if (!findMatches.empty()) {
            const auto cursor = location().selection.caret;
            const auto nearest = std::ranges::lower_bound(findMatches, cursor, {},
                                                            &std::pair<long, long>::first);
            findCurrent = nearest == findMatches.end() ? 0 : static_cast<int>(nearest - findMatches.begin());
            if (jump) selectText(findMatches[findCurrent].first, findMatches[findCurrent].second);
        }
        updateFindStatus();
    }

    void showFind() {
        if (!current() || settingsSelected()) return;
        cancelLink();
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

    void hideMatches() {
        tagGeneration=0;
        if (!matches.empty()) {
            matches.clear();
            ShowWindow(suggestions,SW_HIDE);
        }
    }

    void showMatches() {
        suggestionQueued = false;
        if (!current() || !snapshot || settingsSelected() || GetFocus() != editorView() ||
            current()->view.composing()) return hideMatches();
        auto& view = current()->view;
        const auto selection = view.saveSelection();
        const auto raw = view.content();
        const auto caret = selection.caret;
        if (selection.anchor != caret || caret < 1) return hideMatches();
        const auto begin = std::max(0L, caret-262);
        const auto prefix = std::wstring_view(*raw).substr(begin,caret-begin);
        const auto wiki=prefix.rfind(L"[[");
        if (wiki!=prefix.npos && prefix.find_first_of(L"]|\r",wiki+2)==prefix.npos &&
            prefix.find(L'#',wiki+2)!=prefix.npos) {
            view.ensureLayout();
            if (!livePreview) current()->preview.updateSnapshot(raw);
            auto start=linkStart(*raw,caret,current()->preview);
            hideMatches();
            if (!start) return;
            if (anchorJob.valid()) { retryAnchors=true; return; }
            auto query=raw->substr(*start+2,caret-*start-2);
            auto name=query.substr(0,query.find(L'#'));
            if (name.empty()) {
                presentMatches(suggestAnchors(current()->preview,*raw,query),*start,caret,false);
                return;
            }
            anchorHost=current()->reference();
            anchorSource=raw;
            anchorFrom=*start;
            anchorCaret=caret;
            EmbedDrafts drafts;
            for (auto& tab:tabs()) if (tab->dirty()) drafts.emplace(tab->path(),tab->view.content());
            anchorJob=std::async(std::launch::async,[hwnd=window,vault=snapshot,path=note(),name,query,drafts=std::move(drafts)] {
                std::vector<LinkSuggestion> items;
                try {
                    auto target=resolveExistingNote(*vault,path,{name,{}});
                    if (target.status==LinkStatus::found) {
                        TextBuffer buffer;
                        auto it=drafts.find(target.file);
                        if (it==drafts.end()) buffer.load(decode(readBytes(target.file)));
                        auto text=it==drafts.end()?buffer.snapshot():it->second;
                        MarkdownPreview preview(false);
                        preview.updateSnapshot(text);
                        items=suggestAnchors(preview,*text,query);
                    }
                } catch (const std::exception&) {}
                PostMessageW(hwnd,anchorsMessage,0,0);
                return items;
            });
            return;
        }
        if (prefix.find(L'#')!=prefix.npos) {
            view.ensureLayout();
            if (!livePreview) current()->preview.updateSnapshot(raw);
            if (auto start=tagPrefix(*raw,caret,current()->preview)) {
                hideMatches();
                linkFrom=*start;
                linkCaret=caret;
                std::vector<SearchDraft> drafts;
                for (const auto& doc : tabs())
                    if (doc->dirty()) drafts.push_back({doc->path(),doc->view.content()});
                tagGeneration=searchIndex.query(L"##"+raw->substr(*start+1,caret-*start-1),std::move(drafts));
                return;
            }
        }
        const auto open = prefix.rfind(L"[[");
        if (open == prefix.npos || prefix.find_first_of(L"]#|\r",open+2) != prefix.npos) return hideMatches();
        view.ensureLayout();
        if (!livePreview) current()->preview.updateSnapshot(raw);
        const auto from = linkStart(*raw,caret,current()->preview);
        if (!from) return hideMatches();
        auto items = suggestLinks(*snapshot,note(),std::wstring_view(*raw).substr(*from+2,caret-*from-2));
        presentMatches(std::move(items),*from,caret,false);
    }

    void finishAnchors() {
        auto items=anchorJob.get();
        auto source=std::move(anchorSource);
        if (std::exchange(retryAnchors,false)) return showMatches();
        if (current() && current()->reference()==anchorHost && current()->view.content()==source &&
            GetFocus()==editorView() && current()->view.saveSelection().caret==anchorCaret)
            presentMatches(std::move(items),anchorFrom,anchorCaret,false);
    }

    void presentMatches(std::vector<LinkSuggestion> items, long from, long caret, bool tag) {
        auto& view=current()->view;
        completingTag=tag;
        tagGeneration=0;
        if (items.empty()) return hideMatches();
        const auto dpi = GetDpiForWindow(window);
        matchHeight = MulDiv(32,dpi,96);
        RECT bounds{};
        GetClientRect(editorView(),&bounds);
        const auto width = std::min<int>(bounds.right,MulDiv(350,dpi,96));
        auto pt = view.completionAnchor();
        const int room = std::max<int>(bounds.bottom-pt.y, pt.y-matchHeight);
        if (room < matchHeight+2) return hideMatches();
        items.resize(std::min(items.size(),static_cast<std::size_t>((room-2)/matchHeight)));
        const auto height = static_cast<int>(items.size())*matchHeight+2;
        pt.x = std::clamp(pt.x,0L,bounds.right-width);
        if (pt.y+height > bounds.bottom) pt.y -= height+matchHeight;
        MapWindowPoints(editorView(),window,&pt,1);
        linkFrom = from;
        linkCaret = caret;
        highlighted = 0;
        matches = std::move(items);
        SetWindowPos(suggestions,HWND_TOP,pt.x,pt.y,width,height,SWP_SHOWWINDOW|SWP_NOACTIVATE);
        InvalidateRect(suggestions,nullptr,FALSE);
    }

    void drawMatches(const DRAWITEMSTRUCT& item) {
        const auto& colors = ui::colors();
        const auto dc = item.hDC;
        const auto saved = SaveDC(dc);
        ui::fill(dc,item.rcItem,colors.rule);
        SelectObject(dc,uiFont);
        SetBkMode(dc,TRANSPARENT);
        for (int i=0; i<static_cast<int>(matches.size()); ++i) {
            RECT row{1,1+i*matchHeight,item.rcItem.right-1,1+(i+1)*matchHeight};
            ui::fill(dc,row,i==highlighted ? colors.selection : colors.sidebar);
            SetTextColor(dc,i==highlighted ? colors.text : colors.secondary);
            row.left += matchHeight/3;
            row.right -= matchHeight/3;
            DrawTextW(dc,matches[i].label.c_str(),-1,&row,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_PATH_ELLIPSIS);
        }
        RestoreDC(dc,saved);
    }

    void acceptMatch(int index) {
        if (!current() || index < 0 || index >= static_cast<int>(matches.size())) return hideMatches();
        auto& view = current()->view;
        const auto raw = view.content();
        if (completingTag) {
            if (view.saveSelection().caret!=linkCaret || tagPrefix(*raw,linkCaret,current()->preview)!=linkFrom)
                return hideMatches();
            auto insertion=matches[index].target;
            auto end=linkCaret;
            while (end<static_cast<long>(raw->size()) && tagChar((*raw)[end])) ++end;
            hideMatches();
            insertingTag=true;
            view.completeLink(linkFrom,end,insertion);
            insertingTag=false;
            return;
        }
        if (view.saveSelection().caret != linkCaret ||
            linkStart(*raw,linkCaret,current()->preview) != linkFrom) return hideMatches();
        auto end = linkCaret;
        auto insertion = L"[[" + matches[index].target;
        auto suffix = std::wstring_view(*raw).substr(end);
        const auto boundary = suffix.find_first_of(L"[]#|\r");
        if (boundary != suffix.npos && suffix.substr(boundary,2) == L"]]") {
            end += static_cast<long>(boundary);
            suffix.remove_prefix(boundary);
        }
        if (!suffix.starts_with(L"|") && !suffix.starts_with(L"#")) {
            if (suffix.starts_with(L"]]")) end += 2;
            else if (suffix.starts_with(L"]")) ++end;
            insertion += L"]]";
        }
        hideMatches();
        view.completeLink(linkFrom,end,insertion);
    }

    bool matchKeys(const MSG& message) {
        if (tagGeneration && (message.message==WM_LBUTTONDOWN || message.message==WM_MOUSEWHEEL ||
            (message.message==WM_KEYDOWN && message.wParam==VK_ESCAPE))) tagGeneration=0;
        if (matches.empty()) return false;
        if (message.message == WM_LBUTTONDOWN && message.hwnd == suggestions) {
            acceptMatch((GET_Y_LPARAM(message.lParam)-1)/matchHeight);
            return true;
        }
        if (message.message == WM_LBUTTONDOWN || message.message == WM_RBUTTONDOWN ||
            message.message == WM_MOUSEWHEEL || GetFocus() != editorView()) hideMatches();
        if (matches.empty() || message.message != WM_KEYDOWN) return false;
        if (GetKeyState(VK_CONTROL)<0 || GetKeyState(VK_MENU)<0) { hideMatches(); return false; }
        const auto count = static_cast<int>(matches.size());
        switch (message.wParam) {
            case VK_ESCAPE: hideMatches(); return true;
            case VK_RETURN: case VK_TAB: acceptMatch(highlighted); return true;
            case VK_UP: case VK_DOWN:
                highlighted = (highlighted+count+(message.wParam==VK_UP ? -1 : 1))%count;
                InvalidateRect(suggestions,nullptr,FALSE);
                return true;
            case VK_LEFT: case VK_RIGHT: case VK_HOME: case VK_END: hideMatches(); break;
        }
        return false;
    }

    bool searchKeys(const MSG& message) {
        if (matchKeys(message)) return true;
        if (editShortcut(message) || searchPanel.keyboard(message)) return true;
        if (searchPanel.visible() && message.message == WM_LBUTTONDOWN &&
            message.hwnd != searchButton && !searchPanel.contains(message.hwnd))
            searchPanel.hide();
        if (settingsSelected() || !finding || message.message != WM_KEYDOWN) return false;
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
        Location result{current() ? current()->reference() : nullptr};
        if (current()) {
            result.selection = current()->view.saveSelection();
            SendMessageW(editorView(), EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&result.scroll));
        }
        return result;
    }

    void selectNoteInTree() {
        TreeView_SelectItem(tree, hierarchy.find(note()));
        revealTreeSelection();
    }

    void resetTitle() {
        titleError.clear();
        SetWindowTextW(title, current() ? note().stem().c_str() : L"");
    }

    void startRename(fs::path old,fs::path renamed,bool tags) {
        update(tags ? L"Updating tags…" : L"Checking links…");
        try {
            renameAccess = std::make_shared<RenameAccess>();
            for (const auto& doc : tabs()) renameAccess->claim(doc->path());
            renameJob = std::async(std::launch::async,[vault=root,old,renamed,hwnd=window,access=renameAccess,tags] {
                try {
                    auto result = RenameLinks::run(vault,old,renamed,*access,tags);
                    PostMessageW(hwnd,renameMessage,0,0);
                    return result;
                } catch (...) {
                    PostMessageW(hwnd,renameMessage,0,0);
                    throw;
                }
            });
        } catch (const std::exception&) {
            update(L"Could not start the vault update.",true);
        }
    }

    void finishRename() {
        if (!renameJob.valid()) return;
        try {
            auto plan = renameJob.get();
            auto count = plan.written.size();
            for (const auto& file : plan.written) searchIndex.changed(file);
            for (const auto& doc : tabs()) {
                if (!plan.after.notes.contains(doc->path())) continue;
                try {
                    const auto changes = plan.edits(doc->path(),*doc->view.content());
                    if (changes.empty()) continue;
                    if (doc->view.applyLinks(changes)) ++count;
                    else ++plan.skipped;
                } catch (const std::exception&) { ++plan.skipped; }
            }
            if (plan.skipped)
                update(L"Could not check or update " + std::to_wstring(plan.skipped) + L" notes.", true);
            else if (count) update((plan.tags ? L"Updated tags in " : L"Updated links in ") + std::to_wstring(count) + L" notes.");
            else if (plan.tags) update(L"No matching tags found.");
            else update();
        } catch (const std::exception&) {
            update(L"Could not verify the vault to update references.",true);
        }
    }

    bool commitTitle(bool retainDraft) {
        if (!current()) return true;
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
        finishRename();
        if (current()->dirty() && !saveBeforeTransition(*current())) {
            if (!retainDraft) resetTitle();
            return false;
        }
        const auto old = note();
        if (auto error = documents.rename(*current(), value); !error.empty()) return reject(std::move(error));
        cancelLink();
        const auto& renamed = note();
        catalog.refresh();
        resetTitle();
        if (!pathInVault(renamed, root).empty()) {
            setSetting(L"LastNote", renamed.native());
            startRename(old,renamed,false);
        } else update();
        return true;
    }

    void activate(Document* doc, bool selectNote = true) {
        hideMatches();
        if (documents.selected() == doc) {
            if (selectNote) leaveSettings();
            return;
        }
        stopWheel();
        if (current()) commitTitle(false);
        documents.select(doc, selectNote);
        editorSurface.present(current() ? &current()->view : nullptr);
        refreshOutline();
        finding = false;
        findMatches.clear();
        resetTitle();
        if (current()) current()->view.setLivePreview(livePreview);
        layout();
        selectNoteInTree();
        if (!current() || !pathInVault(note(), root).empty()) setSetting(L"LastNote", note().native());
        update();
        if (!current()) {
            if (!settingsSelected()) SetFocus(newNoteButton);
            return;
        }
        if (settingsSelected()) return;
        ShowWindow(editorView(), SW_SHOWNA);
        current()->view.ensureLayout();
        editorRail.update(editorView());
        SetFocus(editorView());
        refresh();
    }

    bool openNote(const fs::path& path) {
        if (auto* open = documents.find(path)) {
            documents.consumeBlank();
            activate(open);
            return true;
        }
        auto doc = std::make_unique<Document>(path);
        bindEditor(*doc);
        if (!loadDocument(*doc)) return false;
        activate(documents.add(std::move(doc)));
        return true;
    }

    void closeTab(std::size_t index) {
        if (index >= tabs().size()) return;
        cancelLink();
        const auto active = tabs()[index].get() == documents.selected();
        if (active) commitTitle(false);
        if (!confirmClose(*tabs()[index])) return;
        if (active && tabs().size() == 1) activate(nullptr, !settingsSelected());
        else if (active) {
            const auto adjacent = index + 1 < tabs().size() ? index + 1 : index - 1;
            activate(tabs()[adjacent].get(), !settingsSelected());
        }
        documents.remove(index);
        scheduleAutosave();
        update();
    }

    void selectTab(std::size_t index) {
        cancelLink();
        const auto previous = location();
        auto* target = tabs()[index].get();
        activate(target);
        documents.remember(previous);
        SetFocus(editorView());
    }

    void cycleTab(bool backwards) {
        const auto count = tabs().size() + (settingsOpen() ? 1 : 0);
        if (count < 2) return;
        const auto index = settingsSelected() ? tabs().size() : tabIndex();
        const auto next = backwards ? (index + count - 1) % count : (index + 1) % count;
        if (next == tabs().size()) showSettings();
        else selectTab(next);
    }

    void visit(fs::path path, std::wstring_view heading = {}) {
        path = path.lexically_normal();
        leaveSettings();
        commitTitle(false);
        cancelLink();
        const bool changedNote = !samePath(path, note());
        const auto from = location();
        if (changedNote && !openNote(path)) {
            selectNoteInTree();
            update();
            return;
        }
        if (!changedNote) update();
        bool jumped = false;
        if (!heading.empty()) {
            std::optional<long> position;
            try {
                position = current()->preview.headingPosition(current()->view.snapshot(), heading);
            } catch (const std::runtime_error&) {
                update(L"Could not read the heading from this note.", true);
                documents.remember(from);
                SetFocus(editorView());
                return;
            }
            if (position) {
                selectText(*position, *position);
                update();
                jumped = true;
            } else {
                update(L"Heading not found: " + std::wstring(heading), true);
            }
        }
        documents.remember(from, jumped);
        SetFocus(editorView());
    }

    void cancelLink() {
        waitingLink.reset();
        links.cancel();
    }

    void navigateHistory(bool forward) {
        cancelLink();
        auto from=location();
        const auto previous = documents.previous(forward);
        if (!previous) return;
        leaveSettings();
        if ((!current() || previous->file != current()->reference()) && !openNote(*previous->file)) return;
        documents.navigated(std::move(from),forward);
        current()->view.restoreSelection(previous->selection);
        SendMessageW(editorView(), EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&previous->scroll));
        SetFocus(editorView());
        update();
    }

    bool followAt(long position) {
        if (position < 0 || !current()) return false;
        try {
            const auto raw = current()->view.snapshot();
            if (!livePreview) current()->preview.updateSnapshot(current()->view.content());
            for (const auto& field : metadata(raw,current()->preview)) {
                if (field.tag && position>=field.start-1 && position<field.start+static_cast<long>(field.value.size())) {
                    searchPanel.filter(L"#"+field.value);
                    return true;
                }
            }
            if (const auto dest = current()->preview.footnoteAt(raw, position)) {
                const auto previous = location();
                selectText(*dest, *dest);
                documents.remember(previous, true);
                return true;
            }
            auto target = current()->preview.noteLinkAt(raw, position);
            if (!target) {
                const auto& lines=current()->preview.lines();
                auto row=std::ranges::upper_bound(lines,position,{},&MarkdownPreview::Line::start);
                if (row==lines.begin()) return false;
                --row;
                for (auto [a,b]:row->links) {
                    if (position<row->start+a || position>=row->start+b) continue;
                    auto link=std::wstring_view(raw).substr(row->start+a,b-a);
                    if (link.starts_with(L"[[")) continue;
                    std::wstring url(MarkdownPreview::destination(link));
                    if (!url.starts_with(L"https://") && !url.starts_with(L"http://")) continue;
                    if (reinterpret_cast<INT_PTR>(ShellExecuteW(window,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
                        update(L"Could not open this web link.",true);
                    return true;
                }
                return false;
            }
            if (target->file.empty()) {
                visit(note(), target->heading);
            } else {
                cancelLink();
                catalog.poll(true);
                if (catalog.waiting() || !snapshot) waitingLink = std::move(*target);
                else links.request(window, linkMessage, snapshot, note(), std::move(*target));
                update(L"Finding linked note…");
            }
            return true;
        } catch (const std::runtime_error&) {
            update(L"Could not read the note link.", true);
            return false;
        }
    }

    void followAtCaret() {
        followAt(location().selection.caret);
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

    void acceptCatalog() {
        auto next = catalog.take();
        if (!next) return;
        if (snapshot != next || next->partial) hierarchy.accept(next, sidebar);
        if (next->rootOnly) return;
        if (snapshot != next || searchPanel.visible()) searchIndex.reconcile(next);
        snapshot = std::move(next);
        refreshEmbeds();
        if (searchPanel.visible() && !searchPanel.commands() && sentSearch == searchPanel.queryText())
            requestSearch(sentSearch);
        if (waitingLink && current()) {
            links.request(window, linkMessage, snapshot, note(), std::move(*waitingLink));
            waitingLink.reset();
        }
        if (snapshot->partial) {
            redrawTree();
            update(L"Could not read every folder in the vault.", true);
        }
    }

    bool deferExpansion(const TVITEMW& item) {
        if (!item.lParam) return false;
        auto& node = *reinterpret_cast<VaultTree::Node*>(item.lParam);
        if (!hierarchy.deferExpansion(node, sidebar)) return false;
        catalog.poll(true);
        if (!catalog.waiting() && snapshot && !snapshot->listing(node.path)) catalog.refresh();
        redrawTree();
        return true;
    }

    void insertDirectory() {
        const auto change = hierarchy.step(sidebar);
        if (change == VaultTree::Change::pending) return;
        if (change == VaultTree::Change::expanded) {
            redrawTree();
            return;
        }
        rebuildTreeRows();
        if (change == VaultTree::Change::initial) selectNoteInTree();
        else if (!TreeView_GetSelection(tree) && current())
            TreeView_SelectItem(tree, hierarchy.find(note()));
    }

    void openRoot(const fs::path& path, const fs::path& restore = {}) {
        if (recentMove) dismissMove();
        searchPanel.hide();
        finding = false;
        findMatches.clear();
        cancelLink();
        stopWheel();
        stopTreeWheel();
        sidebar.jump(0);
        editorSurface.present(nullptr);
        documents.reset();
        resetTitle();
        scheduleAutosave();
        root = path.lexically_normal();
        if (root != root.root_path() && !root.has_filename()) root = root.parent_path();
        searchIndex.setVault(window, searchMessage, root);
        sentSearch.clear();
        snapshot.reset();
        hierarchy.reset(tree);
        sidebar.reset({});
        stopFrameClockIfIdle();
        setSetting(L"LastVault", root.native());
        setSetting(L"LastNote", {});
        if (restore.empty() || !openNote(restore)) {
            update();
            layout();
        }
        catalog.open(window, directoryMessage, root);
    }

    fs::path pickPath(bool folder) {
        cancelLink();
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

    void newTab() {
        searchPanel.hide();
        cancelLink();
        activate(documents.add(std::make_unique<Document>(fs::path{})));
    }

    void newNote(fs::path parent={}) {
        if (root.empty()) {
            chooseVault();
            return;
        }
        searchPanel.hide();
        for (unsigned n = 0;; ++n) {
            const auto name = n ? L"Untitled " + std::to_wstring(n) : std::wstring(L"Untitled");
            const auto path = (parent.empty()?root:parent) / (name + L".md");
            if (documents.find(path)) continue;
            const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                          CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) {
                if (GetLastError() == ERROR_FILE_EXISTS) continue;
                update(L"Could not create a note in this vault. Check folder permissions.", true);
                return;
            }
            CloseHandle(file);
            catalog.refresh();
            visit(path);
            if (current() && samePath(note(), path)) {
                SetFocus(title);
                SendMessageW(title, EM_SETSEL, 0, -1);
            }
            return;
        }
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
        if (!item.hItem || !TreeView_GetItem(tree, &item) || !item.lParam) return;
        const auto& entry = *reinterpret_cast<const VaultTree::Node*>(item.lParam);
        if (entry.folder) {
            catalog.poll(true);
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
            if (current() && !settingsSelected()) SetFocus(editorView());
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
            if (restoreNote && current()) SetFocus(editorView());
        }
    }
};

LRESULT CALLBACK treeProc(HWND sender, UINT message, WPARAM wParam, LPARAM lParam,
                          UINT_PTR, DWORD_PTR data) {
    auto& app = *reinterpret_cast<App*>(data);
    if (message == WM_NCDESTROY) RemoveWindowSubclass(sender, treeProc, 1);
    if (sender == app.treeSurface) {
        if (message == WM_ERASEBKGND) return 1;
        if (message == WM_PAINT) {
            RECT viewport{};
            GetClientRect(sender, &viewport);
            auto drag=app.draggingTree()?&*app.gesture:nullptr;
            auto selection=drag?nullptr:TreeView_GetSelection(app.tree);
            auto source=drag?app.hierarchy.find(drag->source):nullptr;
            auto destination=drag && drag->target!=app.root?app.hierarchy.find(drag->target):nullptr;
            const auto& t=ui::colors();
            app.treeView.paint(sender,viewport.right,app.railWidth(),app.sidebar,
                {glass::Area::sidebar,t.sidebar,t.secondary,30,20,{},!source},
                [&](size_t index) {
                    const auto item=app.sidebar.row(index).item;
                    SidebarView::RowState row{item==selection,item==app.contextItem};
                    if(item==source) row.opacity=.42f;
                    if(destination) {
                        auto ancestor=item;
                        while(ancestor && ancestor!=destination) ancestor=TreeView_GetParent(app.tree,ancestor);
                        if(ancestor) row.tint=ancestor==item?.24f:.09f;
                    }
                    return row;
                });
            return 0;
        }
    }
    if (message == WM_MOUSEWHEEL && app.sidebarVisible && app.scrollSidebar(app.sidebar,app.treeSurface,wParam)) return 0;
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
        app.clickTree(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    }
    if (message==WM_CAPTURECHANGED) {
        app.thumbGrab.reset();
        app.cancelTreeDrag();
        app.redrawTree();
    }
    if (app.gesture && GetCapture()==app.treeSurface) {
        POINT pt{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)};
        if (message==WM_CANCELMODE || message==WM_RBUTTONDOWN) { ReleaseCapture(); return 0; }
        if (message==WM_MOUSEMOVE) { app.dragTree(pt); return 0; }
        if (message==WM_LBUTTONUP) { app.endTreeClick(pt); return 0; }
        if (message==WM_KEYDOWN && wParam==VK_ESCAPE) { ReleaseCapture(); return 0; }
    }
    if (message==WM_RBUTTONUP && sender==app.treeSurface) {
        POINT pt{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)};
        ClientToScreen(sender,&pt);
        app.treeMenu(pt,false);
        return 0;
    }
    if (message==WM_CONTEXTMENU) {
        app.treeMenu({GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)},lParam==-1);
        return 0;
    }
    if (message==WM_KEYDOWN && (wParam==VK_F2 || wParam==VK_DELETE || wParam==VK_APPS)) {
        app.treeMenu({},true,wParam==VK_F2?explorer::renameItem:wParam==VK_DELETE?explorer::recycle:0);
        return 0;
    }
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
    if (message == WM_PAINT && glass::enabled() && GetFocus()!=title) {
        PAINTSTRUCT ps{};
        auto dc=BeginPaint(title,&ps);
        RECT box{};GetClientRect(title,&box);
        glass::paint(dc,box,glass::Area::editor,ui::colors().paper,title);
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,ui::colors().heading);
        auto old=SelectObject(dc,app.titleFont);
        wchar_t label[260]{};
        GetWindowTextW(title,label,260);
        DrawTextW(dc,label,-1,&box,DT_NOPREFIX|DT_SINGLELINE|DT_END_ELLIPSIS|DT_VCENTER);
        SelectObject(dc,old);
        EndPaint(title,&ps);
        return 0;
    }
    if(message==WM_SETFOCUS || message==WM_KILLFOCUS) InvalidateRect(title,nullptr,FALSE);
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
        case glass::ready:
            glass::receive(window);
            return 0;
        case WM_HSCROLL:
            if (app->material.scroll(reinterpret_cast<HWND>(lParam))) {
                if (LOWORD(wParam)!=TB_THUMBTRACK) setSetting(L"WindowMaterial",app->material.save());
                return 0;
            }
            break;
        case WM_SETTINGCHANGE:
            if(wParam==SPI_SETDESKWALLPAPER) glass::changed(window,true);
            break;
        case WM_MOVE:
            if(glass::enabled()) {
                glass::changed(window);
                RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
            }
            break;
        case WM_CREATE:
            return app->createControls() ? 0 : -1;
        case WM_SIZE:
            glass::changed(window);
            app->hideMatches();
            app->layout();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            app->paint();
            return 0;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLORSTATIC: {
            const HWND child = reinterpret_cast<HWND>(lParam);
            const HDC dc = reinterpret_cast<HDC>(wParam);
            const auto& theme = ui::colors();
            const auto error = theme.error;
            SetTextColor(dc, child == app->keyHint ? (app->keyError ? error : theme.secondary) :
                         child == app->feedback ? (app->feedbackError ? error : theme.accent) :
                         child == app->updateStatus && (app->updater.state == Updater::State::checkFailed ||
                             app->updater.state == Updater::State::downloadFailed) ? error :
                         child == app->title ? theme.heading :
                         child == app->status || child == app->emptyState || child == app->findStatus
                             ? theme.secondary : theme.text);
            const COLORREF surface = child == app->vaultName
                ? theme.sidebar : child == app->keyFilter || child == app->findInput || child == app->findStatus
                ? theme.toolbar : theme.paper;
            if(glass::enabled() && (child==app->status || child==app->title || child==app->feedback ||
               child==app->emptyState || (app->settingsSelected() && message==WM_CTLCOLORSTATIC))) {
                RECT box{};GetClientRect(child,&box);
                glass::paint(dc,box,app->settingsSelected()?glass::Area::panel:glass::Area::editor,theme.paper,child);
                SetBkMode(dc,TRANSPARENT);
                return reinterpret_cast<LRESULT>(GetStockObject(NULL_BRUSH));
            }
            SetBkColor(dc, surface);
            SetDCBrushColor(dc, surface);
            return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        case WM_CONTEXTMENU:
            if (reinterpret_cast<HWND>(wParam)==app->vaultName && !app->root.empty()) {
                POINT pt{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)};
                if (lParam==-1) {
                    pt={12,12};
                    ClientToScreen(app->vaultName,&pt);
                }
                auto action=explorer::menu(window,pt,true,true);
                if (action) app->treeAction(action,app->root);
                return 0;
            }
            return DefWindowProcW(window,message,wParam,lParam);
        case WM_DRAWITEM: {
            const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            if (item->hwndItem == app->suggestions) {
                app->drawMatches(*item);
                return TRUE;
            }
            if (app->loading && item->hwndItem == app->loading) {
                const auto& theme = ui::colors();
                const auto dc = item->hDC;
                const int saved = SaveDC(dc);
                const auto dpi = GetDpiForWindow(window);
                const int size = MulDiv(56, dpi, 96);
                const int mid = item->rcItem.bottom / 2;
                ui::fill(dc, item->rcItem, theme.paper);
                DrawIconEx(dc, (item->rcItem.right - size) / 2, mid - size,
                           LoadIconW(app->instance, MAKEINTRESOURCEW(appIconId)),
                           size, size, 0, nullptr, DI_NORMAL);
                SetBkMode(dc, TRANSPARENT);
                SelectObject(dc, app->editorFont);
                SetTextColor(dc, theme.text);
                RECT label{0, mid + size / 5, item->rcItem.right, mid + size};
                DrawTextW(dc, L"Striker Note", -1, &label, DT_CENTER | DT_SINGLELINE);
                label.top += size / 2;
                label.bottom += size;
                SelectObject(dc, app->uiFont);
                SetTextColor(dc, theme.secondary);
                DrawTextW(dc, L"Loading…", -1, &label, DT_CENTER | DT_SINGLELINE);
                RestoreDC(dc, saved);
                return TRUE;
            }
            if (item->CtlID>=Appearance::first && item->CtlID<Appearance::first+Appearance::buttons) {
                app->appearance.draw(*item,app->uiFont,GetDpiForWindow(window));
                return TRUE;
            }
            if (item->CtlID == bindingsId) { app->drawBinding(*item); return TRUE; }
            if (item->CtlType == ODT_BUTTON) {
                if (!app->drawIconButton(*item))
                    ui::paintButton(*item, app->uiFont, GetDpiForWindow(window),
                                    item->CtlID == undoMoveId || item->CtlID == newNoteId || item->CtlID == changeKeyId ||
                                    item->CtlID == app->settingsPage || (app->settingsPage==GlassPanel::page && item->CtlID==Appearance::pageId) || app->material.selected(item->CtlID), ui::colors().paper);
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
        case WM_APPCOMMAND: {
            auto key=GET_APPCOMMAND_LPARAM(lParam);
            if (key==APPCOMMAND_BROWSER_BACKWARD || key==APPCOMMAND_BROWSER_FORWARD) {
                app->navigateHistory(key==APPCOMMAND_BROWSER_FORWARD);
                return TRUE;
            }
            return DefWindowProcW(window,message,wParam,lParam);
        }
        case WM_COMMAND:
            if(LOWORD(wParam)==outlineId) {
                if(!app->current() || app->settingsSelected()) return 0;
                app->outlineOpen=!app->outlineOpen;
                SetWindowTextW(app->outlineButton,app->outlineOpen?L"Hide outline":L"Show outline");
                app->layout();
                app->refreshOutline();
                return 0;
            }
            if (LOWORD(wParam)==undoMoveId) { app->undoMove(); return 0; }
            if (LOWORD(wParam)==GlassPanel::page) {
                app->settingsPage=GlassPanel::page;
                app->layout();
                app->focusSettings();
            }
            else if (LOWORD(wParam)>=GlassPanel::first && LOWORD(wParam)<GlassPanel::first+6) {
                app->material.click(LOWORD(wParam));
                setSetting(L"WindowMaterial",app->material.save());
                app->layout();
            }
            else if (LOWORD(wParam)>=Appearance::first && LOWORD(wParam)<Appearance::first+Appearance::buttons) {
                app->chooseTheme(LOWORD(wParam));
            }
            else if (LOWORD(wParam)==Appearance::pageId || LOWORD(wParam)==hotkeysPageId || LOWORD(wParam)==updatesPageId) {
                app->appearance.cancel();
                app->settingsPage=LOWORD(wParam);
                app->layout();
                app->focusSettings();
            }
            else if (LOWORD(wParam) == filterId && HIWORD(wParam) == EN_CHANGE) app->filterBindings();
            else if (LOWORD(wParam) == bindingsId && HIWORD(wParam) == LBN_KILLFOCUS && app->recording)
                app->bindingSelected();
            else if (LOWORD(wParam) == bindingsId && HIWORD(wParam) == LBN_SELCHANGE) app->bindingSelected();
            else if (LOWORD(wParam) == bindingsId && HIWORD(wParam) == LBN_DBLCLK) app->startRecording();
            else if (LOWORD(wParam) == changeKeyId) app->startRecording();
            else if (LOWORD(wParam) == resetKeyId) app->applyBinding(VK_BACK);
            else if (LOWORD(wParam) == tagExplorerId) app->searchPanel.filter(L"#");
            else if (LOWORD(wParam) == addPropertyId && app->current()) app->current()->view.addProperty();
            else if (LOWORD(wParam) == paletteId) app->toggleSearch(true);
            else if (LOWORD(wParam) == insertLinkId && app->current() && GetFocus() == app->editorView())
                app->current()->view.insertLink();
            else if (LOWORD(wParam) >= boldId && LOWORD(wParam) <= inlineCodeId) {
                const auto cmd = std::ranges::find(app->commands, LOWORD(wParam), &Command::id);
                if (cmd != app->commands.end() && app->current() && GetFocus() == app->editorView())
                    app->current()->view.toggleMarkup(cmd->marker);
            }
            else if (LOWORD(wParam) == newTabId) app->newTab();
            else if (LOWORD(wParam) == newNoteId) app->newNote();
            else if (LOWORD(wParam) == goToId) app->toggleSearch();
            else if (LOWORD(wParam) == openVaultId || LOWORD(wParam) == switchVaultId) app->chooseVault();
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
            else if (LOWORD(wParam) == saveId && !app->settingsSelected() && app->current()) {
                if (app->commitTitle(true) && app->dirty()) {
                    app->requestSave(*app->current());
                    app->scheduleAutosave();
                    app->update();
                }
            }
            else if (LOWORD(wParam) == previewId && !app->settingsSelected()) app->togglePreview();
            else if (LOWORD(wParam)==backId || LOWORD(wParam)==forwardId) app->navigateHistory(LOWORD(wParam)==forwardId);
            else if (LOWORD(wParam) == followLinkId && !app->settingsSelected()) app->followAtCaret();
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
                if (app->settingsSelected()) app->closeSettings();
                else app->closeTab(app->tabIndex());
            }
            else if (LOWORD(wParam) == nextTabId || LOWORD(wParam) == prevTabId)
                app->cycleTab(LOWORD(wParam) == prevTabId);
            return 0;
        case WM_NOTIFY: {
            const auto* notification = reinterpret_cast<const NMHDR*>(lParam);
            if(notification->hwndFrom==app->updateAuto && notification->code==NM_CUSTOMDRAW) {
                const auto& d=*reinterpret_cast<NMCUSTOMDRAW*>(lParam);
                if(d.dwDrawStage!=CDDS_PREPAINT) return CDRF_DODEFAULT;
                const auto& theme=ui::colors();
                const auto px=[&](int n){return MulDiv(n,GetDpiForWindow(window),96);};
                auto dc=d.hdc;
                auto state=SaveDC(dc);
                glass::paint(dc,d.rc,glass::Area::panel,theme.paper,app->updateAuto);
                bool checked=SendMessageW(app->updateAuto,BM_GETCHECK,0,0)==BST_CHECKED;
                int y=(d.rc.bottom-px(16))/2;
                RECT box{0,y,px(16),y+px(16)};
                ui::rounded(dc,box,checked?theme.action:theme.secondary,px(4));
                if(!checked) {
                    InflateRect(&box,-1,-1);
                    ui::rounded(dc,box,theme.paper,px(3));
                }
                SetBkMode(dc,TRANSPARENT);
                SelectObject(dc,app->uiFont);
                if(checked) {
                    SetTextColor(dc,theme.actionText);
                    DrawTextW(dc,L"✓",1,&box,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
                }
                wchar_t caption[128]{};
                GetWindowTextW(app->updateAuto,caption,128);
                RECT label=d.rc; label.left+=px(25);
                SetTextColor(dc,theme.text);
                DrawTextW(dc,caption,-1,&label,DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
                if(d.uItemState&CDIS_FOCUS) DrawFocusRect(dc,&label);
                RestoreDC(dc,state);
                return CDRF_SKIPDEFAULT;
            }
            if (notification->hwndFrom != app->tree) break;
            if (notification->code == TVN_DELETEITEMW) {
                const auto& old = reinterpret_cast<const NMTREEVIEWW*>(lParam)->itemOld;
                if (old.lParam) app->hierarchy.deleted(*reinterpret_cast<VaultTree::Node*>(old.lParam));
            } else if (notification->code == TVN_ITEMEXPANDINGW) {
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
            if (wParam==outlineTimer) app->refreshOutline();
            else if (wParam==undoMoveTimer) app->dismissMove();
            else if (wParam == refreshTimer) app->refresh();
            else if (wParam == frameTimer) app->stepFrame();
            else if (wParam == autosaveTimer) app->autosave();
            else if (wParam == updateTimer) app->checkUpdates(false);
            else if (wParam == updateProgressTimer)
                SendMessageW(app->updateProgress, PBM_SETPOS, app->updater.progress.load(), 0);
            return 0;
        case savedMessage:
            app->autosave();
            return 0;
        case directoryMessage:
            app->acceptCatalog();
            return 0;
        case anchorsMessage: if (app->anchorJob.valid()) app->finishAnchors(); return 0;
        case suggestMessage: app->showMatches(); return 0;
        case embedsMessage: app->finishEmbeds(); return 0;
        case renameMessage: app->finishRename(); return 0;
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
            app->cancelLink();
            app->commitTitle(false);
            if (app->confirmCloseAll()) DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            glass::stop(window);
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
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_TREEVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_BAR_CLASSES};
    if (!InitCommonControlsEx(&controls)) {
        MessageBoxW(nullptr, L"Could not start the Windows editing controls.",
                    L"Striker Note", MB_OK | MB_ICONERROR);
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
    app.appearance.load(getSetting(L"CustomThemes"),getSetting(L"LightTheme"),
                        getSetting(L"DarkTheme"),getSetting(L"Theme")==L"dark");
    type.hbrBackground = CreateSolidBrush(ui::colors().paper);
    type.lpszClassName = windowClass;
    RegisterClassW(&type);
    const HWND window = CreateWindowExW(0, windowClass, L"Striker Note", WS_OVERLAPPEDWINDOW |
                                       WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 1080, 740,
                                       nullptr, nullptr, instance, &app);
    if (!window || !SetPropW(window, name.c_str(), reinterpret_cast<HANDLE>(1))) {
        if (window) DestroyWindow(window);
        CoUninitialize();
        return 1;
    }
    app.loadShortcuts();
    SetWindowPos(window, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    ShowWindow(window, SW_SHOWMAXIMIZED);
    UpdateWindow(app.loading);
    if (path.empty()) app.restore();
    else app.openLaunchPath(path);
    DestroyWindow(app.loading);
    app.loading = nullptr;
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    PostMessageW(window, WM_TIMER, updateTimer, 0);

    MSG message{};
    const auto dispatch = [&] {
        if (message.message==WM_XBUTTONUP && (message.hwnd==window || IsChild(window,message.hwnd))) {
            app.navigateHistory(GET_XBUTTON_WPARAM(message.wParam)==XBUTTON2);
            return;
        }
        if (!app.searchKeys(message) && !(app.current() && app.current()->view.shortcut(message)) &&
            !TranslateAcceleratorW(window, app.accelerator, &message) &&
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
            app.hierarchy.busy() || app.pendingLayout() ? 0 : INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (ready == WAIT_TIMEOUT) {
            if (app.hierarchy.busy()) app.insertDirectory();
            else if (auto* editor = app.pendingLayout()) editor->layoutSlice();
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
    DestroyAcceleratorTable(app.accelerator);
    CoUninitialize();
    return static_cast<int>(message.wParam);
}
