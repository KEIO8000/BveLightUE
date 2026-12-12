// Direct3D 12 renderer: the label of the rate frame generation really shows ([Render] FrameGenFps).
#include "renderer12.h"
#include "shaders.h"

#pragma comment(lib, "gdi32.lib")  // the frame-rate label is drawn with GDI

#include <algorithm>
#include <cmath>

namespace bl {

// ------------------------------------------------------------------ frame-rate label

namespace {

// BVE draws its own frame-rate line at a fixed size in pixels, whatever the window's size: a strip
// 27 pixels high, 27 from the right edge, its top 62 above the bottom, its next line 31 pixels lower.
// Ours is one more line of the same kind above it.
const UINT kLabelTexW = 512, kLabelTexH = 32;  // texture size (the strip uses the top left part)
const int kLabelStripH = 27, kLabelRight = 27, kLabelBottom = 62 + 4;  // 4 = BVE's gap between its lines
const int kLabelPadL = 11, kLabelPadR = 12, kLabelBaseline = 19, kLabelFontPx = 17;
const float kLabelBgAlpha = 0.5f;  // BVE's strip: black, half transparent

}  // namespace

bool Renderer::initFpsLabel() {
    ComPtr<ID3DBlob> vs, ps;
    if (!compileShader(kLabelShader, "label", "VSLabel", "vs_5_0", vs) || !compileShader(kLabelShader, "label", "PSLabel", "ps_5_0", ps))
        return false;
    // b0 8 constants (LabelCB, both stages), t0 the label's texture
    if (!fullscreenRootSig({fsConstants(0, sizeof(LabelCB) / 4, D3D12_SHADER_VISIBILITY_ALL), fsSrv(0)}, false, "label", rootSigLabel_))
        return false;
    D3D12_RENDER_TARGET_BLEND_DESC b{};
    b.BlendEnable = TRUE;  // premultiplied alpha
    b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE;
    b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    b.LogicOp = D3D12_LOGIC_OP_NOOP;
    b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    const DXGI_FORMAT fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    if (!fullscreenPso(rootSigLabel_.Get(), bytecode(vs.Get()), bytecode(ps.Get()), 1, &fmt, &b, psoLabel_)) {
        log("r12: label pipeline failed");
        return false;
    }
    auto hp = heapProps(D3D12_HEAP_TYPE_DEFAULT);
    auto rd = tex2DDesc(DXGI_FORMAT_B8G8R8A8_UNORM, kLabelTexW, kLabelTexH, 1, D3D12_RESOURCE_FLAG_NONE);
    labelState_ = D3D12_RESOURCE_STATE_COPY_DEST;
    if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, (D3D12_RESOURCE_STATES)labelState_, nullptr,
                                             IID_PPV_ARGS(&labelTex_))))
        return false;
    labelSrv_ = allocSrv();
    if (labelSrv_ == UINT32_MAX) return false;
    dev_->CreateShaderResourceView(labelTex_.Get(), nullptr, srvCpu(labelSrv_));

    // GDI: a memory DC with a top-down 32-bit DIB and the font, kept for the renderer's lifetime
    labelDc_ = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = (LONG)kLabelTexW;
    bi.bmiHeader.biHeight = -(LONG)kLabelTexH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    labelBmp_ = labelDc_ ? CreateDIBSection(labelDc_, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!labelBmp_ || !bits) {
        log("r12: label bitmap failed");
        releaseLabelGdi();
        return false;
    }
    labelBits_ = static_cast<uint32_t*>(bits);
    labelOldBmp_ = (HBITMAP)SelectObject(labelDc_, labelBmp_);
    // a Japanese UI font (the label starts with a Japanese word), bold like BVE's own line (which is
    // Yu Gothic UI Bold at 17 pixels): the first one this system has
    wchar_t face[LF_FACESIZE] = L"";
    for (const wchar_t* name : {L"Yu Gothic UI", L"Meiryo UI", L"MS UI Gothic"}) {
        HFONT font = CreateFontW(-kLabelFontPx, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, name);
        if (!font) continue;
        HFONT old = (HFONT)SelectObject(labelDc_, font);
        GetTextFaceW(labelDc_, LF_FACESIZE, face);
        if (!_wcsicmp(face, name)) {
            labelFont_ = font;
            labelOldFont_ = old;
            break;
        }
        SelectObject(labelDc_, old);
        DeleteObject(font);
    }
    if (!labelFont_) {  // none of them: whatever GDI picks for Japanese
        labelFont_ = CreateFontW(-kLabelFontPx, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, SHIFTJIS_CHARSET, OUT_TT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, nullptr);
        if (labelFont_) labelOldFont_ = (HFONT)SelectObject(labelDc_, labelFont_);
        GetTextFaceW(labelDc_, LF_FACESIZE, face);
    }
    SetBkMode(labelDc_, TRANSPARENT);
    SetTextColor(labelDc_, RGB(255, 255, 255));
    SetTextAlign(labelDc_, TA_BASELINE | TA_LEFT | TA_NOUPDATECP);
    log("r12: frame-rate label ready (font %s)", narrow(face).c_str());
    return true;
}

