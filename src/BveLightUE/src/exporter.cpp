// glTF 2.0 export of one recorded frame (see exporter.h).
//
// Coordinates: BVE / Direct3D 9 is left-handed (x right, y up, z forward). glTF is right-handed
// with y up, so z is negated: p' = p S with S = diag(1, 1, -1). A world matrix W (row vectors)
// becomes W' = S W S. Scene and camera are mirrored together, so the rendered image - and the
// on-screen winding of every triangle - stays the same: BVE's front faces stay clockwise on
// screen, while glTF front faces are counter-clockwise. Each triangle's index order is therefore
// reversed. glTF stores column-major matrices for column vectors, which is the same element order
// as a row-major matrix for row vectors.
#include "exporter.h"
#include "blformat.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <utility>

namespace bl {
namespace {

// ---------------- small helpers ----------------
bool isIdentity16(const float* m) {
    for (int i = 0; i < 16; ++i)
        if (std::fabs(m[i] - ((i % 5 == 0) ? 1.0f : 0.0f)) > 1e-6f) return false;
    return true;
}
bool isOrtho16(const float* p) { return std::fabs(p[11]) < 1e-6f && std::fabs(p[15] - 1.0f) < 1e-6f; }
bool sameMatrix(const float* a, const float* b) {
    for (int i = 0; i < 16; ++i)
        if (std::fabs(a[i] - b[i]) > 1e-5f * std::max(1.0f, std::fabs(a[i]))) return false;
    return true;
}

// Near and far plane of a Direct3D perspective projection (p[10] = f / (f - n), p[14] = -n p[10]).
// `fallback` where the matrix does not give the plane; the far plane is computed from the near plane `zn`.
float projNear(const float* p, float fallback) { return std::fabs(p[10]) > 1e-9f ? -p[14] / p[10] : fallback; }
float projFar(const float* p, float zn, float fallback) {
    return std::fabs(p[10] - 1.0f) > 1e-9f ? zn * p[10] / (p[10] - 1.0f) : fallback;
}

// The RGB of a D3DCOLOR as floats 0..1.
void colorToFloat3(D3DCOLOR c, float* rgb) {
    rgb[0] = ((c >> 16) & 255) / 255.0f;
    rgb[1] = ((c >> 8) & 255) / 255.0f;
    rgb[2] = (c & 255) / 255.0f;
}

// W' = S W S with S = diag(1,1,-1,1): negate the elements where exactly one index is the z row/column.
void toGltfMatrix(const float* w, float* out) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out[r * 4 + c] = ((r == 2) != (c == 2)) ? -w[r * 4 + c] : w[r * 4 + c];
}

// inverse of an affine row-vector matrix (last column 0,0,0,1)
bool invertAffine(const float* m, float* out) {
    float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
    float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
    float det = a * A + b * B + c * C;
    if (std::fabs(det) < 1e-20f) return false;
    float inv = 1.0f / det;
    float r[9] = {A * inv, -(b * i - c * h) * inv, (b * f - c * e) * inv,
                  B * inv, (a * i - c * g) * inv, -(a * f - c * d) * inv,
                  C * inv, -(a * h - b * g) * inv, (a * e - b * d) * inv};
    out[0] = r[0], out[1] = r[1], out[2] = r[2], out[3] = 0;
    out[4] = r[3], out[5] = r[4], out[6] = r[5], out[7] = 0;
    out[8] = r[6], out[9] = r[7], out[10] = r[8], out[11] = 0;
    float tx = m[12], ty = m[13], tz = m[14];
    out[12] = -(tx * r[0] + ty * r[3] + tz * r[6]);
    out[13] = -(tx * r[1] + ty * r[4] + tz * r[7]);
    out[14] = -(tx * r[2] + ty * r[5] + tz * r[8]);
    out[15] = 1;
    return true;
}

std::string fmt(float v) {
    if (!std::isfinite(v)) v = 0;
    char b[32];
    snprintf(b, sizeof b, "%.7g", v);
    return b;
}

std::string jsonStr(const std::string& s) {
    std::string o = "\"";
    for (unsigned char ch : s) {
        switch (ch) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (ch < 0x20) {
                char b[8];
                snprintf(b, sizeof b, "\\u%04x", ch);
                o += b;
            } else {
                o += (char)ch;
            }
        }
    }
    return o + "\"";
}

std::string arr(const float* v, int n) {
    std::string s = "[";
    for (int i = 0; i < n; ++i) s += (i ? "," : "") + fmt(v[i]);
    return s + "]";
}

std::wstring baseName(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    std::wstring n = p == std::wstring::npos ? path : path.substr(p + 1);
    size_t dot = n.find_last_of(L'.');
    return dot == std::wstring::npos ? n : n.substr(0, dot);
}

// ASCII-only file name part (glTF URIs must otherwise be percent-encoded)
std::wstring safeName(const std::wstring& n) {
    std::wstring o;
    for (wchar_t c : n) o += (c < 128 && (iswalnum(c) || c == L'-' || c == L'_')) ? c : L'_';
    if (o.size() > 40) o.resize(40);
    return o;
}

bool writeFile(const std::wstring& path, const void* data, size_t bytes) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, bytes, f) == bytes;
    fclose(f);
    return ok;
}

// ---------------- D3DX (texture read-back and PNG encoding) ----------------
using PFN_LoadSurfaceFromSurface = HRESULT(WINAPI*)(IDirect3DSurface9*, const PALETTEENTRY*, const RECT*, IDirect3DSurface9*,
                                                    const PALETTEENTRY*, const RECT*, DWORD, D3DCOLOR);
using PFN_SaveSurfaceToFileW = HRESULT(WINAPI*)(LPCWSTR, DWORD, IDirect3DSurface9*, const PALETTEENTRY*, const RECT*);
constexpr DWORD kD3DX_FILTER_NONE = 1;
constexpr DWORD kD3DXIFF_PNG = 3;

// ---------------- glTF numeric codes (OpenGL enums) ----------------
constexpr uint32_t kGlArrayBuffer = 34962;  // bufferView targets
constexpr uint32_t kGlElementArrayBuffer = 34963;
constexpr uint32_t kGlFloat = 5126;  // accessor component types
constexpr uint32_t kGlUnsignedInt = 5125;
constexpr uint32_t kGlLinear = 9729;  // sampler filters
constexpr uint32_t kGlLinearMipmapLinear = 9987;
constexpr int kGlMirroredRepeat = 33648;  // sampler wrap modes
constexpr int kGlClampToEdge = 33071;
constexpr int kGlRepeat = 10497;

