// Frame generation for our own Direct3D 12 presenter (docs/FRAMEGEN.md): one interface, two backends.
//   - NVIDIA DLSS frame generation through Streamline (streamline.h / streamline.cpp)
//   - AMD FSR frame generation through the FSR API's frame generation swap chain (ffxframegen.cpp; makeFfxFrameGen below)
// [Render] FrameGenType picks one (auto: DLSS where DLSS-G can run, FSR otherwise); [Render] FrameGen
// is the multiple. Neither backend's DLLs are touched while FrameGen is off.
#pragma once
#include <d3d12.h>
#include <dxgi1_6.h>

#include <cstdint>
#include <memory>

namespace bl {

// The state the renderer's frame generation inputs are in when a frame is presented (Inputs::state)
inline constexpr uint32_t kFgReadState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

// The rate shown on screen, the same in both backends (shownRate, heldBack): measured over windows of at least
// kRateWindowSec; generated pictures count as shown when more than kShownRatio pictures are presented per game
// frame; a measurement older than kRateStaleSec, about two windows, is stale. The [fg] line is written every
// kLogLineSec.
inline constexpr double kRateWindowSec = 0.5;
inline constexpr double kShownRatio = 1.4;
inline constexpr double kRateStaleSec = 1.2;
inline constexpr double kLogLineSec = 1.0;

class FrameGen {
public:
    // What frame generation is given for one frame. All textures have the back buffer's size and are
    // in `state` when the frame is presented (they are not touched again before that).
    struct Inputs {
        ID3D12Resource* depth = nullptr;    // R32_FLOAT, reversed Z (near = 1), infinite far plane
        ID3D12Resource* mvec = nullptr;     // R16G16_FLOAT: to the previous picture, in [0,1] screen units
        ID3D12Resource* hudless = nullptr;  // the picture before the cab panel and BVE's 2D
        ID3D12Resource* ui = nullptr;       // the cab panel and the 2D, premultiplied, alpha = covered
        uint32_t state = 0;
        uint32_t width = 0, height = 0;
        // row-major for row vectors (Unreal's convention, the one Streamline expects), no jitter
        float viewToClip[16], clipToView[16], clipToPrevClip[16], prevClipToClip[16];
        float camPos[3], camRight[3], camUp[3], camFwd[3];  // Unreal units (cm)
        float nearPlane = 10, farPlane = 1e7f, fovY = 1, aspect = 1;
        bool reset = false;  // no connection to the previous picture (first frame, a jump, ...)
    };

    virtual ~FrameGen() = default;

    virtual const char* name() const = 0;  // "DLSS" / "FSR" (log lines, the shown-rate label)

    // `multiple`: 2, 3, 4 or -1 (auto). DLSS: before the device is made (Streamline's rule).
    virtual bool init(int multiple) = 0;
    // After the device is made: checks that frame generation can run here (the reason is logged when
    // it cannot).
    virtual bool setDevice(ID3D12Device* device, LUID adapter) = 0;
    // The swap chain, made by the backend (a proxy that does the generating and the pacing).
    virtual HRESULT createSwapChain(IDXGIFactory4* factory, ID3D12CommandQueue* queue, HWND wnd,
                                    const DXGI_SWAP_CHAIN_DESC1& desc, IDXGISwapChain1** out) = 0;
    virtual bool ok() const = 0;

    // ---- per frame, in this order
    virtual void frameStart() = 0;                                              // start of our part of the frame
    virtual void submit(const Inputs* in, ID3D12GraphicsCommandList* cl) = 0;  // before the command list is closed; null: off this frame
    // After submit(): the backend puts the UI layer (Inputs::ui) over every picture it shows, so the
    // back buffer must be presented without it (the renderer copies Inputs::hudless back).
    virtual bool composesUi() const { return false; }
    virtual void presentStart() = 0;
    virtual void presentEnd() = 0;  // after Present
    // Asked right after a Present: what of that frame the backend's next Present waits for without a limit - the
    // renderer then waits for it itself first, with its own limit, so that a stalled queue is found in time:
    //   None    - nothing (Streamline, as far as its headers tell)
    //   Work    - the frame's own work on the game queue (FSR passing the frame through: its next Present waits for
    //             the back buffer this one gave back, which waits for the frame)
    //   Present - also what the backend put on the game queue in that Present (FSR generating: the generation runs on
    //             our queue, and the next Present waits for the frame's composition, which waits for it)
    enum class LastFrameWait { None, Work, Present };
    virtual LastFrameWait presentWaitsFor() const { return LastFrameWait::None; }

    // Frame generation off until the next submit() with inputs (window hidden, before a resize). False: a wait it
    // needed was not made (setQueueWait: the renderer's card did not finish in time) - nothing may be let go then.
    [[nodiscard]] virtual bool suspend() = 0;
    // [Render] MaxFps (frames shown a second, 0 / -1 = no limit).
    virtual void setFrameLimit(int maxFps) = 0;
    // True when the backend itself holds the game frames to MaxFps (DLSS: Reflex). Otherwise the
    // renderer's own limiter does, at MaxFps / framesPerGameFrame().
    virtual bool limitsFrames() const = 0;
    virtual uint32_t framesPerGameFrame() const { return 1; }  // shown per game frame while generating
    // [Render] FrameGen changed while BVE runs: 0 = off (the backend stays loaded), 2 / 3 / 4 or -1
    // (auto). Takes effect with the next submit(), with a reset.
    virtual void setMode(int multiple) = 0;
    virtual bool enabled() const = 0;  // ok() and not switched off by setMode(0)
    // Before the device and after the renderer let go of the swap chain. False: as suspend() - nothing was let go.
    [[nodiscard]] virtual bool shutdown() = 0;

    // The rate the screen really gets (game frames and generated ones) and the multiple in effect.
    // False while no generated frames are being shown (off, suspended, not working, no fresh measurement).
    virtual bool shownRate(double now, double* fps, uint32_t* factor) const = 0;
    // Frame generation is on and working, but no generated frames are shown because the window is not the
    // foreground window (DLSS-G's own rule, nothing we can set: docs/FRAMEGEN.md) - true then, with the rate
    // the screen gets meanwhile. The shown-rate label says so instead of leaving without a word.
    virtual bool heldBack(double now, double* fps) const {
        (void)now, (void)fps;
        return false;
    }

    // Set by the renderer: called by the backend before it enters one of its own calls that waits, without a limit,
    // for all that was presented so far (FSR: generation switched on or off, its presents waited for) - the renderer
    // waits for everything on its queue first, with its own limit. False: the card did not finish in time (the
    // renderer is lost), and the backend leaves the call out.
    void setQueueWait(bool (*fn)(void*), void* ctx) { queueWait_ = fn, queueWaitCtx_ = ctx; }

protected:
    bool queueDone() const { return !queueWait_ || queueWait_(queueWaitCtx_); }

private:
    bool (*queueWait_)(void*) = nullptr;
    void* queueWaitCtx_ = nullptr;
};

// [Render] FrameGenType
enum class FrameGenType { Auto, Dlss, Fsr };

std::unique_ptr<FrameGen> makeStreamlineFrameGen();
std::unique_ptr<FrameGen> makeFfxFrameGen();

}  // namespace bl
