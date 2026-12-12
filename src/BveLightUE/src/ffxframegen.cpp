// AMD FSR frame generation for our own Direct3D 12 presenter (docs/FRAMEGEN.md), the second backend of
// FrameGen (framegen.h). It goes through the FSR API (AMD FidelityFX SDK 2.4: amd_fidelityfx_loader_dx12.dll
// and amd_fidelityfx_framegeneration_dx12.dll next to d3d9.dll), loaded by hand only when frame
// generation is on and FSR is the one chosen. The API picks the implementation itself: FSR frame
// generation 4 on Radeon RX 9000 and later, FidelityFX Super Resolution frame generation 3.1 on every
// other card (any vendor).
//
// The swap chain is the FSR API's frame generation swap chain (a proxy that implements IDXGISwapChain4):
// at Present it generates the picture between the last two, composes the UI layer over both and paces
// the presents on threads of its own. Per frame we configure it (the frame id goes up by exactly one),
// give it depth, motion vectors and the camera (the "prepare" pass, recorded into our command list) and
// register the UI layer. The back buffer is presented without the cab panel and BVE's 2D: they come
// back as the UI layer on the game frame and on the generated one alike (like DLSS-G's UI tag).
#include "common.h"  // first: NOMINMAX before windows.h
#include "framegen.h"

// AMD FSR API headers (MIT, third_party/ffx/LICENSE.txt). No import library: every function comes
// from GetProcAddress on the loader DLL.
#include "api/include/ffx_api.h"
#include "api/include/dx12/ffx_api_dx12.h"
#include "framegeneration/include/ffx_framegeneration.h"
#include "framegeneration/include/dx12/ffx_api_framegeneration_dx12.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string>

namespace bl {

namespace {

PfnFfxCreateContext p_create = nullptr;
PfnFfxDestroyContext p_destroy = nullptr;
PfnFfxConfigure p_configure = nullptr;
PfnFfxQuery p_query = nullptr;
PfnFfxDispatch p_dispatch = nullptr;

const wchar_t kLoaderDll[] = L"amd_fidelityfx_loader_dx12.dll";
const wchar_t kFrameGenDll[] = L"amd_fidelityfx_framegeneration_dx12.dll";

// [Render] FrameGen above 2 (init, setMode): FSR makes 2x only.
void logFsrMultiple(int multiple) {
    if (multiple > 2) log("fg: FSR makes one picture between two game frames: %dx asked for, 2x used", multiple);
}

const char* rcText(ffxReturnCode_t r) {
    switch (r) {
    case FFX_API_RETURN_OK: return "ok";
    case FFX_API_RETURN_ERROR: return "error";
    case FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE: return "unknown description type";
    case FFX_API_RETURN_ERROR_RUNTIME_ERROR: return "runtime error (Direct3D or the effect)";
    case FFX_API_RETURN_NO_PROVIDER: return "no provider (not supported by these DLLs or this card)";
    case FFX_API_RETURN_ERROR_MEMORY: return "out of memory";
    case FFX_API_RETURN_ERROR_PARAMETER: return "invalid parameter";
    case FFX_API_RETURN_PROVIDER_NO_SUPPORT_NEW_DESCTYPE: return "description type too new for the provider";
    default: return "?";
    }
}

// The runtime's warnings and errors go into our log (the first hundred, then every 200th).
void ffxMessage(uint32_t type, const wchar_t* msg) {
    static std::atomic<int> count{0};
    const int n = count++;
    if (n >= 100 && n % 200 != 0) return;
    std::wstring s = msg ? msg : L"";
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r')) s.pop_back();
    log("ffx %s: %ls", type == FFX_API_MESSAGE_TYPE_ERROR ? "ERROR" : "warn", s.c_str());
}

// Called by the frame generation swap chain during Present (on our thread): records the generation
// work into the command list it gives.
ffxReturnCode_t dispatchFrameGeneration(ffxDispatchDescFrameGeneration* params, void* ctx) {
    return p_dispatch(static_cast<ffxContext*>(ctx), &params->header);
}

FfxApiResource resource(ID3D12Resource* r, uint32_t d3dState) {
    // our inputs are all read by shaders (kFgReadState, framegen.h); anything else would be a mistake in the renderer
    return ffxApiGetResourceDX12(r, d3dState == kFgReadState ? FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ : FFX_API_RESOURCE_STATE_COMMON);
}

class FfxFrameGen final : public FrameGen {
public:
    FfxFrameGen() = default;
    ~FfxFrameGen() override { (void)shutdown(); }  // (the renderer has shut it down by then, or left it in memory)
    FfxFrameGen(const FfxFrameGen&) = delete;
    FfxFrameGen& operator=(const FfxFrameGen&) = delete;

