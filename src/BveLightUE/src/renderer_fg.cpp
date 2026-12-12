// Direct3D 12 renderer: frame generation's set-up and inputs (motion vectors, depth, the picture before the cab panel, the UI layer).
#include "renderer12.h"
#include "renderer_internal.h"
#include "shaders.h"

#include <algorithm>
#include <cmath>

namespace bl {

// ------------------------------------------------------------------ frame generation

namespace {

// 4x4 matrices, row-major, row vectors (Unreal's convention): c = a * b
void mul4(const double* a, const double* b, double* c) {
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k)
            c[r * 4 + k] = a[r * 4 + 0] * b[0 * 4 + k] + a[r * 4 + 1] * b[1 * 4 + k] + a[r * 4 + 2] * b[2 * 4 + k] + a[r * 4 + 3] * b[3 * 4 + k];
}

// General inverse (Gauss-Jordan with partial pivoting). false when singular.
bool inv4(const double* m, double* out) {
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 8; ++c) a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c) {
        int p = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
        if (std::fabs(a[p][c]) < 1e-300) return false;
        if (p != c)
            for (int k = 0; k < 8; ++k) std::swap(a[p][k], a[c][k]);
        const double d = 1.0 / a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] *= d;
        for (int r = 0; r < 4; ++r) {
            if (r == c || a[r][c] == 0) continue;
            const double f = a[r][c];
            for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k];
        }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out[r * 4 + c] = a[r][c + 4];
    return true;
}

void toFloat16(const double* d, float* f) {
    for (int i = 0; i < 16; ++i) f[i] = (float)d[i];
}

}  // namespace

// Pipelines of the two passes that make frame generation's inputs.
bool Renderer::initFrameGen() {
    // (its VSFull is the form without uv: BL_FULL_NO_UV in kFgShader)
    ComPtr<ID3DBlob> vs, psMv, psUi;
    if (!compileShader(kFgShader, "fg", "VSFull", "vs_5_0", vs) || !compileShader(kFgShader, "fg", "PSMotion", "ps_5_0", psMv) ||
        !compileShader(kFgShader, "fg", "PSUi", "ps_5_0", psUi))
        return false;
    // b0 24 constants (FgCB), t0 the application's depth, t1 the picture before the cab panel, t2 the finished one,
    // t3 the application's object motion
    if (!fullscreenRootSig({fsConstants(0, sizeof(FgCB) / 4), fsSrv(0), fsSrv(1), fsSrv(2), fsSrv(3)}, false, "fg", rootSigFg_)) return false;
    const DXGI_FORMAT mvFmts[2] = {DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R32_FLOAT};  // kFgRtvMotion, kFgRtvDepth
    const DXGI_FORMAT uiFmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    if (!fullscreenPso(rootSigFg_.Get(), bytecode(vs.Get()), bytecode(psMv.Get()), 2, mvFmts, nullptr, psoFgMotion_) ||
        !fullscreenPso(rootSigFg_.Get(), bytecode(vs.Get()), bytecode(psUi.Get()), 1, &uiFmt, nullptr, psoFgUi_)) {
        log("fg: pipelines failed");
        return false;
    }
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = kFgRtvCount;
    if (FAILED(dev_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&fgRtvHeap_)))) return false;
    for (auto& s : fgSrvDepth_) s = allocSrv();
    for (auto& s : fgSrvMotion_) s = allocSrv();
    fgSrvHudless_ = allocSrv();
    fgSrvFinal_ = allocSrv();
    if (fgSrvFinal_ == UINT32_MAX) return false;
    if (!createFgTargets()) return false;
    log("fg: inputs ready (motion vectors from the application's depth, camera and object motion; the cab panel apart)");
    return true;
}

