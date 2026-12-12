// Lights of the route on the link: which lights a mesh carries (the scenario's rules, the signal list, the lamps
// found by their looks), the lit lamps of signals, and which lights go out with a frame (docs/LIGHTS.md).
#include "uelink.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bl {

// The lights of a mesh (docs/LIGHTS.md), asked for by every draw that is worked out (submit: resolve).
// Two questions, each with its own life:
//   - what the scenario says about the structure - a light rule, the map's signal list (ruleLights): once
//     per scenario load (MeshLook::scn against scnSerial_). ensureScenario throws every answer away, so
//     a mesh whose buffers outlive a load is asked again under the rules of the new one.
//   - whether the part is a lamp by its looks (lookLights): once per texture it is drawn with
//     (MeshLook::texDone; 0: drawn without one). The lights found carry that texture (MeshLight::tex)
//     and go out only with draws that use it (finishFrame).
// False: the look was put off by the frame's budget - the draw goes out without it and is not remembered.
bool UeLink::lightsFor(uint32_t id, const Cmd& c, uint32_t texId) {
    const auto li = meshLook_.find(id);
    const auto mi = meshData_.find(id);
    if (li == meshLook_.end() || mi == meshData_.end()) return true;
    MeshLook& lk = li->second;
    const MeshData& md = mi->second;
    if (lk.scn != scnSerial_) {
        // (not put off: the parts of a structure are asked in drawing order, the first one carries the rule's light)
        ruleLights(id, md, lk, c);
        lk.scn = scnSerial_;
        lk.texDone.clear();
        if (lk.ruled && dump_.out.on())  // [Test] LampDump: a part the detection is not asked about, and why
            dumpLook(id, md, lk.in, c.tex != nullptr, texId,
                     (lk.ruleBits & lamps::RULE_TRAIN_CAR) ? lamps::CLASS_TRAIN_CAR : (lk.ruleBits & lamps::RULE_SIGNAL) ? lamps::CLASS_SIGNAL : lamps::CLASS_RULE,
                     lk.ruleBits, false, nullptr, lamps::Looked());
    }
    if (lk.ruled || !autoLamps_) return true;
    const bool textured = c.tex != nullptr;
    if (textured && !texId) return true;  // not a texture this side reads: nothing to look at
    if (std::find(lk.texDone.begin(), lk.texDone.end(), texId) != lk.texDone.end()) return true;
    if (overBudget()) return false;
    // Textures that are gone (BVE made them anew under another number, or they were given back): their
    // entries and lights go, so that neither grows with every texture made anew. One that comes back
    // is looked at again.
    for (size_t k = 0; k < lk.texDone.size();) {
        const uint32_t old = lk.texDone[k];
        if (!old || textures_.count(old)) {
            ++k;
            continue;
        }
        lk.texDone.erase(lk.texDone.begin() + k);
        const auto ml = meshLights_.find(id);
        if (ml == meshLights_.end()) continue;
        auto& v = ml->second;
        v.erase(std::remove_if(v.begin(), v.end(), [old](const MeshLight& e) { return !e.rule && e.tex == old; }), v.end());
        if (v.empty()) meshLights_.erase(ml);
    }
    lk.texDone.push_back(texId);
    lk.in.textured = textured;
    lk.in.tex = texId;
    lk.in.texName.clear();
    Tag tt;
    if (textured && lampAudit_ && findTag(c.tex, &tt) && !tt.name.empty()) lk.in.texName = narrow(tt.name);
    // A structure the general rule turned down by its shape is looked at like any other, with the
    // condition on the height (review 2026-11-30: it went without it).
    lookLights(id, md, lk.in, lk.general && !ruleRejected_.count(lk.in.vb));
    return true;
}

