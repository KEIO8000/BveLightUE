#include "common.h"  // first: NOMINMAX before windows.h
#include "streamline.h"

// Streamline SDK 2.14 headers (MIT licence; build.ps1 says where they come from). The interposer is loaded by hand, so
// no import library is needed: every function comes from GetProcAddress / slGetFeatureFunction.
#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss_g.h>
#include <sl_helpers.h>
#include <sl_pcl.h>
#include <sl_reflex.h>
#include <sl_security.h>  // verifyEmbeddedSignature (defined in the header: this file only)

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace bl {

namespace {

HMODULE g_sl = nullptr;
PFun_slInit* p_slInit = nullptr;
PFun_slShutdown* p_slShutdown = nullptr;
PFun_slIsFeatureSupported* p_slIsFeatureSupported = nullptr;
PFun_slGetFeatureRequirements* p_slGetFeatureRequirements = nullptr;
PFun_slGetFeatureVersion* p_slGetFeatureVersion = nullptr;
PFun_slSetTagForFrame* p_slSetTagForFrame = nullptr;
PFun_slSetConstants* p_slSetConstants = nullptr;
PFun_slUpgradeInterface* p_slUpgradeInterface = nullptr;
PFun_slGetNativeInterface* p_slGetNativeInterface = nullptr;
PFun_slGetFeatureFunction* p_slGetFeatureFunction = nullptr;
PFun_slGetNewFrameToken* p_slGetNewFrameToken = nullptr;
PFun_slSetD3DDevice* p_slSetD3DDevice = nullptr;
PFun_slDLSSGGetState* p_slDLSSGGetState = nullptr;
PFun_slDLSSGSetOptions* p_slDLSSGSetOptions = nullptr;
PFun_slReflexSleep* p_slReflexSleep = nullptr;
PFun_slReflexSetOptions* p_slReflexSetOptions = nullptr;
PFun_slPCLSetMarker* p_slPCLSetMarker = nullptr;

const sl::ViewportHandle kViewport{0u};
// Our own project id (no NVIDIA application id: engine "custom" + version + project id instead).
const char kProjectId[] = "6b0f7d1e-3c52-4c8e-9a51-2f6e0b9d4a17";

std::atomic<long> g_apiError{0};  // last error DXGI returned to Streamline's present thread

// Streamline's messages go into our log (the first few hundred, then every 200th: a per-frame
// warning must not fill the disk).
void slLog(sl::LogType type, const char* msg) {
    // Streamline's own log file (BveLightUELogs\Streamline) has everything; ours gets its warnings and
    // errors and only the first information lines, apart from DLSS-G's own decision to interpolate or
    // not (logged on a change only, e.g. "DLSS-G disabled: window not focused": status stays ok then)
    static std::atomic<int> count{0}, infos{0};
    const bool decision = msg && (strstr(msg, "shouldInterpolate") || strstr(msg, "interpolation state changed"));
    if (type == sl::LogType::eInfo && !decision && infos++ >= 25) return;
    const int n = count++;
    if (n >= 300 && n % 200 != 0) return;
    std::string s = msg ? msg : "";
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    log("sl %s: %s", type == sl::LogType::eError ? "ERROR" : type == sl::LogType::eWarn ? "warn" : "info", s.c_str());
}

void slApiError(const sl::APIError& e) { g_apiError = e.hres; }  // present thread: store and return at once

template <typename F>
bool proc(const char* name, F*& out) {
    out = reinterpret_cast<F*>(GetProcAddress(g_sl, name));
    if (!out) log("fg: sl.interposer.dll has no %s", name);
    return out != nullptr;
}

template <typename F>
bool featureFn(sl::Feature f, const char* name, F*& out) {
    void* p = nullptr;
    const sl::Result r = p_slGetFeatureFunction(f, name, p);
    out = reinterpret_cast<F*>(p);
    if (r != sl::Result::eOk || !p) log("fg: %s not available (%s)", name, sl::getResultAsStr(r));
    return r == sl::Result::eOk && p;
}

void marker(sl::PCLMarker m, void* token) {
    if (p_slPCLSetMarker && token) p_slPCLSetMarker(m, *static_cast<sl::FrameToken*>(token));
}

std::string statusText(uint32_t s) {
    if (s == 0) return "ok";
    std::string t;
    auto add = [&](uint32_t bit, const char* name) {
        if (s & bit) t += (t.empty() ? "" : "+") + std::string(name);
    };
    add((uint32_t)sl::DLSSGStatus::eFailResolutionTooLow, "resolution too low");
    add((uint32_t)sl::DLSSGStatus::eFailReflexNotDetectedAtRuntime, "Reflex not detected");
    add((uint32_t)sl::DLSSGStatus::eFailHDRFormatNotSupported, "HDR format not supported");
    add((uint32_t)sl::DLSSGStatus::eFailCommonConstantsInvalid, "constants invalid");
    add((uint32_t)sl::DLSSGStatus::eFailGetCurrentBackBufferIndexNotCalled, "GetCurrentBackBufferIndex not called");
    char hex[32];
    snprintf(hex, sizeof hex, " (0x%X)", s);
    return t + hex;
}

// Is our window "in front" the way DLSS-G takes it? What was measured (2026-12-09; the public
// interface says nothing): it goes on generating while another window of BVE's own process has the focus (BVE's
// tool window, a settings dialog), and holds back while a window of another program has it. So: the foreground
// window belongs to this process. (No foreground window at all - Windows is between two - counts as not in front.)
bool inFront(HWND wnd) {
    if (!wnd) return true;
    const HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

// Streamline writes sl.log anew at every start. The one of the last start is kept under the time it was last
// written (sl_YYYYMMDD_HHMMSS.log), the newest kKeepSlLogs of them: what DLSS-G decided in an earlier run can
// then still be read (2026-12-07: "DLSS-G disabled: window not focused" was the answer, in a log already gone).
constexpr size_t kKeepSlLogs = 10;
void keepLastSlLog(const std::wstring& dir) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    const std::wstring cur = dir + L"\\sl.log";
    if (GetFileAttributesExW(cur.c_str(), GetFileExInfoStandard, &a) && !(a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        SYSTEMTIME utc{}, t{};
        if (FileTimeToSystemTime(&a.ftLastWriteTime, &utc) && SystemTimeToTzSpecificLocalTime(nullptr, &utc, &t)) {
            wchar_t name[48];
            swprintf(name, 48, L"\\sl_%04u%02u%02u_%02u%02u%02u.log", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
            if (!MoveFileExW(cur.c_str(), (dir + name).c_str(), MOVEFILE_REPLACE_EXISTING))
                log("fg: the last sl.log could not be kept (%lu) - Streamline overwrites it", GetLastError());
        }
    }
    // the names sort by time
    std::vector<std::wstring> kept;
    WIN32_FIND_DATAW f{};
    const HANDLE h = FindFirstFileW((dir + L"\\sl_*.log").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    // (only names of that very form: a log somebody saved here under a name of their own stays)
    auto ours = [](const wchar_t* n) {
        static const wchar_t form[] = L"sl_dddddddd_dddddd.log";
        size_t i = 0;
        for (; form[i]; ++i)
            if (form[i] == L'd' ? !(n[i] >= L'0' && n[i] <= L'9') : n[i] != form[i]) return false;
        return n[i] == 0;
    };
    do {
        if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && ours(f.cFileName)) kept.push_back(f.cFileName);
    } while (FindNextFileW(h, &f));
    FindClose(h);
    std::sort(kept.begin(), kept.end());
    for (size_t i = 0; i + kKeepSlLogs < kept.size(); ++i) DeleteFileW((dir + L"\\" + kept[i]).c_str());
}

sl::float4x4 m4(const float* m) {
    sl::float4x4 r;
    for (int i = 0; i < 4; ++i) r.setRow(i, sl::float4(m[i * 4 + 0], m[i * 4 + 1], m[i * 4 + 2], m[i * 4 + 3]));
    return r;
}

}  // namespace

StreamlineFrameGen::~StreamlineFrameGen() { (void)shutdown(); }  // (always true: nothing it waits for)

std::unique_ptr<FrameGen> makeStreamlineFrameGen() { return std::make_unique<StreamlineFrameGen>(); }

bool StreamlineFrameGen::init(int multiple) {
    requested_ = multiple;
    // The DLLs: those the user installed with the settings window (BveLightUE-DLSS, docs/DLSS.md) when
    // complete, else next to d3d9.dll (build.ps1 puts them there in the development setup)
    const std::wstring installed = installedDlssDir(true);
    const std::wstring dir = !installed.empty() ? installed : config().dir;  // with the trailing backslash
    const std::wstring path = dir + L"sl.interposer.dll";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        log("fg: no Streamline DLLs (neither installed with the settings window into BveLightUE-DLSS nor next to d3d9.dll) - frame generation off");
        return false;
    }
    log("fg: Streamline DLLs from %s", !installed.empty() ? "BveLightUE-DLSS (installed by the user)" : "next to d3d9.dll");
    // NVIDIA's rule for Streamline: load only the interposer they signed
    if (!sl::security::verifyEmbeddedSignature(path.c_str())) {
        log("fg: sl.interposer.dll does not carry NVIDIA's signature - not loaded, frame generation off");
        return false;
    }
    g_sl = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_sl) {
        log("fg: sl.interposer.dll could not be loaded (%lu)", GetLastError());
        return false;
    }
    if (!proc("slInit", p_slInit) || !proc("slShutdown", p_slShutdown) || !proc("slIsFeatureSupported", p_slIsFeatureSupported) ||
        !proc("slGetFeatureRequirements", p_slGetFeatureRequirements) || !proc("slGetFeatureVersion", p_slGetFeatureVersion) ||
        !proc("slSetTagForFrame", p_slSetTagForFrame) || !proc("slSetConstants", p_slSetConstants) ||
        !proc("slUpgradeInterface", p_slUpgradeInterface) || !proc("slGetNativeInterface", p_slGetNativeInterface) ||
        !proc("slGetFeatureFunction", p_slGetFeatureFunction) || !proc("slGetNewFrameToken", p_slGetNewFrameToken) ||
        !proc("slSetD3DDevice", p_slSetD3DDevice))
        return false;

    // Streamline's own log files go to a folder of their own (the test scripts take the newest
    // *.log in BveLightUELogs for ours).
    static std::wstring pluginDir, logDir;
    pluginDir = dir.substr(0, dir.size() - 1);
    logDir = config().logDir + L"Streamline";
    CreateDirectoryW(config().logDir.c_str(), nullptr);
    CreateDirectoryW(logDir.c_str(), nullptr);
    keepLastSlLog(logDir);
    static const wchar_t* paths[1];
    paths[0] = pluginDir.c_str();
    // the PC-latency plug-in (markers) is always loaded by Streamline and is not asked for
    static const sl::Feature features[] = {sl::kFeatureDLSS_G, sl::kFeatureReflex};

    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = sl::LogLevel::eDefault;
    pref.pathsToPlugins = paths;
    pref.numPathsToPlugins = 1;
    pref.pathToLogsAndData = logDir.c_str();
    pref.logMessageCallback = slLog;
    // Manual hooking: only our swap chain goes through Streamline. No eAllowOTA /
    // eLoadDownloadedPlugins (on by default): Streamline must not download anything.
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking |
                 sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    pref.featuresToLoad = features;
    pref.numFeaturesToLoad = (uint32_t)(sizeof features / sizeof features[0]);
    pref.applicationId = 0;
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = "1.0";
    pref.projectId = kProjectId;
    pref.renderAPI = sl::RenderAPI::eD3D12;
    const sl::Result r = p_slInit(pref, sl::kSDKVersion);
    if (r != sl::Result::eOk) {
        log("fg: slInit failed: %s - frame generation off", sl::getResultAsStr(r));
        return false;
    }
    loaded_ = true;
    log("fg: Streamline %u.%u.%u initialised (manual hooking, DLSS-G + Reflex, no NVIDIA application id)", SL_VERSION_MAJOR,
        SL_VERSION_MINOR, SL_VERSION_PATCH);
    return true;
}

bool StreamlineFrameGen::setDevice(ID3D12Device* device, LUID adapter) {
    if (!loaded_) return false;
    sl::Result r = p_slSetD3DDevice(device);
    if (r != sl::Result::eOk) {
        log("fg: slSetD3DDevice failed: %s - frame generation off", sl::getResultAsStr(r));
        return false;
    }
    sl::AdapterInfo ai{};
    ai.deviceLUID = reinterpret_cast<uint8_t*>(&adapter);
    ai.deviceLUIDSizeInBytes = sizeof(LUID);
    sl::FeatureRequirements req{};
    if (p_slGetFeatureRequirements(sl::kFeatureDLSS_G, req) == sl::Result::eOk) {
        log("fg: DLSS-G needs OS %s (here %s), driver %s (here %s)%s%s", req.osVersionRequired.toStr().c_str(),
            req.osVersionDetected.toStr().c_str(), req.driverVersionRequired.toStr().c_str(), req.driverVersionDetected.toStr().c_str(),
            (req.flags & sl::FeatureRequirementFlags::eHardwareSchedulingRequired) ? ", hardware-accelerated GPU scheduling" : "",
            (req.flags & sl::FeatureRequirementFlags::eVSyncOffRequired) ? ", V-Sync off" : "");
    }
    r = p_slIsFeatureSupported(sl::kFeatureDLSS_G, ai);
    if (r != sl::Result::eOk) {
        // eErrorOSDisabledHWS: hardware-accelerated GPU scheduling is off (Windows settings, the user's to switch)
        log("fg: DLSS-G is not supported here: %s%s - frame generation off", sl::getResultAsStr(r),
            r == sl::Result::eErrorOSDisabledHWS ? " (hardware-accelerated GPU scheduling is off: Settings > System > Display > Graphics)" : "");
        return false;
    }
    const sl::Result rr = p_slIsFeatureSupported(sl::kFeatureReflex, ai);
    if (rr != sl::Result::eOk) log("fg: Reflex is not supported here: %s", sl::getResultAsStr(rr));
    sl::FeatureVersion ver{};
    if (p_slGetFeatureVersion(sl::kFeatureDLSS_G, ver) == sl::Result::eOk)
        log("fg: sl.dlss_g %s, NGX %s", ver.versionSL.toStr().c_str(), ver.versionNGX.toStr().c_str());
    if (!featureFn(sl::kFeatureDLSS_G, "slDLSSGGetState", p_slDLSSGGetState) ||
        !featureFn(sl::kFeatureDLSS_G, "slDLSSGSetOptions", p_slDLSSGSetOptions) ||
        !featureFn(sl::kFeatureReflex, "slReflexSleep", p_slReflexSleep) ||
        !featureFn(sl::kFeatureReflex, "slReflexSetOptions", p_slReflexSetOptions) ||
        !featureFn(sl::kFeaturePCL, "slPCLSetMarker", p_slPCLSetMarker))
        return false;

    sl::DLSSGState st{};
    uint32_t maxGen = 1;
    bool dynOk = false;
    r = p_slDLSSGGetState(kViewport, st, nullptr);
    if (r == sl::Result::eOk) {
        maxGen = std::max<uint32_t>(st.numFramesToGenerateMax, 1);
        dynOk = st.bIsDynamicMFGSupported == sl::Boolean::eTrue;
        log("fg: DLSS-G state: status %s, up to %u generated frames per game frame, dynamic %s, V-Sync %s, min size %u",
            statusText((uint32_t)st.status).c_str(), st.numFramesToGenerateMax, dynOk ? "yes" : "no",
            st.bIsVsyncSupportAvailable == sl::Boolean::eTrue ? "yes" : "no", st.minWidthOrHeight);
    } else {
        log("fg: slDLSSGGetState failed: %s", sl::getResultAsStr(r));
    }
    maxGen_ = maxGen;
    dynOk_ = dynOk;
    chooseMultiple();
    ok_ = true;
    setFrameLimit(config().maxFps);
    log("fg: ready: %s", dynamic_ ? "dynamic multi frame generation" : requested_ < 0 ? "auto mode, 2x" : (std::to_string(multiple_) + "x").c_str());
    return true;
}

// The multiple to ask DLSS-G for, from [Render] FrameGen and what this system can do.
void StreamlineFrameGen::chooseMultiple() {
    if (requested_ < 0) {
        dynamic_ = dynOk_;
        multiple_ = dynamic_ ? 0 : 2;  // without dynamic support: auto mode at 2x (DLSS-G turns itself off when it does not pay)
    } else {
        dynamic_ = false;
        multiple_ = std::min<uint32_t>((uint32_t)requested_, maxGen_ + 1);
        if (multiple_ != (uint32_t)requested_) log("fg: %dx asked for, this system can do %ux at most", requested_, multiple_);
    }
}

void StreamlineFrameGen::setMode(int multiple) {
    if (!ok_) return;
    if (on_) setOptions(false);  // off first; the next submit switches it on again with the new options
    wantReset_ = true;
    off_ = multiple == 0;
    if (!off_) {
        requested_ = multiple;
        chooseMultiple();
    }
    setFrameLimit(maxFps_);  // the game frames' limit depends on the multiple
    log("fg: mode changed: %s", off_ ? "off (Streamline stays loaded)" : dynamic_ ? "dynamic multi frame generation"
                                : requested_ < 0 ? "auto mode, 2x" : (std::to_string(multiple_) + "x").c_str());
}

HRESULT StreamlineFrameGen::createSwapChain(IDXGIFactory4* factory, ID3D12CommandQueue* queue, HWND wnd, const DXGI_SWAP_CHAIN_DESC1& desc,
                                  IDXGISwapChain1** out) {
    if (!ok_) return factory->CreateSwapChainForHwnd(queue, wnd, &desc, nullptr, nullptr, out);
    wnd_ = wnd;
    // Streamline replaces the pointer by its factory proxy; the proxy is not released (Streamline
    // owns it, like the Unreal Engine plug-in does).
    IDXGIFactory4* proxy = factory;
    const sl::Result r = p_slUpgradeInterface(reinterpret_cast<void**>(&proxy));
    if (r != sl::Result::eOk || !proxy) {
        log("fg: slUpgradeInterface(factory) failed: %s - frame generation off", sl::getResultAsStr(r));
        ok_ = false;
        return factory->CreateSwapChainForHwnd(queue, wnd, &desc, nullptr, nullptr, out);
    }
    const HRESULT hr = proxy->CreateSwapChainForHwnd(queue, wnd, &desc, nullptr, nullptr, out);
    if (FAILED(hr)) {
        log("fg: CreateSwapChainForHwnd through Streamline failed 0x%08lX - frame generation off", hr);
        ok_ = false;
        return factory->CreateSwapChainForHwnd(queue, wnd, &desc, nullptr, nullptr, out);
    }
    void* native = nullptr;
    p_slGetNativeInterface(*out, &native);
    log("fg: swap chain through Streamline (proxy %p, native %p)", (void*)*out, native);
    if (native) static_cast<IUnknown*>(native)->Release();  // slGetNativeInterface adds a reference
    return hr;
}

void StreamlineFrameGen::frameStart() {
    if (!ok_) return;
    if (!token_) {
        sl::FrameToken* t = nullptr;
        const uint32_t idx = ++frameIndex_;
        if (p_slGetNewFrameToken(t, &idx) == sl::Result::eOk) token_ = t;
        marker(sl::PCLMarker::eSimulationStart, token_);
    }
    marker(sl::PCLMarker::eSimulationEnd, token_);
    marker(sl::PCLMarker::eRenderSubmitStart, token_);
}

bool StreamlineFrameGen::setOptions(bool on) {
    sl::DLSSGOptions o{};
    o.mode = !on ? sl::DLSSGMode::eOff : dynamic_ ? sl::DLSSGMode::eDynamic : requested_ < 0 ? sl::DLSSGMode::eAuto : sl::DLSSGMode::eOn;
    o.numFramesToGenerate = std::max<uint32_t>(multiple_, 2) - 1;
    // switched off and on again for every resize and F9: keep the memory, avoid the stall
    o.flags = sl::DLSSGFlags::eRetainResourcesWhenOff;
    o.onErrorCallback = slApiError;
    if (dynamic_ && maxFps_ > 0) o.dynamicTargetFrameRate = (float)maxFps_;
    const sl::Result r = p_slDLSSGSetOptions(kViewport, o);
    if (r != sl::Result::eOk) {
        log("fg: slDLSSGSetOptions(%s) failed: %s", on ? "on" : "off", sl::getResultAsStr(r));
        return false;
    }
    const bool changed = on_ != on;
    on_ = on;
    log("fg: frame generation %s", on ? "on" : "off");
    if (changed) setFrameLimit(maxFps_);  // the game frames' limit depends on whether frames are generated
    return true;
}

void StreamlineFrameGen::submit(const Inputs* in, ID3D12GraphicsCommandList* cl) {
    if (!ok_ || !token_) return;
    if (!in || off_) {
        if (on_) setOptions(false);
        wantReset_ = true;
        return;
    }
    sl::FrameToken& token = *static_cast<sl::FrameToken*>(token_);
    sl::Constants c{};
    c.cameraViewToClip = m4(in->viewToClip);
    c.clipToCameraView = m4(in->clipToView);
    const float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    c.clipToLensClip = m4(id);
    c.clipToPrevClip = m4(in->clipToPrevClip);
    c.prevClipToClip = m4(in->prevClipToClip);
    c.jitterOffset = sl::float2(0, 0);
    c.mvecScale = sl::float2(1, 1);  // the motion vectors are already in [0,1] screen units
    c.cameraPinholeOffset = sl::float2(0, 0);
    c.cameraPos = sl::float3(in->camPos[0], in->camPos[1], in->camPos[2]);
    c.cameraUp = sl::float3(in->camUp[0], in->camUp[1], in->camUp[2]);
    c.cameraRight = sl::float3(in->camRight[0], in->camRight[1], in->camRight[2]);
    c.cameraFwd = sl::float3(in->camFwd[0], in->camFwd[1], in->camFwd[2]);
    c.cameraNear = in->nearPlane;
    c.cameraFar = in->farPlane;
    c.cameraFOV = in->fovY;
    c.cameraAspectRatio = in->aspect;
    c.depthInverted = sl::Boolean::eTrue;
    c.cameraMotionIncluded = sl::Boolean::eTrue;
    c.motionVectors3D = sl::Boolean::eFalse;
    const bool reset = in->reset || wantReset_;
    c.reset = reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    c.orthographicProjection = sl::Boolean::eFalse;
    c.motionVectorsDilated = sl::Boolean::eFalse;
    c.motionVectorsJittered = sl::Boolean::eFalse;
    sl::Result r = p_slSetConstants(c, token, kViewport);
    if (r != sl::Result::eOk && frames_ < 3) log("fg: slSetConstants failed: %s", sl::getResultAsStr(r));

    sl::Resource depth(sl::ResourceType::eTex2d, in->depth, nullptr, nullptr, in->state);
    sl::Resource mvec(sl::ResourceType::eTex2d, in->mvec, nullptr, nullptr, in->state);
    sl::Resource hudless(sl::ResourceType::eTex2d, in->hudless, nullptr, nullptr, in->state);
    sl::Resource ui(sl::ResourceType::eTex2d, in->ui, nullptr, nullptr, in->state);
    sl::Extent full{0, 0, in->width, in->height};
    sl::ResourceTag tags[] = {
        sl::ResourceTag(&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent, &full),
        sl::ResourceTag(&mvec, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent, &full),
        sl::ResourceTag(&hudless, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent, &full),
        sl::ResourceTag(&ui, sl::kBufferTypeUIColorAndAlpha, sl::ResourceLifecycle::eValidUntilPresent, &full),
    };
    r = p_slSetTagForFrame(token, kViewport, tags, (uint32_t)(sizeof tags / sizeof tags[0]), cl);
    if (r != sl::Result::eOk && frames_ < 3) log("fg: slSetTagForFrame failed: %s", sl::getResultAsStr(r));
    if (!on_) {
        if (setOptions(true) && !loggedVram_) {
            loggedVram_ = true;
            // a rough estimate of the memory DLSS-G takes, asked once (too costly every frame)
            sl::DLSSGOptions o{};
            o.mode = sl::DLSSGMode::eOn;
            o.numFramesToGenerate = std::max<uint32_t>(multiple_, 2) - 1;
            o.flags = sl::DLSSGFlags::eRequestVRAMEstimate;
            o.numBackBuffers = 2;
            o.mvecDepthWidth = o.colorWidth = in->width;
            o.mvecDepthHeight = o.colorHeight = in->height;
            o.colorBufferFormat = o.hudLessBufferFormat = o.uiBufferFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
            o.mvecBufferFormat = DXGI_FORMAT_R16G16_FLOAT;
            o.depthBufferFormat = DXGI_FORMAT_R32_FLOAT;
            sl::DLSSGState st{};
            if (p_slDLSSGGetState(kViewport, st, &o) == sl::Result::eOk)
                log("fg: estimated memory of DLSS-G at %ux%u: %.0f MB", in->width, in->height, st.estimatedVRAMUsageInBytes / 1048576.0);
        }
    }
    if (reset) ++resets_;
    wantReset_ = false;
    ++framesOn_;
}

void StreamlineFrameGen::presentStart() {
    if (!ok_) return;
    marker(sl::PCLMarker::eRenderSubmitEnd, token_);
    marker(sl::PCLMarker::ePresentStart, token_);
}

void StreamlineFrameGen::presentEnd() {
    if (!ok_) return;
    marker(sl::PCLMarker::ePresentEnd, token_);
    logState();
    // The next game frame starts when we return to BVE: Reflex holds it here until the best moment.
    sl::FrameToken* t = nullptr;
    const uint32_t idx = ++frameIndex_;
    token_ = p_slGetNewFrameToken(t, &idx) == sl::Result::eOk ? t : nullptr;
    if (token_ && p_slReflexSleep) p_slReflexSleep(*t);
    marker(sl::PCLMarker::eSimulationStart, token_);
}

// slDLSSGGetState every frame (cheap without the memory estimate): the frames really presented
// add up, and a change of the status is logged at once with its reasons.
void StreamlineFrameGen::logState() {
    sl::DLSSGState st{};
    if (p_slDLSSGGetState(kViewport, st, nullptr) != sl::Result::eOk) return;
    ++frames_;
    presented_ += st.numFramesActuallyPresented;
    // (asked every frame, for the line of the second: a window that was not in front for a part of it counts)
    const bool frontNow = inFront(wnd_);
    if (!frontNow) ++backFrames_;
    const uint32_t status = (uint32_t)st.status;
    if (status != lastStatus_) {
        log("fg: DLSS-G status %s", statusText(status).c_str());
        lastStatus_ = status;
    }
    const double now = nowSec();
    // the rate shown on screen: frames really presented over about half a second (not the game's
    // rate times the multiple asked for, which is wrong whenever DLSS-G skips or holds frames)
    ++rateFrames_;
    ratePresented_ += st.numFramesActuallyPresented;
    if (rateAt_ == 0) rateAt_ = now;
    if (now - rateAt_ >= kRateWindowSec) {
        const double ratio = (double)ratePresented_ / rateFrames_;
        // generated frames are being shown: clearly more frames presented than made
        if (on_ && status == 0 && ratio > kShownRatio) {
            rateFps_ = ratePresented_ / (now - rateAt_);
            // fixed modes: the multiple asked for; auto / dynamic: the one in effect, as measured
            rateFactor_ = (!dynamic_ && requested_ > 0) ? multiple_ : (uint32_t)std::clamp((int)std::lround(ratio), 2, 4);
            rateMeasuredAt_ = now;
            heldAt_ = -100;
        } else {
            rateMeasuredAt_ = -100;
            // No generated frames although it is on and reports no fault, and the window is not the foreground
            // window: DLSS-G holds back (its own rule; the status stays ok and nothing in the public interface
            // tells it - both halves are what we see ourselves, not read from Streamline's log text).
            if (on_ && status == 0 && !frontNow) {
                heldFps_ = ratePresented_ / (now - rateAt_);
                heldAt_ = now;
            } else
                heldAt_ = -100;
        }
        rateAt_ = now;
        rateFrames_ = ratePresented_ = 0;
    }
    if (logAt_ == 0) logAt_ = now;
    if (now - logAt_ < kLogLineSec) return;
    const double dt = std::max(now - logAt_, 1e-3);
    const long apiErr = g_apiError.exchange(0);
    // DLSS-G generates no frames while our window is not in front (Streamline's log: "window not focused";
    // the status stays ok): say so on the line, with the frames of this line it was so in
    char back[64] = "";
    if (backFrames_) snprintf(back, sizeof back, ", window not in front in %u frames", backFrames_);
    log("[fg] %.2f s: game frames %u (%.1f/s), presented %u (%.1f/s, x%.2f), with frame generation %u, resets %u, status %s%s%s",
        dt, frames_, frames_ / dt, presented_, presented_ / dt, frames_ ? (double)presented_ / frames_ : 0.0, framesOn_, resets_,
        statusText(status).c_str(), back, apiErr ? (" present error " + std::to_string(apiErr)).c_str() : "");
    logAt_ = now;
    frames_ = presented_ = framesOn_ = resets_ = backFrames_ = 0;
}

bool StreamlineFrameGen::heldBack(double now, double* fps) const {
    if (!ok_ || !on_ || now - heldAt_ > kRateStaleSec) return false;
    *fps = heldFps_;
    return true;
}

bool StreamlineFrameGen::shownRate(double now, double* fps, uint32_t* factor) const {
    // a measurement older than two windows is stale (frames stopped, or the last one was without)
    if (!ok_ || !on_ || now - rateMeasuredAt_ > kRateStaleSec) return false;
    *fps = rateFps_;
    *factor = rateFactor_;
    return true;
}

bool StreamlineFrameGen::suspend() {
    if (!ok_) return true;
    if (on_) setOptions(false);
    wantReset_ = true;
    return true;
}

void StreamlineFrameGen::setFrameLimit(int maxFps) {
    maxFps_ = maxFps;
    if (!ok_ || !p_slReflexSetOptions) return;
    sl::ReflexOptions o{};
    o.mode = sl::ReflexMode::eLowLatency;
    // MaxFps counts the frames shown: while frames are generated, the game frames are limited to a
    // share of it (dynamic: the target frame rate does that instead). While none are (switched off,
    // suspended, no inputs this frame - no picture from the application), every frame shown is a game
    // frame. setOptions calls this again whenever that changes.
    const bool generating = on_ && !off_;
    if (maxFps > 0 && (!generating || !dynamic_))
        o.frameLimitUs = (uint32_t)(1e6 * (generating ? std::max<uint32_t>(multiple_, 1) : 1u) / maxFps);
    const sl::Result r = p_slReflexSetOptions(o);
    if (r != sl::Result::eOk) log("fg: slReflexSetOptions failed: %s", sl::getResultAsStr(r));
    else log("fg: Reflex low latency on, game frames limited to %s", o.frameLimitUs ? (std::to_string(1e6 / o.frameLimitUs) + " a second").c_str() : "none");
}

bool StreamlineFrameGen::shutdown() {
    if (!loaded_) return true;
    if (ok_ && on_) setOptions(false);
    p_slShutdown();
    loaded_ = ok_ = on_ = false;
    token_ = nullptr;
    log("fg: Streamline shut down");
    // sl.interposer.dll stays loaded: Streamline's threads may still be leaving
    return true;
}

}  // namespace bl