// The textures handed to frame generation, at the back buffer's size.
bool Renderer::createFgTargets() {
    fgMvec_.Reset();
    fgDepth_.Reset();
    fgHudless_.Reset();
    fgHudlessPrev_.Reset();  // (test dump: made again by fgCaptureHudless)
    fgMvecBefore_.Reset();   // (test dump: made again by copyMvecBefore)
    fgUi_.Reset();
    fgFinal_.Reset();
    auto hp = heapProps(D3D12_HEAP_TYPE_DEFAULT);
    auto make = [&](DXGI_FORMAT fmt, bool rt, ComPtr<ID3D12Resource>& out, uint32_t& state) {
        auto rd = tex2DDesc(fmt, width_, height_, 1, rt ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE);
        state = kFgReadState;
        return SUCCEEDED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, (D3D12_RESOURCE_STATES)state, nullptr,
                                                       IID_PPV_ARGS(&out)));
    };
    if (!make(DXGI_FORMAT_R16G16_FLOAT, true, fgMvec_, fgMvecState_) || !make(DXGI_FORMAT_R32_FLOAT, true, fgDepth_, fgDepthState_) ||
        !make(DXGI_FORMAT_B8G8R8A8_UNORM, false, fgHudless_, fgHudlessState_) ||
        !make(DXGI_FORMAT_B8G8R8A8_UNORM, true, fgUi_, fgUiState_) || !make(DXGI_FORMAT_B8G8R8A8_UNORM, false, fgFinal_, fgFinalState_))
        return false;
    dev_->CreateRenderTargetView(fgMvec_.Get(), nullptr, fgRtvCpu(kFgRtvMotion));
    dev_->CreateRenderTargetView(fgDepth_.Get(), nullptr, fgRtvCpu(kFgRtvDepth));
    dev_->CreateRenderTargetView(fgUi_.Get(), nullptr, fgRtvCpu(kFgRtvUi));
    dev_->CreateShaderResourceView(fgHudless_.Get(), nullptr, srvCpu(fgSrvHudless_));
    dev_->CreateShaderResourceView(fgFinal_.Get(), nullptr, srvCpu(fgSrvFinal_));
    fgSrvGeneration_ = 0;  // the application's depth textures: views made again with the next picture
    return true;
}

// Right after the application's picture is drawn (with the rain on the glass), before the cab panel:
// the "HUD-less" picture frame generation interpolates the scenery from.
void Renderer::fgCaptureHudless(UINT bb, uint32_t& bbState) {
    if (fgKeepPrev) {  // test dump: the picture before this one stays
        if (!fgHudlessPrev_) {
            auto hp = heapProps(D3D12_HEAP_TYPE_DEFAULT);
            auto rd = fgHudless_->GetDesc();
            fgHudlessPrevState_ = kFgReadState;
            dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, (D3D12_RESOURCE_STATES)kFgReadState, nullptr, IID_PPV_ARGS(&fgHudlessPrev_));
        }
        if (fgHudlessPrev_) {
            transition(fgHudless_.Get(), fgHudlessState_, D3D12_RESOURCE_STATE_COPY_SOURCE);
            transition(fgHudlessPrev_.Get(), fgHudlessPrevState_, D3D12_RESOURCE_STATE_COPY_DEST);
            cl_->CopyResource(fgHudlessPrev_.Get(), fgHudless_.Get());
            transition(fgHudlessPrev_.Get(), fgHudlessPrevState_, (D3D12_RESOURCE_STATES)kFgReadState);
        }
    }
    transition(backbuf_[bb].Get(), bbState, D3D12_RESOURCE_STATE_COPY_SOURCE);
    transition(fgHudless_.Get(), fgHudlessState_, D3D12_RESOURCE_STATE_COPY_DEST);
    cl_->CopyResource(fgHudless_.Get(), backbuf_[bb].Get());
    transition(fgHudless_.Get(), fgHudlessState_, (D3D12_RESOURCE_STATES)kFgReadState);
    transition(backbuf_[bb].Get(), bbState, D3D12_RESOURCE_STATE_RENDER_TARGET);
    fgHudlessDone_ = true;
}

