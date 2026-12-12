// Hooks the D3DX functions SlimDX.dll imports (delay-loaded) by patching its
// import address table in memory. Used to learn which file each mesh / texture
// came from. Nothing on disk is modified.
#include "common.h"

#include <cstring>

using namespace bl;

namespace {

HMODULE d3dx() {
    static HMODULE h = LoadLibraryW(L"d3dx9_43.dll");
    return h;
}

template <typename Fn>
Fn realFn(const char* name) {
    return reinterpret_cast<Fn>(GetProcAddress(d3dx(), name));
}

// ID3DXBaseMesh vtable: 13 = GetVertexBuffer, 14 = GetIndexBuffer
void tagMeshBuffers(void* mesh, TagKind kind, const std::wstring& name) {
    if (!mesh) return;
    using GetVB = HRESULT(STDMETHODCALLTYPE*)(void*, IDirect3DVertexBuffer9**);
    using GetIB = HRESULT(STDMETHODCALLTYPE*)(void*, IDirect3DIndexBuffer9**);
    void** vt = *reinterpret_cast<void***>(mesh);
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    if (SUCCEEDED(reinterpret_cast<GetVB>(vt[13])(mesh, &vb)) && vb) {
        tagExplicit(vb, kind, name);
        vb->Release();
    }
    if (SUCCEEDED(reinterpret_cast<GetIB>(vt[14])(mesh, &ib)) && ib) {
        tagExplicit(ib, kind, name);
        ib->Release();
    }
}

// ---- D3DXLoadMeshFromXW ----
using PFN_LoadMeshFromXW = HRESULT(WINAPI*)(LPCWSTR, DWORD, IDirect3DDevice9*, void**, void**, void**, DWORD*, void**);
HRESULT WINAPI Hook_D3DXLoadMeshFromXW(LPCWSTR file, DWORD opts, IDirect3DDevice9* dev, void** adj, void** mats,
                                       void** effects, DWORD* numMats, void** mesh) {
    SlowScope slow__(1);
    static auto real = realFn<PFN_LoadMeshFromXW>("D3DXLoadMeshFromXW");
    std::wstring name = file ? file : L"";
    setLoadContext(TagKind::MeshFile, name);
    HRESULT hr = real(file, opts, dev, adj, mats, effects, numMats, mesh);
    endLoadContext();
    if (SUCCEEDED(hr) && mesh && *mesh) {
        tagMeshBuffers(*mesh, TagKind::MeshFile, name);
        InterlockedIncrement(&loadCounters().meshFile);
        log("[mesh] %s opts=0x%lX mats=%lu -> %p", narrow(name).c_str(), opts, numMats ? *numMats : 0, *mesh);
    } else {
        InterlockedIncrement(&loadCounters().meshFailed);
        log("[mesh] FAILED hr=0x%08lX %s", hr, narrow(name).c_str());
    }
    return hr;
}

// ---- D3DXLoadMeshFromXInMemory ----
using PFN_LoadMeshFromXInMemory = HRESULT(WINAPI*)(LPCVOID, DWORD, DWORD, IDirect3DDevice9*, void**, void**, void**, DWORD*, void**);
HRESULT WINAPI Hook_D3DXLoadMeshFromXInMemory(LPCVOID data, DWORD size, DWORD opts, IDirect3DDevice9* dev, void** adj,
                                              void** mats, void** effects, DWORD* numMats, void** mesh) {
    SlowScope slow__(1);
    static auto real = realFn<PFN_LoadMeshFromXInMemory>("D3DXLoadMeshFromXInMemory");
    wchar_t name[64];
    swprintf(name, 64, L"<memory %lu bytes>", size);
    setLoadContext(TagKind::MeshMemory, name);
    HRESULT hr = real(data, size, opts, dev, adj, mats, effects, numMats, mesh);
    endLoadContext();
    if (SUCCEEDED(hr) && mesh && *mesh) {
        tagMeshBuffers(*mesh, TagKind::MeshMemory, name);
        InterlockedIncrement(&loadCounters().meshMemory);
        log("[meshmem] %lu bytes mats=%lu -> %p", size, numMats ? *numMats : 0, *mesh);
    } else {
        InterlockedIncrement(&loadCounters().meshFailed);
        log("[meshmem] FAILED hr=0x%08lX", hr);
    }
    return hr;
}

// ---- D3DXCreateMeshFVF / D3DXCreateMesh ----
// Both hooks: the load context is set around the real call (callReal), then the mesh's buffers are tagged
// and counted as generated.
template <typename CallReal>
HRESULT createGeneratedMesh(void** mesh, CallReal callReal) {
    setLoadContext(TagKind::MeshGenerated, L"<generated>");
    HRESULT hr = callReal();
    endLoadContext();
    if (SUCCEEDED(hr) && mesh && *mesh) {
        tagMeshBuffers(*mesh, TagKind::MeshGenerated, L"<generated>");
        InterlockedIncrement(&loadCounters().meshGenerated);
    }
    return hr;
}

using PFN_CreateMeshFVF = HRESULT(WINAPI*)(DWORD, DWORD, DWORD, DWORD, IDirect3DDevice9*, void**);
HRESULT WINAPI Hook_D3DXCreateMeshFVF(DWORD faces, DWORD verts, DWORD opts, DWORD fvf, IDirect3DDevice9* dev, void** mesh) {
    SlowScope slow__(1);
    static auto real = realFn<PFN_CreateMeshFVF>("D3DXCreateMeshFVF");
    return createGeneratedMesh(mesh, [&] { return real(faces, verts, opts, fvf, dev, mesh); });
}

using PFN_CreateMesh = HRESULT(WINAPI*)(DWORD, DWORD, DWORD, const D3DVERTEXELEMENT9*, IDirect3DDevice9*, void**);
HRESULT WINAPI Hook_D3DXCreateMesh(DWORD faces, DWORD verts, DWORD opts, const D3DVERTEXELEMENT9* decl,
                                   IDirect3DDevice9* dev, void** mesh) {
    SlowScope slow__(1);
    static auto real = realFn<PFN_CreateMesh>("D3DXCreateMesh");
    return createGeneratedMesh(mesh, [&] { return real(faces, verts, opts, decl, dev, mesh); });
}

// ---- D3DXCreateTextureFromFileExW ----
using PFN_TexFromFileExW = HRESULT(WINAPI*)(IDirect3DDevice9*, LPCWSTR, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                            DWORD, DWORD, D3DCOLOR, void*, PALETTEENTRY*, IDirect3DTexture9**);
HRESULT WINAPI Hook_D3DXCreateTextureFromFileExW(IDirect3DDevice9* dev, LPCWSTR file, UINT w, UINT h, UINT mips, DWORD usage,
                                                 D3DFORMAT fmt, D3DPOOL pool, DWORD filter, DWORD mipFilter,
                                                 D3DCOLOR colorKey, void* info, PALETTEENTRY* pal, IDirect3DTexture9** tex) {
    SlowScope slow__(0);
    static auto real = realFn<PFN_TexFromFileExW>("D3DXCreateTextureFromFileExW");
    std::wstring name = file ? file : L"";
    setLoadContext(TagKind::TextureFile, name);
    HRESULT hr = real(dev, file, w, h, mips, usage, fmt, pool, filter, mipFilter, colorKey, info, pal, tex);
    endLoadContext();
    if (SUCCEEDED(hr) && tex && *tex) {
        tagExplicit(*tex, TagKind::TextureFile, name);
        InterlockedIncrement(&loadCounters().texFile);
        log("[tex] %s fmt=%d pool=%d colorKey=0x%08lX -> %p", narrow(name).c_str(), (int)fmt, (int)pool, colorKey, (void*)*tex);
    } else {
        InterlockedIncrement(&loadCounters().texFailed);
        log("[tex] FAILED hr=0x%08lX %s", hr, narrow(name).c_str());
    }
    return hr;
}

// ---- D3DXCreateTextureFromFileInMemoryEx ----
using PFN_TexFromMemEx = HRESULT(WINAPI*)(IDirect3DDevice9*, LPCVOID, UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                          DWORD, DWORD, D3DCOLOR, void*, PALETTEENTRY*, IDirect3DTexture9**);
HRESULT WINAPI Hook_D3DXCreateTextureFromFileInMemoryEx(IDirect3DDevice9* dev, LPCVOID data, UINT size, UINT w, UINT h,
                                                        UINT mips, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, DWORD filter,
                                                        DWORD mipFilter, D3DCOLOR colorKey, void* info, PALETTEENTRY* pal,
                                                        IDirect3DTexture9** tex) {
    SlowScope slow__(0);
    static auto real = realFn<PFN_TexFromMemEx>("D3DXCreateTextureFromFileInMemoryEx");
    wchar_t name[64];
    swprintf(name, 64, L"<memory %u bytes>", size);
    setLoadContext(TagKind::TextureMemory, name);
    HRESULT hr = real(dev, data, size, w, h, mips, usage, fmt, pool, filter, mipFilter, colorKey, info, pal, tex);
    endLoadContext();
    if (SUCCEEDED(hr) && tex && *tex) {
        tagExplicit(*tex, TagKind::TextureMemory, name);
        InterlockedIncrement(&loadCounters().texMemory);
        log("[texmem] %u bytes fmt=%d pool=%d colorKey=0x%08lX -> %p", size, (int)fmt, (int)pool, colorKey, (void*)*tex);
    } else {
        InterlockedIncrement(&loadCounters().texFailed);
        log("[texmem] FAILED hr=0x%08lX", hr);
    }
    return hr;
}

struct HookDef {
    const char* name;
    void* fn;
};

const HookDef kHooks[] = {
    {"D3DXLoadMeshFromXW", (void*)&Hook_D3DXLoadMeshFromXW},
    {"D3DXLoadMeshFromXInMemory", (void*)&Hook_D3DXLoadMeshFromXInMemory},
    {"D3DXCreateMeshFVF", (void*)&Hook_D3DXCreateMeshFVF},
    {"D3DXCreateMesh", (void*)&Hook_D3DXCreateMesh},
    {"D3DXCreateTextureFromFileExW", (void*)&Hook_D3DXCreateTextureFromFileExW},
    {"D3DXCreateTextureFromFileInMemoryEx", (void*)&Hook_D3DXCreateTextureFromFileInMemoryEx},
};

void patchSlot(ULONG_PTR* slot, void* fn) {
    DWORD old;
    if (VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) {
        *slot = reinterpret_cast<ULONG_PTR>(fn);
        VirtualProtect(slot, sizeof(*slot), old, &old);
    }
}

int patchThunks(BYTE* base, IMAGE_THUNK_DATA* names, IMAGE_THUNK_DATA* iat, const char* where) {
    int patched = 0;
    for (; names->u1.AddressOfData; ++names, ++iat) {
        if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
        auto ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
        for (const auto& h : kHooks) {
            if (strcmp(reinterpret_cast<const char*>(ibn->Name), h.name) == 0) {
                patchSlot(&iat->u1.Function, h.fn);
                log("  hooked %s (%s)", h.name, where);
                ++patched;
            }
        }
    }
    return patched;
}

} // namespace