void Renderer::releaseLabelGdi() {
    if (labelDc_) {
        if (labelOldFont_) SelectObject(labelDc_, labelOldFont_);
        if (labelOldBmp_) SelectObject(labelDc_, labelOldBmp_);
        DeleteDC(labelDc_);
    }
    if (labelFont_) DeleteObject(labelFont_);
    if (labelBmp_) DeleteObject(labelBmp_);
    labelDc_ = nullptr;
    labelFont_ = labelOldFont_ = nullptr;
    labelBmp_ = labelOldBmp_ = nullptr;
    labelBits_ = nullptr;
}

// White text on BVE's half transparent black strip, premultiplied. Only when the text changes.
bool Renderer::rasterizeLabel(const std::wstring& text) {
    if (!labelDc_ || !labelBits_) return false;
    memset(labelBits_, 0, (size_t)kLabelTexW * kLabelTexH * 4);
    SIZE ext{};
    GetTextExtentPoint32W(labelDc_, text.c_str(), (int)text.size(), &ext);
    const UINT w = (UINT)std::min<LONG>(kLabelPadL + ext.cx + kLabelPadR, (LONG)kLabelTexW);
    const UINT h = (UINT)kLabelStripH;
    TextOutW(labelDc_, kLabelPadL, kLabelBaseline, text.c_str(), (int)text.size());
    GdiFlush();
    labelPixels_.resize((size_t)w * h);
    for (UINT y = 0; y < h; ++y)
        for (UINT x = 0; x < w; ++x) {
            const uint32_t px = labelBits_[(size_t)y * kLabelTexW + x];
            // grey antialiasing: any channel is the coverage
            const float cov = std::max({(px >> 16) & 255u, (px >> 8) & 255u, px & 255u}) / 255.0f;
            const uint32_t c = (uint32_t)std::lround(cov * 255.0f);
            const uint32_t a = (uint32_t)std::lround((cov + kLabelBgAlpha * (1.0f - cov)) * 255.0f);
            labelPixels_[(size_t)y * w + x] = (a << 24) | (c << 16) | (c << 8) | c;
        }
    labelW_ = w;
    labelH_ = h;
    labelUpload_ = true;
    return true;
}

void Renderer::drawFpsLabel(FrameCtx& f, D3D12_CPU_DESCRIPTOR_HANDLE rtv) {
    double fps = 0;
    uint32_t factor = 0;
    const double now = nowSec();
    wchar_t buf[96];
    if (fg_->shownRate(now, &fps, &factor)) swprintf(buf, 96, L"表示 %d fps (%hs %ux)", (int)std::lround(fps), fg_->name(), factor);
    // held back because the window is not in front (DLSS): said here, or the "2x" would just vanish without a reason
    else if (fg_->heldBack(now, &fps)) swprintf(buf, 96, L"表示 %d fps (%hs 停止中: 窓が前面にない)", (int)std::lround(fps), fg_->name());
    else return;  // no generated frames shown, for another reason or none: BVE's own line is right
    if (labelText_ != buf) {
        if (!rasterizeLabel(buf)) return;
        labelText_ = buf;
    }
    const int x = (int)width_ - kLabelRight - (int)labelW_, y = (int)height_ - kLabelBottom - (int)labelH_;
    if (x < 0 || y < 0) return;  // a window too small for it
    if (labelUpload_) {
        const UINT pitch = (labelW_ * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
        Upload u = allocUpload(f, (size_t)pitch * labelH_, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        if (!u.ptr) return;
        for (UINT row = 0; row < labelH_; ++row)
            memcpy(u.ptr + (size_t)row * pitch, labelPixels_.data() + (size_t)row * labelW_, (size_t)labelW_ * 4);
        transition(labelTex_.Get(), labelState_, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION src{u.res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        src.PlacedFootprint.Offset = u.offset;
        src.PlacedFootprint.Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, labelW_, labelH_, 1, pitch};
        D3D12_TEXTURE_COPY_LOCATION dst{labelTex_.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        dst.SubresourceIndex = 0;
        cl_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        labelUpload_ = false;
    }
    transition(labelTex_.Get(), labelState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    beginFullscreen(rootSigLabel_.Get(), psoLabel_.Get(), rtv, 1, width_, height_, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    const LabelCB c{{(float)x, (float)y, (float)labelW_, (float)labelH_}, {1.0f / width_, 1.0f / height_, 0, 0}};
    cl_->SetGraphicsRoot32BitConstants(0, sizeof c / 4, &c, 0);
    cl_->SetGraphicsRootDescriptorTable(1, srvGpu(labelSrv_));
    cl_->DrawInstanced(4, 1, 0, 0);
}

}  // namespace bl