    const char* name() const override { return "FSR"; }
    bool init(int multiple) override;
    bool setDevice(ID3D12Device* device, LUID adapter) override;
    HRESULT createSwapChain(IDXGIFactory4* factory, ID3D12CommandQueue* queue, HWND wnd, const DXGI_SWAP_CHAIN_DESC1& desc,
                            IDXGISwapChain1** out) override;
    bool ok() const override { return ok_; }

    void frameStart() override {}
    void submit(const Inputs* in, ID3D12GraphicsCommandList* cl) override;
    bool composesUi() const override { return uiThisFrame_; }
    void presentStart() override {}
    void presentEnd() override;
    // FidelityFX SDK 2.4 (swap chain 3.1.7), FrameInterpolationSwapChainDX12::Present waits without a limit, first for
    // the previous frame's composition (compositionFenceCPU), at the end for the next replacement back buffer, the one
    // the previous frame gave back (replacementBufferFence). For a frame passed through (presentWithUiComposition) the
    // composition is signalled at once and the buffer comes back on the present queue after a wait for the game fence
    // signalled behind the frame - so the frame's own work. For a generated frame (presentInterpolated, on our queue:
    // allowAsyncWorkloads off) the composition waits for the interpolation FSR put on our queue in that Present. (A frame
    // passed through also leaves a wait for its real present on our queue at the end of its Present: that one is
    // not waited for by the next Present, so it is not asked for here.)
    LastFrameWait presentWaitsFor() const override {
        return !scCtx_ ? LastFrameWait::None : on_ ? LastFrameWait::Present : LastFrameWait::Work;
    }

    bool suspend() override;
    void setFrameLimit(int maxFps) override { maxFps_ = maxFps; }
    bool limitsFrames() const override { return false; }  // no Reflex: the renderer's limiter holds the game frames
    uint32_t framesPerGameFrame() const override { return on_ ? 2u : 1u; }
    void setMode(int multiple) override;
    bool enabled() const override { return ok_ && !off_; }
    bool shutdown() override;
    bool shownRate(double now, double* fps, uint32_t* factor) const override;

private:
    bool createFgContext(uint32_t width, uint32_t height);
    bool destroyFgContext();  // false: the presents could not be waited for (queueDone), the context stays
    bool configure(bool generate);  // once per frame (and when switching off), with the next frame id
    void registerUi(ID3D12Resource* ui, uint32_t state);
    bool waitForPresents();   // false: the renderer's queue did not finish in time (queueDone), nothing waited for
    void logVersions();