// What the scenario says about a mesh: a light rule that names its structure file, the map's signal
// list and the map's other trains. Leaves lk.ruled (no lamp is looked for by its looks) and lk.general
// (a general rule matched).
void UeLink::ruleLights(uint32_t id, const MeshData& md, MeshLook& lk, const Cmd& c) {
    const LightInput& in = lk.in;
    bool ruled = false, hint = false;
    uint8_t bits = 0;  // lamps::RuleBits: which of them (for the corpus only)
    const bool tagged = !in.file.empty();
    // What the map says the model is: of its signal list, or a car of one of its other trains (a model in
    // both is a signal, as before the trains were read).
    const std::wstring norm = tagged && (!scn_.signalModels.empty() || !scn_.trainModels.empty()) ? normalizePath(in.file) : std::wstring();
    const auto sm = norm.empty() ? scn_.signalModels.end() : scn_.signalModels.find(norm);
    const bool car = !norm.empty() && sm == scn_.signalModels.end() && scn_.trainModels.count(norm) != 0;
    // a structure that is a light source (rules, docs/LIGHTS.md)
    if (tagged && !scn_.rules.lights.empty()) {
        const LightRule* rule = scn_.rules.lightFor(in.file);
        // A general rule only knows usual file names of lamps; that a model is a train car the map says
        // itself. So no stand-in light and no look without the condition on the height for a car. A rule
        // the author wrote for the file holds as for any structure.
        if (car && rule && rule->general) rule = nullptr;
        if (rule && rule->intensity <= 0) {
            ruled = true;  // switched off by name: not looked at any further
            bits |= lamps::RULE_NAMED | lamps::RULE_OFF;
        } else if (rule) {
            bits |= rule->general ? lamps::RULE_GENERAL : lamps::RULE_NAMED;
            // A rule written for the route is taken at its word. A general rule only knows a usual
            // file name, which is weak evidence (the names of track pieces can contain "light" too,
            // and a row of lamps would then stand in the track bed): the
            // parts are then looked at like any other, without the condition on their height, and
            // the lamps found that way replace the light of the rule. Until one is found a stand-in
            // light is kept, but only when the whole structure has the shape of a fixture or a post.
            hint = rule->general;
            ruled = !rule->general;
            // a structure with several materials is drawn in several parts: one light for all of them
            // (a structure file names a vertex buffer: in.vb is not 0 here)
            if (!lightBuffers_.count(in.vb) && !ruleRejected_.count(in.vb)) {
                // how large the whole structure is (all its parts share the vertex buffer): read from the
                // buffer of this draw, only for a general rule
                float wlo[3] = {1e30f, 1e30f, 1e30f}, whi[3] = {-1e30f, -1e30f, -1e30f};
                bool sized = false;
                if (rule->general && in.stride) {
                    const std::vector<uint8_t>* vb = readBuffer(c.vb, false);
                    const size_t bytes = vb && c.vbOffset < vb->size() ? vb->size() - c.vbOffset : 0;
                    for (size_t off = 0; off + in.stride <= bytes; off += in.stride) {
                        float t[3];
                        memcpy(t, vb->data() + c.vbOffset + off + in.posOff, 12);
                        for (int a = 0; a < 3; ++a) wlo[a] = std::min(wlo[a], t[a]), whi[a] = std::max(whi[a], t[a]);
                        sized = true;
                    }
                }
                const float ex = whi[0] - wlo[0], ey = whi[1] - wlo[1], ez = whi[2] - wlo[2];
                const float longest = std::max(ex, std::max(ey, ez));
                const bool fixture = longest <= 3.0f, post = longest <= 10.0f && ey >= 1.5f * std::max(ex, ez);
                if (rule->general && !sized) {
                    // (the buffer could not be read: left open, the next part of the structure asks again)
                } else if (rule->general && !fixture && !post) {
                    ruleRejected_.insert(in.vb);
                    static int logged = 0;
                    if (logged++ < 20) log("light: %s matches [Light %s] but is %.1f x %.1f x %.1f m - no lamp by its shape", in.name.c_str(), narrow(rule->pattern).c_str(), ex, ey, ez);
                } else {
                    lightBuffers_.insert(in.vb);
                    const Box box = partBox(md);  // of this part
                    MeshLight ml;
                    ml.rule = rule;
                    for (int a = 0; a < 3; ++a) ml.at[a] = (box.lo[a] + box.hi[a]) * 0.5f + rule->offset[a];
                    meshLights_[id].push_back(ml);
                    markLights(id, kLightsOwn);
                    if (rule->general) standIn_[in.vb] = id;
                    static int logged = 0;
                    if (logged++ < 30) log("light: %s (rule [Light %s])", in.name.c_str(), narrow(rule->pattern).c_str());
                }
            }
        }
    }
    // a model of the map's signal list: its lit lamp is looked for per texture (signalLamp)
    if (sm != scn_.signalModels.end()) {
        ruled = true;  // nothing of a signal is a room lamp
        bits |= lamps::RULE_SIGNAL | (sm->second == 1 ? lamps::RULE_SIGNAL_HEAD : 0);
        if (sm->second == 1) signalMeshes_.insert(id), markLights(id, kLightsSignal);
    }
    // A car of another train is not a luminaire: its bright window textures and white roof parts are not
    // looked at for lamps (otherwise trains standing in stations, and lamps painted on car models,
    // are taken for luminaires). What a car is comes
    // from the map alone (its train files), not from a file name or a folder.
    if (car) {
        ruled = true;
        bits |= lamps::RULE_TRAIN_CAR;
        ++trainCarParts_;
        if (trainCarFiles_.insert(norm).second && trainCarFiles_.size() <= 40) log("train car: %s", in.name.c_str());
        if (lampAudit_) {
            const Box box = partBox(md);
            log("lampaudit: mesh %u | %s | train car (named by a train file of the map): not looked at for lamps | box %.2f %.2f %.2f .. %.2f %.2f %.2f | %zu triangles | %s", id,
                in.name.c_str(), box.lo[0], box.lo[1], box.lo[2], box.hi[0], box.hi[1], box.hi[2], md.idx.size() / 3, in.materialNote().c_str());
        }
    }
    lk.ruled = ruled;
    lk.general = hint;
    lk.ruleBits = bits;
}