enum AlphaClass { ALPHA_OPAQUE, ALPHA_MASK, ALPHA_BLEND };

struct TexOut {
    std::string uri;
    std::string source;  // original file (UTF-8)
    std::wstring sourceW;
    AlphaClass alpha = ALPHA_OPAQUE;
    bool ok = false;
    // for the .blscene file: all mip levels as BGRA8
    uint32_t width = 0, height = 0, mips = 0;
    std::vector<uint8_t> pixels;
};

// Alpha class of a material: its texture's class (opaque without a usable texture), translucent when the
// diffuse alpha is below 0.999, masked instead of translucent when blending is off. The glTF and the
// .blscene writer differ in what counts as a usable texture and pass the alpha clamped or as recorded.
AlphaClass materialAlpha(const TexOut* usableTex, float alpha, uint8_t blend) {
    AlphaClass ac = usableTex ? usableTex->alpha : ALPHA_OPAQUE;
    if (alpha < 0.999f) ac = ALPHA_BLEND;
    if (!blend && ac == ALPHA_BLEND) ac = ALPHA_MASK;
    return ac;
}

// Appends one record to a .blscene byte stream.
struct BlWriter {
    std::vector<uint8_t> out;
    size_t recStart = 0;
    void begin(uint32_t type) {
        blf::RecordHeader h{type, 0};
        recStart = out.size();
        put(&h, sizeof h);
    }
    void put(const void* p, size_t n) { out.insert(out.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
    void pad() {
        while (out.size() % 4) out.push_back(0);
    }
    void name(const std::string& s) {
        put(s.data(), s.size());
        pad();
    }
    void end() {
        pad();
        uint32_t bytes = (uint32_t)(out.size() - recStart - sizeof(blf::RecordHeader));
        memcpy(out.data() + recStart + 4, &bytes, 4);
    }
};

// ---------------- scene building ----------------
struct MaterialKey {
    IDirect3DBaseTexture9* tex;
    float diffuse[4];
    float emissive[3];
    uint8_t lighting, blend, zwrite, cull, addrU, addrV, dstBlend, pad;
    bool operator==(const MaterialKey& o) const { return memcmp(this, &o, sizeof *this) == 0; }
};
struct MaterialKeyHash {
    size_t operator()(const MaterialKey& k) const {
        const uint8_t* p = (const uint8_t*)&k;
        size_t h = 1469598103934665603ull;
        for (size_t i = 0; i < sizeof k; ++i) h = (h ^ p[i]) * 1099511628211ull;
        return h;
    }
};

struct MeshOut {
    std::string name;
    uint32_t material;
    uint32_t posAcc, normAcc, uvAcc, idxAcc;  // UINT32_MAX = absent
    // for the .blscene file (glTF conventions: z negated, winding reversed)
    std::vector<float> pos, nrm, uv;
    std::vector<uint32_t> idx;
};

struct NodeOut {
    std::string name;
    uint32_t mesh;
    float matrix[16];
    float world[16];  // as recorded (BVE coordinates)
    uint32_t material;
    bool sky;
};

class Writer {
public:
    std::vector<uint8_t> bin;
    std::string views, accessors;
    uint32_t viewCount = 0, accCount = 0;

    // adds a buffer view + accessor; returns the accessor index
    uint32_t add(const void* data, size_t bytes, uint32_t count, const char* type, uint32_t compType, bool isIndex,
                 const float* mn = nullptr, const float* mx = nullptr, int comps = 0) {
        while (bin.size() % 4) bin.push_back(0);
        size_t off = bin.size();
        bin.insert(bin.end(), (const uint8_t*)data, (const uint8_t*)data + bytes);
        if (viewCount) views += ",";
        char b[160];
        snprintf(b, sizeof b, "{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu,\"target\":%u}", off, bytes,
                 isIndex ? kGlElementArrayBuffer : kGlArrayBuffer);
        views += b;
        if (accCount) accessors += ",";
        snprintf(b, sizeof b, "{\"bufferView\":%u,\"componentType\":%u,\"count\":%u,\"type\":\"%s\"", viewCount, compType,
                 count, type);
        accessors += b;
        if (mn && mx) accessors += ",\"min\":" + arr(mn, comps) + ",\"max\":" + arr(mx, comps);
        accessors += "}";
        ++viewCount;
        return accCount++;
    }
};

// The results of exportGltf's camera, sun and fog stage, as the writers read them.
struct View {
    bool haveCam;
    const float* camWorld;  // the camera's world matrix (BVE coordinates); written only when haveCam
    const float* camNode;   // the same as a glTF node matrix; written only when haveCam
    float yfov, aspect, znear, zfar;
    const LightData* sun;  // the main pass's first directional light, or null
    const float* sunDir;   // direction the light travels, glTF coordinates
    const float* q;        // rotation of the glTF sun node
    D3DCOLOR clearColor;
};

// ---------------- pass classification ----------------
// BVE keeps the view matrix at identity and bakes the camera into the world matrices, so passes
// are told apart by their projection: the scenery and the sky use perspective projections reaching
// hundreds of metres or more, the cab panel one that ends about 1.6 m in front of the eye, and 2D
// overlays orthographic projections.
bool isScenePass(const FrameRecord& rec, uint32_t p) {
    const PassConstants& c = rec.passes[p].cb;
    return !isOrtho16(c.proj) && projFar(c.proj, projNear(c.proj, 0.0f), 1e9f) > 20.0f;
}

// The scene pass with the most draws; UINT32_MAX when the frame has no scene draw.
uint32_t findMainPass(const FrameRecord& rec) {
    std::vector<uint32_t> passDraws(rec.passes.size(), 0);
    for (const Cmd& c : rec.cmds)
        if (c.type == CMD_DRAW && c.pass < rec.passes.size() && isScenePass(rec, c.pass)) ++passDraws[c.pass];
    uint32_t mainPass = UINT32_MAX;
    for (uint32_t p = 0; p < passDraws.size(); ++p)
        if (passDraws[p] && (mainPass == UINT32_MAX || passDraws[p] > passDraws[mainPass])) mainPass = p;
    return mainPass;
}

// One export in progress: its inputs, and what the stages of exportGltf build from the frame - the
// textures, materials, meshes and nodes, and the glTF buffer the geometry is written to.
struct Scene {
    const FrameRecord& rec;
    const std::vector<VertexLayout>& layouts;
    IDirect3DDevice9* dev;
    const std::wstring& outDir;
    PFN_LoadSurfaceFromSurface loadSurf = nullptr;  // null when d3dx9_43.dll is not available
    PFN_SaveSurfaceToFileW saveSurf = nullptr;

    std::unordered_map<void*, std::vector<uint8_t>> bufCache;
    std::unordered_map<IDirect3DBaseTexture9*, uint32_t> texIndex;
    std::vector<TexOut> texOut;
    std::vector<MaterialKey> materials;
    Writer w;
    std::vector<MeshOut> meshes;
    std::vector<NodeOut> nodes;

    const std::vector<uint8_t>* readBuffer(IDirect3DResource9* r, bool index);
    uint32_t exportTexture(IDirect3DBaseTexture9* bt);
    void buildMeshes(const PassConstants& mainCb, ExportStats& st);
    std::string gltfJson(const View& view);
    std::vector<uint8_t> blscene(uint32_t mainPass, const View& view);
    std::string sceneInfo(const PassConstants& mainCb, const View& view, const ExportStats& st) const;
};

// ---------------- buffer read-back (cached) ----------------
const std::vector<uint8_t>* Scene::readBuffer(IDirect3DResource9* r, bool index) {
    auto it = bufCache.find(r);
    if (it != bufCache.end()) return it->second.empty() ? nullptr : &it->second;
    std::vector<uint8_t>& v = bufCache[r];
    MirrorRes* m = mirror::find(r);
    if (!m) return nullptr;
    if (m->shadow) {
        v = *m->shadow;
    } else {
        mirror::InternalScope internal;
        void* p = nullptr;
        HRESULT hr = index ? static_cast<IDirect3DIndexBuffer9*>(r)->Lock(0, 0, &p, D3DLOCK_READONLY)
                           : static_cast<IDirect3DVertexBuffer9*>(r)->Lock(0, 0, &p, D3DLOCK_READONLY);
        if (SUCCEEDED(hr) && p) {
            v.assign((const uint8_t*)p, (const uint8_t*)p + m->bytes);
            if (index) static_cast<IDirect3DIndexBuffer9*>(r)->Unlock();
            else static_cast<IDirect3DVertexBuffer9*>(r)->Unlock();
        }
    }
    return v.empty() ? nullptr : &v;
}

// ---------------- texture export ----------------
// Writes the texture once as textures/tNNNN_<name>.png and keeps every mip level for the .blscene
// file; returns its image index.
uint32_t Scene::exportTexture(IDirect3DBaseTexture9* bt) {
    auto it = texIndex.find(bt);
    if (it != texIndex.end()) return it->second;
    uint32_t idx = (uint32_t)texOut.size();
    texIndex[bt] = idx;
    texOut.emplace_back();
    TexOut& t = texOut.back();
    Tag tag;
    std::wstring src = findTag(bt, &tag) ? tag.name : L"";
    t.source = narrow(src);
    t.sourceW = src;
    wchar_t name[96];
    swprintf(name, 96, L"t%04u_%s.png", idx, safeName(src.empty() ? L"untagged" : baseName(src)).c_str());
    t.uri = "textures/" + narrow(name);
    if (!loadSurf || !saveSurf || bt->GetType() != D3DRTYPE_TEXTURE) return idx;
    auto* tex = static_cast<IDirect3DTexture9*>(bt);
    IDirect3DSurface9* s0 = nullptr;
    D3DSURFACE_DESC d{};
    if (FAILED(tex->GetSurfaceLevel(0, &s0)) || !s0) return idx;
    s0->GetDesc(&d);
    IDirect3DSurface9* tmp = nullptr;
    if (SUCCEEDED(dev->CreateOffscreenPlainSurface(d.Width, d.Height, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &tmp, nullptr)) && tmp) {
        mirror::InternalScope internal;
        if (SUCCEEDED(loadSurf(tmp, nullptr, nullptr, s0, nullptr, nullptr, kD3DX_FILTER_NONE, 0))) {
            D3DLOCKED_RECT lr{};
            if (SUCCEEDED(tmp->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
                uint64_t zero = 0, mid = 0, total = (uint64_t)d.Width * d.Height;
                for (UINT y = 0; y < d.Height; ++y) {
                    const uint32_t* row = (const uint32_t*)((const uint8_t*)lr.pBits + (size_t)y * lr.Pitch);
                    for (UINT x = 0; x < d.Width; ++x) {
                        uint32_t a = row[x] >> 24;
                        if (a == 0) ++zero;
                        else if (a != 255) ++mid;
                    }
                }
                tmp->UnlockRect();
                t.alpha = (zero == 0 && mid == 0) ? ALPHA_OPAQUE : (mid * 100 < total * 3) ? ALPHA_MASK : ALPHA_BLEND;
            }
            // every mip level as BGRA8, for the .blscene file
            t.width = d.Width;
            t.height = d.Height;
            UINT levels = tex->GetLevelCount();
            for (UINT l = 0; l < levels; ++l) {
                IDirect3DSurface9* sl = nullptr;
                D3DSURFACE_DESC dl{};
                if (FAILED(tex->GetSurfaceLevel(l, &sl)) || !sl) break;
                sl->GetDesc(&dl);
                IDirect3DSurface9* tl = nullptr;
                bool got = false;
                if (SUCCEEDED(dev->CreateOffscreenPlainSurface(dl.Width, dl.Height, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &tl, nullptr)) && tl) {
                    D3DLOCKED_RECT ll{};
                    if (SUCCEEDED(loadSurf(tl, nullptr, nullptr, sl, nullptr, nullptr, kD3DX_FILTER_NONE, 0)) &&
                        SUCCEEDED(tl->LockRect(&ll, nullptr, D3DLOCK_READONLY))) {
                        for (UINT y = 0; y < dl.Height; ++y) {
                            const uint8_t* row = (const uint8_t*)ll.pBits + (size_t)y * ll.Pitch;
                            t.pixels.insert(t.pixels.end(), row, row + (size_t)dl.Width * 4);
                        }
                        tl->UnlockRect();
                        got = true;
                    }
                    tl->Release();
                }
                sl->Release();
                if (!got) break;
                ++t.mips;
            }
            HRESULT hr = saveSurf((outDir + L"\\textures\\" + name).c_str(), kD3DXIFF_PNG, tmp, nullptr, nullptr);
            t.ok = SUCCEEDED(hr);
            if (!t.ok) log("export: saving %s failed hr=0x%08lX", narrow(name).c_str(), hr);
        } else {
            log("export: reading texture %s failed", narrow(name).c_str());
        }
        tmp->Release();
    }
    s0->Release();
    return idx;
}

// ---------------- mesh building ----------------
// One node per scene draw. Materials (with their textures) and meshes are shared between draws;
// vertices and matrices are converted to glTF coordinates here (see the comment at the top).
void Scene::buildMeshes(const PassConstants& mainCb, ExportStats& st) {
    std::unordered_map<MaterialKey, uint32_t, MaterialKeyHash> matIndex;
    std::unordered_map<std::string, uint32_t> meshIndex;
    std::unordered_map<std::string, uint32_t> nameCount;

    for (size_t ci = 0; ci < rec.cmds.size(); ++ci) {
        const Cmd& c = rec.cmds[ci];
        if (c.type != CMD_DRAW || c.pass >= rec.passes.size() || !isScenePass(rec, c.pass)) continue;
        const DrawConstants& dc = rec.draws[c.drawConst];
        if (dc.flags & DF_RHW) continue;
        const PassConstants& pc = rec.passes[c.pass].cb;
        const PipeKey& pk = rec.pipes[c.pipe];
        const VertexLayout& L = layouts[pk.layout];
        if (c.topology != D3DPT_TRIANGLELIST && c.topology != D3DPT_TRIANGLESTRIP) {
            ++st.skipped;
            continue;
        }

        // material
        MaterialKey mk;
        memset(&mk, 0, sizeof mk);
        mk.tex = c.tex;
        memcpy(mk.diffuse, dc.matDiffuse, 16);
        memcpy(mk.emissive, dc.matEmissive, 12);
        mk.lighting = (pc.flags & PF_LIGHTING) ? 1 : 0;
        mk.blend = pk.blendEnable;
        mk.zwrite = pk.zWrite;
        mk.cull = pk.cull;
        mk.dstBlend = pk.dstBlend;
        if (c.sampler < rec.samplers.size()) {
            mk.addrU = rec.samplers[c.sampler].addrU;
            mk.addrV = rec.samplers[c.sampler].addrV;
        }
        auto mit = matIndex.find(mk);
        uint32_t mat;
        if (mit == matIndex.end()) {
            mat = (uint32_t)materials.size();
            matIndex.emplace(mk, mat);
            materials.push_back(mk);
            if (mk.tex) exportTexture(mk.tex);
        } else {
            mat = mit->second;
        }

        // geometry identity (draws from user memory are never shared)
        bool fromArena = (c.geo & GF_VTX_ARENA) != 0;
        char keyBuf[160];
        snprintf(keyBuf, sizeof keyBuf, "%p|%p|%u|%u|%d|%u|%u|%u|%u|%u", (void*)c.vb, (void*)c.ib, c.start, c.count,
                 c.baseVertex, c.vbOffset, c.stride, (unsigned)c.topology, (unsigned)pk.layout, mat);
        std::string key = fromArena ? ("arena" + std::to_string(ci)) : std::string(keyBuf);

        uint32_t meshId;
        auto meshIt = meshIndex.find(key);
        if (meshIt != meshIndex.end()) {
            meshId = meshIt->second;
        } else {
            // vertex source
            const uint8_t* vsrc = nullptr;
            size_t vbytes = 0;
            if (fromArena) {
                vsrc = rec.arena.data() + c.arenaVtx;
                vbytes = c.arenaVtxBytes;
            } else if (c.vb) {
                const std::vector<uint8_t>* vb = readBuffer(c.vb, false);
                if (vb && c.vbOffset < vb->size()) {
                    vsrc = vb->data() + c.vbOffset;
                    vbytes = vb->size() - c.vbOffset;
                }
            }
            // vertex indices of the draw, relative to vsrc
            std::vector<uint32_t> src;
            src.reserve(c.count);
            bool ok = vsrc != nullptr;
            if (ok && (c.geo & GF_IDX_MIRROR)) {
                const std::vector<uint8_t>* ib = readBuffer(c.ib, true);
                MirrorRes* mi = mirror::find(c.ib);
                bool i32 = mi && mi->format == D3DFMT_INDEX32;
                size_t isz = i32 ? 4 : 2;
                if (!ib || (size_t)(c.start + c.count) * isz > ib->size()) {
                    ok = false;
                } else {
                    for (uint32_t i = 0; i < c.count; ++i) {
                        uint32_t v = i32 ? ((const uint32_t*)ib->data())[c.start + i] : ((const uint16_t*)ib->data())[c.start + i];
                        src.push_back((uint32_t)((int64_t)v + c.baseVertex));
                    }
                }
            } else if (ok && (c.geo & GF_IDX_ARENA)) {
                bool i32 = (c.geo & GF_IDX32) != 0;
                const uint8_t* ip = rec.arena.data() + c.arenaIdx;
                for (uint32_t i = 0; i < c.count; ++i) {
                    uint32_t v = i32 ? ((const uint32_t*)ip)[i] : ((const uint16_t*)ip)[i];
                    src.push_back((uint32_t)((int64_t)v + c.baseVertex));
                }
            } else if (ok) {
                for (uint32_t i = 0; i < c.count; ++i) src.push_back(c.start + i);
            }
            // strips -> lists, then reverse each triangle's winding (see the comment at the top)
            std::vector<uint32_t> tri;
            if (ok) {
                if (c.topology == D3DPT_TRIANGLELIST) {
                    tri.assign(src.begin(), src.begin() + (src.size() / 3) * 3);
                } else {
                    for (size_t i = 0; i + 2 < src.size(); ++i) {
                        uint32_t a = src[i], b = src[i + 1], d = src[i + 2];
                        if (a == b || b == d || a == d) continue;
                        if (i & 1) std::swap(a, b);
                        tri.push_back(a), tri.push_back(b), tri.push_back(d);
                    }
                }
                for (size_t i = 0; i + 2 < tri.size(); i += 3) std::swap(tri[i + 1], tri[i + 2]);
            }
            // compact vertices
            std::unordered_map<uint32_t, uint32_t> remap;
            std::vector<float> pos, nrm, uv;
            std::vector<uint32_t> idx;
            float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
            for (uint32_t v : tri) {
                if ((size_t)v * c.stride + c.stride > vbytes) {
                    ok = false;
                    break;
                }
                auto r = remap.find(v);
                if (r == remap.end()) {
                    const uint8_t* p = vsrc + (size_t)v * c.stride;
                    float xyz[3];
                    memcpy(xyz, p + L.posOff, 12);
                    xyz[2] = -xyz[2];
                    for (int k = 0; k < 3; ++k) mn[k] = std::min(mn[k], xyz[k]), mx[k] = std::max(mx[k], xyz[k]);
                    pos.insert(pos.end(), xyz, xyz + 3);
                    if (L.normalOff >= 0) {
                        float n[3];
                        memcpy(n, p + L.normalOff, 12);
                        n[2] = -n[2];
                        float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                        if (len > 1e-12f) n[0] /= len, n[1] /= len, n[2] /= len;
                        else n[0] = 0, n[1] = 1, n[2] = 0;
                        nrm.insert(nrm.end(), n, n + 3);
                    }
                    if (L.uvOff >= 0) {
                        float t[2];
                        memcpy(t, p + L.uvOff, 8);
                        uv.insert(uv.end(), t, t + 2);
                    }
                    r = remap.emplace(v, (uint32_t)remap.size()).first;
                }
                idx.push_back(r->second);
            }
            if (!ok || idx.empty()) {
                ++st.skipped;
                meshIndex[key] = UINT32_MAX;
                continue;
            }
            MeshOut m;
            Tag tag;
            m.name = (c.vb && findTag(c.vb, &tag)) ? narrow(baseName(tag.name)) : std::string(fromArena ? "user" : "mesh");
            m.material = mat;
            uint32_t nv = (uint32_t)(pos.size() / 3);
            m.posAcc = w.add(pos.data(), pos.size() * 4, nv, "VEC3", kGlFloat, false, mn, mx, 3);
            m.normAcc = nrm.empty() ? UINT32_MAX : w.add(nrm.data(), nrm.size() * 4, nv, "VEC3", kGlFloat, false);
            m.uvAcc = uv.empty() ? UINT32_MAX : w.add(uv.data(), uv.size() * 4, nv, "VEC2", kGlFloat, false);
            m.idxAcc = w.add(idx.data(), idx.size() * 4, (uint32_t)idx.size(), "SCALAR", kGlUnsignedInt, true);
            m.pos = std::move(pos);
            m.nrm = std::move(nrm);
            m.uv = std::move(uv);
            m.idx = std::move(idx);
            meshId = (uint32_t)meshes.size();
            meshes.push_back(std::move(m));
            meshIndex[key] = meshId;
        }
        if (meshId == UINT32_MAX) {
            ++st.skipped;
            continue;
        }

        NodeOut n;
        uint32_t k = ++nameCount[meshes[meshId].name];
        n.name = meshes[meshId].name + "#" + std::to_string(k);
        n.mesh = meshId;
        toGltfMatrix(dc.world, n.matrix);
        memcpy(n.world, dc.world, sizeof n.world);
        n.material = mat;
        n.sky = !sameMatrix(pc.proj, mainCb.proj);
        nodes.push_back(n);
        ++st.draws;
    }
}

// ---------------- glTF JSON ----------------
std::string Scene::gltfJson(const View& view) {
    std::string j = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"BveLightUE scene export\"}";
    j += ",\"extensionsUsed\":[\"KHR_materials_unlit\",\"KHR_lights_punctual\"]";
    if (view.sun) {
        float col[3] = {std::min(view.sun->diffuse[0], 1.0f), std::min(view.sun->diffuse[1], 1.0f),
                        std::min(view.sun->diffuse[2], 1.0f)};
        j += ",\"extensions\":{\"KHR_lights_punctual\":{\"lights\":[{\"name\":\"BVE_Sun\",\"type\":\"directional\",\"color\":" +
             arr(col, 3) + ",\"intensity\":1}]}}";
    }

    // samplers: one per wrap combination
    auto wrapCode = [](uint8_t a) {
        return a == D3DTADDRESS_MIRROR ? kGlMirroredRepeat
               : (a == D3DTADDRESS_CLAMP || a == D3DTADDRESS_BORDER) ? kGlClampToEdge : kGlRepeat;
    };
    std::unordered_map<int, uint32_t> samplerIndex;
    std::string samplers, textures;
    std::unordered_map<uint64_t, uint32_t> gltfTex;  // (texture image, sampler) -> glTF texture
    auto gltfTexture = [&](uint32_t image, uint8_t u, uint8_t v) -> uint32_t {
        int sk = wrapCode(u) * 100000 + wrapCode(v);
        auto si = samplerIndex.find(sk);
        uint32_t s;
        if (si == samplerIndex.end()) {
            s = (uint32_t)samplerIndex.size();
            samplerIndex[sk] = s;
            if (s) samplers += ",";
            samplers += "{\"magFilter\":" + std::to_string(kGlLinear) + ",\"minFilter\":" + std::to_string(kGlLinearMipmapLinear) +
                        ",\"wrapS\":" + std::to_string(wrapCode(u)) +
                        ",\"wrapT\":" + std::to_string(wrapCode(v)) + "}";
        } else {
            s = si->second;
        }
        uint64_t key = ((uint64_t)image << 32) | s;
        auto ti = gltfTex.find(key);
        if (ti != gltfTex.end()) return ti->second;
        uint32_t t = (uint32_t)gltfTex.size();
        gltfTex[key] = t;
        if (t) textures += ",";
        textures += "{\"source\":" + std::to_string(image) + ",\"sampler\":" + std::to_string(s) + "}";
        return t;
    };

    std::string mats;
    for (size_t i = 0; i < materials.size(); ++i) {
        const MaterialKey& m = materials[i];
        const TexOut* t = m.tex ? &texOut[texIndex[m.tex]] : nullptr;
        bool hasTex = t && t->ok;
        float base[4] = {std::min(m.diffuse[0], 1.0f), std::min(m.diffuse[1], 1.0f), std::min(m.diffuse[2], 1.0f),
                         std::min(std::max(m.diffuse[3], 0.0f), 1.0f)};
        bool unlit = !m.lighting;
        AlphaClass ac = materialAlpha(hasTex ? t : nullptr, base[3], m.blend);
        std::string s = "{\"name\":" + jsonStr("bve_m" + std::to_string(i) + (hasTex ? "_" + narrow(baseName(t->sourceW)) : std::string())) +
                        ",\"pbrMetallicRoughness\":{";
        if (hasTex) s += "\"baseColorTexture\":{\"index\":" + std::to_string(gltfTexture(texIndex[m.tex], m.addrU, m.addrV)) + "},";
        s += "\"baseColorFactor\":" + arr(base, 4) + ",\"metallicFactor\":0,\"roughnessFactor\":0.8}";
        if (ac == ALPHA_MASK) s += ",\"alphaMode\":\"MASK\",\"alphaCutoff\":0.5";
        else if (ac == ALPHA_BLEND) s += ",\"alphaMode\":\"BLEND\"";
        s += std::string(",\"doubleSided\":") + (m.cull == D3DCULL_NONE ? "true" : "false");
        float em[3] = {std::min(m.emissive[0], 1.0f), std::min(m.emissive[1], 1.0f), std::min(m.emissive[2], 1.0f)};
        if (!unlit && (em[0] > 0 || em[1] > 0 || em[2] > 0)) {
            s += ",\"emissiveFactor\":" + arr(em, 3);
            if (hasTex) s += ",\"emissiveTexture\":{\"index\":" + std::to_string(gltfTexture(texIndex[m.tex], m.addrU, m.addrV)) + "}";
        }
        if (unlit) s += ",\"extensions\":{\"KHR_materials_unlit\":{}}";
        s += ",\"extras\":{\"bveTexture\":" + jsonStr(t ? t->source : "") + ",\"bveLighting\":" + (m.lighting ? "true" : "false") +
             ",\"bveZWrite\":" + (m.zwrite ? "true" : "false") + ",\"bveEmissive\":" + arr(m.emissive, 3) + "}}";
        if (i) mats += ",";
        mats += s;
    }

    std::string imgs;
    for (size_t i = 0; i < texOut.size(); ++i) imgs += (i ? "," : "") + std::string("{\"uri\":") + jsonStr(texOut[i].uri) + "}";

    std::string meshJ;
    for (size_t i = 0; i < meshes.size(); ++i) {
        const MeshOut& m = meshes[i];
        std::string attrs = "\"POSITION\":" + std::to_string(m.posAcc);
        if (m.normAcc != UINT32_MAX) attrs += ",\"NORMAL\":" + std::to_string(m.normAcc);
        if (m.uvAcc != UINT32_MAX) attrs += ",\"TEXCOORD_0\":" + std::to_string(m.uvAcc);
        meshJ += (i ? "," : "") + std::string("{\"name\":") + jsonStr(m.name) + ",\"primitives\":[{\"attributes\":{" + attrs +
                 "},\"indices\":" + std::to_string(m.idxAcc) + ",\"material\":" + std::to_string(m.material) + "}]}";
    }

    // nodes: 0 = root, 1 = Scenery group, 2 = Sky group, 3 = camera, 4 = sun, then draws
    std::string sceneryKids, skyKids, nodeJ;
    const uint32_t first = 5;
    for (size_t i = 0; i < nodes.size(); ++i) {
        std::string& kids = nodes[i].sky ? skyKids : sceneryKids;
        kids += (kids.empty() ? "" : ",") + std::to_string(first + i);
        nodeJ += ",{\"name\":" + jsonStr(nodes[i].name) + ",\"mesh\":" + std::to_string(nodes[i].mesh) + ",\"matrix\":" +
                 arr(nodes[i].matrix, 16) + "}";
    }
    std::string camJ = view.haveCam ? ",\"camera\":0,\"matrix\":" + arr(view.camNode, 16) : std::string();
    std::string nodesHead = "{\"name\":\"BVE_Frame\",\"children\":[1,2,3" + std::string(view.sun ? ",4" : "") + "]}";
    nodesHead += ",{\"name\":\"BVE_Scenery\",\"children\":[" + sceneryKids + "]}";
    nodesHead += ",{\"name\":\"BVE_Sky\",\"children\":[" + skyKids + "]}";
    nodesHead += ",{\"name\":\"BVE_Camera\"" + camJ + "}";
    nodesHead += ",{\"name\":\"BVE_SunNode\",\"rotation\":" + arr(view.q, 4) +
                 (view.sun ? std::string(",\"extensions\":{\"KHR_lights_punctual\":{\"light\":0}}") : std::string()) + "}";
    // glTF does not allow empty "children" arrays
    auto fixEmpty = [](std::string s) {
        size_t p;
        while ((p = s.find(",\"children\":[]")) != std::string::npos) s.erase(p, 14);
        return s;
    };

    j += ",\"scene\":0,\"scenes\":[{\"name\":\"BVE\",\"nodes\":[0]}]";
    j += ",\"nodes\":[" + fixEmpty(nodesHead) + nodeJ + "]";
    j += ",\"cameras\":[{\"type\":\"perspective\",\"perspective\":{\"yfov\":" + fmt(view.yfov) + ",\"aspectRatio\":" + fmt(view.aspect) +
         ",\"znear\":" + fmt(view.znear) + ",\"zfar\":" + fmt(view.zfar) + "}}]";
    j += ",\"meshes\":[" + meshJ + "]";
    j += ",\"materials\":[" + mats + "]";
    if (!texOut.empty()) {
        j += ",\"images\":[" + imgs + "]";
        if (!textures.empty()) j += ",\"textures\":[" + textures + "]";
        if (!samplers.empty()) j += ",\"samplers\":[" + samplers + "]";
    }
    j += ",\"buffers\":[{\"uri\":\"scene.bin\",\"byteLength\":" + std::to_string(w.bin.size()) + "}]";
    j += ",\"bufferViews\":[" + w.views + "]";
    j += ",\"accessors\":[" + w.accessors + "]}";
    return j;
}

// ---------------- scene.blscene writer ----------------
// The same frame in BVE's own coordinates, for the run-time loader of the Unreal Engine application
// (docs/U1_DESIGN.md). Undoes the two glTF conversions of buildMeshes.
std::vector<uint8_t> Scene::blscene(uint32_t mainPass, const View& view) {
    const PassConstants& mainCb = rec.passes[mainPass].cb;
    BlWriter bw;
    blf::FileHeader fh{blf::kMagic, blf::kVersion};
    bw.put(&fh, sizeof fh);
    for (size_t i = 0; i < texOut.size(); ++i) {
        const TexOut& t = texOut[i];
        if (!t.ok || t.mips == 0) continue;
        blf::Texture h{(uint32_t)i, t.width, t.height, t.mips, (uint32_t)t.alpha, (uint32_t)t.source.size()};
        bw.begin(blf::REC_TEXTURE);
        bw.put(&h, sizeof h);
        bw.name(t.source);
        bw.put(t.pixels.data(), t.pixels.size());
        bw.end();
    }
    for (size_t i = 0; i < meshes.size(); ++i) {
        const MeshOut& m = meshes[i];
        uint32_t nv = (uint32_t)(m.pos.size() / 3);
        blf::Mesh h{(uint32_t)i, nv, (uint32_t)m.idx.size(),
                    (m.nrm.empty() ? 0u : (uint32_t)blf::MESH_NORMALS) | (m.uv.empty() ? 0u : (uint32_t)blf::MESH_UVS),
                    (uint32_t)m.name.size()};
        std::vector<float> pos = m.pos, nrm = m.nrm;
        for (size_t k = 2; k < pos.size(); k += 3) pos[k] = -pos[k];
        for (size_t k = 2; k < nrm.size(); k += 3) nrm[k] = -nrm[k];
        std::vector<uint32_t> idx = m.idx;
        for (size_t k = 0; k + 2 < idx.size(); k += 3) std::swap(idx[k + 1], idx[k + 2]);
        bw.begin(blf::REC_MESH);
        bw.put(&h, sizeof h);
        bw.name(m.name);
        bw.put(pos.data(), pos.size() * 4);
        bw.put(nrm.data(), nrm.size() * 4);
        bw.put(m.uv.data(), m.uv.size() * 4);
        bw.put(idx.data(), idx.size() * 4);
        bw.end();
    }
    for (size_t i = 0; i < materials.size(); ++i) {
        const MaterialKey& m = materials[i];
        const TexOut* t = m.tex ? &texOut[texIndex[m.tex]] : nullptr;
        bool hasTex = t && t->ok && t->mips > 0;
        AlphaClass ac = materialAlpha(hasTex ? t : nullptr, m.diffuse[3], m.blend);
        blf::Material h{};
        h.id = (uint32_t)i;
        h.texture = hasTex ? texIndex[m.tex] : blf::kNone;
        h.blendClass = (m.blend && m.dstBlend == D3DBLEND_ONE) ? blf::BLEND_ADDITIVE
                       : ac == ALPHA_MASK                      ? blf::BLEND_MASKED
                       : ac == ALPHA_BLEND                     ? blf::BLEND_TRANSLUCENT
                                                               : blf::BLEND_OPAQUE;
        h.flags = (m.lighting ? blf::MAT_LIT : 0) | (m.cull == D3DCULL_NONE ? blf::MAT_TWO_SIDED : 0) |
                  (m.zwrite ? blf::MAT_ZWRITE : 0);
        h.addrU = m.addrU;
        h.addrV = m.addrV;
        memcpy(h.diffuse, m.diffuse, sizeof h.diffuse);
        memcpy(h.emissive, m.emissive, sizeof h.emissive);
        bw.begin(blf::REC_MATERIAL);
        bw.put(&h, sizeof h);
        bw.end();
    }
    blf::Frame fr{};
    memcpy(fr.proj, mainCb.proj, sizeof fr.proj);
    memcpy(fr.view, mainCb.view, sizeof fr.view);
    if (view.sun) {
        fr.hasSun = 1;
        memcpy(fr.sunDir, view.sun->dir, sizeof fr.sunDir);
        memcpy(fr.sunDiffuse, view.sun->diffuse, sizeof fr.sunDiffuse);
        for (int k = 0; k < 3; ++k) fr.ambient[k] = view.sun->ambient[k] + mainCb.globalAmbient[k];
    } else {
        memcpy(fr.ambient, mainCb.globalAmbient, sizeof fr.ambient);
    }
    memcpy(fr.fogColor, mainCb.fogColor, sizeof fr.fogColor);
    fr.fogEnabled = (mainCb.flags & PF_FOG) ? 1 : 0;
    fr.fogStart = mainCb.fogStart;
    fr.fogEnd = mainCb.fogEnd;
    fr.fogMode = mainCb.fogMode;
    fr.fogDensity = mainCb.fogDensity;
    fr.width = rec.passes[mainPass].vp.Width;
    fr.height = rec.passes[mainPass].vp.Height;
    colorToFloat3(view.clearColor, fr.clearColor);
    fr.instanceCount = (uint32_t)nodes.size();
    bw.begin(blf::REC_FRAME);
    bw.put(&fr, sizeof fr);
    for (const NodeOut& n : nodes) {
        blf::Instance in{};
        in.mesh = n.mesh;
        in.material = n.material;
        in.flags = n.sky ? blf::INST_SKY : 0;
        in.id = n.sky ? 0 : (uint32_t)(&n - nodes.data()) + 1;  // every node of the picture is an object of its own
        memcpy(in.world, n.world, sizeof in.world);
        bw.put(&in, sizeof in);
    }
    bw.end();
    return std::move(bw.out);
}

// ---------------- scene_info.json writer ----------------
// Values the UE5 setup script needs, in BVE and glTF coordinates.
std::string Scene::sceneInfo(const PassConstants& mainCb, const View& view, const ExportStats& st) const {
    float camPos[3] = {view.camWorld[12], view.camWorld[13], view.camWorld[14]};
    float camFwd[3] = {view.camWorld[8], view.camWorld[9], view.camWorld[10]};
    float camUp[3] = {view.camWorld[4], view.camWorld[5], view.camWorld[6]};
    float camPosG[3] = {camPos[0], camPos[1], -camPos[2]}, camFwdG[3] = {camFwd[0], camFwd[1], -camFwd[2]},
          camUpG[3] = {camUp[0], camUp[1], -camUp[2]};
    float clear[3];
    colorToFloat3(view.clearColor, clear);
    std::string info = "{\n  \"generator\": \"BveLightUE scene export\",\n";
    info += "  \"coordinates\": \"glTF values are right-handed, y up, metres (BVE z negated)\",\n";
    info += "  \"camera\": {\"position_gltf\": " + arr(camPosG, 3) + ", \"forward_gltf\": " + arr(camFwdG, 3) +
            ", \"up_gltf\": " + arr(camUpG, 3) + ", \"position_bve\": " + arr(camPos, 3) + ", \"yfov_rad\": " + fmt(view.yfov) +
            ", \"aspect\": " + fmt(view.aspect) + ", \"znear\": " + fmt(view.znear) + ", \"zfar\": " + fmt(view.zfar) +
            ", \"lens_shift\": [" + fmt(mainCb.proj[8]) + "," + fmt(mainCb.proj[9]) + "]},\n";
    if (view.sun) {
        float amb[3] = {view.sun->ambient[0] + mainCb.globalAmbient[0], view.sun->ambient[1] + mainCb.globalAmbient[1],
                        view.sun->ambient[2] + mainCb.globalAmbient[2]};
        info += "  \"sun\": {\"direction_gltf\": " + arr(view.sunDir, 3) + ", \"direction_bve\": " + arr(view.sun->dir, 3) +
                ", \"diffuse\": " + arr(view.sun->diffuse, 3) + ", \"ambient\": " + arr(amb, 3) + "},\n";
    }
    info += "  \"fog\": {\"enabled\": " + std::string((mainCb.flags & PF_FOG) ? "true" : "false") +
            ", \"mode\": " + std::to_string(mainCb.fogMode) + ", \"start\": " + fmt(mainCb.fogStart) + ", \"end\": " +
            fmt(mainCb.fogEnd) + ", \"density\": " + fmt(mainCb.fogDensity) + ", \"color\": " + arr(mainCb.fogColor, 3) + "},\n";
    info += "  \"clear_color\": " + arr(clear, 3) + ",\n";
    info += "  \"counts\": {\"draws\": " + std::to_string(st.draws) + ", \"skipped\": " + std::to_string(st.skipped) +
            ", \"meshes\": " + std::to_string(meshes.size()) + ", \"materials\": " + std::to_string(materials.size()) +
            ", \"textures\": " + std::to_string(texOut.size()) + "}\n}\n";
    return info;
}

}  // namespace

bool exportGltf(const FrameRecord& rec, const std::vector<VertexLayout>& layouts, IDirect3DDevice9* dev,
                const std::wstring& outDir, ExportStats* statsOut) {
    auto t0 = std::chrono::steady_clock::now();
    ExportStats st;
    CreateDirectoryW(outDir.c_str(), nullptr);
    CreateDirectoryW((outDir + L"\\textures").c_str(), nullptr);

    uint32_t mainPass = findMainPass(rec);
    if (mainPass == UINT32_MAX) {
        log("export: no 3D scene draws in this frame");
        return false;
    }
    const PassConstants& mainCb = rec.passes[mainPass].cb;
    Scene s{rec, layouts, dev, outDir};

    // ---- textures
    static HMODULE d3dx = LoadLibraryW(L"d3dx9_43.dll");  // already loaded by SlimDX inside BVE
    s.loadSurf = d3dx ? (PFN_LoadSurfaceFromSurface)GetProcAddress(d3dx, "D3DXLoadSurfaceFromSurface") : nullptr;
    s.saveSurf = d3dx ? (PFN_SaveSurfaceToFileW)GetProcAddress(d3dx, "D3DXSaveSurfaceToFileW") : nullptr;
    if (!s.loadSurf || !s.saveSurf) log("export: d3dx9_43.dll not available - textures are not written");

    // ---- materials, meshes and nodes (reads the buffers and textures back)
    s.buildMeshes(mainCb, st);

    // ---- camera (main pass), sun, fog
    float camWorld[16], camNode[16];
    bool haveCam = invertAffine(mainCb.view, camWorld);
    if (haveCam) toGltfMatrix(camWorld, camNode);
    const float* P = mainCb.proj;
    float yfov = 2.0f * std::atan(1.0f / std::max(P[5], 1e-6f));
    float aspect = P[5] / std::max(P[0], 1e-6f);
    float znear = projNear(P, 0.1f);
    float zfar = projFar(P, znear, 10000.0f);
    if (!(znear > 0)) znear = 0.1f;
    if (!(zfar > znear)) zfar = znear * 10000.0f;

    const LightData* sun = nullptr;
    for (uint32_t i = 0; i < mainCb.lightCount; ++i)
        if (mainCb.lights[i].type == D3DLIGHT_DIRECTIONAL) {
            sun = &mainCb.lights[i];
            break;
        }
    float sunDir[3] = {0, -1, 0};  // direction the light travels, glTF coordinates
    if (sun) {
        float d[3] = {sun->dir[0], sun->dir[1], -sun->dir[2]};
        float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (len > 1e-9f) sunDir[0] = d[0] / len, sunDir[1] = d[1] / len, sunDir[2] = d[2] / len;
    }
    // rotation taking the light's -Z axis onto sunDir
    float q[4] = {0, 0, 0, 1};
    {
        const float a[3] = {0, 0, -1};
        float dot = a[0] * sunDir[0] + a[1] * sunDir[1] + a[2] * sunDir[2];
        if (dot < -0.999999f) {
            q[0] = 0, q[1] = 1, q[2] = 0, q[3] = 0;
        } else {
            float cx = a[1] * sunDir[2] - a[2] * sunDir[1], cy = a[2] * sunDir[0] - a[0] * sunDir[2],
                  cz = a[0] * sunDir[1] - a[1] * sunDir[0];
            q[0] = cx, q[1] = cy, q[2] = cz, q[3] = 1 + dot;
            float l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
            for (float& v : q) v /= l;
        }
    }
    D3DCOLOR clearColor = 0;
    for (const Cmd& c : rec.cmds)
        if (c.type == CMD_CLEAR && (c.clearFlags & D3DCLEAR_TARGET)) {
            clearColor = c.clearColor;
            break;
        }
    const View view{haveCam, camWorld, camNode, yfov, aspect, znear, zfar, sun, sunDir, q, clearColor};

    std::string j = s.gltfJson(view);
    bool ok = writeFile(outDir + L"\\scene.bin", s.w.bin.data(), s.w.bin.size()) &&
              writeFile(outDir + L"\\scene.gltf", j.data(), j.size());

    {
        std::vector<uint8_t> bl = s.blscene(mainPass, view);  // freed before scene_info.json is built
        ok = writeFile(outDir + L"\\scene.blscene", bl.data(), bl.size()) && ok;
    }

    std::string info = s.sceneInfo(mainCb, view, st);
    ok = writeFile(outDir + L"\\scene_info.json", info.data(), info.size()) && ok;

    st.meshes = (uint32_t)s.meshes.size();
    st.materials = (uint32_t)s.materials.size();
    st.textures = (uint32_t)s.texOut.size();
    st.binBytes = s.w.bin.size();
    st.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    uint32_t texFailed = 0;
    for (const TexOut& t : s.texOut) texFailed += t.ok ? 0 : 1;
    if (texFailed) log("export: %u textures could not be written", texFailed);
    if (statsOut) *statsOut = st;
    return ok;
}

}  // namespace bl
