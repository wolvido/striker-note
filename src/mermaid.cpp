#include "editor_images.h"
#include "flow_drawing.h"
#include <algorithm>
#include <array>
#include <memory>

namespace {
struct Close {
    void operator()(HANDLE h) const { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};
using Handle = std::unique_ptr<void, Close>;

struct TempPng {
    wchar_t path[MAX_PATH]{};
    ~TempPng() { if (*path) DeleteFileW(path); }
};

struct Attributes {
    std::vector<BYTE> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST list{};
    ~Attributes() { if (list) DeleteProcThreadAttributeList(list); }
    bool inherit(std::array<HANDLE,2>& handles) {
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        storage.resize(bytes);
        auto* p = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(p, 1, 0, &bytes)) return false;
        list = p;
        return UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            handles.data(), sizeof(handles), nullptr, nullptr) != FALSE;
    }
};

// The worker runs a fixed local executable. Only the diagram body crosses
// stdin. The CLI requires a path for PNG output, removed after WIC decoding.
bool render(std::wstring_view source, bool dark, const wchar_t* output) {
    wchar_t module[32768];
    auto length = GetModuleFileNameW(nullptr, module, 32768);
    if (!length || length >= 32768 || source.empty() || source.size() > 65536) return false;
    const auto folder = std::filesystem::path(module).parent_path();
    const auto exe = folder / L"mmdr.exe";
    auto command = std::wstring(L"\"mmdr.exe\" -i - -e png -t ") +
        (dark ? L"dark" : L"default") + L" -o \"" + output + L"\"";
    std::string utf8(source.size()*3, '\0');
    const auto n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, source.data(),
        static_cast<int>(source.size()), utf8.data(), static_cast<int>(utf8.size()), nullptr, nullptr);
    if (n <= 0) return false;
    utf8.resize(n);
    std::replace(utf8.begin(), utf8.end(), '\r', '\n');

    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE reader{}, writer{};
    // One bounded write fits in the pipe before launch. Close the writer for EOF.
    if (!CreatePipe(&reader, &writer, &security, 256 * 1024)) return false;
    Handle in(reader), out(writer);
    DWORD written{};
    if (!WriteFile(out.get(), utf8.data(), n, &written, nullptr) || written != utf8.size()) return false;
    out.reset();
    Handle sink(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &security, OPEN_EXISTING, 0, nullptr));
    if (sink.get() == INVALID_HANDLE_VALUE) return false;
    std::array<HANDLE,2> handles{in.get(), sink.get()};
    Attributes attributes;
    if (!attributes.inherit(handles)) return false;

    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
        JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limit.BasicLimitInformation.ActiveProcessLimit = 1;
    limit.ProcessMemoryLimit = 384 * 1024 * 1024;
    if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limit, sizeof(limit)))
        return false;
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = in.get();
    startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = sink.get();
    startup.lpAttributeList = attributes.list;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
            nullptr, folder.c_str(), &startup.StartupInfo, &pi)) return false;
    Handle process(pi.hProcess), thread(pi.hThread);
    if (!AssignProcessToJobObject(job.get(), process.get())) {
        TerminateProcess(process.get(), 1);
        return false;
    }
    if (ResumeThread(thread.get()) == DWORD(-1) || WaitForSingleObject(process.get(), 5000) != WAIT_OBJECT_0) {
        TerminateJobObject(job.get(), 1);
        WaitForSingleObject(process.get(), 1000);
        return false;
    }
    DWORD code{};
    return GetExitCodeProcess(process.get(), &code) && code == 0;
}
}

void EditorImages::Image::diagram() {
    flow = FlowDrawing::create(name);
    if (flow) {
        width = flow->width();
        height = flow->height();
        return;
    }
    wchar_t folder[MAX_PATH];
    const auto size = GetTempPathW(MAX_PATH, folder);
    TempPng png;
    if (!size || size > MAX_PATH - 14 || !GetTempFileNameW(folder, L"snm", 0, png.path)) return;
    if (render(name, kind == Kind::darkDiagram, png.path)) raster(png.path);
}