// A lamp by its looks, for one part drawn with one texture (in.textured, in.tex; lightsFor). In this
// order: a lamp surface (texture), a lamp painted into the texture, a plain white bar without a texture.
// hint: a general light rule names the structure - no condition on the height.
// What is decided is lamps::look (lamps.cpp: lampTexture, lampGeometry, paintedLamps, the white bar);
// here: what it is given of this side's state, and what becomes of the lamps it found.
void UeLink::lookLights(uint32_t id, const MeshData& md, const LightInput& in, bool hint) {
    const Box box = partBox(md);  // of this part
    const auto ti = in.textured && in.tex ? textures_.find(in.tex) : textures_.end();
    const bool ready = ti != textures_.end() && ti->second.ok;
    // the real lamps of the part's structure found so far: a painted lamp within 1.5 m of one is its glow
    const auto vl = in.vb ? vbLamps_.find(in.vb) : vbLamps_.end();
    const std::vector<std::array<float, 3>>* vbLamps = vl != vbLamps_.end() ? &vl->second : nullptr;
    const bool dumping = dump_.out.on();
    std::vector<std::array<float, 3>> lampsBefore;  // (the corpus gets them as they are now: addLamps adds to them below)
    if (dumping && vbLamps) lampsBefore = *vbLamps;
    lamps::Looked lk;
    lamps::look(md, box, in, hint, ti != textures_.end() ? &ti->second : nullptr, ready, vbLamps, lampAudit_ || dumping, lampLog_, lk);
    PartAudit& audit = lk.audit;
    std::vector<MeshLight>& found = lk.found;
    if (audit.path == 1 && audit.looksLamp) {
        // a bright, colourless texture on a small or thin surface above the train
        if (audit.lamps) {
            // finishFrame gives these lights only to draws with the texture they were found with
            for (MeshLight& e : found) e.tex = (uint32_t)in.tex;
            addLamps(id, in.vb, found, lk.fixtures);
            if (in.vb) dropPaintedNear(in.vb);
            if (lampTextures_.insert(in.tex).second) ++resolveEpoch_;
            // the lamp itself was found: the stand-in light of the general rule goes
            const auto si = hint ? standIn_.find(in.vb) : standIn_.end();
            if (si != standIn_.end()) {
                auto ml = meshLights_.find(si->second);
                if (ml != meshLights_.end()) {
                    auto& v = ml->second;
                    v.erase(std::remove_if(v.begin(), v.end(), [](const MeshLight& e) { return e.rule != nullptr; }), v.end());
                    if (v.empty()) meshLights_.erase(ml);
                }
                standIn_.erase(si);
            }
            if (hint) lightBuffers_.insert(in.vb), ruleRejected_.erase(in.vb);
        }
    } else if (audit.path == 1 && audit.painted) {
        // not a lamp surface itself, but a lamp is painted into its texture
        for (MeshLight& e : found) e.tex = (uint32_t)in.tex;
        if (lampAudit_) audit.paintedLights = found;
        std::vector<MeshLight>& out = meshLights_[id];
        markLights(id, kLightsOwn);
        out.insert(out.end(), found.begin(), found.end());
        if (in.vb) {
            auto& parts = vbPainted_[in.vb];
            if (std::find(parts.begin(), parts.end(), id) == parts.end()) parts.push_back(id);
        }
        if (paintedTextures_.insert(in.tex).second) ++resolveEpoch_;
    } else if (audit.path == 2 && audit.lamps) {
        // a lamp without a texture: a tube modelled as a plain white bar
        addLamps(id, in.vb, found, lk.fixtures);  // (texture 0: a plain white material)
        if (in.vb) dropPaintedNear(in.vb);
    }
    if (lampAudit_ && audit.path) auditPart(id, md, box, in, audit);
    if (dumping)
        dumpLook(id, md, in, in.textured, (uint32_t)in.tex, audit.path ? lamps::CLASS_LOOKED : lamps::CLASS_UNTAGGED, hint ? lamps::RULE_GENERAL : 0, hint, &lampsBefore, lk);
}