    bool loaded_ = false, ok_ = false, off_ = false;
    bool on_ = false;           // generating (the last configure switched it on)
    bool wantReset_ = true;
    bool uiThisFrame_ = false;  // the UI layer is registered for the frame being presented
    int requested_ = 0;         // [Render] FrameGen
    int maxFps_ = 0;
    ID3D12Device* dev_ = nullptr;
    IDXGISwapChain4* swap_ = nullptr;  // the proxy (our own reference: released after the contexts, in shutdown)
    ffxContext scCtx_ = nullptr;       // the frame generation swap chain
    ffxContext fgCtx_ = nullptr;       // frame generation
    uint32_t ctxW_ = 0, ctxH_ = 0;     // the size fgCtx_ was made for
    uint64_t frameId_ = 0;
    double lastSubmit_ = 0;
    // statistics since the last log line, and the shown rate (windows of about half a second)
    double logAt_ = 0;
    uint32_t frames_ = 0, framesOn_ = 0, resets_ = 0;
    UINT lastPresentCount_ = 0, presented_ = 0;
    bool havePresentCount_ = false;
    double rateAt_ = 0, rateFps_ = 0, rateMeasuredAt_ = -100;
    uint32_t rateFrames_ = 0, ratePresented_ = 0;
    ffxReturnCode_t lastError_ = FFX_API_RETURN_OK;
};

bool FfxFrameGen::init(int multiple) {
    requested_ = multiple;
    logFsrMultiple(multiple);
    // next to d3d9.dll (the distribution and build.ps1 put them there); LOAD_WITH_ALTERED_SEARCH_PATH:
    // the loader finds the frame generation DLL in the same folder
    const std::wstring dir = config().dir;  // with the trailing backslash
    const std::wstring loader = dir + kLoaderDll;
    if (GetFileAttributesW(loader.c_str()) == INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW((dir + kFrameGenDll).c_str()) == INVALID_FILE_ATTRIBUTES) {
        log("fg: no AMD FSR DLLs next to d3d9.dll (%ls, %ls) - FSR frame generation off", kLoaderDll, kFrameGenDll);
        return false;
    }
    HMODULE m = LoadLibraryExW(loader.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) {
        log("fg: %ls could not be loaded (%lu) - FSR frame generation off", kLoaderDll, GetLastError());
        return false;
    }
    p_create = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(m, "ffxCreateContext"));
    p_destroy = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(m, "ffxDestroyContext"));
    p_configure = reinterpret_cast<PfnFfxConfigure>(GetProcAddress(m, "ffxConfigure"));
    p_query = reinterpret_cast<PfnFfxQuery>(GetProcAddress(m, "ffxQuery"));
    p_dispatch = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(m, "ffxDispatch"));
    if (!p_create || !p_destroy || !p_configure || !p_query || !p_dispatch) {
        log("fg: %ls lacks the FSR API functions - FSR frame generation off", kLoaderDll);
        return false;  // (the DLL stays loaded: harmless, and nothing of it runs)
    }
    loaded_ = true;
    log("fg: AMD FSR API loaded (%ls next to d3d9.dll)", kLoaderDll);
    return true;
}

// The frame generation versions the DLLs offer on this card (the first one is the one the API uses).
void FfxFrameGen::logVersions() {
    ffxQueryDescGetVersions q{};
    q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    q.device = dev_;
    uint64_t count = 0;
    q.outputCount = &count;
    if (p_query(nullptr, &q.header) != FFX_API_RETURN_OK || count == 0) {
        log("fg: FSR frame generation: no version offered for this card");
        return;
    }
    const char* names[8] = {};
    uint64_t ids[8] = {};
    count = std::min<uint64_t>(count, 8);
    q.versionNames = names;
    q.versionIds = ids;
    q.outputCount = &count;
    if (p_query(nullptr, &q.header) != FFX_API_RETURN_OK) return;
    std::string list;
    for (uint64_t i = 0; i < count; ++i) list += (i ? ", " : "") + std::string(names[i] ? names[i] : "?");
    log("fg: FSR frame generation versions on this card: %s", list.c_str());
}

bool FfxFrameGen::setDevice(ID3D12Device* device, LUID adapter) {
    (void)adapter;
    if (!loaded_) return false;
    dev_ = device;
    logVersions();
    ok_ = true;  // whether it really runs shows when the swap chain and the context are made
    log("fg: ready: FSR 2x%s", requested_ < 0 ? " (auto)" : "");
    return true;
}

HRESULT FfxFrameGen::createSwapChain(IDXGIFactory4* factory, ID3D12CommandQueue* queue, HWND wnd, const DXGI_SWAP_CHAIN_DESC1& desc,
                                     IDXGISwapChain1** out) {
    if (!ok_) return factory->CreateSwapChainForHwnd(queue, wnd, &desc, nullptr, nullptr, out);
    DXGI_SWAP_CHAIN_DESC1 d1 = desc;
    IDXGISwapChain4* sc = nullptr;
    ffxCreateContextDescFrameGenerationSwapChainForHwndDX12 c{};
    c.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_FOR_HWND_DX12;
    c.swapchain = &sc;
    c.hwnd = wnd;
    c.desc = &d1;
    c.fullscreenDesc = nullptr;  // a child window, never exclusive full screen
    c.dxgiFactory = factory;
    c.gameQueue = queue;
    ffxCreateContextDescFrameGenerationSwapChainVersionDX12 v{};
    v.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_DX12;
    v.version = FFX_FRAMEGENERATION_SWAPCHAIN_DX12_VERSION;
    c.header.pNext = &v.header;
    const ffxReturnCode_t r = p_create(&scCtx_, &c.header, nullptr);
    if (r != FFX_API_RETURN_OK || !sc) {
        log("fg: the FSR frame generation swap chain could not be made: %s - frame generation off", rcText(r));
        scCtx_ = nullptr;
        ok_ = false;
        return factory->CreateSwapChainForHwnd(queue, wnd, &desc, nullptr, nullptr, out);
    }
    swap_ = sc;  // the reference the creation gave: ours
    const HRESULT hr = sc->QueryInterface(IID_PPV_ARGS(out));  // the renderer's own reference
    if (FAILED(hr)) {
        log("fg: the FSR swap chain has no IDXGISwapChain1 (0x%08lX)", hr);
        return hr;
    }
    ffxQueryGetProviderVersion pv{};
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    if (p_query(&scCtx_, &pv.header) == FFX_API_RETURN_OK && pv.versionName)
        log("fg: swap chain through FSR (%s, %ux%u)", pv.versionName, desc.Width, desc.Height);
    if (!createFgContext(desc.Width, desc.Height)) {
        // the proxy stays the swap chain (it presents like a plain one); frame generation stays off
        ok_ = false;
    }
    return S_OK;
}

