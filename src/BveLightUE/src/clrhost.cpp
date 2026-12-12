// Loads BveLightUESettings.dll (the settings window, C# WinForms) into BVE's own .NET runtime.
// BVE is a .NET Framework program, so its runtime is already running in this process: we only ask it
// to run one static method of our assembly on BVE's UI thread. Everything here is best effort: when
// the assembly is missing or the runtime refuses, one log line is written and BveLightUE goes on without it.
#include "common.h"

// The hosting interfaces of the .NET Framework (metahost.h / mscoree.h). Their header comes only with
// the .NET Framework SDK, which a build machine need not have, so the few we use are declared here,
// in their vtable order; methods we never call take void* placeholders.
struct __declspec(uuid("D332DB9E-B9B3-4125-8207-A14884F53216")) ICLRMetaHost : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetRuntime(LPCWSTR, REFIID, LPVOID*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetVersionFromFile(LPCWSTR, LPWSTR, DWORD*) = 0;
    virtual HRESULT STDMETHODCALLTYPE EnumerateInstalledRuntimes(IEnumUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE EnumerateLoadedRuntimes(HANDLE, IEnumUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE RequestRuntimeLoadedNotification(void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryLegacyV2RuntimeBinding(REFIID, LPVOID*) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExitProcess(INT32) = 0;
};
struct __declspec(uuid("BD39D1D2-BA2F-486a-89B0-B4B0CB466891")) ICLRRuntimeInfo : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetVersionString(LPWSTR, DWORD*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetRuntimeDirectory(LPWSTR, DWORD*) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsLoaded(HANDLE, BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE LoadErrorString(UINT, LPWSTR, DWORD*, LONG) = 0;
    virtual HRESULT STDMETHODCALLTYPE LoadLibraryW(LPCWSTR, HMODULE*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcAddress(LPCSTR, LPVOID*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetInterface(REFCLSID, REFIID, LPVOID*) = 0;
};
struct __declspec(uuid("90F1A06C-7712-4762-86B5-7A5EBA6BDB02")) ICLRRuntimeHost : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Start() = 0;
    virtual HRESULT STDMETHODCALLTYPE Stop() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetHostControl(void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCLRControl(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnloadAppDomain(DWORD, BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecuteInAppDomain(DWORD, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentAppDomainId(DWORD*) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecuteApplication(LPCWSTR, DWORD, LPCWSTR*, DWORD, LPCWSTR*, int*) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecuteInDefaultAppDomain(LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, DWORD*) = 0;
};

namespace bl {

// {9280188d-0e8e-4867-b30c-7fa83884e8de}
static const GUID kClsidClrMetaHost = {0x9280188d, 0x0e8e, 0x4867, {0xb3, 0x0c, 0x7f, 0xa8, 0x38, 0x84, 0xe8, 0xde}};
// {90F1A06E-7712-4762-86B5-7A5EBA6BDB02}
static const GUID kClsidClrRuntimeHost = {0x90f1a06e, 0x7712, 0x4762, {0x86, 0xb5, 0x7a, 0x5e, 0xba, 0x6b, 0xdb, 0x02}};

void startSettingsAssembly() {
    static bool started = false;
    if (started) return;
    started = true;
    if (_wtoi(iniSetting(L"Settings", L"Enabled", L"1").c_str()) == 0) {
        log("settings: [Settings] Enabled=0 - no settings window");
        return;
    }
    const std::wstring path = config().dir + L"BveLightUESettings.dll";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        log("settings: %s not found - no settings window", narrow(path).c_str());
        return;
    }
    // mscoree.dll is in the process already when it is a .NET program; we never load a runtime ourselves
    HMODULE mscoree = GetModuleHandleW(L"mscoree.dll");
    using CreateFn = HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*);
    auto create = mscoree ? (CreateFn)GetProcAddress(mscoree, "CLRCreateInstance") : nullptr;
    if (!create) {
        log("settings: no .NET runtime in this process - no settings window");
        return;
    }
    ICLRMetaHost* meta = nullptr;
    IEnumUnknown* runtimes = nullptr;
    ICLRRuntimeHost* host = nullptr;
    HRESULT hr = create(kClsidClrMetaHost, __uuidof(ICLRMetaHost), (void**)&meta);
    if (SUCCEEDED(hr)) hr = meta->EnumerateLoadedRuntimes(GetCurrentProcess(), &runtimes);
    if (SUCCEEDED(hr)) {
        IUnknown* u = nullptr;
        ULONG n = 0;
        // the first loaded runtime is BVE's (a .NET Framework 4 program has only one)
        while (!host && runtimes->Next(1, &u, &n) == S_OK && u) {
            ICLRRuntimeInfo* info = nullptr;
            if (SUCCEEDED(u->QueryInterface(__uuidof(ICLRRuntimeInfo), (void**)&info)) && info) {
                wchar_t ver[64] = L"";
                DWORD len = 64;
                info->GetVersionString(ver, &len);
                if (FAILED(info->GetInterface(kClsidClrRuntimeHost, __uuidof(ICLRRuntimeHost), (void**)&host))) host = nullptr;
                log("settings: .NET runtime %s in this process", narrow(ver).c_str());
                info->Release();
            }
            u->Release();
            u = nullptr;
        }
        if (!host) hr = E_NOINTERFACE;
    }
    DWORD ret = 0;
    if (SUCCEEDED(hr)) {
        // the argument is the full path of the settings file (settingsFile: BVELIGHTUE_INI, bvelightue.ini next to
        // this DLL, or its copy in the user's folder), so that the window reads, writes and watches the file the proxy uses
        hr = host->ExecuteInDefaultAppDomain(path.c_str(), L"BveLightUESettings.Entry", L"Start", settingsFile().c_str(), &ret);
    }
    log("settings: BveLightUESettings.dll %s (hr=0x%08lX ret=%lu, thread %lu)", SUCCEEDED(hr) && ret == 0 ? "started" : "NOT started",
        (unsigned long)hr, (unsigned long)ret, GetCurrentThreadId());
    if (host) host->Release();
    if (runtimes) runtimes->Release();
    if (meta) meta->Release();
    logFlush();
}

// BveLightUESettings.dll's checks (its key, BVE's settings window). Its own WinForms timer stops while a
// scenario runs: BVE repaints its window all the time and timer messages come after everything else.
// So we call it from Present, about ten times a second.
using FrameCallback = void(WINAPI*)();
static FrameCallback g_frameCallback = nullptr;

void settingsFrame() {
    if (!g_frameCallback) return;
    static double last = 0;
    const double now = nowSec();
    if (now - last < 0.1) return;
    last = now;
    g_frameCallback();  // the managed side catches all of its exceptions
}

} // namespace bl

extern "C" __declspec(dllexport) void WINAPI BveLightUE_SetFrameCallback(bl::FrameCallback cb) { bl::g_frameCallback = cb; }

// Called by BveLightUESettings.dll (P/Invoke by module name): its messages go into BveLightUE's own log.
extern "C" __declspec(dllexport) void WINAPI BveLightUE_Log(const wchar_t* text) {
    bl::log("settings: %s", bl::narrow(text ? text : L"").c_str());
    bl::logFlush();
}
