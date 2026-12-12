#include "d3d9proxy.h"
#include "device.h"

using namespace bl;

HRESULT STDMETHODCALLTYPE Direct3D9Proxy::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IDirect3D9)) {
        *ppv = this;
        AddRef();
        return S_OK;
    }
    return real_->QueryInterface(riid, ppv);
}

ULONG STDMETHODCALLTYPE Direct3D9Proxy::Release() {
    ULONG r = real_->Release();
    if (r == 0) delete this;
    return r;
}

static const char* swapEffectName(D3DSWAPEFFECT s) {
    switch (s) {
    case D3DSWAPEFFECT_DISCARD: return "DISCARD";
    case D3DSWAPEFFECT_FLIP: return "FLIP";
    case D3DSWAPEFFECT_COPY: return "COPY";
    case D3DSWAPEFFECT_OVERLAY: return "OVERLAY";
    case D3DSWAPEFFECT_FLIPEX: return "FLIPEX";
    default: return "?";
    }
}

HRESULT STDMETHODCALLTYPE Direct3D9Proxy::CreateDevice(UINT a, D3DDEVTYPE t, HWND focus, DWORD flags,
                                                       D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    D3DADAPTER_IDENTIFIER9 id{};
    real_->GetAdapterIdentifier(a, 0, &id);
    log("CreateDevice adapter=%u '%s' type=%d flags=0x%08lX", a, id.Description, (int)t, flags);
    if (pp) {
        log("  present: %ux%u fmt=%d count=%u windowed=%d swap=%s autoDS=%d dsfmt=%d interval=0x%X flags=0x%lX ms=%d",
            pp->BackBufferWidth, pp->BackBufferHeight, (int)pp->BackBufferFormat, pp->BackBufferCount,
            pp->Windowed, swapEffectName(pp->SwapEffect), pp->EnableAutoDepthStencil,
            (int)pp->AutoDepthStencilFormat, pp->PresentationInterval, pp->Flags, (int)pp->MultiSampleType);
    }
    IDirect3DDevice9* realDev = nullptr;
    HRESULT hr = real_->CreateDevice(a, t, focus, flags, pp, &realDev);
    log("  -> hr=0x%08lX device=%p", hr, (void*)realDev);
    if (FAILED(hr) || !realDev) {
        if (out) *out = nullptr;
        logFlush();
        return hr;
    }
    if (config().mute >= 0) setProcessMute(config().mute != 0);
    *out = new DeviceProxy(realDev, this, pp, flags, focus);
    logFlush();
    return hr;
}
