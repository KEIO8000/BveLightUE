// Direct3D 12 set-up shared by the renderer and the rain on the glass: see d3dutil.h.
#include "d3dutil.h"

#include "shaders.h"
// the text the glass shader shares with the CPU, as a string for the shader's `#include` (written by
// wiper-header.ps1, which build.ps1 and build-glasswarp.ps1 call)
#include "glasswiper_hlsl.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cfloat>
#include <cstring>

namespace bl {

namespace {

// The files a shader may `#include`, in the order they are matched: name, text, length without the final zero.
struct IncludeFile {
    const char* name;
    const char* text;
    UINT bytes;
};
const IncludeFile kIncludeFiles[] = {
    {kHlslFullscreenName, kHlslFullscreen, (UINT)(sizeof kHlslFullscreen - 1)},
    {kHlslGlassWiperName, kHlslGlassWiper, (UINT)(sizeof kHlslGlassWiper - 1)},
    {kHlslGlassCbName, kHlslGlassCb, (UINT)(sizeof kHlslGlassCb - 1)},
};

class ShaderIncludes final : public ID3DInclude {
public:
    HRESULT STDMETHODCALLTYPE Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override {
        for (const IncludeFile& f : kIncludeFiles) {
            if (name && strcmp(name, f.name) == 0) {
                *data = f.text;
                *bytes = f.bytes;
                return S_OK;
            }
        }
        return E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE Close(LPCVOID) override { return S_OK; }
};

}  // namespace

D3D12_HEAP_PROPERTIES heapProps(D3D12_HEAP_TYPE t) {
    D3D12_HEAP_PROPERTIES p{};
    p.Type = t;
    return p;
}

D3D12_RESOURCE_DESC bufferDesc(uint64_t bytes) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes ? ((bytes + 3) & ~uint64_t(3)) : 16;  // whole 32-bit words: buffers are also read as raw SRVs
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return d;
}

D3D12_RESOURCE_DESC tex2DDesc(DXGI_FORMAT fmt, UINT w, UINT h, UINT mips, D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = 1;
    d.MipLevels = (UINT16)mips;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.Flags = flags;
    return d;
}

TexelInfo texelInfo(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return {16, "RGBA32F"};
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return {8, "RGBA16F"};
    case DXGI_FORMAT_B8G8R8A8_UNORM: return {4, "BGRA8"};
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return {4, "BGRA8 sRGB"};
    case DXGI_FORMAT_R8G8B8A8_UNORM: return {4, "RGBA8"};
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return {4, "RGBA8 sRGB"};
    case DXGI_FORMAT_R32_FLOAT: return {4, "R32F"};
    case DXGI_FORMAT_R16G16_FLOAT: return {4, "RG16F"};
    case DXGI_FORMAT_R8_UINT: return {1, "R8 uint"};
    default: return {0, "?"};
    }
}

void transition(ID3D12GraphicsCommandList* cl, ID3D12Resource* res, uint32_t& state, D3D12_RESOURCE_STATES to) {
    if (state == (uint32_t)to) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = (D3D12_RESOURCE_STATES)state;
    b.Transition.StateAfter = to;
    cl->ResourceBarrier(1, &b);
    state = (uint32_t)to;
}

bool compileShader(const char* src, const char* what, const char* entry, const char* target, ComPtr<ID3DBlob>& out) {
    ShaderIncludes includes;
    ComPtr<ID3DBlob> err;
    const HRESULT hr = D3DCompile(src, strlen(src), what, nullptr, &includes, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                  &out, &err);
    if (FAILED(hr)) log("r12: %s shader %s failed: %s", what, entry, err ? (const char*)err->GetBufferPointer() : "?");
    return SUCCEEDED(hr);
}

bool createRootSig(ID3D12Device* dev, const D3D12_ROOT_SIGNATURE_DESC& desc, const char* what, ComPtr<ID3D12RootSignature>& out) {
    ComPtr<ID3DBlob> blob, err;
    HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err);
    if (SUCCEEDED(hr)) hr = dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&out));
    if (FAILED(hr)) {
        log("r12: %s root signature failed 0x%08lX %s", what, (unsigned long)hr, err ? (const char*)err->GetBufferPointer() : "");
        out.Reset();
    }
    return SUCCEEDED(hr);
}

