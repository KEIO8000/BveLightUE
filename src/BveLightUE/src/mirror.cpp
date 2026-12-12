// Registry of D3D9 resources (vertex / index buffers, textures) and change tracking.
// Changes are detected by patching the Unlock entries of the resource vtables in memory.
#include "recorder.h"

#include <unordered_map>

namespace bl {
namespace mirror {

namespace {

std::unordered_map<void*, MirrorRes> g_res;
uint64_t g_nextId = 1;
void (*g_destroyFn)(MirrorRes&, void*) = nullptr;
void* g_destroyCtx = nullptr;
thread_local int t_internal = 0;
uint32_t g_unlocks = 0;

// Removes a registry entry: the destroy handler first, then the shadow buffer.
void eraseEntry(std::unordered_map<void*, MirrorRes>::iterator it) {
    if (g_destroyFn) g_destroyFn(it->second, g_destroyCtx);
    delete it->second.shadow;
    g_res.erase(it);
}

// {7B2E6C1F-52A4-4F0B-9D3E-BE1F5A0C7D11}
const GUID kNotifierGuid = {0x7b2e6c1f, 0x52a4, 0x4f0b, {0x9d, 0x3e, 0xbe, 0x1f, 0x5a, 0x0c, 0x7d, 0x11}};

// Attached to each resource as private data; destroyed together with the resource.
class Notifier final : public IUnknown {
public:
    Notifier(void* key, uint64_t id) : key_(key), id_(id) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == __uuidof(IUnknown)) {
            *ppv = this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) {
            auto it = g_res.find(key_);
            if (it != g_res.end() && it->second.id == id_) eraseEntry(it);
            delete this;
        }
        return r;
    }

private:
    ULONG ref_ = 1;
    void* key_;
    uint64_t id_;
};

// ---- vtable patching ----
struct VtHook {
    void** vtable;
    void* orig;
};
// The hook lists (the number is written in the "hooked vtable" log line).
enum HookList : int {
    kListVbUnlock = 0,
    kListIbUnlock = 1,
    kListTexUnlockRect = 2,
    kListSurfUnlockRect = 3,
    kListVbLock = 4,
    kListIbLock = 5,
    kListSurfReleaseDC = 6,
    kListTexAddDirtyRect = 7,
    kHookListCount = 8,
};
// Vtable slots of the patched methods (IUnknown and IDirect3DResource9 take slots 0-10).
constexpr int kSlotBufferLock = 11;          // IDirect3DVertexBuffer9 / IDirect3DIndexBuffer9::Lock
constexpr int kSlotBufferUnlock = 12;        // IDirect3DVertexBuffer9 / IDirect3DIndexBuffer9::Unlock
constexpr int kSlotSurfUnlockRect = 14;      // IDirect3DSurface9::UnlockRect
constexpr int kSlotSurfReleaseDC = 16;       // IDirect3DSurface9::ReleaseDC
constexpr int kSlotTexUnlockRect = 20;       // IDirect3DTexture9::UnlockRect
constexpr int kSlotTexAddDirtyRect = 21;     // IDirect3DTexture9::AddDirtyRect
// per list, the vtables patched and their original entries
std::vector<VtHook> g_hooks[kHookListCount];

void* origFor(int list, void* obj) {
    void** vt = *reinterpret_cast<void***>(obj);
    for (auto& h : g_hooks[list])
        if (h.vtable == vt) return h.orig;
    return nullptr;
}

void patch(int list, void* obj, int slot, void* hook) {
    void** vt = *reinterpret_cast<void***>(obj);
    for (auto& h : g_hooks[list])
        if (h.vtable == vt) return;
    if (vt[slot] == hook) return;
    DWORD old;
    if (!VirtualProtect(&vt[slot], sizeof(void*), PAGE_READWRITE, &old)) {
        log("mirror: VirtualProtect failed for vtable %p slot %d", (void*)vt, slot);
        return;
    }
    g_hooks[list].push_back({vt, vt[slot]});
    vt[slot] = hook;
    VirtualProtect(&vt[slot], sizeof(void*), old, &old);
    log("mirror: hooked vtable %p slot %d (list %d)", (void*)vt, slot, list);
}

// Shadowed buffers: the application is handed our own memory instead of the driver's
// (reading the driver's write-combined memory back would be very slow). On Unlock the
// written range is copied to the real buffer.
void noteLock(void* self, UINT off, UINT size, void** data) {
    if (t_internal || !data || !*data) return;
    MirrorRes* m = find(self);
    if (!m || !m->shadow) return;
    if (off >= m->bytes) return;
    if (size == 0 || off + size > m->bytes) size = m->bytes - off;
    if (m->shadow->size() != m->bytes) m->shadow->resize(m->bytes);
    m->lockPtr = *data;
    m->lockOff = off;
    m->lockSize = size;
    *data = m->shadow->data() + off;
}

void copyOnUnlock(void* self) {
    if (t_internal) return;
    MirrorRes* m = find(self);
    if (!m || !m->shadow || !m->lockPtr) return;
    memcpy(m->lockPtr, m->shadow->data() + m->lockOff, m->lockSize);
    m->lockPtr = nullptr;
}

HRESULT STDMETHODCALLTYPE Hook_VBLock(IDirect3DVertexBuffer9* self, UINT off, UINT size, void** data, DWORD flags) {
    auto orig = reinterpret_cast<HRESULT(STDMETHODCALLTYPE*)(IDirect3DVertexBuffer9*, UINT, UINT, void**, DWORD)>(origFor(kListVbLock, self));
    HRESULT hr = orig(self, off, size, data, flags);
    if (SUCCEEDED(hr) && !(flags & D3DLOCK_READONLY)) noteLock(self, off, size, data);
    return hr;
}

HRESULT STDMETHODCALLTYPE Hook_IBLock(IDirect3DIndexBuffer9* self, UINT off, UINT size, void** data, DWORD flags) {
    auto orig = reinterpret_cast<HRESULT(STDMETHODCALLTYPE*)(IDirect3DIndexBuffer9*, UINT, UINT, void**, DWORD)>(origFor(kListIbLock, self));
    HRESULT hr = orig(self, off, size, data, flags);
    if (SUCCEEDED(hr) && !(flags & D3DLOCK_READONLY)) noteLock(self, off, size, data);
    return hr;
}

HRESULT STDMETHODCALLTYPE Hook_VBUnlock(IDirect3DVertexBuffer9* self) {
    SlowScope slow__(3);
    auto orig = reinterpret_cast<HRESULT(STDMETHODCALLTYPE*)(IDirect3DVertexBuffer9*)>(origFor(kListVbUnlock, self));
    copyOnUnlock(self);
    HRESULT hr = orig(self);
    if (!t_internal) {
        markDirty(self);
        ++g_unlocks;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hook_IBUnlock(IDirect3DIndexBuffer9* self) {
    SlowScope slow__(3);
    auto orig = reinterpret_cast<HRESULT(STDMETHODCALLTYPE*)(IDirect3DIndexBuffer9*)>(origFor(kListIbUnlock, self));
    copyOnUnlock(self);
    HRESULT hr = orig(self);
    if (!t_internal) {
        markDirty(self);
        ++g_unlocks;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hook_TexUnlockRect(IDirect3DTexture9* self, UINT level) {
    SlowScope slow__(3);
    auto orig = reinterpret_cast<HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT)>(origFor(kListTexUnlockRect, self));
    HRESULT hr = orig(self, level);
    if (!t_internal) {
        markDirty(self);
        ++g_unlocks;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hook_SurfUnlockRect(IDirect3DSurface9* self) {
    auto orig = reinterpret_cast<HRESULT(STDMETHODCALLTYPE*)(IDirect3DSurface9*)>(origFor(kListSurfUnlockRect, self));
    HRESULT hr = orig(self);
    if (!t_internal) markSurfaceDirty(self);
    return hr;
}

// GDI drawing into a texture (GetDC / ReleaseDC) changes it without any Unlock call.
HRESULT STDMETHODCALLTYPE Hook_SurfReleaseDC(IDirect3DSurface9* self, HDC dc) {
    auto orig = reinterpret_cast<HRESULT(STDMETHODCALLTYPE*)(IDirect3DSurface9*, HDC)>(origFor(kListSurfReleaseDC, self));
    HRESULT hr = orig(self, dc);
    if (!t_internal) {
        markSurfaceDirty(self);
        ++g_unlocks;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hook_TexAddDirtyRect(IDirect3DTexture9* self, const RECT* rc) {
    auto orig = reinterpret_cast<HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, const RECT*)>(origFor(kListTexAddDirtyRect, self));
    HRESULT hr = orig(self, rc);
    if (!t_internal) markDirty(self);
    return hr;
}

}  // namespace

InternalScope::InternalScope() { ++t_internal; }
InternalScope::~InternalScope() { --t_internal; }

void setDestroyHandler(void (*fn)(MirrorRes&, void*), void* ctx) {
    g_destroyFn = fn;
    g_destroyCtx = ctx;
}

void forEach(void (*fn)(MirrorRes&, void*), void* ctx) {
    for (auto& kv : g_res) fn(kv.second, ctx);
}

uint32_t takeUnlockCount() {
    uint32_t n = g_unlocks;
    g_unlocks = 0;
    return n;
}

MirrorRes* find(void* p) {
    if (!p) return nullptr;
    auto it = g_res.find(p);
    return it == g_res.end() ? nullptr : &it->second;
}

void markDirty(void* p) {
    if (MirrorRes* r = find(p)) {
        r->dirty = true;
        ++r->content;
    }
}

void markSurfaceDirty(IDirect3DSurface9* s) {
    if (!s) return;
    IDirect3DTexture9* tex = nullptr;
    if (SUCCEEDED(s->GetContainer(__uuidof(IDirect3DTexture9), (void**)&tex)) && tex) {
        markDirty(tex);
        tex->Release();
    }
}

void onCreated(IDirect3DResource9* r, ResKind kind, D3DPOOL pool, DWORD usage, UINT bytes, D3DFORMAT fmt) {
    if (!r) return;
    // An old entry at the same address belongs to a resource that is already gone.
    auto it = g_res.find(r);
    if (it != g_res.end()) eraseEntry(it);
    MirrorRes m;
    m.id = g_nextId++;
    m.kind = kind;
    m.pool = pool;
    m.usage = usage;
    m.bytes = bytes;
    m.format = fmt;
    if (const Tag* t = loadContext()) m.tag = *t;  // created inside a D3DX load: that file's name
    if (kind != ResKind::Tex && pool == D3DPOOL_DEFAULT) m.shadow = new std::vector<uint8_t>();
    const uint64_t id = m.id;
    g_res.emplace(r, std::move(m));

    auto* n = new Notifier(r, id);
    r->SetPrivateData(kNotifierGuid, n, sizeof(IUnknown*), D3DSPD_IUNKNOWN);
    n->Release();  // the resource now holds the only reference

    switch (kind) {
    case ResKind::VB:
        patch(kListVbUnlock, r, kSlotBufferUnlock, (void*)&Hook_VBUnlock);
        patch(kListVbLock, r, kSlotBufferLock, (void*)&Hook_VBLock);
        break;
    case ResKind::IB:
        patch(kListIbUnlock, r, kSlotBufferUnlock, (void*)&Hook_IBUnlock);
        patch(kListIbLock, r, kSlotBufferLock, (void*)&Hook_IBLock);
        break;
    case ResKind::Tex: {
        patch(kListTexUnlockRect, r, kSlotTexUnlockRect, (void*)&Hook_TexUnlockRect);
        patch(kListTexAddDirtyRect, r, kSlotTexAddDirtyRect, (void*)&Hook_TexAddDirtyRect);
        IDirect3DSurface9* s = nullptr;
        if (SUCCEEDED(static_cast<IDirect3DTexture9*>(r)->GetSurfaceLevel(0, &s)) && s) {
            patch(kListSurfUnlockRect, s, kSlotSurfUnlockRect, (void*)&Hook_SurfUnlockRect);
            patch(kListSurfReleaseDC, s, kSlotSurfReleaseDC, (void*)&Hook_SurfReleaseDC);
            s->Release();
        }
        break;
    }
    }
}

}  // namespace mirror

// ---- resource tags (common.h): kept in the registry entry ----
// The device is created without D3DCREATE_MULTITHREADED, so resources are created, tagged and looked up
// on BVE's thread, like every other use of the registry.
void tagExplicit(void* resource, TagKind kind, const std::wstring& name) {
    // (D3DX creates a loaded mesh's buffers and a loaded texture through DeviceProxy while the load
    // context is set, so this normally states the same tag again)
    if (MirrorRes* m = mirror::find(resource)) m->tag = Tag{kind, name};
}

const Tag* tagOf(void* resource) {
    const MirrorRes* m = mirror::find(resource);
    return m && m->tag.kind != TagKind::None ? &m->tag : nullptr;
}

bool findTag(void* resource, Tag* out) {
    const Tag* t = tagOf(resource);
    if (t && out) *out = *t;
    return t != nullptr;
}

}  // namespace bl