bool FfxFrameGen::createFgContext(uint32_t width, uint32_t height) {
    ffxCreateContextDescFrameGeneration c{};
    c.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    // our depth: Unreal's reversed infinite projection; motion vectors at the back buffer's size
    c.flags = FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED | FFX_FRAMEGENERATION_ENABLE_DEPTH_INFINITE |
              FFX_FRAMEGENERATION_ENABLE_DISPLAY_RESOLUTION_MOTION_VECTORS;
    c.displaySize = {width, height};
    c.maxRenderSize = {width, height};
    c.backBufferFormat = FFX_API_SURFACE_FORMAT_B8G8R8A8_UNORM;
    ffxCreateBackendDX12Desc be{};
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    be.device = dev_;
    ffxCreateContextDescFrameGenerationVersion v{};
    v.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
    v.version = FFX_FRAMEGENERATION_VERSION;
    c.header.pNext = &be.header;
    be.header.pNext = &v.header;
    const ffxReturnCode_t r = p_create(&fgCtx_, &c.header, nullptr);
    if (r != FFX_API_RETURN_OK) {
        log("fg: the FSR frame generation context could not be made at %ux%u: %s - frame generation off", width, height, rcText(r));
        fgCtx_ = nullptr;
        return false;
    }
    ctxW_ = width;
    ctxH_ = height;
    ffxConfigureDescGlobalDebug dbg{};
    dbg.header.type = FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG;
    dbg.fpMessage = ffxMessage;
    dbg.debugLevel = FFX_API_CONFIGURE_GLOBALDEBUG_LEVEL_WARNINGS;
    p_configure(&fgCtx_, &dbg.header);
    ffxQueryGetProviderVersion pv{};
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    const bool named = p_query(&fgCtx_, &pv.header) == FFX_API_RETURN_OK && pv.versionName;
    ffxQueryDescFrameGenerationGetGPUMemoryUsage mq{};
    FfxApiEffectMemoryUsage mem{};
    mq.header.type = FFX_API_QUERY_DESC_TYPE_FRAMEGENERATION_GPU_MEMORY_USAGE;
    mq.gpuMemoryUsageFrameGeneration = &mem;
    const bool sized = p_query(&fgCtx_, &mq.header) == FFX_API_RETURN_OK;
    log("fg: FSR frame generation context %ux%u (%s)%s", width, height, named ? pv.versionName : "version unknown",
        sized ? (", " + std::to_string((int)(mem.totalUsageInBytes / 1048576)) + " MB").c_str() : "");
    wantReset_ = true;
    return true;
}

// Order of AMD's sample: frame generation off in the swap chain, the presents done, then the context.
bool FfxFrameGen::destroyFgContext() {
    if (!fgCtx_) return true;
    configure(false);
    registerUi(nullptr, 0);
    if (!waitForPresents()) return false;
    p_destroy(&fgCtx_, nullptr);
    fgCtx_ = nullptr;
    ctxW_ = ctxH_ = 0;
    return true;
}