void UeLink::addLamps(uint32_t id, uint64_t vb, std::vector<MeshLight>& lights, const std::vector<std::array<float, 3>>& fixtures) {
    std::vector<MeshLight>& out = meshLights_[id];
    markLights(id, kLightsOwn);
    out.insert(out.end(), lights.begin(), lights.end());
    if (vb) {
        auto& at = vbLamps_[vb];
        for (const auto& f : fixtures)  // (the same part with another texture finds the same places)
            if (std::find(at.begin(), at.end(), f) == at.end()) at.push_back(f);
    }
}

// BVELIGHTUE_LAMPAUDIT=1: every part looked at for lamps, whatever came of it - why a lamp was not
// found (docs/OPEN_ISSUES.md, the lamp survey). All "lampaudit:" lines come from here.
void UeLink::auditPart(uint32_t id, const MeshData& md, const Box& box, const LightInput& in, const PartAudit& a) const {
    const float* lo = box.lo;
    const float* hi = box.hi;
    const std::string material = in.materialNote();
    if (a.path == 1) {
        log("lampaudit: mesh %u | %s | texture %s | box %.2f %.2f %.2f .. %.2f %.2f %.2f | %zu triangles | texture looks like a lamp: %s (%s) | painted spots %zu | "
            "lamps %u, painted lamps %u | %s",
            id, in.name.c_str(), in.texName.empty() ? "(no file)" : in.texName.c_str(), lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], md.idx.size() / 3, a.looksLamp ? "yes" : "no",
            a.texState == 0 ? "texture not known" : a.texState == 1 ? "texture not ready" : a.looks.c_str(), a.spots, a.lamps, a.painted, material.c_str());
        for (size_t k = 0; a.ts && k < a.paintedLights.size() && k < a.spotOf.size(); ++k) {
            if (a.spotOf[k] >= a.ts->spots.size()) continue;
            const TexSpot& sp = a.ts->spots[a.spotOf[k]];
            const MeshLight& ml = a.paintedLights[k];
            log("lampaudit: painted spot | mesh %u | %s | uv %.4f %.4f .. %.4f %.4f | at %.2f %.2f %.2f", id, in.name.c_str(), sp.u0, sp.v0, sp.u1, sp.v1, ml.at[0], ml.at[1], ml.at[2]);
        }
    } else {
        const float* d = in.diffuse;
        log("lampaudit: mesh %u | %s | no texture | box %.2f %.2f %.2f .. %.2f %.2f %.2f | %zu triangles | diffuse %.2f %.2f %.2f %.2f, colours per vertex %d | lamps %u | %s", id,
            in.name.c_str(), lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], md.idx.size() / 3, d[0], d[1], d[2], d[3], in.vertexColors ? 1 : 0, a.lamps, material.c_str());
    }
}

// ---- lamps found by their looks (docs/LIGHTS.md): the detection is lamps.cpp (lampTexture, lampGeometry,
// paintedLamps, faceGroups; moved there as it was, 2026-12-05) -------------------------------------------

