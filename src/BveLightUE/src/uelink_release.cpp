// Giving back on the link what has not been drawn for a while (releaseUnused): what was sent and where it was
// used, sending it again, forgetting it here, and the "[release]" log line.
#include "uelink.h"
#include "uelink_internal.h"

#include <algorithm>
#include <iterator>
#include <psapi.h>
#include <thread>

namespace bl {

// ---------------------------------------------------------------- giving back (release)

void UeLink::noteMesh(uint32_t id, const MeshKey* key, const VariantKey* vkey, uint64_t unit, uint64_t vb, bool arena, const MeshData& md) {
    MeshInfo& m = meshInfo_[id];
    if (key) m.key = *key;
    if (vkey) m.vkey = *vkey, m.variant = true;
    m.unit = unit;
    m.arena = arena;
    m.bytes = (uint32_t)((md.pos.size() + md.nrm.size() + md.uv.size() + md.idx.size()) * 4);
    Unit& u = units_[unit];
    if (u.meshes.empty()) {
        u.vb = vb;
        if (vb) ++vbUnits_[vb];
    }
    u.meshes.push_back(id);
    u.bytes += m.bytes;
    u.releasedAt = 0;
    heldMeshBytes_ += m.bytes;
    keptMeshBytes_ += m.bytes;
    if (meshUse_.size() <= id) meshUse_.resize((size_t)id + 1 + id / 4, 0), meshSide_.resize(meshUse_.size(), 0);
    meshUse_[id] = std::max(useFrame_, 1u);
    meshSide_[id] = 1;
}

// A mesh the other side gave back, wanted again: the same record under the same id. (Should the
// application not have taken in the release yet, it has the same mesh still: either way it is right.)
void UeLink::resendMesh(uint32_t id) {
    const auto md = meshData_.find(id);
    const auto mi = meshInfo_.find(id);
    if (md == meshData_.end() || mi == meshInfo_.end() || id >= meshSide_.size()) return;
    sendMesh(id, md->second);
    meshSide_[id] = 1;
    heldMeshBytes_ += mi->second.bytes;
    const auto ui = units_.find(mi->second.unit);
    if (ui != units_.end()) ui->second.releasedAt = 0;
    ++relTotal_.meshesAgain, ++relWindow_.meshesAgain;
}

void UeLink::resendMaterial(uint32_t id) {
    const auto mi = matInfo_.find(id);
    if (mi == matInfo_.end() || id >= matSide_.size()) return;
    if (mi->second.tex) {
        const auto ti = textures_.find(mi->second.tex);
        if (ti != textures_.end()) ++ti->second.refs;
    }
    std::vector<uint8_t> rec;
    put(rec, &mi->second.rec);
    queueRecord(blf::REC_MATERIAL, rec);
    matSide_[id] = 1;
    mi->second.releasedAt = 0;
    ++relTotal_.materialsAgain, ++relWindow_.materialsAgain;
}

// At least `sec` of driving since `frame` (0: never).
bool UeLink::drivenSince(uint32_t frame, double sec) const {
    if (frame == 0 || camMarks_.empty()) return false;
    return drivenSec_ - camMarks_[std::min<size_t>(frame >> 4, camMarks_.size() - 1)].t >= sec;
}

// Last used in `frame` (0: never), and that long enough ago: [UE] ReleaseAfterSec of driving since, and
// the camera then more than [UE] ReleaseFarM from where it is now - or in an earlier world (a jump
// started a new one since: what was there is nowhere near). The distance keeps whatever the application
// still shows behind the camera (KeepBehind) and what stands around a train that waits at a station.
bool UeLink::unusedFor(uint32_t frame) const {
    if (frame == 0 || camMarks_.empty()) return false;
    const CamMark& m = camMarks_[std::min<size_t>(frame >> 4, camMarks_.size() - 1)];
    if (drivenSec_ - m.t < releaseAfter_) return false;
    if (m.world != trackResets) return true;
    const double dx = m.pos[0] - viewInv_[12], dy = m.pos[1] - viewInv_[13], dz = m.pos[2] - viewInv_[14];
    return dx * dx + dy * dy + dz * dz > releaseFar_ * releaseFar_;
}

// Gives a model back on the other side: its parts and their deformed copies that are there. This side
// keeps them (resendMesh).
void UeLink::releaseUnit(uint64_t key, std::vector<uint32_t>& ids) {
    auto ui = units_.find(key);
    if (ui == units_.end()) return;
    for (uint32_t id : ui->second.meshes) {
        if (!meshOnSide(id)) continue;
        const auto mi = meshInfo_.find(id);
        const uint32_t bytes = mi != meshInfo_.end() ? mi->second.bytes : 0;
        heldMeshBytes_ -= std::min<uint64_t>(heldMeshBytes_, bytes);
        relWindow_.meshBytes += bytes, relTotal_.meshBytes += bytes;
        ++relWindow_.meshes, ++relTotal_.meshes;
        meshSide_[id] = 0;
        ids.push_back(id);
    }
    ui->second.releasedAt = std::max(useFrame_, 1u);
    ++relWindow_.units, ++relTotal_.units;
}

// Forgets a model that the other side gave back long ago: its parts and their deformed copies, their
// lights, the layers they were laid on, and - with the last model of the vertex buffer - what was found
// out about the buffer's lamps (made again with the parts, the light of a rule must find its first part
// again). Should BVE draw it once more, it is made anew under new ids.
void UeLink::forgetUnit(uint64_t key) {
    auto ui = units_.find(key);
    if (ui == units_.end()) return;
    Unit& u = ui->second;
    for (uint32_t id : u.meshes) {
        auto mi = meshInfo_.find(id);
        if (mi != meshInfo_.end()) {
            const MeshInfo& m = mi->second;
            if (m.variant) {
                variants_.erase(m.vkey);
                variantOf_.erase(id);  // (remembered draws never point at a copy's entry: finishFrame)
            } else {
                meshIds_.erase(m.key);
                releasedMeshKeys_.insert(meshKeyHash(m.key));
            }
            if (m.arena && arenaMeshes_) --arenaMeshes_;
            if (meshOnSide(id)) heldMeshBytes_ -= std::min<uint64_t>(heldMeshBytes_, m.bytes);  // (not expected: only given-back models are forgotten)
            keptMeshBytes_ -= std::min<uint64_t>(keptMeshBytes_, m.bytes);
            meshInfo_.erase(mi);
        }
        {
            auto md = meshData_.find(id);
            if (md != meshData_.end()) {
                trashMeshes_.push_back(std::move(md->second));  // freed on a thread of its own (releaseUnused)
                meshData_.erase(md);
            }
        }
        meshLights_.erase(id);
        meshLook_.erase(id);
        if (signalMeshes_.erase(id))
            for (auto it = signalLights_.begin(); it != signalLights_.end();) it = (it->first >> 32) == id ? signalLights_.erase(it) : std::next(it);
        if (id < meshUse_.size()) meshUse_[id] = 0, meshSide_[id] = 0;
    }
    if (u.layers) {
        auto li = layers_.find(key);
        if (li != layers_.end()) {
            for (const auto& p : li->second) layerTris_ -= std::min<uint64_t>(layerTris_, p.second.size());
            trashLayers_.push_back(std::move(li->second));  // (freeing the layers of a large model took 7 ms)
            layers_.erase(li);
        }
    }
    if (u.vb) {
        auto vi = vbUnits_.find(u.vb);
        if (vi != vbUnits_.end() && --vi->second == 0) {
            vbUnits_.erase(vi);
            lightBuffers_.erase(u.vb);
            standIn_.erase(u.vb);
            vbLamps_.erase(u.vb);
            vbPainted_.erase(u.vb);
        }
    }
    ++relWindow_.forgotUnits, ++relTotal_.forgotUnits;
    units_.erase(ui);
}

void UeLink::sendRelease(uint32_t kind, const std::vector<uint32_t>& ids) {
    for (size_t at = 0; at < ids.size(); at += 8192) {
        const blf::Release h{kind, (uint32_t)std::min<size_t>(8192, ids.size() - at)};
        std::vector<uint8_t> rec;
        rec.reserve(sizeof h + h.count * 4);
        put(rec, &h);
        put(rec, ids.data() + at, h.count);
        queueRecord(blf::REC_RELEASE, rec);
    }
}

// BVE's thread, every 30 frames (submit; the second half of the last frame is done). While the other
// side holds more than [UE] ReleaseKeepMB, models and textures no draw has used for long enough (and
// far away) are given back there, the longest unused first, until it holds an eighth less. A texture
// goes with all its materials: on its own a material holds next to nothing, and the same materials come
// back at every station of a line (given back alone, many of them were sent again). At most
// [UE] ReleaseMs a pass (giving back all at once makes a long frame: renderer12's sweep); the rest waits
// for the next pass. The application spreads its own part over its frames.
// Then, whatever the other side holds: models given back are forgotten here too while the copies kept
// here exceed [UE] ForgetKeepMB (forgetUnit), materials given back [UE] ForgetAfterSec ago.
void UeLink::releaseUnused() {
    lastReleaseFrame_ = useFrame_;
    releaseIdle_ = false;
    if (camMarks_.empty()) return;
    const double t0 = nowSec();
    if (releasedMeshKeys_.size() > 200000) releasedMeshKeys_.clear();  // (only for counting what is made anew)
    std::vector<uint32_t> mats, meshes, texs;
    double tEnd = 0;  // (set where each of the two passes below starts)
    if (heldMeshBytes_ + heldTexBytes_ > releaseKeep_) {
        auto dropMaterial = [&](uint32_t id) {
            auto it = matInfo_.find(id);
            if (it == matInfo_.end() || !matOnSide(id)) return;
            const uint32_t used = id < matUse_.size() ? matUse_[id] : 0;
            if (it->second.tex) {
                auto ti = textures_.find(it->second.tex);
                if (ti != textures_.end()) {
                    if (ti->second.refs) --ti->second.refs;
                    ti->second.lastUse = std::max(ti->second.lastUse, used);
                }
            }
            matSide_[id] = 0;
            it->second.releasedAt = std::max(useFrame_, 1u);
            mats.push_back(id);
        };
        // The materials on the other side, by texture: a texture is a candidate when none of them has
        // been used for long enough; a material without a texture goes as soon as that holds for it.
        // (This look over everything takes about a millisecond on a large route; the time limit is for
        // the giving back below - counting the look as well, nothing would be given back any more once
        // a few thousand textures are known.)
        struct TexUse {
            uint32_t used = 0;
            bool unused = true;
        };
        std::unordered_map<uint64_t, TexUse> byTex;
        byTex.reserve(textures_.size());
        std::vector<uint32_t> loose;
        for (const auto& mi : matInfo_) {
            if (!matOnSide(mi.first)) continue;
            const uint32_t used = mi.first < matUse_.size() ? matUse_[mi.first] : 0;
            const bool unused = unusedFor(used);
            if (!mi.second.tex) {
                if (unused) loose.push_back(mi.first);
                continue;
            }
            TexUse& tu = byTex[mi.second.tex];
            tu.used = std::max(tu.used, used);
            tu.unused = tu.unused && unused;
        }
        for (uint32_t id : loose) dropMaterial(id);

        struct Cand {
            uint32_t used;
            bool tex;
            uint64_t key, bytes;
        };
        std::vector<Cand> cands;
        for (const auto& u : units_) {
            if (u.second.releasedAt) continue;  // nothing of it on the other side
            uint32_t used = 0;
            for (uint32_t m : u.second.meshes) used = std::max(used, m < meshUse_.size() ? meshUse_[m] : 0u);
            if (unusedFor(used)) cands.push_back({used, false, u.first, u.second.bytes});
        }
        std::vector<uint64_t> unsent;  // looked at but never sent (a format that could not be read): nothing to give back there
        for (const auto& t : textures_) {
            const TexState& ts = t.second;
            if (ts.pending || !unusedFor(ts.lastUse)) continue;
            const auto tu = byTex.find(t.first);
            if (tu != byTex.end() && !tu->second.unused) continue;  // a material of it is still in use
            const uint32_t used = tu != byTex.end() ? std::max(ts.lastUse, tu->second.used) : ts.lastUse;
            if (ts.bytes) cands.push_back({used, true, t.first, ts.bytes});
            else if (tu == byTex.end() && !ts.refs) unsent.push_back(t.first);
        }
        for (uint64_t id : unsent) textures_.erase(id);
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.used < b.used; });
        const uint64_t target = releaseKeep_ - releaseKeep_ / 8;
        tEnd = nowSec() + releaseMs_ / 1000.0;
        std::unordered_set<uint64_t> texGoing;
        uint64_t texPending = 0;  // the textures chosen to go: given back below, after their materials
        for (const Cand& c : cands) {
            const uint64_t held = heldMeshBytes_ + heldTexBytes_;
            if (held - std::min(held, texPending) <= target || nowSec() > tEnd) break;
            if (c.tex) {
                if (texGoing.insert(c.key).second) texPending += c.bytes;
            } else {
                releaseUnit(c.key, meshes);
            }
        }
        if (!texGoing.empty()) {
            // the textures that go take their materials with them (the instance groups drawn with
            // those go on the other side)
            for (const auto& mi : matInfo_)
                if (mi.second.tex && matOnSide(mi.first) && texGoing.count(mi.second.tex)) dropMaterial(mi.first);
            for (uint64_t key : texGoing) {
                auto ti = textures_.find(key);
                if (ti == textures_.end() || ti->second.refs) continue;
                heldTexBytes_ -= std::min<uint64_t>(heldTexBytes_, ti->second.bytes);
                relWindow_.texBytes += ti->second.bytes, relTotal_.texBytes += ti->second.bytes;
                ++relWindow_.textures, ++relTotal_.textures;
                texs.push_back((uint32_t)key);
                releasedTex_.insert(key);
                textures_.erase(ti);  // (read from BVE's texture again if it is wanted again)
            }
            if (releasedTex_.size() > 200000) releasedTex_.clear();
        }
        relWindow_.materials += (uint32_t)mats.size(), relTotal_.materials += (uint32_t)mats.size();
        releaseIdle_ = mats.empty() && meshes.empty() && texs.empty();  // nothing could go: look again less often
    }
    tEnd = nowSec() + releaseMs_ / 1000.0;
    // Forgotten here as well: models the other side gave back, the longest ago first, while what is
    // kept here of them (data and layers) exceeds [UE] ForgetKeepMB - made anew they cost what they cost
    // the first time (63 ms for a large road, laying its faces), so only when the copies grow large.
    // Materials hold next to nothing: those not wanted for [UE] ForgetAfterSec go.
    const uint64_t keptNow = keptMeshBytes_ + layerTris_ * sizeof(LayerTri);
    if (keptNow > forgetKeep_) {
        std::vector<std::pair<uint32_t, uint64_t>> forget;  // (released at, unit)
        for (const auto& u : units_) {
            if (!u.second.releasedAt) continue;
            // only what is also out of use here: after a restart of the application every unit counts
            // as given back (forgetOtherSide), including the ones in view that are about to be sent again
            uint32_t used = 0;
            for (uint32_t m : u.second.meshes) used = std::max(used, m < meshUse_.size() ? meshUse_[m] : 0u);
            if (unusedFor(used)) forget.push_back({u.second.releasedAt, u.first});
        }
        std::sort(forget.begin(), forget.end());
        const uint64_t forgetTarget = forgetKeep_ - forgetKeep_ / 8;
        for (const auto& f : forget) {
            if (keptMeshBytes_ + layerTris_ * sizeof(LayerTri) <= forgetTarget || nowSec() > tEnd) break;
            forgetUnit(f.second);
        }
    }
    if (forgetAfter_ > 0) {
        for (auto it = matInfo_.begin(); it != matInfo_.end();) {
            if (it->second.releasedAt && !matOnSide(it->first) && drivenSince(it->second.releasedAt, forgetAfter_)) {
                matIds_.erase(it->second.key);
                if (it->first < matUse_.size()) matUse_[it->first] = 0;
                ++relWindow_.forgotMaterials, ++relTotal_.forgotMaterials;
                it = matInfo_.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (!trashMeshes_.empty() || !trashLayers_.empty()) {
        // what was forgotten is freed on a thread of its own: many small blocks, not BVE's time
        std::thread([m = std::move(trashMeshes_), l = std::move(trashLayers_)]() mutable {
            m.clear();
            l.clear();
        }).detach();
        trashMeshes_.clear();
        trashLayers_.clear();
    }
    // to the other side: the instance groups of a material or mesh go before the textures they show
    sendRelease(blf::RELEASE_MATERIAL, mats);
    sendRelease(blf::RELEASE_MESH, meshes);
    sendRelease(blf::RELEASE_TEXTURE, texs);
    const double ms = (nowSec() - t0) * 1000.0;
    relWindow_.worstMs = std::max(relWindow_.worstMs, ms);
    relTotal_.worstMs = std::max(relTotal_.worstMs, ms);
    if (ms > 5.0 && slowLogBudget_ > 0) {
        --slowLogBudget_;
        log("ue slow: giving back took %.1f ms (%zu materials, %zu meshes, %zu textures)", ms, mats.size(), meshes.size(), texs.size());
    }
}

// "[release]" every 10 s: what is held on both sides' behalf, what was given back and sent again.
void UeLink::logMemory(double now) {
    if (now - memLogAt_ < 10.0) return;
    memLogAt_ = now;
    size_t looks = 0;
    for (const auto& t : textures_) looks += t.second.grid.capacity() * sizeof(TexCell) + t.second.spots.capacity() * sizeof(TexSpot);
    size_t dataBytes = 0;
    for (const auto& m : meshData_) dataBytes += (m.second.pos.capacity() + m.second.nrm.capacity() + m.second.uv.capacity() + m.second.idx.capacity()) * 4;
    size_t onSide = 0, matsOnSide = 0;
    for (const auto& m : meshInfo_) onSide += meshOnSide(m.first) ? 1 : 0;
    for (const auto& m : matInfo_) matsOnSide += matOnSide(m.first) ? 1 : 0;
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof pmc;
    K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof pmc);
    const double mb = 1.0 / 1048576.0;
    log("[release] on the other side: %zu meshes (%.1f MB), %zu textures (%.1f MB), %zu materials | kept here: %zu meshes in %zu models (%.1f MB data, %.1f MB layers), %zu textures' looks (%.1f MB), %zu materials | "
        "given back in 10 s: %u meshes (%.1f MB) in %u models, %u textures (%.1f MB), %u materials, longest pass %.2f ms; since the start: %u meshes (%.1f MB), %u textures (%.1f MB), %u materials, longest %.2f ms | "
        "sent again in 10 s: %u meshes, %u textures, %u materials (since the start %u / %u / %u) | forgotten here: %u models, %u materials (since the start %u / %u), made anew %u | memo %zu, map %zu, ids mesh %u material %u | private %.0f MB",
        onSide, heldMeshBytes_ * mb, textures_.size(), heldTexBytes_ * mb, matsOnSide, meshInfo_.size(), units_.size(), dataBytes * mb, layerTris_ * sizeof(LayerTri) * mb, textures_.size(), looks * mb, matInfo_.size(),
        relWindow_.meshes, relWindow_.meshBytes * mb, relWindow_.units, relWindow_.textures, relWindow_.texBytes * mb, relWindow_.materials, relWindow_.worstMs,
        relTotal_.meshes, relTotal_.meshBytes * mb, relTotal_.textures, relTotal_.texBytes * mb, relTotal_.materials, relTotal_.worstMs,
        relWindow_.meshesAgain, relWindow_.texturesAgain, relWindow_.materialsAgain, relTotal_.meshesAgain, relTotal_.texturesAgain, relTotal_.materialsAgain,
        relWindow_.forgotUnits, relWindow_.forgotMaterials, relTotal_.forgotUnits, relTotal_.forgotMaterials, relTotal_.remade,
        drawMemo_.size(), mapSize, nextMesh_, nextMaterial_, pmc.PrivateUsage * mb);
    relWindow_ = ReleaseCount{};
}

}  // namespace bl
