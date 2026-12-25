#include "explorer.h"
#include "vault_paths.h"
#include "workspace.h"
#include "note_io.h"
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>
namespace fs=std::filesystem;
namespace explorer {
int menu(HWND owner,POINT pt,bool root,bool folder,bool expanded) {
    auto menu=CreatePopupMenu();
    auto item=[&](int action,const wchar_t* label){AppendMenuW(menu,MF_STRING,action,label);};
    auto separator=[&]{AppendMenuW(menu,MF_SEPARATOR,0,nullptr);};
    if (folder) {
        item(createNote,L"New note");
        item(createFolder,L"New folder");
        if (!root) {
            item(toggle,expanded?L"Collapse folder":L"Expand folder");
            item(search,L"Search in folder");
        }
    } else item(open,L"Open in new tab");
    separator();
    if (!root) {
        item(duplicate,L"Duplicate");
        item(move,folder?L"Move folder to…":L"Move file to…");
        if (!folder) item(copyLink,L"Copy internal link");
    }
    if (!root) {
        auto submenu=CreatePopupMenu();
        if (!folder) AppendMenuW(submenu,MF_STRING,copyUri,L"Obsidian URL");
        AppendMenuW(submenu,MF_STRING,copyRelative,L"Vault-relative path");
        AppendMenuW(submenu,MF_STRING,copyAbsolute,L"Absolute path");
        AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(submenu),L"Copy path");
    } else item(copyAbsolute,L"Copy vault path");
    if (!folder) item(external,L"Open in default app");
    item(reveal,L"Show in system explorer");
    if (!root) {
        separator();
        item(renameItem,L"Rename…\tF2");
        item(recycle,L"Delete…\tDel");
    }
    int action=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,owner,nullptr);
    DestroyMenu(menu);
    return action;
}

struct Prompt { std::wstring text; bool folder,creating; };
static INT_PTR CALLBACK dialog(HWND hwnd,UINT msg,WPARAM key,LPARAM data) {
    if (msg==WM_INITDIALOG) {
        auto& p=*reinterpret_cast<Prompt*>(data);
        SetWindowLongPtrW(hwnd,DWLP_USER,data);
        SetWindowTextW(hwnd,p.creating?L"New folder":p.folder?L"Rename folder":L"Rename note");
        SetDlgItemTextW(hwnd,301,p.text.c_str());
        SendDlgItemMessageW(hwnd,301,EM_SETLIMITTEXT,255,0);
        SendDlgItemMessageW(hwnd,301,EM_SETSEL,0,-1);
        if (p.creating) SetDlgItemTextW(hwnd,IDOK,L"Create");
        return TRUE;
    }
    if (msg==WM_CTLCOLORSTATIC && GetDlgCtrlID(reinterpret_cast<HWND>(data))==302) {
        SetTextColor(reinterpret_cast<HDC>(key),RGB(190,25,25));
        SetBkColor(reinterpret_cast<HDC>(key),GetSysColor(COLOR_BTNFACE));
        return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_BTNFACE));
    }
    if (msg!=WM_COMMAND) return FALSE;
    if (LOWORD(key)==IDCANCEL) { EndDialog(hwnd,IDCANCEL); return TRUE; }
    if (LOWORD(key)!=IDOK) return FALSE;
    auto& p=*reinterpret_cast<Prompt*>(GetWindowLongPtrW(hwnd,DWLP_USER));
    wchar_t value[256]{};
    GetDlgItemTextW(hwnd,301,value,256);
    auto error=Workspace::invalidTitle(value,p.folder?0:3);
    if (value[0]==L'.') error=L"Choose a visible name without a leading dot.";
    if (error) SetDlgItemTextW(hwnd,302,error);
    else { p.text=value; EndDialog(hwnd,IDOK); }
    return TRUE;
}
std::optional<std::wstring> prompt(HWND owner,std::wstring initial,bool folder,bool creating) {
    Prompt p{std::move(initial),folder,creating};
    if (DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(300),owner,dialog,
                        reinterpret_cast<LPARAM>(&p))!=IDOK) return {};
    return p.text;
}

static std::wstring uriPart(const std::wstring& s) {
    std::wstring out;
    constexpr auto digits=L"0123456789ABCDEF";
    for (unsigned char c:encode(s,false)) {
        if ((c>='0'&&c<='9') || (c>='a'&&c<='z') || (c>='A'&&c<='Z') || c=='-' || c=='_' || c=='.') out+=c;
        else { out+=L'%'; out+=digits[c>>4]; out+=digits[c&15]; }
    }
    return out;
}
bool copy(HWND owner,int action,const fs::path& file,const fs::path& vault) {
    auto path=pathInVault(file,vault);
    std::wstring text=file.native();
    if (action==copyRelative) text=path.generic_wstring();
    if (action==copyLink) text=L"[["+path.replace_extension().generic_wstring()+L"]]";
    if (action==copyUri) text=L"obsidian://open?vault="+uriPart(vault.filename().native())+L"&file="+uriPart(path.generic_wstring());
    auto bytes=(text.size()+1)*sizeof(wchar_t);
    auto data=GlobalAlloc(GMEM_MOVEABLE,bytes);
    if (!data) return false;
    if (auto buffer=GlobalLock(data)) {
        memcpy(buffer,text.c_str(),bytes);
        GlobalUnlock(data);
        if (OpenClipboard(owner)) {
            bool done=EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,data);
            CloseClipboard();
            if (done) return true;
        }
    }
    GlobalFree(data);
    return false;
}

bool valid(const fs::path& path,const fs::path& root) {
    if (root.empty() || !withinPath(path,root) || !withinPath(fs::canonical(path),fs::canonical(root))) return false;
    auto part=root;
    for (auto& name:pathInVault(path,root)) {
        part/=name;
        if (name.native().starts_with(L".") || GetFileAttributesW(part.c_str())&FILE_ATTRIBUTE_REPARSE_POINT) return false;
    }
    return true;
}

bool trash(HWND owner,const fs::path& file) {
    Microsoft::WRL::ComPtr<IFileOperation> op;
    Microsoft::WRL::ComPtr<IShellItem> item;
    BOOL aborted=TRUE;
    return SUCCEEDED(CoCreateInstance(CLSID_FileOperation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&op))) &&
        SUCCEEDED(op->SetOwnerWindow(owner)) && SUCCEEDED(op->SetOperationFlags(FOFX_RECYCLEONDELETE|FOF_WANTNUKEWARNING|FOF_ALLOWUNDO)) &&
        SUCCEEDED(SHCreateItemFromParsingName(file.c_str(),nullptr,IID_PPV_ARGS(&item))) &&
        SUCCEEDED(op->DeleteItem(item.Get(),nullptr)) && SUCCEEDED(op->PerformOperations()) &&
        SUCCEEDED(op->GetAnyOperationsAborted(&aborted)) && !aborted && !fs::exists(file);
}
}
