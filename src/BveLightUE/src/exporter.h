// Writes the 3D scene of one recorded frame as glTF 2.0 (scene.gltf + scene.bin + textures/*.png),
// as scene.blscene in BVE's own coordinates (blformat.h; the Unreal Engine application's run-time
// loader reads it, -BlScene=<path>), and scene_info.json (camera, sun, fog) for the UE5 setup script.
#pragma once
#include "recorder.h"

#include <string>
#include <vector>

namespace bl {

struct ExportStats {
    uint32_t draws = 0;      // scene draws exported as nodes
    uint32_t skipped = 0;    // scene draws that could not be exported
    uint32_t meshes = 0;     // unique meshes
    uint32_t materials = 0;
    uint32_t textures = 0;
    uint64_t binBytes = 0;
    double seconds = 0;
};

// `layouts` resolves PipeKey::layout. `dev` is the real D3D9 device (used to read textures).
bool exportGltf(const FrameRecord& rec, const std::vector<VertexLayout>& layouts, IDirect3DDevice9* dev,
                const std::wstring& outDir, ExportStats* stats);

}  // namespace bl
