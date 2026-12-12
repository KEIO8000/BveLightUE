// Meshes of the link: what a draw's buffers make (meshId), faces laid on top of each other lifted apart
// (liftCoplanar), the mesh record, and the deformed copies of objects stretched at a slant (shearVariant).
#include "uelink.h"
#include "uelink_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bl {

namespace {

// The model a part made from a vertex buffer belongs to (units_) and the key of its layers (layers_): the buffer
// with its contents.
uint64_t unitKey(const MirrorRes& vb) { return vb.id * 1000003ull + vb.content; }

}  // namespace

const std::vector<uint8_t>* UeLink::readBuffer(IDirect3DResource9* r, bool index) {
    auto it = bufCache_.find(r);
    if (it != bufCache_.end()) return it->second.empty() ? nullptr : &it->second;
    std::vector<uint8_t>& v = bufCache_[r];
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

uint32_t UeLink::meshId(const FrameRecord& rec, const Cmd& c, const PipeKey& pk, const VertexLayout& L, bool* final) {
    if (final) *final = false;
    if (L.posOff < 0 || L.posFloat4 || c.stride == 0) return blf::kNone;
    const bool vArena = (c.geo & GF_VTX_ARENA) != 0, iArena = (c.geo & GF_IDX_ARENA) != 0;
    MirrorRes* vbM = vArena ? nullptr : mirror::find(c.vb);
    MirrorRes* ibM = (c.geo & GF_IDX_MIRROR) ? mirror::find(c.ib) : nullptr;
    if ((!vArena && !vbM) || ((c.geo & GF_IDX_MIRROR) && !ibM)) return blf::kNone;
    MeshKey k;
    memset(&k, 0, sizeof k);
    // Geometry drawn from user memory (BVE deforms Structure.PutBetween objects on the CPU and
    // draws them this way) has no buffer to name it: it is named by its contents instead, so the
    // same shape is sent once however often it is drawn.
    auto fnv = [](const uint8_t* p, size_t n) {
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
        return h;
    };
    if (vArena) {
        if ((size_t)c.arenaVtx + c.arenaVtxBytes > rec.arena.size()) return blf::kNone;
        k.vbId = fnv(rec.arena.data() + c.arenaVtx, c.arenaVtxBytes);
        k.vbVer = c.arenaVtxBytes;
    } else {
        k.vbId = vbM->id;
        k.vbVer = vbM->content;
        k.vbOffset = c.vbOffset;
    }
    if (iArena) {
        if ((size_t)c.arenaIdx + c.arenaIdxBytes > rec.arena.size()) return blf::kNone;
        k.ibId = fnv(rec.arena.data() + c.arenaIdx, c.arenaIdxBytes);
        k.ibVer = c.arenaIdxBytes;
    } else {
        k.ibId = ibM ? ibM->id : 0;
        k.ibVer = ibM ? ibM->content : 0;
    }
    k.stride = c.stride;
    k.start = c.start;
    k.count = c.count;
    k.baseVertex = c.baseVertex;
    k.layout = pk.layout;
    k.topology = c.topology;
    k.geo = c.geo;
    auto it = meshIds_.find(k);
    if (it != meshIds_.end()) {
        if (it->second != blf::kNone && !meshOnSide(it->second)) {
            // given back on the other side: the same record again, within the frame's budget
            if (overBudget()) {
                ++deferredThisFrame;
                return blf::kNone;
            }
            resendMesh(it->second);
        }
        if (final) *final = true;
        return it->second;
    }
    // new: next frame (not remembered as "no mesh"). The later parts of the same model wait as
    // well: the parts must be made in drawing order (liftCoplanar).
    if (overBudget() || (vbM && deferredVbs_.count(vbM->id))) {
        ++deferredThisFrame;
        if (vbM) deferredVbs_.insert(vbM->id);
        return blf::kNone;
    }
    if (vArena || iArena) {
        // a shape that changes every frame would fill the other side with meshes: give up on those
        if (arenaMeshesThisFrame_ >= 64 || arenaMeshes_ >= 200000) return blf::kNone;
        ++arenaMeshesThisFrame_;
        ++arenaMeshes_;
    }
    uint32_t& id = meshIds_[k];
    id = blf::kNone;
    if (final) *final = true;  // whatever comes of it below is what this key gives from now on
    // (a mesh that takes long is logged with its parts: one shape took a second after a station jump)
    const double m0 = nowSec();
    double mRead = m0, mBuilt = m0, mLift = m0, mSent = m0;
    struct SlowMesh {
        UeLink* self; const double& m0; const double& mRead; const double& mBuilt; const double& mLift; const double& mSent;
        const uint32_t& id; const Cmd& c; size_t vbBytes = 0;
        ~SlowMesh() {
            const double t = nowSec();
            if ((t - m0) * 1000.0 > 20.0 && self->slowLogBudget_ > 0) {
                --self->slowLogBudget_;
                Tag tag;
                const bool tagged = !(c.geo & GF_VTX_ARENA) && findTag(c.vb, &tag) && !tag.name.empty();
                log("ue slow: mesh %u took %.0f ms = read %.0f + build %.0f + layers %.0f + send %.0f + lamps %.0f | %u indices, vertex buffer %.1f MB, %s", id,
                    (t - m0) * 1000.0, (mRead - m0) * 1000.0, (mBuilt - mRead) * 1000.0, (mLift - mBuilt) * 1000.0, (mSent - mLift) * 1000.0,
                    (t - mSent) * 1000.0, c.count, vbBytes / 1048576.0, tagged ? narrow(tag.name).c_str() : "(no file)");
            }
        }
    } slowMesh{this, m0, mRead, mBuilt, mLift, mSent, id, c};

    const uint8_t* vsrc = nullptr;
    size_t vbytes = 0;
    if (vArena) {
        vsrc = rec.arena.data() + c.arenaVtx;
        vbytes = c.arenaVtxBytes;
    } else {
        const std::vector<uint8_t>* vb = readBuffer(c.vb, false);
        if (!vb || c.vbOffset >= vb->size()) return id;
        vsrc = vb->data() + c.vbOffset;
        vbytes = vb->size() - c.vbOffset;
        slowMesh.vbBytes = vb->size();
    }
    mRead = nowSec();
    std::vector<uint32_t> src;
    src.reserve(c.count);
    if (iArena) {
        const bool i32 = (c.geo & GF_IDX32) != 0;
        const uint8_t* ip = rec.arena.data() + c.arenaIdx;
        if ((size_t)c.count * (i32 ? 4 : 2) > c.arenaIdxBytes) return id;
        for (uint32_t i = 0; i < c.count; ++i) {
            uint32_t v = i32 ? ((const uint32_t*)ip)[i] : ((const uint16_t*)ip)[i];
            src.push_back((uint32_t)((int64_t)v + c.baseVertex));
        }
    } else if (c.geo & GF_IDX_MIRROR) {
        const std::vector<uint8_t>* ib = readBuffer(c.ib, true);
        const bool i32 = ibM->format == D3DFMT_INDEX32;
        if (!ib || (size_t)(c.start + c.count) * (i32 ? 4 : 2) > ib->size()) return id;
        for (uint32_t i = 0; i < c.count; ++i) {
            uint32_t v = i32 ? ((const uint32_t*)ib->data())[c.start + i] : ((const uint16_t*)ib->data())[c.start + i];
            src.push_back((uint32_t)((int64_t)v + c.baseVertex));
        }
    } else {
        for (uint32_t i = 0; i < c.count; ++i) src.push_back(c.start + i);
    }
    std::vector<uint32_t> tri;
    if (c.topology == D3DPT_TRIANGLELIST) {
        tri.assign(src.begin(), src.begin() + (src.size() / 3) * 3);
    } else {  // strip
        for (size_t i = 0; i + 2 < src.size(); ++i) {
            uint32_t a = src[i], b = src[i + 1], d = src[i + 2];
            if (a == b || b == d || a == d) continue;
            if (i & 1) std::swap(a, b);
            tri.push_back(a), tri.push_back(b), tri.push_back(d);
        }
    }
    std::unordered_map<uint32_t, uint32_t> remap;
    std::vector<float> pos, nrm, uv;
    std::vector<uint32_t> idx;
    idx.reserve(tri.size());
    for (uint32_t v : tri) {
        if ((size_t)v * c.stride + c.stride > vbytes) return id;
        auto r = remap.find(v);
        if (r == remap.end()) {
            const uint8_t* p = vsrc + (size_t)v * c.stride;
            float t[3];
            memcpy(t, p + L.posOff, 12);
            pos.insert(pos.end(), t, t + 3);
            if (L.normalOff >= 0) {
                memcpy(t, p + L.normalOff, 12);
                nrm.insert(nrm.end(), t, t + 3);
            }
            if (L.uvOff >= 0) {
                memcpy(t, p + L.uvOff, 8);
                uv.insert(uv.end(), t, t + 2);
            }
            r = remap.emplace(v, (uint32_t)remap.size()).first;
        }
        idx.push_back(r->second);
    }
    if (idx.empty()) return id;
    mBuilt = nowSec();
    if (!vArena && !iArena) liftCoplanar(unitKey(*vbM), c.start, pos, nrm, idx);
    mLift = nowSec();

    id = nextMesh_++;
    MeshData& md = meshData_[id];
    md.pos = std::move(pos);
    md.nrm = std::move(nrm);
    md.uv = std::move(uv);
    md.idx = std::move(idx);
    sendMesh(id, md);
    {
        // its model, for giving it back later (releaseUnused); geometry from user memory stands alone
        const uint64_t unit = vArena ? (0x8000000000000000ull | id) : unitKey(*vbM);
        noteMesh(id, &k, nullptr, unit, vArena ? 0 : vbM->id, vArena || iArena, md);
        if (!vArena && !iArena) units_[unit].layers = true;  // the layers_ key liftCoplanar used above
        if (!releasedMeshKeys_.empty() && releasedMeshKeys_.erase(meshKeyHash(k))) ++relTotal_.remade, ++relWindow_.remade;  // forgotten, now made anew
    }
    mSent = nowSec();
    // The lights it carries are asked for by the draws (lightsFor), not here: they depend on the scenario
    // and on the texture of the draw, and both change under a mesh that stays. Kept for that: what they
    // depend on of the mesh itself and of its material (a part of a model has one), as plain values.
    LightInput in;
    {
        Tag tag;
        if (!vArena && findTag(c.vb, &tag) && !tag.name.empty()) in.file = std::move(tag.name);
        in.name = in.file.empty() ? std::string("(no file)") : narrow(in.file);
    }
    in.vb = vbM ? vbM->id : 0;
    in.stride = c.stride;
    in.posOff = L.posOff;
    if (c.drawConst < rec.draws.size()) {
        const DrawConstants& dc = rec.draws[c.drawConst];
        in.hasMaterial = true;
        memcpy(in.diffuse, dc.matDiffuse, sizeof in.diffuse);
        memcpy(in.emissive, dc.matEmissive, sizeof in.emissive);
        in.vertexColors = (dc.flags & DF_HAS_COLOR) != 0;
    }
    if (c.pass < rec.passes.size()) in.lit = (rec.passes[c.pass].cb.flags & PF_LIGHTING) ? 1 : 0;
    meshLook_[id].in = std::move(in);
    return id;
}

// Faces laid on top of each other. Direct3D 9 shows what is drawn later when the depth is the
// same; the other side has no such order. So the triangles of a new part that lie on triangles
// drawn before them (earlier parts of the same model, or earlier triangles of the same part) are
// moved a little towards their front. (Otherwise a wall with cut-out windows laid exactly on a dark
// window face can come out as a plain box.)
//
// How far: usually 4 mm above the highest face underneath. Authors also put faces 1 mm or so in
// front of others on purpose, and those may come *before* in drawing order: a face is never moved
// past one that was in front of it (a fixed 4 mm would do that in many models).
void UeLink::liftCoplanar(uint64_t vbKey, uint32_t order, std::vector<float>& pos, const std::vector<float>& nrm, const std::vector<uint32_t>& idx) {
    const float kStep = layerStep_;  // [UE] LayerStepTenthMm (readSettings): 4 mm
    if (kStep <= 0) return;
    const float kSame = 5e-5f;      // closer than this = the same plane (0.05 mm)
    const float kNear = 0.02f;      // faces up to 2 cm in front are looked at
    const float kMin = 3e-4f;       // the least distance kept between two faces (0.3 mm)
    auto& planes = layers_[vbKey];
    struct New { uint64_t key; LayerTri t; };
    std::vector<New> added;
    added.reserve(idx.size() / 3);
    // The earlier triangles of this part, by axis and 1 mm step of their distance: look() only takes
    // those of the same axis within kNear (2 cm), so only 43 steps need looking at. Going through all
    // of them made a large ground mesh take over a second.
    std::unordered_map<int64_t, std::vector<uint32_t>> addedAt;
    auto addedKey = [](int ax, int64_t dq) { return dq * 4 + ax; };
    std::vector<float> disp(pos.size(), 0.0f);
    bool any = false;
    size_t checks = 0;
    for (size_t i = 0; i + 2 < idx.size(); i += 3) {
        const float* a = &pos[(size_t)idx[i] * 3];
        const float* b = &pos[(size_t)idx[i + 1] * 3];
        const float* c = &pos[(size_t)idx[i + 2] * 3];
        const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
        const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (len < 1e-10f) continue;
        for (float& x : n) x /= len;
        if (nrm.size() == pos.size()) {  // the front is where the vertex normals point
            float sum = 0;
            for (int k = 0; k < 3; ++k) {
                const float* vn = &nrm[(size_t)idx[i + k] * 3];
                sum += vn[0] * n[0] + vn[1] * n[1] + vn[2] * n[2];
            }
            if (sum < 0) for (float& x : n) x = -x;
        }
        LayerTri t{};
        // in the plane: drop the axis the normal points along most
        const int ax = std::fabs(n[0]) > std::fabs(n[1]) ? (std::fabs(n[0]) > std::fabs(n[2]) ? 0 : 2) : (std::fabs(n[1]) > std::fabs(n[2]) ? 1 : 2);
        const int u = (ax + 1) % 3, v = (ax + 2) % 3;
        const float* vs[3] = {a, b, c};
        for (int k = 0; k < 3; ++k) {
            t.p[k][0] = vs[k][u];
            t.p[k][1] = vs[k][v];
        }
        for (int k = 0; k < 2; ++k) {
            t.lo[k] = std::min(t.p[0][k], std::min(t.p[1][k], t.p[2][k]));
            t.hi[k] = std::max(t.p[0][k], std::max(t.p[1][k], t.p[2][k]));
        }
        t.axis = (uint8_t)ax;
        t.d = n[0] * a[0] + n[1] * a[1] + n[2] * a[2];
        t.at = t.d;
        t.order = ((uint64_t)order << 32) | (uint32_t)(i / 3);
        const int64_t q[3] = {(int64_t)std::lround(n[0] * 500), (int64_t)std::lround(n[1] * 500), (int64_t)std::lround(n[2] * 500)};  // normals to 0.002
        auto key = [&](int64_t dq) {
            uint64_t h = 1469598103934665603ull;
            for (int64_t x : q) h = (h ^ (uint64_t)x) * 1099511628211ull;
            return (h ^ (uint64_t)dq) * 1099511628211ull;
        };
        const int64_t dq = (int64_t)std::floor(t.d * 1000.0f);  // 1 mm steps
        float below = -1e30f, above = 1e30f;  // the highest face under this one / the lowest face kept in front
        auto look = [&](const LayerTri& o) {
            if (o.axis != t.axis || o.d > t.d + kNear || o.d < t.d - kNear) return;
            const bool under = o.d <= t.d + kSame;
            if (under ? o.at <= below : o.at >= above) return;  // would change nothing
            if (o.hi[0] - t.lo[0] < 1e-3f || t.hi[0] - o.lo[0] < 1e-3f || o.hi[1] - t.lo[1] < 1e-3f || t.hi[1] - o.lo[1] < 1e-3f) return;
            // do the two triangles overlap by more than a millimetre? (separating axes: the edges of both)
            ++checks;
            for (int w = 0; w < 2; ++w) {
                const float (*tp)[2] = w ? o.p : t.p;
                const float (*op)[2] = w ? t.p : o.p;
                const float area = (tp[1][0] - tp[0][0]) * (tp[2][1] - tp[0][1]) - (tp[1][1] - tp[0][1]) * (tp[2][0] - tp[0][0]);
                const float sign = area < 0 ? -1.0f : 1.0f;
                for (int k = 0; k < 3; ++k) {
                    const float ex = tp[(k + 1) % 3][0] - tp[k][0], ey = tp[(k + 1) % 3][1] - tp[k][1];
                    const float el = std::sqrt(ex * ex + ey * ey);
                    if (el < 1e-9f) continue;
                    const float nx = sign * ey / el, ny = -sign * ex / el;  // points away from the triangle
                    float least = 1e30f;
                    for (int j = 0; j < 3; ++j) least = std::min(least, (op[j][0] - tp[k][0]) * nx + (op[j][1] - tp[k][1]) * ny);
                    if (least > -1e-3f) return;  // the other one lies outside this edge (or reaches in by less than 1 mm)
                }
            }
            if (under) below = o.at;
            else above = o.at;
        };
        for (int64_t step = -20; step <= 20 && checks < 400000; ++step) {
            auto it = planes.find(key(dq + step));
            if (it == planes.end()) continue;
            for (const LayerTri& o : it->second) look(o);  // all of them were drawn before this part
        }
        for (int64_t step = -21; step <= 21 && checks < 400000; ++step) {  // earlier triangles of this part
            auto it = addedAt.find(addedKey(ax, dq + step));
            if (it == addedAt.end()) continue;
            for (uint32_t j : it->second) {
                if (checks >= 400000) break;
                look(added[j].t);
            }
        }
        if (below > -1e29f && below + kMin > t.at) {
            float want = below + kStep;
            if (above < 1e29f && want > above - kMin) want = std::max(below + kMin, std::min(above - kMin, (below + above) * 0.5f + 0.0f));
            if (above < 1e29f && want >= above) want = (below + above) * 0.5f;
            if (want > t.at) {
                const float lift = want - t.d;
                t.at = want;
                any = true;
                ++liftedTris;
                for (int k = 0; k < 3; ++k) {
                    float* dv = &disp[(size_t)idx[i + k] * 3];
                    const float need = lift - (dv[0] * n[0] + dv[1] * n[1] + dv[2] * n[2]);
                    if (need > 0) for (int j = 0; j < 3; ++j) dv[j] += n[j] * need;
                }
            }
        }
        addedAt[addedKey(ax, dq)].push_back((uint32_t)added.size());
        added.push_back({key(dq), t});
    }
    for (const New& x : added) planes[x.key].push_back(x.t);
    layerTris_ += added.size();
    if (any) for (size_t i = 0; i < pos.size(); ++i) pos[i] += disp[i];
}

void UeLink::sendMesh(uint32_t id, const MeshData& md) {
    blf::Mesh h{id, (uint32_t)(md.pos.size() / 3), (uint32_t)md.idx.size(),
                (md.nrm.empty() ? 0u : (uint32_t)blf::MESH_NORMALS) | (md.uv.empty() ? 0u : (uint32_t)blf::MESH_UVS), 0};
    std::vector<uint8_t> rec;
    put(rec, &h);
    put(rec, md.pos.data(), md.pos.size());
    put(rec, md.nrm.data(), md.nrm.size());
    put(rec, md.uv.data(), md.uv.size());
    put(rec, md.idx.data(), md.idx.size());
    queueRecord(blf::REC_MESH, rec);
    ++sentMeshes;
}

// Objects stretched at a slant (Structure.PutBetween: a wall, fence or platform edge spanned
// between two tracks) have a world matrix with shear, which an Unreal instance transform cannot
// express. The matrix is split into L (scale and shear, the same from every camera position) and
// a rotation; L is applied to a copy of the mesh, the rotation stays with the instance.
// Returns the id of the deformed mesh and replaces the 3x3 part of w, or returns `mesh` unchanged - or
// kNone, w unchanged, when the copy would have to be sent while the application is behind with reading
// (noteBacklog): the draw waits.
uint32_t UeLink::shearVariant(uint32_t mesh, float* w) {
    const float* r0 = w;
    const float* r1 = w + 4;
    const float* r2 = w + 8;
    auto dot = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const float n0 = dot(r0, r0), n1 = dot(r1, r1), n2 = dot(r2, r2);
    if (n0 < 1e-12f || n1 < 1e-12f || n2 < 1e-12f) return mesh;
    const float d01 = dot(r0, r1), d02 = dot(r0, r2), d12 = dot(r1, r2);
    const float tol = 4e-8f;  // (2e-4)^2: 0.5 cm over 25 m
    const float det = r0[0] * (r1[1] * r2[2] - r1[2] * r2[1]) - r0[1] * (r1[0] * r2[2] - r1[2] * r2[0]) +
                      r0[2] * (r1[0] * r2[1] - r1[1] * r2[0]);
    if (det > 0 && d01 * d01 < tol * n0 * n1 && d02 * d02 < tol * n0 * n2 && d12 * d12 < tol * n1 * n2) return mesh;

    // rows = L * Q (Gram-Schmidt on the rows; Q is a proper rotation)
    float q[3][3], L[3][3] = {};
    const float l00 = std::sqrt(n0);
    for (int k = 0; k < 3; ++k) q[0][k] = r0[k] / l00;
    const float l10 = dot(r1, q[0]);
    float t[3];
    for (int k = 0; k < 3; ++k) t[k] = r1[k] - l10 * q[0][k];
    const float l11 = std::sqrt(dot(t, t));
    if (l11 < 1e-6f) return mesh;
    for (int k = 0; k < 3; ++k) q[1][k] = t[k] / l11;
    q[2][0] = q[0][1] * q[1][2] - q[0][2] * q[1][1];
    q[2][1] = q[0][2] * q[1][0] - q[0][0] * q[1][2];
    q[2][2] = q[0][0] * q[1][1] - q[0][1] * q[1][0];
    L[0][0] = l00;
    L[1][0] = l10, L[1][1] = l11;
    L[2][0] = dot(r2, q[0]), L[2][1] = dot(r2, q[1]), L[2][2] = dot(r2, q[2]);
    if (std::fabs(L[2][2]) < 1e-6f) return mesh;

    VariantKey key;
    memset(&key, 0, sizeof key);
    key.mesh = mesh;
    const float* lv[6] = {&L[0][0], &L[1][0], &L[1][1], &L[2][0], &L[2][1], &L[2][2]};
    for (int k = 0; k < 6; ++k) key.l[k] = (int32_t)std::lround(*lv[k] * 4096.0f);
    auto it = variants_.find(key);
    uint32_t id;
    if (it != variants_.end()) {
        id = it->second;
        if (!meshOnSide(id)) {
            if (backlogged_) return blf::kNone;
            resendMesh(id);  // given back on the other side (it is quick: no time budget)
        }
    } else {
        auto src = meshData_.find(mesh);
        if (src == meshData_.end() || variantsThisFrame_ >= 48 || variants_.size() >= 50000) return mesh;
        if (backlogged_) return blf::kNone;
        ++variantsThisFrame_;
        // normals go through the inverse transpose
        const float a = L[0][0], b = L[1][0], c = L[1][1], d = L[2][0], e = L[2][1], f = L[2][2];
        // inverse of the lower triangular L
        const float i00 = 1 / a, i11 = 1 / c, i22 = 1 / f;
        const float i10 = -b * i00 * i11, i21 = -e * i11 * i22, i20 = -(d * i00 + e * i10) * i22;
        id = nextMesh_++;
        MeshData& md = meshData_[id];
        const MeshData& sm = meshData_.find(mesh)->second;
        md.uv = sm.uv;
        md.idx = sm.idx;
        md.pos.resize(sm.pos.size());
        for (size_t v = 0; v + 2 < sm.pos.size(); v += 3) {
            const float x = sm.pos[v], y = sm.pos[v + 1], z = sm.pos[v + 2];
            md.pos[v] = x * a + y * b + z * d;
            md.pos[v + 1] = y * c + z * e;
            md.pos[v + 2] = z * f;
        }
        md.nrm.resize(sm.nrm.size());
        for (size_t v = 0; v + 2 < sm.nrm.size(); v += 3) {
            const float x = sm.nrm[v], y = sm.nrm[v + 1], z = sm.nrm[v + 2];
            // n' = n * (L^-1)^T
            float nx = x * i00, ny = x * i10 + y * i11, nz = x * i20 + y * i21 + z * i22;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (len > 1e-12f) nx /= len, ny /= len, nz /= len;
            md.nrm[v] = nx, md.nrm[v + 1] = ny, md.nrm[v + 2] = nz;
        }
        if (f < 0)  // mirrored: keep the faces towards the viewer
            for (size_t v = 0; v + 2 < md.idx.size(); v += 3) std::swap(md.idx[v + 1], md.idx[v + 2]);
        sendMesh(id, md);
        {
            // it belongs to the model of the mesh it was made from and goes with it
            const auto bi = meshInfo_.find(mesh);
            noteMesh(id, nullptr, &key, bi != meshInfo_.end() ? bi->second.unit : (0x4000000000000000ull | id), 0, false, md);
        }
        variants_[key] = id;
        variantOf_[id] = VariantOf{mesh, {a, b, c, d, e, f}};
        markLights(id, kLightsCopy);  // the lights of a copy are those of its base mesh, sheared (finishFrame)
        ++sentVariants;
    }
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) w[i * 4 + k] = q[i][k];
    return id;
}

}  // namespace bl