// Test dump ([Test] FgDump): the motion vectors as PSMotion left them, copied before drawGlassMotion writes into
// them, so that test/fg-reproject.py can hold every pixel against them exactly. Called inside fgInputs's motion
// pass, where fgMvec_ is a render target and PSMotion's draw is recorded: the transition to COPY_SOURCE is the
// barrier that finishes that draw's writes before the copy reads; fgMvec_ goes back to RENDER_TARGET, the state
// drawGlassMotion draws in (it binds its own target) and the one fgInputs moves on from.
void Renderer::copyMvecBefore() {
    if (!fgMvecBefore_) {
        auto hp = heapProps(D3D12_HEAP_TYPE_DEFAULT);
        auto rd = fgMvec_->GetDesc();
        rd.Flags = D3D12_RESOURCE_FLAG_NONE;  // (only copied into and out of)
        fgMvecBeforeState_ = D3D12_RESOURCE_STATE_COPY_DEST;
        if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&fgMvecBefore_)))) {
            fgMvecBefore_.Reset();
            return;
        }
    }
    transition(fgMvec_.Get(), fgMvecState_, D3D12_RESOURCE_STATE_COPY_SOURCE);
    transition(fgMvecBefore_.Get(), fgMvecBeforeState_, D3D12_RESOURCE_STATE_COPY_DEST);
    cl_->CopyResource(fgMvecBefore_.Get(), fgMvec_.Get());
    transition(fgMvecBefore_.Get(), fgMvecBeforeState_, D3D12_RESOURCE_STATE_COPY_SOURCE);  // (read back with the dump's planes)
    transition(fgMvec_.Get(), fgMvecState_, D3D12_RESOURCE_STATE_RENDER_TARGET);
    fgMvecBeforeMade_ = true;
}