bool FfxFrameGen::configure(bool generate) {
    if (!fgCtx_ || !swap_) return false;
    // generation switched on or off: the swap chain applies it at once and waits for all presents first, without a
    // limit (setFrameGenerationConfig -> waitForPresents) - the renderer's queue is waited for before, with its limit
    if (generate != on_ && !queueDone()) return false;
    ffxConfigureDescFrameGeneration c{};
    c.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    c.swapChain = swap_;
    c.presentCallback = nullptr;  // the swap chain composes the UI layer itself (registerUi)
    c.frameGenerationCallback = generate ? dispatchFrameGeneration : nullptr;
    c.frameGenerationCallbackUserContext = generate ? &fgCtx_ : nullptr;
    c.frameGenerationEnabled = generate;
    c.allowAsyncWorkloads = false;  // on our queue: less memory, and safe when a frame is not presented
    c.HUDLessColor = FfxApiResource{};
    c.flags = 0;
    c.onlyPresentGenerated = false;
    c.generationRect = {0, 0, (int32_t)ctxW_, (int32_t)ctxH_};
    c.frameID = ++frameId_;
    const ffxReturnCode_t r = p_configure(&fgCtx_, &c.header);
    if (r != FFX_API_RETURN_OK && r != lastError_) log("fg: FSR configure (%s) failed: %s", generate ? "on" : "off", rcText(r));
    lastError_ = r;
    if (r != FFX_API_RETURN_OK) return false;
    if (on_ != generate) log("fg: frame generation %s", generate ? "on" : "off");
    on_ = generate;
    return true;
}

// The UI layer (the cab panel and BVE's 2D) the swap chain puts over the game frame and the generated
// one; empty: the back buffer is shown as it is. Double-buffered inside the swap chain: our texture is
// drawn again by the next frame while this one may still be composed.
void FfxFrameGen::registerUi(ID3D12Resource* ui, uint32_t state) {
    if (!scCtx_) return;
    ffxConfigureDescFrameGenerationSwapChainRegisterUiResourceDX12 c{};
    c.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_REGISTERUIRESOURCE_DX12;
    c.uiResource = ui ? resource(ui, state) : FfxApiResource{};
    c.flags = FFX_FRAMEGENERATION_UI_COMPOSITION_FLAG_USE_PREMUL_ALPHA | FFX_FRAMEGENERATION_UI_COMPOSITION_FLAG_ENABLE_INTERNAL_UI_DOUBLE_BUFFERING;
    p_configure(&scCtx_, &c.header);
}

// FSR waits for its presents without a limit, and they wait for the renderer's queue: that is waited for first, with
// the renderer's limit (queueDone).
bool FfxFrameGen::waitForPresents() {
    if (!scCtx_) return true;
    if (!queueDone()) return false;
    ffxDispatchDescFrameGenerationSwapChainWaitForPresentsDX12 d{};
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_WAIT_FOR_PRESENTS_DX12;
    p_dispatch(&scCtx_, &d.header);
    return true;
}

void FfxFrameGen::submit(const Inputs* in, ID3D12GraphicsCommandList* cl) {
    uiThisFrame_ = false;
    if (!ok_) return;
    const double now = nowSec();
    const double dtMs = lastSubmit_ > 0 ? (now - lastSubmit_) * 1000.0 : 16.7;
    lastSubmit_ = now;
    if (!in || off_) {
        // still configured every frame (the frame id runs on), with generation off and no UI layer
        configure(false);
        registerUi(nullptr, 0);
        wantReset_ = true;
        return;
    }
    // a new size (after a resize): the context is made again for it
    if (in->width != ctxW_ || in->height != ctxH_) {
        if (!destroyFgContext()) return;  // (the renderer's card did not finish in time: it is lost)
        if (!createFgContext(in->width, in->height)) {
            ok_ = false;
            return;
        }
    }
    if (!configure(true)) {
        registerUi(nullptr, 0);
        wantReset_ = true;
        return;
    }
    const bool reset = in->reset || wantReset_;
    ffxDispatchDescFrameGenerationPrepareV2 p{};
    p.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
    p.frameID = frameId_;  // the same as the configure of this frame
    p.flags = 0;
    p.commandList = cl;
    p.renderSize = {in->width, in->height};
    p.jitterOffset = {0, 0};
    p.motionVectorScale = {(float)in->width, (float)in->height};  // ours are in [0,1] screen units
    p.frameTimeDelta = (float)dtMs;
    p.reset = reset;
    p.cameraNear = in->nearPlane;
    p.cameraFar = in->farPlane;
    p.cameraFovAngleVertical = in->fovY;
    p.viewSpaceToMetersFactor = 0.01f;  // Unreal units are centimetres
    p.depth = resource(in->depth, in->state);
    p.motionVectors = resource(in->mvec, in->state);
    memcpy(p.cameraPosition, in->camPos, sizeof p.cameraPosition);
    memcpy(p.cameraUp, in->camUp, sizeof p.cameraUp);
    memcpy(p.cameraRight, in->camRight, sizeof p.cameraRight);
    memcpy(p.cameraForward, in->camFwd, sizeof p.cameraForward);
    const ffxReturnCode_t r = p_dispatch(&fgCtx_, &p.header);
    if (r != FFX_API_RETURN_OK) {
        if (r != lastError_) log("fg: FSR prepare failed: %s", rcText(r));
        lastError_ = r;
        configure(false);  // (one more frame id: the next frame starts with a reset anyway)
        registerUi(nullptr, 0);
        wantReset_ = true;
        return;
    }
    registerUi(in->ui, in->state);
    uiThisFrame_ = true;
    if (reset) ++resets_;
    wantReset_ = false;
    ++framesOn_;
}