D3D12_STATIC_SAMPLER_DESC fsSamplerClamp(UINT reg) {
    D3D12_STATIC_SAMPLER_DESC s{};
    s.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.MaxLOD = FLT_MAX;
    s.ShaderRegister = reg;
    s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    return s;
}

D3D12_STATIC_SAMPLER_DESC fsSamplerRepeat(UINT reg) {
    D3D12_STATIC_SAMPLER_DESC s = fsSamplerClamp(reg);
    s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    return s;
}

D3D12_STATIC_SAMPLER_DESC fsSamplerAnisotropic(UINT reg, UINT maxAnisotropy) {
    D3D12_STATIC_SAMPLER_DESC s = fsSamplerRepeat(reg);
    s.Filter = D3D12_FILTER_ANISOTROPIC;
    s.MaxAnisotropy = std::clamp<UINT>(maxAnisotropy, D3D12_MIN_MAXANISOTROPY, D3D12_MAX_MAXANISOTROPY);  // (the range Direct3D takes)
    return s;
}

bool fullscreenRootSig(ID3D12Device* dev, std::initializer_list<FsParam> params, std::initializer_list<D3D12_STATIC_SAMPLER_DESC> samplers,
                       const char* what, ComPtr<ID3D12RootSignature>& out) {
    constexpr size_t kMax = 8;
    D3D12_DESCRIPTOR_RANGE ranges[kMax]{};
    D3D12_ROOT_PARAMETER p[kMax]{};
    if (params.size() > kMax) return false;
    UINT n = 0;
    for (const FsParam& f : params) {
        D3D12_ROOT_PARAMETER& q = p[n];
        q.ShaderVisibility = f.visibility;
        switch (f.kind) {
        case FsParam::Srv:
            ranges[n] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, f.reg, 0, 0};
            q.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            q.DescriptorTable = {1, &ranges[n]};
            break;
        case FsParam::Constants:
            q.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            q.Constants = {f.reg, 0, f.count};
            break;
        case FsParam::Cbv:
            q.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            q.Descriptor.ShaderRegister = f.reg;
            break;
        case FsParam::RootSrv:
            q.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            q.Descriptor.ShaderRegister = f.reg;
            break;
        }
        ++n;
    }
    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = n;
    rsd.pParameters = p;
    rsd.NumStaticSamplers = (UINT)samplers.size();
    rsd.pStaticSamplers = samplers.size() ? samplers.begin() : nullptr;
    return createRootSig(dev, rsd, what, out);
}

bool fullscreenPso(ID3D12Device* dev, ID3D12RootSignature* rs, D3D12_SHADER_BYTECODE vs, D3D12_SHADER_BYTECODE ps, UINT rtCount,
                   const DXGI_FORMAT* formats, const D3D12_RENDER_TARGET_BLEND_DESC* blend, ComPtr<ID3D12PipelineState>& out) {
    if (!rs || rtCount == 0 || rtCount > D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT) return false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.pRootSignature = rs;
    d.VS = vs;
    d.PS = ps;
    for (UINT i = 0; i < rtCount; ++i) {
        if (blend) {
            d.BlendState.RenderTarget[i] = *blend;
        } else {
            d.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        }
        d.RTVFormats[i] = formats[i];
    }
    d.SampleMask = UINT_MAX;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = rtCount;
    d.SampleDesc.Count = 1;
    return SUCCEEDED(dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&out)));
}

void beginFullscreen(ID3D12GraphicsCommandList* cl, ID3D12RootSignature* rs, ID3D12PipelineState* pso, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                     UINT rtCount, UINT w, UINT h, D3D12_PRIMITIVE_TOPOLOGY topology) {
    const D3D12_VIEWPORT vp{0, 0, (float)w, (float)h, 0, 1};
    const D3D12_RECT sc{0, 0, (LONG)w, (LONG)h};
    cl->OMSetRenderTargets(rtCount, &rtv, rtCount > 1 ? TRUE : FALSE, nullptr);
    cl->RSSetViewports(1, &vp);
    cl->RSSetScissorRects(1, &sc);
    cl->IASetPrimitiveTopology(topology);
    if (rs) cl->SetGraphicsRootSignature(rs);
    cl->SetPipelineState(pso);
}

}  // namespace bl