// The lit lamp of a railway signal, for one part of a signal model drawn with one texture.
// Two ways of building signals are common:
//   - one model per aspect, the lit lens being a part of its own with an LED texture: the whole
//     part is strongly coloured -> a light at each lens
//   - one plate for all aspects whose texture changes: a small strongly coloured spot inside the
//     texture -> a light where that spot lies on the plate
void UeLink::signalLamp(uint32_t mesh, uint32_t tex) {
    const uint64_t key = ((uint64_t)mesh << 32) | tex;
    if (signalLights_.count(key)) return;
    std::vector<MeshLight>& out = signalLights_[key];  // stays empty when this part is not lit
    const auto mi = meshData_.find(mesh);
    const auto ti = textures_.find(tex);
    if (mi == meshData_.end() || ti == textures_.end() || !ti->second.ok || ti->second.grid.empty()) return;
    const MeshData& md = mi->second;
    const TexState& ts = ti->second;
    const size_t nv = md.pos.size() / 3, nt = md.idx.size() / 3;
    if (!nt || nt > 2000 || md.uv.size() / 2 != nv) return;
    float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
    for (size_t i = 0; i + 1 < md.uv.size(); i += 2)
        for (int a = 0; a < 2; ++a) lo[a] = std::min(lo[a], md.uv[i + a]), hi[a] = std::max(hi[a], md.uv[i + a]);
    int r0[2] = {0, 0}, r1[2] = {ts.gw, ts.gh};
    float base[2] = {0, 0};  // whole turns taken off the texture coordinates
    bool whole = false;
    for (int a = 0; a < 2; ++a) {
        const int n = a ? ts.gh : ts.gw;
        if (!(hi[a] - lo[a] <= 1.0f)) { whole = true; continue; }
        const float f = std::floor(lo[a]), x0 = lo[a] - f, x1 = hi[a] - f;
        if (x1 > 1.001f) { whole = true; continue; }
        base[a] = f;
        r0[a] = std::clamp((int)std::floor(x0 * n + 0.25f), 0, n - 1);
        r1[a] = std::clamp((int)std::ceil(x1 * n - 0.25f), r0[a] + 1, n);
    }
    uint64_t n = 0, vivid = 0;
    double c[3] = {0, 0, 0}, cu = 0, cv = 0;
    for (int y = r0[1]; y < r1[1]; ++y)
        for (int x = r0[0]; x < r1[0]; ++x) {
            const TexCell& t = ts.grid[(size_t)y * ts.gw + x];
            n += t.n, vivid += t.vivid;
            for (int a = 0; a < 3; ++a) c[a] += t.vrgb[a];
            cu += (x + 0.5) * t.vivid, cv += (y + 0.5) * t.vivid;
        }
    if (!n || !vivid) return;
    const double top = std::max(c[0], std::max(c[1], c[2]));
    if (top <= 0) return;
    MeshLight ml;
    for (int a = 0; a < 3; ++a) ml.color[a] = (float)(c[a] / top);
    ml.flags = blf::LIGHT_SIGNAL;
    ml.intensity = 30;  // a signal is made to be seen, not to light the place
    ml.radius = 7;
    auto place = [&](const double at[3], const double nrm[3]) {
        double len = std::sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
        for (int a = 0; a < 3; ++a) {
            ml.dir[a] = len > 1e-9 ? (float)(nrm[a] / len) : (a == 2 ? -1.0f : 0.0f);
            ml.at[a] = (float)at[a] + ml.dir[a] * 0.12f;  // in front of the lens and its hood
        }
        out.push_back(ml);
    };
    auto triNormal = [&](uint32_t t, double nrm[3]) {
        const float* p0 = &md.pos[(size_t)md.idx[t * 3] * 3];
        const float* p1 = &md.pos[(size_t)md.idx[t * 3 + 1] * 3];
        const float* p2 = &md.pos[(size_t)md.idx[t * 3 + 2] * 3];
        const double e1[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]}, e2[3] = {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
        nrm[0] = e1[1] * e2[2] - e1[2] * e2[1], nrm[1] = e1[2] * e2[0] - e1[0] * e2[2], nrm[2] = e1[0] * e2[1] - e1[1] * e2[0];
    };
    if (vivid * 2 >= n) {
        // the part is the lens (or several lenses)
        std::vector<FaceGroup> groups;
        if (!lamps::faceGroups(md, 0.03f, 64, groups)) return;
        for (const FaceGroup& g : groups) {
            if (g.dead) continue;
            if (g.hi[0] - g.lo[0] > 0.6f || g.hi[1] - g.lo[1] > 0.6f || g.hi[2] - g.lo[2] > 0.6f) continue;  // no lens is that large
            const double at[3] = {(g.lo[0] + g.hi[0]) * 0.5, (g.lo[1] + g.hi[1]) * 0.5, (g.lo[2] + g.hi[2]) * 0.5};
            double nrm[3] = {0, 0, 0};
            for (uint32_t t : g.tris) {
                double tn[3];
                triNormal(t, tn);
                for (int a = 0; a < 3; ++a) nrm[a] += tn[a];
            }
            place(at, nrm);
        }
    } else if (!whole && vivid * 250 >= n) {
        // a lit spot inside the texture of a plate: most of the coloured texels must lie together
        const double mu = cu / vivid, mv = cv / vivid;
        uint64_t nearSpot = 0;
        for (int y = std::max(r0[1], (int)mv - 1); y < std::min(r1[1], (int)mv + 2); ++y)
            for (int x = std::max(r0[0], (int)mu - 1); x < std::min(r1[0], (int)mu + 2); ++x) nearSpot += ts.grid[(size_t)y * ts.gw + x].vivid;
        if (nearSpot * 10 < vivid * 6) return;
        const double u = mu / ts.gw + base[0], v = mv / ts.gh + base[1];
        for (uint32_t t = 0; t < nt; ++t) {
            const uint32_t i0 = md.idx[t * 3], i1 = md.idx[t * 3 + 1], i2 = md.idx[t * 3 + 2];
            if (i0 >= nv || i1 >= nv || i2 >= nv) return;
            const double a0 = md.uv[i0 * 2], b0 = md.uv[i0 * 2 + 1], a1 = md.uv[i1 * 2] - a0, b1 = md.uv[i1 * 2 + 1] - b0, a2 = md.uv[i2 * 2] - a0, b2 = md.uv[i2 * 2 + 1] - b0;
            const double det = a1 * b2 - a2 * b1;
            if (std::fabs(det) < 1e-12) continue;
            const double s1 = ((u - a0) * b2 - a2 * (v - b0)) / det, s2 = (a1 * (v - b0) - (u - a0) * b1) / det;
            if (s1 < -0.01 || s2 < -0.01 || s1 + s2 > 1.01) continue;
            double at[3], nrm[3];
            for (int a = 0; a < 3; ++a) {
                const double p0 = md.pos[(size_t)i0 * 3 + a];
                at[a] = p0 + s1 * (md.pos[(size_t)i1 * 3 + a] - p0) + s2 * (md.pos[(size_t)i2 * 3 + a] - p0);
            }
            triNormal(t, nrm);
            place(at, nrm);
            break;
        }
    }
    if (!out.empty()) {
        if (lampTextures_.insert(tex).second) ++resolveEpoch_;
        static int logged = 0;
        if (logged++ < 40)
            log("signal lamp: mesh %u texture %u | %zu lamp(s), first at (%.2f, %.2f, %.2f), colour %.2f %.2f %.2f (%llu of %llu texels coloured)", mesh, tex, out.size(), out[0].at[0],
                out[0].at[1], out[0].at[2], out[0].color[0], out[0].color[1], out[0].color[2], (unsigned long long)vivid, (unsigned long long)n);
    }
}

