// DeviceProxy's aids for tests and development: pictures saved as BMP, the comparison of the Direct3D 9 and
// Direct3D 12 pictures of one frame ([Render] CompareKey, [Test] AutoCompareFrame) and the scene export as glTF
// ([Export] Key, [Test] AutoExportFrame). Present calls them; beginNextFrame decides when.
#include "device.h"
#include "exporter.h"

#include <algorithm>

using namespace bl;

void writeBmp(const std::wstring& path, const std::vector<uint32_t>& px, UINT w, UINT h) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return;
    UINT rowBytes = (w * 3 + 3) & ~3u;
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof fh + sizeof ih;
    fh.bfSize = fh.bfOffBits + rowBytes * h;
    ih.biSize = sizeof ih;
    ih.biWidth = (LONG)w;
    ih.biHeight = (LONG)h;
    ih.biPlanes = 1;
    ih.biBitCount = 24;
    fwrite(&fh, sizeof fh, 1, f);
    fwrite(&ih, sizeof ih, 1, f);
    std::vector<uint8_t> row(rowBytes);
    for (UINT y = 0; y < h; ++y) {
        const uint32_t* s = px.data() + (size_t)(h - 1 - y) * w;
        for (UINT x = 0; x < w; ++x) {
            row[x * 3] = (uint8_t)(s[x] & 255);
            row[x * 3 + 1] = (uint8_t)((s[x] >> 8) & 255);
            row[x * 3 + 2] = (uint8_t)((s[x] >> 16) & 255);
        }
        fwrite(row.data(), 1, rowBytes, f);
    }
    fclose(f);
}

// ---------------- comparison of the two renderers ----------------
bool DeviceProxy::captureD3D9(std::vector<uint32_t>& out, UINT& w, UINT& h) {
    mirror::InternalScope internal;
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(real_->GetRenderTarget(0, &rt)) || !rt) return false;
    D3DSURFACE_DESC d{};
    rt->GetDesc(&d);
    bool ok = false;
    IDirect3DSurface9* sys = nullptr;
    if ((d.Format == D3DFMT_X8R8G8B8 || d.Format == D3DFMT_A8R8G8B8) &&
        SUCCEEDED(real_->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr)) && sys) {
        D3DLOCKED_RECT lr{};
        if (SUCCEEDED(real_->GetRenderTargetData(rt, sys)) && SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            w = d.Width;
            h = d.Height;
            out.resize((size_t)w * h);
            for (UINT y = 0; y < h; ++y) memcpy(out.data() + (size_t)y * w, (const uint8_t*)lr.pBits + (size_t)y * lr.Pitch, (size_t)w * 4);
            sys->UnlockRect();
            ok = true;
        }
        sys->Release();
    }
    rt->Release();
    return ok;
}

// Writes the 3D scene of the recorded frame as glTF for the UE5 experiment (exporter.cpp).
void DeviceProxy::runExport() {
    ++exportIndex_;
    wchar_t name[32];
    swprintf(name, 32, L"_%03d", exportIndex_);
    std::wstring base = config().writeDir + L"BveLightUEExport";
    CreateDirectoryW(base.c_str(), nullptr);
    std::wstring dir = base + L"\\" + config().runTag + name;
    ExportStats st;
    bool ok = exportGltf(rec_, renderer_->layouts(), real_, dir, &st);
    log("EXPORT #%d %s: draws=%u skipped=%u meshes=%u materials=%u textures=%u bin=%.1fMB time=%.2fs -> %s", exportIndex_,
        ok ? "ok" : "FAILED", st.draws, st.skipped, st.meshes, st.materials, st.textures, st.binBytes / 1048576.0, st.seconds,
        narrow(dir).c_str());
    logFlush();
}

void DeviceProxy::runCompare() {
    ++compareIndex_;
    std::vector<uint32_t> a, b;
    UINT w = 0, h = 0;
    bool got9 = captureD3D9(a, w, h);
    renderer_->render(rec_, &b, false);  // without shadows: this checks the Direct3D 9 look
    wchar_t num[32];
    swprintf(num, 32, L"_cmp%03d", compareIndex_);
    std::wstring base = config().logDir + L"BveLightUE_" + config().runTag + num;
    UINT w12 = renderer_->width(), h12 = renderer_->height();
    if (!b.empty()) writeBmp(base + L"_d3d12.bmp", b, w12, h12);
    if (got9) writeBmp(base + L"_d3d9.bmp", a, w, h);
    if (!got9 || b.empty() || w != w12 || h != h12) {
        log("COMPARE #%d incomplete: d3d9=%d (%ux%u) d3d12=%d (%ux%u)", compareIndex_, got9 ? 1 : 0, w, h, b.empty() ? 0 : 1, w12, h12);
        logFlush();
        return;
    }
    std::vector<uint32_t> diff(a.size());
    uint64_t sum = 0, over2 = 0, over8 = 0, over32 = 0;
    uint32_t maxd = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        uint32_t m = 0, px = 0xff000000;
        for (int c = 0; c < 3; ++c) {
            int d = (int)((a[i] >> (c * 8)) & 255) - (int)((b[i] >> (c * 8)) & 255);
            uint32_t ad = (uint32_t)(d < 0 ? -d : d);
            sum += ad;
            m = std::max(m, ad);
            px |= std::min<uint32_t>(ad * 8, 255) << (c * 8);
        }
        diff[i] = px;
        maxd = std::max(maxd, m);
        if (m > 2) ++over2;
        if (m > 8) ++over8;
        if (m > 32) ++over32;
    }
    writeBmp(base + L"_diff.bmp", diff, w, h);
    double n = (double)a.size();
    log("COMPARE #%d %ux%u cmds=%zu: meanAbs=%.4f max=%u | pixels differing >2: %.3f%%  >8: %.3f%%  >32: %.3f%% | r12 skipped=%u uploads=%u",
        compareIndex_, w, h, rec_.cmds.size(), sum / (n * 3.0), maxd, 100.0 * over2 / n, 100.0 * over8 / n,
        100.0 * over32 / n, renderer_->lastSkipped, renderer_->lastUploads);
    logFlush();
}
