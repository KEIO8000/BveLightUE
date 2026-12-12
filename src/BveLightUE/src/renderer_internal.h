// Direct3D 12 renderer: what more than one of its files (renderer12.cpp, renderer_*.cpp) uses, inside the renderer only.
#pragma once
#include "renderer12.h"

namespace bl {

struct FormatInfo {
    DXGI_FORMAT dxgi = DXGI_FORMAT_UNKNOWN;
    bool convert = false;  // converted to BGRA8 on the CPU
    UINT blockBytes = 0;   // > 0 for block-compressed formats
    UINT srcBpp = 0;       // bytes per pixel of the D3D9 format when converting
};

inline FormatInfo formatInfo(D3DFORMAT f) {
    FormatInfo i;
    switch ((DWORD)f) {
    case D3DFMT_A8R8G8B8: i.dxgi = DXGI_FORMAT_B8G8R8A8_UNORM; break;
    case D3DFMT_X8R8G8B8: i.dxgi = DXGI_FORMAT_B8G8R8X8_UNORM; break;
    case D3DFMT_DXT1: i.dxgi = DXGI_FORMAT_BC1_UNORM; i.blockBytes = 8; break;
    case D3DFMT_DXT2:
    case D3DFMT_DXT3: i.dxgi = DXGI_FORMAT_BC2_UNORM; i.blockBytes = 16; break;
    case D3DFMT_DXT4:
    case D3DFMT_DXT5: i.dxgi = DXGI_FORMAT_BC3_UNORM; i.blockBytes = 16; break;
    case D3DFMT_R8G8B8: i.convert = true; i.srcBpp = 3; break;
    case D3DFMT_R5G6B5:
    case D3DFMT_X1R5G5B5:
    case D3DFMT_A1R5G5B5:
    case D3DFMT_A4R4G4B4:
    case D3DFMT_X4R4G4B4:
    case D3DFMT_A8L8: i.convert = true; i.srcBpp = 2; break;
    case D3DFMT_A8:
    case D3DFMT_L8: i.convert = true; i.srcBpp = 1; break;
    case D3DFMT_A8B8G8R8:
    case D3DFMT_X8B8G8R8: i.convert = true; i.srcBpp = 4; break;
    default: break;
    }
    if (i.convert) i.dxgi = DXGI_FORMAT_B8G8R8A8_UNORM;
    return i;
}

inline uint32_t bgra(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return (a << 24) | (r << 16) | (g << 8) | b; }

inline void convertRow(D3DFORMAT f, const uint8_t* s, uint32_t* d, UINT w) {
    for (UINT x = 0; x < w; ++x) {
        switch ((DWORD)f) {
        case D3DFMT_R8G8B8: d[x] = bgra(s[2], s[1], s[0], 255); s += 3; break;
        case D3DFMT_R5G6B5: {
            uint16_t v = *(const uint16_t*)s; s += 2;
            uint32_t r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
            d[x] = bgra((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2), 255);
            break;
        }
        case D3DFMT_X1R5G5B5:
        case D3DFMT_A1R5G5B5: {
            uint16_t v = *(const uint16_t*)s; s += 2;
            uint32_t r = (v >> 10) & 31, g = (v >> 5) & 31, b = v & 31;
            uint32_t a = (f == D3DFMT_X1R5G5B5 || (v & 0x8000)) ? 255 : 0;
            d[x] = bgra((r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2), a);
            break;
        }
        case D3DFMT_A4R4G4B4:
        case D3DFMT_X4R4G4B4: {
            uint16_t v = *(const uint16_t*)s; s += 2;
            uint32_t a = (f == D3DFMT_X4R4G4B4) ? 15 : (v >> 12) & 15;
            uint32_t r = (v >> 8) & 15, g = (v >> 4) & 15, b = v & 15;
            d[x] = bgra(r * 17, g * 17, b * 17, a * 17);
            break;
        }
        case D3DFMT_A8L8: d[x] = bgra(s[0], s[0], s[0], s[1]); s += 2; break;
        case D3DFMT_A8: d[x] = bgra(0, 0, 0, s[0]); s += 1; break;
        case D3DFMT_L8: d[x] = bgra(s[0], s[0], s[0], 255); s += 1; break;
        case D3DFMT_A8B8G8R8: d[x] = bgra(s[0], s[1], s[2], s[3]); s += 4; break;
        case D3DFMT_X8B8G8R8: d[x] = bgra(s[0], s[1], s[2], 255); s += 4; break;
        default: d[x] = 0xffffffff; break;
        }
    }
}

// The view of one of the application's depth pictures (R32_FLOAT): a 2D texture of one level
inline D3D12_SHADER_RESOURCE_VIEW_DESC ueDepthSrvDesc() {
    D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_R32_FLOAT;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sd.Texture2D.MipLevels = 1;
    return sd;
}

inline constexpr DXGI_FORMAT kHdrFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

}  // namespace bl