// Which lights of the route go out this frame (frameLights_ is cut down to them).
//
// By distance, not by number: every lamp up to lightRange_ ahead of the camera (450 m) and
// lightRangeBack_ behind it (40 m; a lamp reaches about 25 m). With "the nearest 64" a long
// station would have its near end lit and its far end dark until the train was almost there.
// The number is only a safety limit (maxLights_). When more lamps are in range, the far ones are
// drawn together: the range is divided into cells of the world, the cells nearest to the camera
// keep their lamps one by one, and each of the others becomes one light as strong as its lamps
// together - far away the single lamps cannot be told apart. Whole cells, so that what stands for
// a cell does not change from frame to frame while the train moves.
void UeLink::chooseLights() {
    const float cx = (float)viewInv_[12], cy = (float)viewInv_[13], cz = (float)viewInv_[14];
    const float fx = (float)viewInv_[8], fy = (float)viewInv_[9], fz = (float)viewInv_[10];
    size_t n = 0;
    // A structure BVE draws twice at the same place (two passes, or the same object placed twice
    // in the map) gave its lamps twice: twice as bright once drawn together, and the limit reached
    // early (review 2026-11-30). One light per place (5 cm) and kind.
    lightSeen_.clear();
    for (const blf::Light& l : frameLights_) {
        const float x = l.pos[0] - cx, y = l.pos[1] - cy, z = l.pos[2] - cz;
        const float d2 = x * x + y * y + z * z;
        const float reach = (x * fx + y * fy + z * fz >= 0 ? lightRange_ : lightRangeBack_) + l.radius;
        if (d2 > reach * reach) continue;
        // 3 x 19 bits of position (5 cm steps, repeating every 26 km - two lamps exactly that far apart
        // in one frame do not happen) and the 5 kind bits: 62 bits, nothing shifted out.
        static_assert(blf::LIGHT_PAINTED < 32, "light kinds must fit in 5 bits of the key");
        uint64_t key = l.flags & 31u;
        for (int a = 0; a < 3; ++a) key = (key << 19) | (uint64_t)((int64_t)std::floor(l.pos[a] * 20.0f) & 0x7FFFF);
        if (!lightSeen_.insert(key).second) continue;
        frameLights_[n++] = l;
    }
    frameLights_.resize(n);
    const uint32_t lightsWanted = (uint32_t)n;  // in range
    uint32_t lightsMerged = 0;                  // lights that stand for several
    {
        static uint32_t most = 0, frames = 0, mostMerged = 0;
        most = std::max(most, lightsWanted);
        if (++frames % 600 == 0) {
            log("lights: up to %u in range (%.0f m ahead, %.0f m behind), limit %u, %u drawn together at most", most, lightRange_, lightRangeBack_, maxLights_, mostMerged);
            most = mostMerged = 0;
        }
        if (n <= maxLights_) return;
        struct Cell {
            float d2 = 0;
            std::vector<uint32_t> lamps;
        };
        std::vector<blf::Light> out;
        out.reserve(maxLights_ + 64);
        std::unordered_map<uint64_t, Cell> cells;
        cells.reserve(n);
        // cells of 15, 24, 38, 61, 98, 157 and 252 m
        for (float size = 15.0f; size < 400.0f; size *= 1.6f) {
            cells.clear();
            for (uint32_t i = 0; i < n; ++i) {
                const blf::Light& l = frameLights_[i];
                uint64_t key = 0;
                float mid[3];
                for (int a = 0; a < 3; ++a) {
                    const float c = std::floor(l.pos[a] / size);
                    mid[a] = (c + 0.5f) * size;
                    key = key * 2097152ull + (uint64_t)((int64_t)c + 1048576);
                }
                Cell& ce = cells[key];
                ce.d2 = (mid[0] - cx) * (mid[0] - cx) + (mid[1] - cy) * (mid[1] - cy) + (mid[2] - cz) * (mid[2] - cz);
                ce.lamps.push_back(i);
            }
            if (cells.size() > maxLights_) continue;  // even one light a cell is too many: larger cells
            std::vector<const Cell*> order;
            order.reserve(cells.size());
            for (const auto& kv : cells) order.push_back(&kv.second);
            std::sort(order.begin(), order.end(), [](const Cell* a, const Cell* b) { return a->d2 < b->d2; });
            // the nearest cells keep their lamps as long as the rest still fits as one light a cell
            size_t single = 0, used = 0;
            while (single < order.size() && used + order[single]->lamps.size() + (order.size() - single - 1) <= maxLights_) used += order[single++]->lamps.size();
            out.clear();
            for (size_t k = 0; k < order.size(); ++k) {
                const Cell& ce = *order[k];
                // signals are never drawn together (their colour is the point), nor is a cell with one lamp
                if (k < single || ce.lamps.size() == 1) {
                    for (uint32_t i : ce.lamps) out.push_back(frameLights_[i]);
                    continue;
                }
                blf::Light m{};
                float w = 0, reachMax = 0;
                bool painted = true;
                for (uint32_t i : ce.lamps) {
                    const blf::Light& l = frameLights_[i];
                    if (l.flags & blf::LIGHT_SIGNAL) {
                        out.push_back(l);
                        continue;
                    }
                    for (int a = 0; a < 3; ++a) m.pos[a] += l.pos[a] * l.intensity, m.dir[a] += l.dir[a] * l.intensity, m.color[a] += l.color[a] * l.intensity;
                    w += l.intensity;
                    reachMax = std::max(reachMax, l.radius);
                    painted = painted && (l.flags & blf::LIGHT_PAINTED);
                }
                if (w <= 0) continue;
                float dl = 0;
                for (int a = 0; a < 3; ++a) m.pos[a] /= w, m.color[a] /= w, dl += m.dir[a] * m.dir[a];
                dl = std::sqrt(dl);
                // half a metre off the wall the lamps sit on, so that it does not burn a spot into it
                for (int a = 0; a < 3; ++a) m.dir[a] = dl > 1e-6f ? m.dir[a] / dl : (a == 1 ? -1.0f : 0.0f), m.pos[a] += m.dir[a] * (dl > 0.3f * w ? 0.5f : 0.0f);
                m.intensity = w;
                m.radius = std::min(reachMax + size * 0.5f, 80.0f);
                m.flags = painted ? blf::LIGHT_PAINTED : 0;  // a point light: no shape any more
                out.push_back(m);
                ++lightsMerged;
            }
            if (out.size() <= maxLights_) break;
            out.clear();
            lightsMerged = 0;
        }
        if (out.empty()) {
            // nothing fits even with cells of 252 m (more than the limit of such cells within the range): the nearest ones
            auto d2 = [&](const blf::Light& l) { return (l.pos[0] - cx) * (l.pos[0] - cx) + (l.pos[1] - cy) * (l.pos[1] - cy) + (l.pos[2] - cz) * (l.pos[2] - cz); };
            std::partial_sort(frameLights_.begin(), frameLights_.begin() + maxLights_, frameLights_.end(), [&](const blf::Light& a, const blf::Light& b) { return d2(a) < d2(b); });
            frameLights_.resize(maxLights_);
        } else {
            frameLights_.swap(out);
        }
        mostMerged = std::max(mostMerged, lightsMerged);
    }
}

