// The graphics adapters (GPUs) of this PC: which one BveLightUE draws on ([Render] Adapter), how that one is
// named in the settings file, and where the Unreal application finds the same one.
//
// Both sides must be on the same adapter: the pictures, depth and fence the Unreal application writes into
// are Direct3D 12 objects this DLL makes on its device and the application opens by name
// (OpenSharedHandleByName, BveLink.cpp), which works only on a device of the same adapter. Before
// 2026-12-11 nothing told the application which one (review 2026-12-11, dll.md M3): with two graphics cards
// it could take the other, and the DLL only saw "hung" and gave up after three starts.
#pragma once
#include "common.h"

#include <dxgi1_6.h>
#include <wrl/client.h>

#include <vector>

namespace bl {

struct GpuAdapter {
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 desc{};
    // The adapter's name in [Render] Adapter: "<description> [VVVV:DDDD]" (PCI vendor and device id), and
    // " #2", " #3" ... for the second and further card of the same kind, counted in DXGI's own order. Not
    // the place in a list (it changes when a card is added or the preference changes) nor the LUID (new at
    // every start of Windows).
    std::wstring id;
    bool software() const { return (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0; }
};

struct GpuAdapterList {
    // Every adapter, in the order of the automatic choice: IDXGIFactory6's high-performance order where
    // Windows has it (Windows 10 1803 and later); without it the hardware adapters by their dedicated video
    // memory, most first. Software adapters (Microsoft Basic Render Driver) come last; the automatic choice
    // and the settings window leave them out.
    std::vector<GpuAdapter> items;
    bool byPreference = false;  // true: the order is IDXGIFactory6's high-performance order
};
GpuAdapterList listGpuAdapters(IDXGIFactory1* factory);

// One number for a LUID (LowPart in the low 32 bits, HighPart in the high ones), as blformat.h's Control
// carries it to the application, which builds it the same way.
inline uint64_t luidValue(const LUID& l) { return (uint64_t)l.LowPart | ((uint64_t)(uint32_t)l.HighPart << 32); }

// The value of the Unreal application's -graphicsadapter= that puts it on the adapter with this LUID under
// -gpupreference=2, or -1 when DXGI does not list it. See gpuadapter.cpp for how the engine reads the switches.
int engineAdapterIndex(LUID luid);

}  // namespace bl
