#include "dialog.h"
#include "menu.h"
#include "explorer.h"
#include "vault_paths.h"
#include "workspace.h"
#include "note_io.h"
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>
namespace fs=std::filesystem;
namespace explorer {
int menu(HWND owner,POINT pt,bool root,bool folder) {
    using S=ui::Symbol;
    ui::Menu menu;
    if (folder) {
        menu.add(createNote,L"New note",S::newNote);
        menu.add(createFolder,L"New folder",S::newFolder);
    } else menu.add(open,L"Open in new tab",S::tab);
    menu.divider();
    if (!root) {
        menu.add(renameItem,L"Rename…\tF2",S::rename);
        if (!folder) menu.add(duplicate,L"Make a copy",S::copy);
        menu.add(move,folder?L"Move folder to…":L"Move file to…",S::move);
        if (folder) menu.add(search,L"Search in folder",S::search);
        menu.divider();
        ui::Menu paths;
        if (!folder) {
            paths.add(copyLink,L"Copy internal link",S::link);
            paths.add(copyUri,L"Obsidian URL",S::external);
        }
        paths.add(copyRelative,L"Vault-relative path",S::folder);
        paths.add(copyAbsolute,L"Absolute path",S::copy);
        menu.group(L"Copy path",S::copy,std::move(paths));
    } else menu.add(copyAbsolute,L"Copy vault path",S::copy);
    menu.divider();
    if (!folder) menu.add(external,L"Open in default app",S::external);
    menu.add(reveal,L"Show in system explorer",S::folder);
    if (!root) {
        menu.divider();
        menu.add(recycle,folder?L"Delete folder…\tDel":L"Delete file…\tDel",S::remove,true,false,true);
    }
    return menu.show(owner,pt);
}

std::optional<std::wstring> prompt(HWND owner,std::wstring initial,bool folder,bool creating) {
    return ui::askName(owner,creating?L"New folder":folder?L"Rename folder":L"Rename note",
        std::move(initial),creating?L"Create":L"Rename",[folder](const std::wstring& name)->std::wstring {
            if (name.starts_with(L".")) return L"Choose a visible name without a leading dot.";
            if (auto error=Workspace::invalidTitle(name,folder?0:3)) return error;
            return {};
        });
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
        SUCCEEDED(op->SetOwnerWindow(owner)) && SUCCEEDED(op->SetOperationFlags(FOFX_RECYCLEONDELETE|FOF_WANTNUKEWARNING|FOF_ALLOWUNDO|FOF_SILENT)) &&
        SUCCEEDED(SHCreateItemFromParsingName(file.c_str(),nullptr,IID_PPV_ARGS(&item))) &&
        SUCCEEDED(op->DeleteItem(item.Get(),nullptr)) && SUCCEEDED(op->PerformOperations()) &&
        SUCCEEDED(op->GetAnyOperationsAborted(&aborted)) && !aborted && !fs::exists(file);
}
}