// One light of an instance into this frame's list.
void UeLink::emitLight(const MeshLight& e, const float* m, bool dynamic) {
    const float* p = e.at;
    blf::Light L{};
    for (int a = 0; a < 3; ++a) L.pos[a] = p[0] * m[a] + p[1] * m[4 + a] + p[2] * m[8 + a] + m[12 + a];
    if (e.rule) {
        const LightRule& r = *e.rule;
        for (int a = 0; a < 3; ++a) {
            L.dir[a] = r.dir[0] * m[a] + r.dir[1] * m[4 + a] + r.dir[2] * m[8 + a];
            L.color[a] = r.color[a];
        }
        L.radius = r.radius;
        L.coneDeg = r.cone;
        L.intensity = r.intensity;
        L.flags = (r.spot ? blf::LIGHT_SPOT : 0) | (r.shadow ? blf::LIGHT_SHADOW : 0);
    } else {
        if (dynamic && !(e.flags & blf::LIGHT_SIGNAL)) return;  // rides with the camera (the own train): not a lamp of the route
        if (!autoLamps_ && !(e.flags & blf::LIGHT_SIGNAL)) return;  // [UE] AutoLamps switched off while BVE runs

        for (int a = 0; a < 3; ++a) {
            L.dir[a] = e.dir[0] * m[a] + e.dir[1] * m[4 + a] + e.dir[2] * m[8 + a];
            L.axis[a] = e.axis[0] * m[a] + e.axis[1] * m[4 + a] + e.axis[2] * m[8 + a];
            L.color[a] = e.color[a];
        }
        L.radius = e.radius;
        L.intensity = e.intensity;
        L.length = e.length;
        L.width = e.width;
        L.flags = e.flags;
    }
    frameLights_.push_back(L);
}

// A real lamp of the structure was found: painted lamps within 1.5 m of it go (they are its glow on the wall).
void UeLink::dropPaintedNear(uint64_t vb) {
    const auto lamps = vbLamps_.find(vb);
    const auto parts = vbPainted_.find(vb);
    if (lamps == vbLamps_.end() || parts == vbPainted_.end()) return;
    for (uint32_t mesh : parts->second) {
        auto ml = meshLights_.find(mesh);
        if (ml == meshLights_.end()) continue;
        auto& v = ml->second;
        v.erase(std::remove_if(v.begin(), v.end(), [&](const MeshLight& e) {
            if (!(e.flags & blf::LIGHT_PAINTED)) return false;
            for (const auto& l : lamps->second) {
                const float d0 = e.at[0] - l[0], d1 = e.at[1] - l[1], d2 = e.at[2] - l[2];
                if (d0 * d0 + d1 * d1 + d2 * d2 < 2.25f) return true;
            }
            return false;
        }), v.end());
        if (v.empty()) meshLights_.erase(ml);
    }
}

}  // namespace bl