void bl::installD3DXHooks() {
    HMODULE slim = GetModuleHandleW(L"SlimDX.dll");
    if (!slim) {
        log("D3DX hooks: SlimDX.dll not loaded - skipped");
        return;
    }
    if (!d3dx()) {
        log("D3DX hooks: d3dx9_43.dll not found - skipped");
        return;
    }
    auto base = reinterpret_cast<BYTE*>(slim);
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    int total = 0;

    // delay-load imports (SlimDX delay-loads d3d9 and d3dx9_43)
    const auto& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    if (dd.VirtualAddress) {
        for (auto d = reinterpret_cast<IMAGE_DELAYLOAD_DESCRIPTOR*>(base + dd.VirtualAddress); d->DllNameRVA; ++d) {
            if (_stricmp(reinterpret_cast<const char*>(base + d->DllNameRVA), "d3dx9_43.dll") != 0) continue;
            total += patchThunks(base, reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->ImportNameTableRVA),
                                 reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->ImportAddressTableRVA), "delay");
        }
    }
    // regular imports, in case a build links d3dx9 normally
    const auto& id = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (id.VirtualAddress) {
        for (auto d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + id.VirtualAddress); d->Name; ++d) {
            if (_stricmp(reinterpret_cast<const char*>(base + d->Name), "d3dx9_43.dll") != 0) continue;
            total += patchThunks(base, reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->OriginalFirstThunk),
                                 reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->FirstThunk), "import");
        }
    }
    log("D3DX hooks installed: %d", total);
}
