#include "editor_view.h"
#include "vault_paths.h"
#include "note_io.h"
#include <shellapi.h>
#include <wincodec.h>
#include <shlwapi.h>
#include <stdexcept>
#ifdef _MSC_VER
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Data.Json.h>
#endif

namespace fs=std::filesystem;
using Microsoft::WRL::ComPtr;

namespace {
fs::path destinationFolder(const fs::path& vault,const fs::path& folder) {
    fs::path dest=vault;
#ifdef _MSC_VER
    const auto settings=vault/L".obsidian"/L"app.json";
    if (fs::exists(settings) && fs::file_size(settings)<1024*1024) {
        winrt::Windows::Data::Json::JsonObject json{nullptr};
        if (winrt::Windows::Data::Json::JsonObject::TryParse(decode(readBytes(settings)),json)) {
            std::wstring name=json.GetNamedString(L"attachmentFolderPath",L"").c_str();
            if (name==L"/") name.clear();
            fs::path path=name;
            if (path.has_root_path() || name.find(L':')!=name.npos) throw std::runtime_error("Invalid folder");
            dest=(name.starts_with(L"./") || name==L"."?folder:vault)/path;
        }
    }
#endif
    dest=fs::weakly_canonical(dest);
    if (!samePath(vault,dest) && pathInVault(dest,vault).empty()) throw std::runtime_error("Outside vault");
    fs::create_directories(dest);
    return dest;
}

fs::path saveBitmap(HBITMAP image,const fs::path& dest) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmap> source;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    auto check=[](HRESULT result){ if (FAILED(result)) throw std::runtime_error("PNG encoding"); };
    check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    check(factory->CreateBitmapFromHBITMAP(image,nullptr,WICBitmapIgnoreAlpha,&source));
    UINT w=0,h=0;
    check(source->GetSize(&w,&h));
    if (UINT64(w)*h>80000000) throw std::runtime_error("Image too large");
    check(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder));
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t stamp[96]{};
    swprintf_s(stamp,L"Pasted image %04d%02d%02d%02d%02d%02d%03d.png",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,t.wMilliseconds);
    auto file=dest/stamp;
    ComPtr<IStream> stream;
    check(SHCreateStreamOnFileEx(file.c_str(),STGM_WRITE|STGM_SHARE_EXCLUSIVE|STGM_FAILIFTHERE,0,TRUE,nullptr,&stream));
    try {
        check(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache));
        check(encoder->CreateNewFrame(&frame,nullptr));
        check(frame->Initialize(nullptr));
        check(frame->SetSize(w,h));
        auto format=GUID_WICPixelFormat24bppBGR;
        check(frame->SetPixelFormat(&format));
        check(frame->WriteSource(source.Get(),nullptr));
        check(frame->Commit());
        check(encoder->Commit());
        check(stream->Commit(STGC_DEFAULT));
    } catch (...) {
        frame.Reset(); encoder.Reset(); stream.Reset();
        DeleteFileW(file.c_str());
        throw;
    }
    return file;
}

fs::path importFile(const fs::path& source,const fs::path& vault,const fs::path& folder) {
    auto file=fs::canonical(source);
    auto ext=file.extension().wstring();
    for (auto& c:ext) c=static_cast<wchar_t>(towlower(c));
    if (ext!=L".png" && ext!=L".jpg" && ext!=L".jpeg" && ext!=L".webp" && ext!=L".gif" &&
        ext!=L".bmp" && ext!=L".svg" && ext!=L".pdf") throw std::runtime_error("Unsupported format");
    if (!fs::is_regular_file(file) || fs::file_size(file)>64*1024*1024) throw std::runtime_error("Invalid size");
    if (!pathInVault(file,vault).empty()) return file;
    auto dir=destinationFolder(vault,folder);
    for (int i=0;i<10000;++i) {
        auto candidate=dir/(i?file.stem().wstring()+L" "+std::to_wstring(i)+ext:file.filename().wstring());
        if (CopyFileW(file.c_str(),candidate.c_str(),TRUE)) return candidate;
        if (GetLastError()!=ERROR_FILE_EXISTS && GetLastError()!=ERROR_ALREADY_EXISTS) break;
    }
    throw std::runtime_error("Copy failed");
}
}

void EditorView::insertAttachments(HANDLE files,HBITMAP bitmap) {
    if (!edited_ || folder_.empty()) return;
    std::wstring text;
    auto drop=static_cast<HDROP>(files);
    UINT count=drop?DragQueryFileW(drop,0xffffffff,nullptr,0):1;
    UINT failed=0;
    for (UINT i=0;i<count;++i) try {
        auto folder=fs::canonical(folder_);
        auto vault=root_.empty()?folder:fs::canonical(root_);
        if (!samePath(vault,folder) && pathInVault(folder,vault).empty()) vault=folder;
        fs::path file;
        if (drop) {
            std::wstring path(DragQueryFileW(drop,i,nullptr,0)+1,L'\0');
            path.resize(DragQueryFileW(drop,i,path.data(),static_cast<UINT>(path.size())));
            file=importFile(path,vault,folder);
        } else file=saveBitmap(bitmap,destinationFolder(vault,folder));
        auto path=file.lexically_relative(folder).generic_wstring();
        if (!text.empty()) text+=L'\r';
        unsigned width=attachmentWidth_ && _wcsicmp(file.extension().c_str(),L".pdf")?attachmentWidth_(std::nullopt):0;
        std::wstring suffix=width ? L"|"+std::to_wstring(width) : L"";
        if (path.find_first_of(L"[]#%")==path.npos) text+=L"![["+path+suffix+L"]]";
        else {
            text+=L"!["+suffix+L"](<";
            for (auto c:path) {
                if (std::wstring_view(L"[]#%() ").find(c)!=std::wstring_view::npos) {
                    constexpr auto digits=L"0123456789ABCDEF";
                    text+=L'%'; text+=digits[c>>4]; text+=digits[c&15];
                } else text+=c;
            }
            text+=L">)";
        }
    } catch (const std::exception&) { ++failed; }
    if (!text.empty()) {
        auto raw=content();
        auto range=selection();
        if (range.cpMin && (*raw)[range.cpMin-1]!=L'\r') text.insert(text.begin(),L'\r');
        text+=L'\r';
        replace(text);
    }
    if (failed) MessageBoxW(window_,L"Some attachments could not be inserted. Check the vault folder, file type and 64 MB limit.",
                            L"Striker Note",MB_OK|MB_ICONWARNING);
}
