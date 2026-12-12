// Direct3D 12 set-up shared by the renderer (renderer12.cpp), the GPU half of the rain on the glass
// (glassgpu.cpp) and that half's offline test (test/glasswarp.cpp): resource descriptions, the run-time shader
// compiler with its three `#include` texts (fullscreen.hlsl, glasswiper.hlsl, glasscb.hlsl), and the root
// signature, pipeline and target set-up of a full-screen pass.
#pragma once

#include "common.h"

#include <d3d12.h>
#include <d3dcommon.h>
#include <wrl/client.h>

#include <cstdint>
#include <initializer_list>

namespace bl {

using Microsoft::WRL::ComPtr;

D3D12_HEAP_PROPERTIES heapProps(D3D12_HEAP_TYPE t);
D3D12_RESOURCE_DESC bufferDesc(uint64_t bytes);
D3D12_RESOURCE_DESC tex2DDesc(DXGI_FORMAT fmt, UINT w, UINT h, UINT mips, D3D12_RESOURCE_FLAGS flags);
inline D3D12_SHADER_BYTECODE bytecode(ID3DBlob* b) { return {b->GetBufferPointer(), b->GetBufferSize()}; }
// The bytes of one texel of a format and its short name for the log - of the formats whose texels the code
// copies or counts (the rain on the glass and its offline test); any other: 0 bytes, "?".
struct TexelInfo {
    size_t bytes;
    const char* name;
};
TexelInfo texelInfo(DXGI_FORMAT f);

// Memory for one frame's uploads: the buffer, the place in it, where it is mapped, and its address on the
// card. ptr null: none was to be had.
struct UploadSpan {
    ID3D12Resource* res = nullptr;
    uint64_t offset = 0;
    uint8_t* ptr = nullptr;
    uint64_t va = 0;
};

// A transition of all of a resource, when its state is another; `state` is the caller's record of it.
void transition(ID3D12GraphicsCommandList* cl, ID3D12Resource* res, uint32_t& state, D3D12_RESOURCE_STATES to);

// A run-time shader (shader model 5.0, d3dcompiler_47, optimised) from the texts of shaders.h. `#include`
// serves "fullscreen.hlsl", the shared full-screen vertex shader, "glasswiper.hlsl", the text the glass
// shader shares with the CPU (src/glasswiper.hlsl), and "glasscb.hlsl", the table of the glass shader's
// constants (src/glasscb.hlsl); nothing else can be included. `what` names the shader in the log.
bool compileShader(const char* src, const char* what, const char* entry, const char* target, ComPtr<ID3DBlob>& out);

bool createRootSig(ID3D12Device* dev, const D3D12_ROOT_SIGNATURE_DESC& desc, const char* what, ComPtr<ID3D12RootSignature>& out);

// Root parameters of a full-screen root signature, in order: a table of one SRV t<reg>, `count` 32-bit
// constants at b<reg>, a root constant buffer view b<reg>, or a buffer by its address (a structured buffer).
struct FsParam {
    enum Kind { Srv, Constants, Cbv, RootSrv } kind;
    UINT reg;
    UINT count;  // Constants only
    D3D12_SHADER_VISIBILITY visibility;
};
inline FsParam fsSrv(UINT reg) { return {FsParam::Srv, reg, 0, D3D12_SHADER_VISIBILITY_PIXEL}; }
inline FsParam fsConstants(UINT reg, UINT count, D3D12_SHADER_VISIBILITY v = D3D12_SHADER_VISIBILITY_PIXEL) {
    return {FsParam::Constants, reg, count, v};
}
inline FsParam fsCbv(UINT reg, D3D12_SHADER_VISIBILITY v = D3D12_SHADER_VISIBILITY_PIXEL) { return {FsParam::Cbv, reg, 0, v}; }
inline FsParam fsRootSrv(UINT reg, D3D12_SHADER_VISIBILITY v) { return {FsParam::RootSrv, reg, 0, v}; }
// Static samplers of the pixel shader at s<reg>: linear between texels with the nearest level, clamped;
// linear between texels and levels, repeating; anisotropic (linear between the levels), repeating.
D3D12_STATIC_SAMPLER_DESC fsSamplerClamp(UINT reg);
D3D12_STATIC_SAMPLER_DESC fsSamplerRepeat(UINT reg);
D3D12_STATIC_SAMPLER_DESC fsSamplerAnisotropic(UINT reg, UINT maxAnisotropy);
bool fullscreenRootSig(ID3D12Device* dev, std::initializer_list<FsParam> params, std::initializer_list<D3D12_STATIC_SAMPLER_DESC> samplers,
                       const char* what, ComPtr<ID3D12RootSignature>& out);
// A full-screen triangle (or a strip's triangles): no vertex input, no depth, no culling, one sample.
// blend: nullptr = opaque (every target written as it comes out).
bool fullscreenPso(ID3D12Device* dev, ID3D12RootSignature* rs, D3D12_SHADER_BYTECODE vs, D3D12_SHADER_BYTECODE ps, UINT rtCount,
                   const DXGI_FORMAT* formats, const D3D12_RENDER_TARGET_BLEND_DESC* blend, ComPtr<ID3D12PipelineState>& out);
// Target(s) (consecutive views from rtv), viewport and scissor of w x h, topology, root signature (nullptr:
// the current one stays, with its bindings) and pipeline of a full-screen pass.
void beginFullscreen(ID3D12GraphicsCommandList* cl, ID3D12RootSignature* rs, ID3D12PipelineState* pso, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                     UINT rtCount, UINT w, UINT h, D3D12_PRIMITIVE_TOPOLOGY topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

}  // namespace bl