// After the frame is complete: motion vectors and depth from the application's depth and the cameras
// of this and the previously shown picture, and the cab panel (with BVE's 2D) as a layer of its own.
bool Renderer::fgInputs(FrameCtx& f, UINT bb, uint32_t& bbState, uint32_t ueIndex, uint32_t ueSeq, FrameGen::Inputs& in) {
    ID3D12Resource* ueDepth = ue_->depthImage(ueIndex);
    blf::ImageCamera cam{};
    const bool haveCam = ueDepth && ue_->imageCamera(ueIndex, ueSeq, &cam);
    if (!haveCam) {
        constexpr int kNoCameraLogSec = 5;  // at most one such line in this many seconds
        static double lastLog = -10;
        if (nowSec() - lastLog > kNoCameraLogSec) {
            lastLog = nowSec();
            log("fg: picture %u (image %u) without its camera and depth (the camera there is of frame %u)%s", ueSeq, ueIndex,
                ue_->cameraSeq(ueIndex), ueDepth ? "" : " (no depth texture)");
        }
    }
    if (!ueDepth || (!haveCam && !fgPrevValid_)) return false;  // nothing to describe the frame with
    const double* view = haveCam ? cam.view : fgPrevView_;
    const double* proj = haveCam ? cam.proj : fgPrevProj_;
    double vp[16], vpInv[16], clipToPrev[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    double viewInv[16], projInv[16];
    mul4(view, proj, vp);
    if (!inv4(vp, vpInv) || !inv4(view, viewInv) || !inv4(proj, projInv)) return false;
    const double camPos[3] = {viewInv[12], viewInv[13], viewInv[14]};
    // No connection to the picture before: the first one, a picture without its camera (its depth may
    // be of another frame), a jump (more than 50 m in one picture: BVE moved the train, or the camera
    // tracking started a new world).
    bool reset = !haveCam || !fgPrevValid_ || ue_->trackResets != fgPrevTrackResets_;
    if (!reset) {
        constexpr double kJumpCm = 5000.0;  // centimetres
        const double dx = camPos[0] - fgPrevCamPos_[0], dy = camPos[1] - fgPrevCamPos_[1], dz = camPos[2] - fgPrevCamPos_[2];
        reset = dx * dx + dy * dy + dz * dz > kJumpCm * kJumpCm;
    }
    if (!reset) mul4(vpInv, fgPrevVP_, clipToPrev);  // this clip -> world -> previous clip (doubles: the route is many km long)
    // The object motion leads from this picture back to the application's previous one (BVE frame
    // cam.motionFromSeq); the picture shown before this one here is of frame fgPrevSeq_. Mostly the same
    // frame: once. A picture left out in between, or one the application left out: by the ratio of the
    // frame distances (the objects keep their speed over two or three frames). The same picture again: 0.
    float objectTimes = 0;
    if (!reset && cam.motionFromSeq != 0 && ueSeq > cam.motionFromSeq && fgPrevSeq_ != 0 && ueSeq > fgPrevSeq_)
        objectTimes = (float)(ueSeq - fgPrevSeq_) / (float)(ueSeq - cam.motionFromSeq);
    fgDumpInfo_ = {objectTimes, reset ? 1u : 0u, ueSeq, fgPrevSeq_, cam.motionFromSeq};
    if (haveCam) {
        fgPrevSeq_ = ueSeq;
        memcpy(fgPrevVP_, vp, sizeof vp);
        memcpy(fgPrevView_, cam.view, sizeof fgPrevView_);
        memcpy(fgPrevProj_, cam.proj, sizeof fgPrevProj_);
        memcpy(fgPrevCamPos_, camPos, sizeof camPos);
        fgPrevTrackResets_ = ue_->trackResets;
        fgPrevValid_ = true;
    }

    // views of the application's depth textures (made again when they are)
    if (fgSrvGeneration_ != ue_->generation()) {
        fgSrvGeneration_ = ue_->generation();
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = ueDepthSrvDesc();
        for (uint32_t i = 0; i < blf::kImageCount; ++i)
            if (ue_->depthImage(i)) dev_->CreateShaderResourceView(ue_->depthImage(i), &sd, srvCpu(fgSrvDepth_[i]));
        sd.Format = DXGI_FORMAT_R16G16_FLOAT;
        for (uint32_t i = 0; i < blf::kImageCount; ++i)  // (there when BVE started with frame generation: UeLink::createImages)
            if (ue_->motionImage(i)) dev_->CreateShaderResourceView(ue_->motionImage(i), &sd, srvCpu(fgSrvMotion_[i]));
    }
    ID3D12Resource* ueMotion = ue_->motionImage(ueIndex);
    if (!ueMotion) return false;  // (cannot be: frame generation's depth is made together with it)
    FgCB cb;
    toFloat16(clipToPrev, cb.clipToPrevClip);
    cb.size[0] = (float)width_;
    cb.size[1] = (float)height_;
    cb.size[2] = 1.0f / width_;
    cb.size[3] = 1.0f / height_;
    cb.object[0] = objectTimes;
    cb.object[1] = cb.object[2] = cb.object[3] = 0;
    // every 10 s: how the pictures got their object motion (once = the regular case)
    constexpr int kObjectLogSec = 10;
    ++(objectTimes == 1.0f ? fgObjOnce_ : objectTimes > 0 ? fgObjScaled_ : fgObjNone_);
    if (nowSec() - fgObjLogAt_ > kObjectLogSec) {
        if (fgObjLogAt_ > 0)
            log("fg: object motion added once in %u pictures, scaled in %u (shown and drawn pictures apart), not in %u (same picture again, a reset, none sent)",
                fgObjOnce_, fgObjScaled_, fgObjNone_);
        fgObjLogAt_ = nowSec();
        fgObjOnce_ = fgObjScaled_ = fgObjNone_ = 0;
    }

    // motion vectors and depth (one pass, two targets: kFgRtvMotion and the next one, kFgRtvDepth)
    static_assert(kFgRtvDepth == kFgRtvMotion + 1, "the motion pass writes two consecutive views");
    uint32_t depthSt = D3D12_RESOURCE_STATE_COMMON, motionSt = D3D12_RESOURCE_STATE_COMMON;
    transition(ueDepth, depthSt, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    transition(ueMotion, motionSt, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    transition(fgMvec_.Get(), fgMvecState_, D3D12_RESOURCE_STATE_RENDER_TARGET);
    transition(fgDepth_.Get(), fgDepthState_, D3D12_RESOURCE_STATE_RENDER_TARGET);
    beginFullscreen(rootSigFg_.Get(), psoFgMotion_.Get(), fgRtvCpu(kFgRtvMotion), 2, width_, height_);
    cl_->SetGraphicsRoot32BitConstants(0, sizeof cb / 4, &cb, 0);
    cl_->SetGraphicsRootDescriptorTable(1, srvGpu(fgSrvDepth_[ueIndex]));
    cl_->SetGraphicsRootDescriptorTable(2, srvGpu(fgSrvHudless_));
    cl_->SetGraphicsRootDescriptorTable(3, srvGpu(fgSrvFinal_));
    cl_->SetGraphicsRootDescriptorTable(4, srvGpu(fgSrvMotion_[ueIndex]));
    cl_->DrawInstanced(3, 1, 0, 0);
    if (fgDumpMv_) copyMvecBefore();  // (test dump only: the scene's vectors, before the glass's go over them)
    drawGlassMotion(f, fgRtvCpu(kFgRtvMotion));  // (what is on the glass, over the scene's motion)
    transition(ueDepth, depthSt, D3D12_RESOURCE_STATE_COMMON);
    transition(ueMotion, motionSt, D3D12_RESOURCE_STATE_COMMON);
    transition(fgMvec_.Get(), fgMvecState_, (D3D12_RESOURCE_STATES)kFgReadState);
    transition(fgDepth_.Get(), fgDepthState_, (D3D12_RESOURCE_STATES)kFgReadState);

    // the cab panel and the 2D: where the finished picture differs from the one before them
    transition(backbuf_[bb].Get(), bbState, D3D12_RESOURCE_STATE_COPY_SOURCE);
    transition(fgFinal_.Get(), fgFinalState_, D3D12_RESOURCE_STATE_COPY_DEST);
    cl_->CopyResource(fgFinal_.Get(), backbuf_[bb].Get());
    transition(fgFinal_.Get(), fgFinalState_, (D3D12_RESOURCE_STATES)kFgReadState);
    transition(fgUi_.Get(), fgUiState_, D3D12_RESOURCE_STATE_RENDER_TARGET);
    // (its own root signature and arguments again: the glass's motion passes above bound theirs, and a draw
    // with this pipeline under the glass's signature is invalid - the debug layer reports it, and what PSUi
    // then reads is up to the driver)
    beginFullscreen(rootSigFg_.Get(), psoFgUi_.Get(), fgRtvCpu(kFgRtvUi), 1, width_, height_);
    cl_->SetGraphicsRoot32BitConstants(0, sizeof cb / 4, &cb, 0);
    cl_->SetGraphicsRootDescriptorTable(1, srvGpu(fgSrvDepth_[ueIndex]));
    cl_->SetGraphicsRootDescriptorTable(2, srvGpu(fgSrvHudless_));
    cl_->SetGraphicsRootDescriptorTable(3, srvGpu(fgSrvFinal_));
    cl_->SetGraphicsRootDescriptorTable(4, srvGpu(fgSrvMotion_[ueIndex]));
    cl_->DrawInstanced(3, 1, 0, 0);
    transition(fgUi_.Get(), fgUiState_, (D3D12_RESOURCE_STATES)kFgReadState);

    in.depth = fgDepth_.Get();
    in.mvec = fgMvec_.Get();
    in.hudless = fgHudless_.Get();
    in.ui = fgUi_.Get();
    in.state = kFgReadState;
    in.width = width_;
    in.height = height_;
    double clipToPrevInv[16];
    if (!inv4(clipToPrev, clipToPrevInv)) memcpy(clipToPrevInv, clipToPrev, sizeof clipToPrev);
    toFloat16(proj, in.viewToClip);
    toFloat16(projInv, in.clipToView);
    toFloat16(clipToPrev, in.clipToPrevClip);
    toFloat16(clipToPrevInv, in.prevClipToClip);
    // camera -> world: rows 0..3 are right, up, forward and the position (Unreal's view space: x right, y up, z forward)
    for (int k = 0; k < 3; ++k) {
        in.camRight[k] = (float)viewInv[0 * 4 + k];
        in.camUp[k] = (float)viewInv[1 * 4 + k];
        in.camFwd[k] = (float)viewInv[2 * 4 + k];
        in.camPos[k] = (float)camPos[k];
    }
    in.nearPlane = proj[14] > 0 ? (float)proj[14] : 10.0f;  // Unreal's reversed infinite projection keeps the near plane there
    in.farPlane = 1e7f;
    in.fovY = proj[5] > 0 ? (float)(2.0 * std::atan(1.0 / proj[5])) : 1.0f;
    in.aspect = proj[0] > 0 ? (float)(proj[5] / proj[0]) : 1.0f;
    in.reset = reset;
    return true;
}

}  // namespace bl
