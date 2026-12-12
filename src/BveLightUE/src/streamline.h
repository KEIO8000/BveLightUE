// NVIDIA DLSS frame generation (DLSS-G) through the Streamline SDK, for our own Direct3D 12
// presenter (docs/FRAMEGEN.md). Streamline is loaded only when [Render] FrameGen is not off: with it
// off, nothing of this file runs and sl.interposer.dll is never touched.
//
// Streamline is used with manual hooking: only our swap chain goes through it (created through its
// factory proxy, presented through its swap chain proxy); the device and the queues stay native.
#pragma once
#include "framegen.h"

namespace bl {

class StreamlineFrameGen final : public FrameGen {
public:
    StreamlineFrameGen() = default;
    ~StreamlineFrameGen() override;
    StreamlineFrameGen(const StreamlineFrameGen&) = delete;
    StreamlineFrameGen& operator=(const StreamlineFrameGen&) = delete;

    const char* name() const override { return "DLSS"; }
    // Loads sl.interposer.dll (installed by the user, or next to d3d9.dll) and initialises Streamline
    // with DLSS-G and Reflex.
    bool init(int multiple) override;
    // Tells Streamline which device, checks that DLSS-G can run here and gets the feature functions.
    bool setDevice(ID3D12Device* device, LUID adapter) override;
    // Made through Streamline's factory proxy: the returned swap chain is the proxy.
    HRESULT createSwapChain(IDXGIFactory4* factory, ID3D12CommandQueue* queue, HWND wnd,
                            const DXGI_SWAP_CHAIN_DESC1& desc, IDXGISwapChain1** out) override;
    bool ok() const override { return ok_; }

    void frameStart() override;
    void submit(const Inputs* in, ID3D12GraphicsCommandList* cl) override;
    void presentStart() override;
    void presentEnd() override;  // statistics, Reflex sleep for the next frame

    bool suspend() override;  // (no wait of its own that the renderer could bound: always true)
    // The game frames are limited by Reflex, to a share of MaxFps only while frames are being generated
    // (set again whenever that changes).
    void setFrameLimit(int maxFps) override;
    bool limitsFrames() const override { return ok_; }
    void setMode(int multiple) override;
    bool enabled() const override { return ok_ && !off_; }
    bool shutdown() override;  // (likewise)
    // Measured from the frames Streamline reports as presented over about half a second.
    bool shownRate(double now, double* fps, uint32_t* factor) const override;
    bool heldBack(double now, double* fps) const override;

private:
    void logState();
    bool setOptions(bool on);

    void chooseMultiple();

    bool loaded_ = false, ok_ = false, on_ = false, wantReset_ = true, loggedVram_ = false;
    bool off_ = false;           // [Render] FrameGen = off since the start (setMode(0))
    int requested_ = 0;          // [Render] FrameGen
    uint32_t maxGen_ = 1;        // generated frames per game frame this system can do
    bool dynOk_ = false;         // dynamic multi frame generation is supported
    uint32_t multiple_ = 0;      // frames shown per game frame while on (0 = dynamic)
    bool dynamic_ = false;
    uint32_t frameIndex_ = 0;
    void* token_ = nullptr;      // sl::FrameToken* of the current frame
    int maxFps_ = 0;
    HWND wnd_ = nullptr;         // the swap chain's window (DLSS-G interpolates only while a window of this process is in front: inFront)
    // statistics since the last log line
    double logAt_ = 0;
    uint32_t frames_ = 0, presented_ = 0, framesOn_ = 0, resets_ = 0;
    uint32_t lastStatus_ = 0xFFFFFFFFu;
    // the shown rate ([Render] FrameGenFps): counted over windows of about half a second
    double rateAt_ = 0, rateFps_ = 0, rateMeasuredAt_ = -100;
    uint32_t rateFrames_ = 0, ratePresented_ = 0, rateFactor_ = 0;
    // on, status ok, yet one frame presented per game frame while the window is not in front (heldBack)
    double heldFps_ = 0, heldAt_ = -100;
    uint32_t backFrames_ = 0;  // frames since the last [fg] line in which another program's window was in front
};

}  // namespace bl