void FfxFrameGen::presentEnd() {
    if (!ok_ || !swap_) return;
    ++frames_;
    // the presents the real swap chain got (game frames and generated ones); the proxy passes this on
    UINT count = 0;
    if (SUCCEEDED(swap_->GetLastPresentCount(&count))) {
        if (havePresentCount_) {
            const UINT d = count - lastPresentCount_;
            presented_ += d;
            ratePresented_ += d;
        }
        lastPresentCount_ = count;
        havePresentCount_ = true;
    }
    const double now = nowSec();
    ++rateFrames_;
    if (rateAt_ == 0) rateAt_ = now;
    if (now - rateAt_ >= kRateWindowSec) {
        const double ratio = rateFrames_ ? (double)ratePresented_ / rateFrames_ : 0.0;
        if (on_ && ratio > kShownRatio) {  // generated pictures are being shown: clearly more presents than game frames
            rateFps_ = ratePresented_ / (now - rateAt_);
            rateMeasuredAt_ = now;
        } else
            rateMeasuredAt_ = -100;
        rateAt_ = now;
        rateFrames_ = ratePresented_ = 0;
    }
    if (logAt_ == 0) logAt_ = now;
    if (now - logAt_ < kLogLineSec) return;
    const double dt = std::max(now - logAt_, 1e-3);
    log("[fg] %.2f s: game frames %u (%.1f/s), presented %u (%.1f/s, x%.2f), with frame generation %u, resets %u (FSR)", dt, frames_,
        frames_ / dt, presented_, presented_ / dt, frames_ ? (double)presented_ / frames_ : 0.0, framesOn_, resets_);
    logAt_ = now;
    frames_ = presented_ = framesOn_ = resets_ = 0;
}

bool FfxFrameGen::shownRate(double now, double* fps, uint32_t* factor) const {
    if (!ok_ || !on_ || now - rateMeasuredAt_ > kRateStaleSec) return false;
    *fps = rateFps_;
    *factor = 2;
    return true;
}

bool FfxFrameGen::suspend() {
    if (!ok_) return true;
    uiThisFrame_ = false;
    wantReset_ = true;
    // (switching off waits for the presents as well - configure asks the renderer's queue first; when that ran out,
    // so does the wait below at once)
    if (on_) {
        configure(false);
        registerUi(nullptr, 0);
    }
    return waitForPresents();  // before the swap chain is resized or let go
}

void FfxFrameGen::setMode(int multiple) {
    if (!ok_) return;
    off_ = multiple == 0;
    if (!off_) {
        requested_ = multiple;
        logFsrMultiple(multiple);
    }
    wantReset_ = true;  // the next submit switches it off or on again
    log("fg: mode changed: %s", off_ ? "off (FSR stays loaded)" : "FSR 2x");
}

bool FfxFrameGen::shutdown() {
    if (!loaded_) return true;
    // (the presents not waited for - the renderer's card did not finish in time -: nothing is let go)
    if (!destroyFgContext()) return false;
    if (scCtx_) {
        if (!waitForPresents()) return false;
        p_destroy(&scCtx_, nullptr);
        scCtx_ = nullptr;
    }
    if (swap_) {
        swap_->Release();  // the last reference once the renderer let go: the proxy goes now
        swap_ = nullptr;
    }
    loaded_ = ok_ = on_ = false;
    log("fg: FSR frame generation shut down");
    // the loader DLL stays loaded: the swap chain's threads may still be leaving
    return true;
}

}  // namespace

std::unique_ptr<FrameGen> makeFfxFrameGen() { return std::make_unique<FfxFrameGen>(); }

}  // namespace bl
