// The graphics adapters of this PC (gpuadapter.h).
#include "gpuadapter.h"

#include <algorithm>

using Microsoft::WRL::ComPtr;

namespace bl {

GpuAdapterList listGpuAdapters(IDXGIFactory1* factory) {
    GpuAdapterList out;
    if (!factory) return out;
    // DXGI's own order first: the ordinal of identical cards is counted in it. Each walk ends at the first failure:
    // DXGI_ERROR_NOT_FOUND past the last adapter, and any other one as well (it would come again for every index).
    ComPtr<IDXGIAdapter1> a;
    for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, a.ReleaseAndGetAddressOf())) && a; ++i) {
        GpuAdapter g;
        g.adapter = a;
        if (FAILED(a->GetDesc1(&g.desc))) continue;
        wchar_t ids[24];
        swprintf(ids, 24, L" [%04X:%04X]", g.desc.VendorId, g.desc.DeviceId);
        g.id = std::wstring(g.desc.Description) + ids;
        int same = 0;
        for (const GpuAdapter& o : out.items)
            if (o.desc.VendorId == g.desc.VendorId && o.desc.DeviceId == g.desc.DeviceId && wcscmp(o.desc.Description, g.desc.Description) == 0) ++same;
        if (same) g.id += L" #" + std::to_wstring(same + 1);
        out.items.push_back(std::move(g));
    }
    // then the order of the automatic choice
    std::vector<uint64_t> preferred;
    ComPtr<IDXGIFactory6> f6;
    if (SUCCEEDED(factory->QueryInterface(IID_PPV_ARGS(&f6))) && f6) {
        for (UINT i = 0; SUCCEEDED(f6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(a.ReleaseAndGetAddressOf()))) && a; ++i) {
            DXGI_ADAPTER_DESC1 d{};
            if (SUCCEEDED(a->GetDesc1(&d))) preferred.push_back(luidValue(d.AdapterLuid));
        }
        out.byPreference = true;
    }
    auto rank = [&](const GpuAdapter& g) {
        const auto it = std::find(preferred.begin(), preferred.end(), luidValue(g.desc.AdapterLuid));
        return it == preferred.end() ? preferred.size() : (size_t)(it - preferred.begin());
    };
    std::stable_sort(out.items.begin(), out.items.end(), [&](const GpuAdapter& x, const GpuAdapter& y) {
        if (x.software() != y.software()) return y.software();
        if (out.byPreference) return rank(x) < rank(y);
        return x.desc.DedicatedVideoMemory > y.desc.DedicatedVideoMemory;
    });
    return out;
}

// How the Unreal application (UE 5.8) chooses its adapter:
// - No command-line switch names a LUID. The adapters are counted in the order of -gpupreference= (2 = high
//   performance, the default; 1 = minimum power; 0 = IDXGIFactory1::EnumAdapters' order, also used where there is
//   no IDXGIFactory6), every adapter counted. -graphicsadapter=N (or r.GraphicsAdapter = N) takes the adapter
//   counted N, if it makes a Direct3D 12 device. Without it, a vendor asked for with -preferNvidia / -preferAMD /
//   -preferIntel, else the discrete adapter with the most dedicated video memory: not always DXGI's
//   high-performance adapter, which this DLL takes - so the two could part.
// So the application is started with -gpupreference=2 -graphicsadapter=<this number> (uelink.cpp launch), ahead
// of [UE] Args: the first occurrence of a switch on the command line counts, so the user's own
// -gpupreference= / -graphicsadapter= in [UE] Args do not count then (the DLL says so in its log). The number is always one of the high-performance
// order, here and in the application's answer: Windows' graphics settings per program can change the order a
// program is given; the application compares its device's LUID with the one in the shared block and, when they
// differ, answers with its own number for that LUID counted the same way, whatever preference it was started with
// (blformat.h, Control::appAdapterIndex; BveLink.cpp EngineAdapterIndex) - the DLL starts it again with that
// number after -gpupreference=2.
int engineAdapterIndex(LUID luid) {
    ComPtr<IDXGIFactory1> f;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&f)))) return -1;
    ComPtr<IDXGIFactory6> f6;
    f.As(&f6);
    const uint64_t want = luidValue(luid);
    ComPtr<IDXGIAdapter1> a;
    for (UINT i = 0;; ++i) {
        const HRESULT hr = f6 ? f6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(a.ReleaseAndGetAddressOf()))
                              : f->EnumAdapters1(i, a.ReleaseAndGetAddressOf());
        if (FAILED(hr) || !a) return -1;  // DXGI_ERROR_NOT_FOUND past the last adapter; any other failure ends the walk as well
        DXGI_ADAPTER_DESC1 d{};
        if (SUCCEEDED(a->GetDesc1(&d)) && luidValue(d.AdapterLuid) == want) return (int)i;
    }
}

}  // namespace bl

// For the settings window (BveLightUESettings.dll, P/Invoke by module name: it runs inside BVE, where this
// DLL is loaded): the hardware adapters, in the order of the automatic choice (the first is what "auto"
// takes), one line each: "<id>\t<dedicated video memory in MB>\n", id as [Render] Adapter names it. From
// the same code as the choice itself, so the names always match. Returns the text's length (buf gets at
// most size - 1 characters and a 0): call again with a larger buffer when it did not fit.
extern "C" __declspec(dllexport) int WINAPI BveLightUE_Adapters(wchar_t* buf, int size) {
    std::wstring text;
    ComPtr<IDXGIFactory1> f;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&f)))) {
        for (const bl::GpuAdapter& a : bl::listGpuAdapters(f.Get()).items) {
            if (a.software()) continue;
            text += a.id + L"\t" + std::to_wstring(a.desc.DedicatedVideoMemory / (1024 * 1024)) + L"\n";
        }
    }
    if (buf && size > 0) {
        const size_t n = std::min(text.size(), (size_t)size - 1);
        if (n) wmemcpy(buf, text.c_str(), n);
        buf[n] = 0;
    }
    return (int)text.size();
}
