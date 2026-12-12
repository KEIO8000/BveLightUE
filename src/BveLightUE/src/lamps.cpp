// Lamps found by their looks: the detection (lamps.h). Moved out of uelink.cpp as it was (2026-12-05,
// docs/LAMP_REDESIGN.md 4.7): every limit, every order of tests and every log line is the one tuned there.
#include "lamps.h"

#include "blformat.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace bl {
namespace lamps {

void Log::line(const char* fmt, ...) const {
    if (!sink) return;
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n < (int)sizeof b) {
        sink(user, b);
        return;
    }
    std::string big((size_t)n + 1, ' ');  // (a long file name: the log itself has no limit)
    va_start(ap, fmt);
    vsnprintf(big.data(), big.size(), fmt, ap);
    va_end(ap);
    sink(user, big.c_str());
}

std::string LightInput::materialNote() const {
    char b[96];
    if (hasMaterial) snprintf(b, sizeof b, "emissive %.2f %.2f %.2f, lighting %s", emissive[0], emissive[1], emissive[2], lit > 0 ? "on" : lit == 0 ? "off" : "?");
    else snprintf(b, sizeof b, "emissive ?, lighting %s", lit > 0 ? "on" : lit == 0 ? "off" : "?");
    return b;
}

Box partBox(const MeshData& md) {
    Box box;
    for (size_t v = 0; v + 2 < md.pos.size(); v += 3)
        for (int a = 0; a < 3; ++a) box.lo[a] = std::min(box.lo[a], md.pos[v + a]), box.hi[a] = std::max(box.hi[a], md.pos[v + a]);
    return box;
}

// A lamp by its looks, for one part drawn with one texture (in.textured, in.tex; lightsFor). In this
// order: a lamp surface (texture), a lamp painted into the texture, a plain white bar without a texture.
// hint: a general light rule names the structure - no condition on the height.
// (The first half of UeLink::lookLights: what is decided. What becomes of the lamps found - the mesh's
// lights, the structure's lamp places, the glowing textures, the stand-in light of a general rule - is
// its second half and stays there.)
void look(const MeshData& md, const Box& box, const LightInput& in, bool hint, const TexLooks* ts, bool ready,
          const std::vector<std::array<float, 3>>* vbLamps, bool text, Log& lg, Looked& out) {
    PartAudit& audit = out.audit;
    std::vector<MeshLight>& found = out.found;
    std::vector<std::array<float, 3>>& fixtures = out.fixtures;
    lg.noes = text ? &out.noes : nullptr;
    lg.noesKept = lg.noesLeftOut = 0;
    const bool tagged = !in.file.empty();
    // a bright, colourless texture on a small or thin surface above the train
    if (in.textured) {
        float color[3];
        const bool looks = ready && lampTexture(*ts, md, color, text ? &audit.looks : nullptr);
        audit.path = 1;
        audit.texState = !ts ? 0 : ready ? 2 : 1;
        audit.looksLamp = looks;
        audit.spots = ts ? ts->spots.size() : 0;
        audit.ts = ready ? ts : nullptr;
        if (looks) {
            audit.lamps = lampGeometry(md, box, color, in, hint, false, found, fixtures, lg);
        } else if (ready && !ts->spots.empty()) {
            // not a lamp surface itself, but a lamp is painted into its texture
            audit.painted = paintedLamps(md, box, *ts, in, vbLamps, found, text ? &audit.spotOf : nullptr, lg);
        }
    } else if (tagged && in.hasMaterial) {
        // A lamp without a texture: a tube modelled as a plain white bar on a white material with no
        // texture (the test above needs a texture, so such a tunnel would get no light at all). The material's own colour
        // stands for the texture: nearly white and colourless, opaque, and no colours per vertex
        // (they could make it anything). Only parts of a structure file; lampGeometry keeps its
        // limits and adds narrower ones for these (white bars are also handrails and beams).
        const float* d = in.diffuse;
        const float* e = in.emissive;
        audit.path = 2;
        auto white = [](const float* v) {
            const float top = std::max(v[0], std::max(v[1], v[2])), low = std::min(v[0], std::min(v[1], v[2]));
            return low >= 0.9f && top - low <= 0.06f;
        };
        if (!in.vertexColors && d[3] >= 0.99f && (white(d) || white(e))) {
            const float* from = white(d) ? d : e;
            const float peak = std::max(from[0], std::max(from[1], from[2]));
            const float color[3] = {from[0] / peak, from[1] / peak, from[2] / peak};
            audit.lamps = lampGeometry(md, box, color, in, false, true, found, fixtures, lg);
        } else if (text) {
            out.noes = "the material is not a plain opaque white (or the vertices carry colours)";
        }
    }
    out.noesLeftOut = lg.noesLeftOut;
    lg.noes = nullptr;
}

// Why no lamp was found (or what was), as one text: the texture's account, then the shape's.
std::string reasonText(const Looked& lk) {
    const PartAudit& a = lk.audit;
    std::string s;
    if (a.path == 0) return "not looked at: no texture, and no structure file or no material";
    if (a.path == 1) {
        s = a.texState == 0 ? "texture not known" : a.texState == 1 ? "texture not ready" : a.looks;
        if (a.texState == 2) {
            char b[96];
            snprintf(b, sizeof b, " | looks like a lamp: %s | painted spots %zu", a.looksLamp ? "yes" : "no", a.spots);
            s += b;
        }
    } else {
        s = "no texture";
    }
    if (!lk.noes.empty()) {
        s += " | shape: " + lk.noes;
        if (lk.noesLeftOut) s += " (and " + std::to_string(lk.noesLeftOut) + " more)";
    }
    return s;
}

// ---- lamps found by their looks (docs/LIGHTS.md) -------------------------------------------
//
// Fluorescent tubes, tunnel lamps and the light strips of station ceilings are told from what
// else is white by two things together:
//   - the texture, in the part of it the surface uses: bright (40 % of it nearly white) and
//     without colour (signals, LEDs and their glows are saturated)
//   - the shape: small or thin (walls, ceilings and the sky are not), above the train (posts and
//     markers are not), and not facing along the track (signs and mirrors do)
// Each fixture becomes a light of its own shape that shines away from the wall it sits on.
namespace {
// eigenvectors of a symmetric 3x3 matrix (Jacobi rotations): columns of v, eigenvalues in d
void eigenSym3(double a[3][3], double v[3][3], double d[3]) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) v[i][j] = i == j ? 1.0 : 0.0;
    for (int sweep = 0; sweep < 32; ++sweep) {
        if (std::fabs(a[0][1]) + std::fabs(a[0][2]) + std::fabs(a[1][2]) < 1e-15) break;
        for (int p = 0; p < 2; ++p)
            for (int q = p + 1; q < 3; ++q) {
                if (std::fabs(a[p][q]) < 1e-300) continue;
                const double th = (a[q][q] - a[p][p]) / (2 * a[p][q]);
                const double t = (th >= 0 ? 1.0 : -1.0) / (std::fabs(th) + std::sqrt(th * th + 1));
                const double c = 1 / std::sqrt(t * t + 1), sn = t * c;
                for (int k = 0; k < 3; ++k) {
                    const double akp = a[k][p], akq = a[k][q];
                    a[k][p] = c * akp - sn * akq, a[k][q] = sn * akp + c * akq;
                }
                for (int k = 0; k < 3; ++k) {
                    const double apk = a[p][k], aqk = a[q][k];
                    a[p][k] = c * apk - sn * aqk, a[q][k] = sn * apk + c * aqk;
                }
                for (int k = 0; k < 3; ++k) {
                    const double vkp = v[k][p], vkq = v[k][q];
                    v[k][p] = c * vkp - sn * vkq, v[k][q] = sn * vkp + c * vkq;
                }
            }
    }
    for (int i = 0; i < 3; ++i) d[i] = a[i][i];
}
}  // namespace

// Faces that belong together: those that touch (vertices at the same place, within 1 cm, count as
// one) and pieces no further apart than `gap` (the sides of a tube need not touch). False when
// there are more than `most` pieces before joining.
bool faceGroups(const MeshData& md, float gap, size_t most, std::vector<FaceGroup>& groups) {
    const size_t nv = md.pos.size() / 3, nt = md.idx.size() / 3;
    std::vector<uint32_t> parent(nv);
    for (uint32_t v = 0; v < nv; ++v) parent[v] = v;
    auto find = [&](uint32_t v) {
        while (parent[v] != v) v = parent[v] = parent[parent[v]];
        return v;
    };
    auto unite = [&](uint32_t a, uint32_t b) {
        a = find(a), b = find(b);
        if (a != b) parent[b] = a;
    };
    {
        std::unordered_map<uint64_t, uint32_t> at;
        at.reserve(nv);
        for (uint32_t v = 0; v < nv; ++v) {
            uint64_t k = 0;
            for (int a = 0; a < 3; ++a) k = k * 2097152ull + (uint64_t)((int64_t)std::lround(md.pos[v * 3 + a] * 100.0f) + 1048576);
            auto r = at.emplace(k, v);
            if (!r.second) unite(r.first->second, v);
        }
    }
    for (size_t t = 0; t < nt; ++t) {
        if (md.idx[t * 3] >= nv || md.idx[t * 3 + 1] >= nv || md.idx[t * 3 + 2] >= nv) return false;
        unite(md.idx[t * 3], md.idx[t * 3 + 1]);
        unite(md.idx[t * 3], md.idx[t * 3 + 2]);
    }
    {
        std::unordered_map<uint32_t, uint32_t> byRoot;
        for (size_t t = 0; t < nt; ++t) {
            const uint32_t root = find(md.idx[t * 3]);
            auto r = byRoot.emplace(root, (uint32_t)groups.size());
            if (r.second) {
                if (groups.size() >= most) return false;
                groups.emplace_back();
            }
            FaceGroup& g = groups[r.first->second];
            g.tris.push_back((uint32_t)t);
            for (int c = 0; c < 3; ++c)
                for (int a = 0; a < 3; ++a) {
                    const float x = md.pos[(size_t)md.idx[t * 3 + c] * 3 + a];
                    g.lo[a] = std::min(g.lo[a], x), g.hi[a] = std::max(g.hi[a], x);
                }
        }
    }
    for (int pass = 0, merged = 1; merged && pass < 8; ++pass) {
        merged = 0;
        for (size_t i = 0; i < groups.size(); ++i) {
            if (groups[i].dead) continue;
            for (size_t j = i + 1; j < groups.size(); ++j) {
                if (groups[j].dead) continue;
                bool closeBy = true;
                for (int a = 0; a < 3 && closeBy; ++a) closeBy = groups[i].lo[a] - groups[j].hi[a] <= gap && groups[j].lo[a] - groups[i].hi[a] <= gap;
                if (!closeBy) continue;
                for (int a = 0; a < 3; ++a) groups[i].lo[a] = std::min(groups[i].lo[a], groups[j].lo[a]), groups[i].hi[a] = std::max(groups[i].hi[a], groups[j].hi[a]);
                groups[i].tris.insert(groups[i].tris.end(), groups[j].tris.begin(), groups[j].tris.end());
                groups[j].dead = true;
                merged = 1;
            }
        }
    }
    return true;
}

// Lamps that are only painted into a texture (the photograph of a tunnel wall with its tube): a
// light at every place of this part where the patch (TexSpot) shows - a wall piece usually repeats
// its texture, so one patch gives a row of lamps. The same conditions as for real lamp surfaces:
// above the train, not facing along the track; the light shines away from the wall.
uint32_t paintedLamps(const MeshData& md, const Box& box, const TexLooks& ts, const LightInput& in, const std::vector<std::array<float, 3>>* vbLamps,
                      std::vector<MeshLight>& found, std::vector<uint32_t>* spotOf, Log& lg) {
    found.clear();
    if (spotOf) spotOf->clear();
    const size_t nv = md.pos.size() / 3, nt = md.idx.size() / 3;
    if (!nt || nt > 4000 || md.uv.size() / 2 != nv) return 0;
    const char* name = in.name.c_str();
    const uint64_t vb = in.vb;
    // A large floor with a finely repeated texture had up to about 100 million places to test, on
    // BVE's thread (review 2026-11-30): triangles wholly below lamp height are skipped first, and
    // the places tested are counted and limited.
    uint64_t tried = 0;
    constexpr uint64_t kMaxTried = 200000;
    const float* boxLo = box.lo;
    const float* boxHi = box.hi;
    for (size_t spot = 0; spot < ts.spots.size(); ++spot) {
        const TexSpot& sp = ts.spots[spot];
        const double uc = (sp.u0 + sp.u1) * 0.5, vc = (sp.v0 + sp.v1) * 0.5;
        for (size_t t = 0; t < nt && found.size() < 24 && tried < kMaxTried; ++t) {
            const uint32_t i0 = md.idx[t * 3], i1 = md.idx[t * 3 + 1], i2 = md.idx[t * 3 + 2];
            if (i0 >= nv || i1 >= nv || i2 >= nv) {
                found.clear();
                if (spotOf) spotOf->clear();
                return 0;
            }
            if (std::max(md.pos[(size_t)i0 * 3 + 1], std::max(md.pos[(size_t)i1 * 3 + 1], md.pos[(size_t)i2 * 3 + 1])) < 1.8f) continue;
            const double a0 = md.uv[i0 * 2], b0 = md.uv[i0 * 2 + 1], a1 = md.uv[i1 * 2] - a0, b1 = md.uv[i1 * 2 + 1] - b0, a2 = md.uv[i2 * 2] - a0, b2 = md.uv[i2 * 2 + 1] - b0;
            const double det = a1 * b2 - a2 * b1;
            if (!(std::fabs(det) > 1e-12)) continue;
            const double uLo = std::min(a0, std::min(a0 + a1, a0 + a2)), uHi = std::max(a0, std::max(a0 + a1, a0 + a2));
            const double vLo = std::min(b0, std::min(b0 + b1, b0 + b2)), vHi = std::max(b0, std::max(b0 + b1, b0 + b2));
            if (!(uHi - uLo < 64.0 && vHi - vLo < 64.0)) continue;
            const float* p0 = &md.pos[(size_t)i0 * 3];
            const float* p1 = &md.pos[(size_t)i1 * 3];
            const float* p2 = &md.pos[(size_t)i2 * 3];
            const double e1[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]}, e2[3] = {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
            for (double u = uc + std::ceil(uLo - uc); u <= uHi && found.size() < 24; u += 1.0)
                for (double v = vc + std::ceil(vLo - vc); v <= vHi && found.size() < 24; v += 1.0) {
                    ++tried;
                    const double s1 = ((u - a0) * b2 - a2 * (v - b0)) / det, s2 = (a1 * (v - b0) - (u - a0) * b1) / det;
                    if (s1 < -1e-4 || s2 < -1e-4 || s1 + s2 > 1.0001) continue;
                    double at[3], dpu[3], dpv[3];
                    for (int a = 0; a < 3; ++a) {
                        at[a] = p0[a] + s1 * e1[a] + s2 * e2[a];
                        dpu[a] = (e1[a] * b2 - e2[a] * b1) / det;  // metres per unit of u, of v
                        dpv[a] = (e2[a] * a1 - e1[a] * a2) / det;
                    }
                    if (at[1] < 1.8) continue;
                    const double lu = std::sqrt(dpu[0] * dpu[0] + dpu[1] * dpu[1] + dpu[2] * dpu[2]) * (sp.u1 - sp.u0);
                    const double lv = std::sqrt(dpv[0] * dpv[0] + dpv[1] * dpv[1] + dpv[2] * dpv[2]) * (sp.v1 - sp.v0);
                    const double len = std::max(lu, lv), wid = std::min(lu, lv);
                    // the size of a lamp with its glow: not a painted line or band (thin), not a white panel (wide).
                    // Longer: a line of light along a ceiling (a long tube painted into the ceiling
                    // texture) - pieces of 6 m at most, as for the
                    // strips of lampGeometry; both ends must lie on this part.
                    if (wid < 0.12 || wid > 0.7 || len < 0.3) continue;
                    const bool line = len > 3.5;
                    if (line && (len > 30.0 || len < 8.0 * wid)) continue;
                    // a lamp lights the wall around it in its photograph; a white sign does not (around a
                    // lamp the ring is clearly brighter than the texture's median, around a sign it is
                    // not; a line of light along a ceiling is too thin for its ring to tell)
                    if (!line && sp.glow < 1.1f) continue;
                    if (vb) {
                        bool real = false;
                        if (vbLamps)  // (UeLink's vbLamps_ entry of this vertex buffer)
                            for (const auto& l : *vbLamps) {
                                const double d0 = at[0] - l[0], d1 = at[1] - l[1], d2 = at[2] - l[2];
                                real = real || d0 * d0 + d1 * d1 + d2 * d2 < 2.25;
                            }
                        if (real) continue;
                    }
                    double nrm[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
                    const double nl = std::sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
                    if (nl < 1e-12) continue;
                    // towards where the train is (the origin of the structure is on the track)
                    const double side = (-at[0] * nrm[0] + (1.5 - at[1]) * nrm[1]) / nl;
                    const double sign = std::fabs(side) > 0.05 ? (side > 0 ? 1.0 : -1.0) : (nrm[1] > 0 ? -1.0 : 1.0);
                    if (std::fabs(nrm[2] / nl) > 0.7) continue;
                    const double* ax = lu >= lv ? dpu : dpv;
                    const double al = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
                    if (al < 1e-12) continue;
                    if (line) {
                        bool inside = true;
                        for (int e = -1; e <= 1; e += 2)
                            for (int a = 0; a < 3; ++a) {
                                const double end = at[a] + e * 0.5 * len * ax[a] / al;
                                inside = inside && end >= boxLo[a] - 0.3 && end <= boxHi[a] + 0.3;
                            }
                        if (!inside) continue;
                    }
                    const int pieces = line ? (int)std::ceil(len / 6.0) : 1;
                    const double piece = len / pieces;
                    for (int k = 0; k < pieces && found.size() < 24; ++k) {
                        const double s = (k + 0.5) * piece - 0.5 * len;
                        MeshLight ml;
                        for (int a = 0; a < 3; ++a) {
                            ml.dir[a] = (float)(sign * nrm[a] / nl);
                            ml.axis[a] = (float)(ax[a] / al);
                            ml.at[a] = (float)(at[a] + s * ml.axis[a]) + ml.dir[a] * 0.05f;
                            ml.color[a] = sp.rgb[a];
                        }
                        bool twice = false;
                        for (const MeshLight& o : found) {
                            const float d0 = o.at[0] - ml.at[0], d1 = o.at[1] - ml.at[1], d2 = o.at[2] - ml.at[2];
                            twice = twice || d0 * d0 + d1 * d1 + d2 * d2 < 0.09f;
                        }
                        if (twice) continue;
                        ml.length = (float)piece;
                        ml.width = (float)std::max(wid, 0.05);
                        ml.intensity = 300.0f * (float)std::sqrt(std::max(piece, 0.3) / 1.2);
                        ml.radius = (float)std::clamp(14.0 + 2.0 * piece, 16.0, 26.0);
                        ml.flags = blf::LIGHT_RECT | blf::LIGHT_PAINTED;
                        found.push_back(ml);
                        if (spotOf) spotOf->push_back((uint32_t)spot);
                    }
                }
        }
    }
    if (found.empty()) return 0;
    if (lg.painted++ < 40 || lg.audit)
        lg.line("painted lamp: %s | %zu light(s), first %.2f x %.2f m at (%.1f, %.1f, %.1f) shines (%.2f, %.2f, %.2f), colour %.2f %.2f %.2f | %s", name, found.size(), found[0].length,
            found[0].width, found[0].at[0], found[0].at[1], found[0].at[2], found[0].dir[0], found[0].dir[1], found[0].dir[2], found[0].color[0], found[0].color[1], found[0].color[2],
            in.materialNote().c_str());
    return (uint32_t)found.size();
}

// Does the part of the texture this surface shows look like a lit lamp? color: of its bright texels.
bool lampTexture(const TexLooks& ts, const MeshData& md, float color[3], std::string* audit) {
    if (audit)
        *audit = ts.looksDropped ? "no cell of the texture is bright enough (brightest under 250) or vivid: its looks were dropped (prepareTexture)"
                                 : "no cells or no texture coordinates";
    if (ts.grid.empty() || !ts.gw || !ts.gh || md.uv.empty() || md.uv.size() / 2 != md.pos.size() / 3) return false;
    float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
    for (size_t i = 0; i + 1 < md.uv.size(); i += 2)
        for (int a = 0; a < 2; ++a) lo[a] = std::min(lo[a], md.uv[i + a]), hi[a] = std::max(hi[a], md.uv[i + a]);
    int r0[2] = {0, 0}, r1[2] = {ts.gw, ts.gh};
    for (int a = 0; a < 2; ++a) {
        const int n = a ? ts.gh : ts.gw;
        if (!(hi[a] - lo[a] <= 1.0f)) continue;  // repeats (or not a number): the whole texture
        const float f = std::floor(lo[a]), x0 = lo[a] - f, x1 = hi[a] - f;
        if (x1 > 1.001f) continue;               // across the edge: the whole texture
        r0[a] = std::clamp((int)std::floor(x0 * n + 0.25f), 0, n - 1);  // a cell counts when the surface covers most of it
        r1[a] = std::clamp((int)std::ceil(x1 * n - 0.25f), r0[a] + 1, n);
    }
    uint64_t n = 0, bright = 0;
    uint32_t maxLum = 0;
    double sat = 0, c[3] = {0, 0, 0};
    for (int y = r0[1]; y < r1[1]; ++y)
        for (int x = r0[0]; x < r1[0]; ++x) {
            const TexCell& t = ts.grid[(size_t)y * ts.gw + x];
            n += t.n, bright += t.bright, sat += t.sat;
            maxLum = std::max(maxLum, t.maxLum);
            for (int a = 0; a < 3; ++a) c[a] += t.rgb[a];
        }
    if (audit) {
        char b[200];
        snprintf(b, sizeof b, "cells %d..%d x %d..%d of %u x %u, brightest %u (needs 250), bright texels %.0f%% (needs 40), colourfulness %.1f (at most 30)", r0[0], r1[0], r0[1], r1[1],
                 (unsigned)ts.gw, (unsigned)ts.gh, maxLum, n ? 100.0 * bright / n : 0.0, n ? sat / n : 0.0);
        *audit = b;
    }
    if (n == 0 || maxLum < kLampMaxLum || bright * 100 < n * 40 || sat > 30.0 * n) return false;
    const double top = std::max(c[0], std::max(c[1], c[2]));
    for (int a = 0; a < 3; ++a) color[a] = top > 0 ? (float)(c[a] / top) : 1.0f;
    return true;
}

// The fixtures in a part whose texture looks like a lamp: one light each (long strips: several).
// plain: the part has no texture, only a white material (addMesh) - narrower limits, and the log says so.
uint32_t lampGeometry(const MeshData& md, const Box& box, const float color[3], const LightInput& in, bool anyHeight, bool plain,
                      std::vector<MeshLight>& out, std::vector<std::array<float, 3>>& fixtures, Log& lg) {
    const size_t nv = md.pos.size() / 3, nt = md.idx.size() / 3;
    const char* name = in.name.c_str();
    auto no = [&](const char* why, double a = 0, double b = 0, double c = 0) -> uint32_t {
        if (lg.said++ < 80 || lg.audit) lg.line("lamp? %s: no - %s (%.2f %.2f %.2f), %zu triangles", name, why, a, b, c, nt);
        if (lg.noes) {  // (for the corpus: the same words, whatever the log's limit let through)
            if (lg.noesKept >= kNoesMost) {
                ++lg.noesLeftOut;
            } else {
                char t[160];
                snprintf(t, sizeof t, "%s%s (%.2f %.2f %.2f)", lg.noesKept ? "; " : "", why, a, b, c);
                *lg.noes += t;
                ++lg.noesKept;
            }
        }
        return 0;
    };
    if (nt == 0 || nt > 4000 || nv == 0) return no("too many triangles");
    const float top = box.hi[1];  // the highest vertex
    if (top < 2.0f && !anyHeight) return no("below 2 m", top);
    uint32_t count = 0;
    std::vector<FaceGroup> groups;
    if (!faceGroups(md, 0.3f, 512, groups)) return no("hundreds of loose pieces");
    for (const FaceGroup& g : groups) {
        if (g.dead) continue;
        // above the train, measured from the origin of the structure on the track. A structure a
        // rule names as a lamp (anyHeight) may have its origin anywhere, at the lamp itself for one.
        const bool onTrack = g.lo[1] >= 2.0f;
        if (!onTrack && !anyHeight) {
            no("piece reaches below 2 m", g.lo[1], g.hi[1]);
            continue;
        }
        // area, centre and main directions of the fixture
        double area = 0, cen[3] = {0, 0, 0};
        for (uint32_t t : g.tris) {
            const float* p0 = &md.pos[(size_t)md.idx[t * 3] * 3];
            const float* p1 = &md.pos[(size_t)md.idx[t * 3 + 1] * 3];
            const float* p2 = &md.pos[(size_t)md.idx[t * 3 + 2] * 3];
            const double e1[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]}, e2[3] = {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
            const double cx = e1[1] * e2[2] - e1[2] * e2[1], cy = e1[2] * e2[0] - e1[0] * e2[2], cz = e1[0] * e2[1] - e1[1] * e2[0];
            const double a = 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
            area += a;
            for (int k = 0; k < 3; ++k) cen[k] += a * (p0[k] + p1[k] + p2[k]) / 3.0;
        }
        if (area < 2e-4 || area > 8.0) {
            no("area", area);
            continue;
        }
        for (double& x : cen) x /= area;
        double cov[3][3] = {};
        for (uint32_t t : g.tris)
            for (int c = 0; c < 3; ++c) {
                const float* p = &md.pos[(size_t)md.idx[t * 3 + c] * 3];
                const double d[3] = {p[0] - cen[0], p[1] - cen[1], p[2] - cen[2]};
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j) cov[i][j] += d[i] * d[j];
            }
        double vec[3][3], val[3];
        eigenSym3(cov, vec, val);
        int order[3] = {0, 1, 2};
        std::sort(order, order + 3, [&](int a, int b) { return val[a] > val[b]; });
        double ax[3][3], ext[3], mid[3];
        for (int k = 0; k < 3; ++k) {
            for (int a = 0; a < 3; ++a) ax[k][a] = vec[a][order[k]];
            double lo = 1e300, hi = -1e300;
            for (uint32_t t : g.tris)
                for (int c = 0; c < 3; ++c) {
                    const float* p = &md.pos[(size_t)md.idx[t * 3 + c] * 3];
                    const double s = (p[0] - cen[0]) * ax[k][0] + (p[1] - cen[1]) * ax[k][1] + (p[2] - cen[2]) * ax[k][2];
                    lo = std::min(lo, s), hi = std::max(hi, s);
                }
            ext[k] = hi - lo, mid[k] = (hi + lo) * 0.5;
        }
        if (ext[0] > 30.0 || ext[0] < 0.12 || ext[1] > 0.35) {
            no("size", ext[0], ext[1], ext[2]);
            continue;
        }
        // without a texture nothing but the shape says "lamp": one tube or a short bar only (0.3 - 3 m
        // long, at most 20 cm thick), not the long white strips and beams a texture would tell apart
        if (plain && (ext[0] > 3.0 || ext[0] < 0.3 || ext[1] > 0.2)) {
            no("size (untextured)", ext[0], ext[1], ext[2]);
            continue;
        }
        double at[3];
        for (int a = 0; a < 3; ++a) at[a] = cen[a] + ax[0][a] * mid[0] + ax[1][a] * mid[1] + ax[2][a] * mid[2];
        // Where it shines. The winding of the faces cannot be trusted (two-sided tubes, strips
        // that face the ceiling): a flat fixture shines along its thin direction, a round one
        // (a tube) across its length, and both towards where the train is - the structure's own
        // origin is on the track, so that is the point 1.5 m above it at the fixture's place.
        // (a lamp with its origin elsewhere: straight down)
        const double to[3] = {onTrack ? -at[0] : 0.0, onTrack ? 1.5 - at[1] : -1.0, 0.0};
        double dir[3];
        const bool tube = ext[2] > 0.5 * ext[1];
        if (tube) {
            const double along = to[0] * ax[0][0] + to[1] * ax[0][1] + to[2] * ax[0][2];
            for (int a = 0; a < 3; ++a) dir[a] = to[a] - along * ax[0][a];
        } else {
            const double side = to[0] * ax[2][0] + to[1] * ax[2][1] + to[2] * ax[2][2];
            const double sign = std::fabs(side) > 0.05 ? (side > 0 ? 1.0 : -1.0) : (ax[2][1] > 0 ? -1.0 : 1.0);
            for (int a = 0; a < 3; ++a) dir[a] = sign * ax[2][a];
        }
        double dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        if (dl < 1e-6) {
            // straight above the track: down, at a right angle to its length
            const double along = -ax[0][1];
            for (int a = 0; a < 3; ++a) dir[a] = (a == 1 ? -1.0 : 0.0) - along * ax[0][a];
            dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            if (dl < 1e-6) continue;
        }
        for (double& x : dir) x /= dl;
        if (std::fabs(dir[2]) > 0.7) {  // faces along the track: a sign, a mirror, a marker
            no("faces along the track", dir[0], dir[1], dir[2]);
            continue;
        }
        // long strips: one light every 6 m at most
        const int pieces = std::max(1, (int)std::ceil(ext[0] / 6.0));
        const double piece = ext[0] / pieces;
        for (int i = 0; i < pieces; ++i) {
            MeshLight ml;
            const double s = (i + 0.5) * piece - ext[0] * 0.5;
            for (int a = 0; a < 3; ++a) {
                ml.at[a] = (float)(at[a] + ax[0][a] * s + dir[a] * 0.05);  // 5 cm off the surface
                ml.dir[a] = (float)dir[a];
                ml.axis[a] = (float)ax[0][a];
                ml.color[a] = color[a];
            }
            ml.length = (float)piece;
            ml.width = (float)std::max(ext[1], 0.05);
            // one 1.2 m tube is the 300 of the rules; longer ones grow slower than their length
            // (a strip drawn in one piece stands for a row of tubes with gaps)
            ml.intensity = 300.0f * (float)std::sqrt(std::max(piece, 0.3) / 1.2);
            ml.radius = (float)std::clamp(14.0 + 2.0 * piece, 16.0, 26.0);
            ml.flags = blf::LIGHT_RECT;
            out.push_back(ml);
        }
        ++count;
        fixtures.push_back({(float)at[0], (float)at[1], (float)at[2]});
        if (lg.lamps++ < 60 || lg.audit)
            lg.line("lamp: %s | %.2f x %.2f x %.2f m at (%.1f, %.1f, %.1f) shines (%.2f, %.2f, %.2f) %s, %d light(s), colour %.2f %.2f %.2f%s | %s", name, ext[0], ext[1], ext[2], at[0],
                at[1], at[2], dir[0], dir[1], dir[2], tube ? "tube" : "flat", pieces, color[0], color[1], color[2], plain ? " (untextured)" : "", in.materialNote().c_str());
    }
    return count;
}

// A texel whose alpha is at most this counts as transparent: the looks and the reduced picture leave it out
// (lamps.h: "alpha > 16").
constexpr int kTransparentAlpha = 16;
// The luminance of 8-bit R, G, B: (r * kLumR + g * kLumG + b * kLumB) >> 8 (the weights add up to 256).
constexpr int kLumR = 77, kLumG = 151, kLumB = 28;

// The looks of a texture, from the texels of its top level (the part of UeLink::prepareTexture after
// the texels are there; on the texture's worker thread).
void textureLooks(const std::vector<uint32_t>& top, uint32_t w, uint32_t h, TexLooks& done) {
    const struct {
        uint32_t w, h;
    } job{w, h};  // (the names of prepareTexture, where this was written)
    // what it looks like, cell by cell (lamps are told by their looks, lampTexture)
    {
        const uint32_t gw = std::min<uint32_t>(16, job.w), gh = std::min<uint32_t>(16, job.h);
        done.gw = (uint16_t)gw, done.gh = (uint16_t)gh;
        done.grid.assign((size_t)gw * gh, TexCell{});
        for (uint32_t y = 0; y < job.h; ++y) {
            TexCell* row = &done.grid[(size_t)(y * gh / job.h) * gw];
            const uint32_t* px = &top[(size_t)y * job.w];
            for (uint32_t x = 0; x < job.w; ++x) {
                const uint32_t q = px[x];
                if ((q >> 24) <= kTransparentAlpha) continue;
                const int r = (q >> 16) & 255, g = (q >> 8) & 255, b = q & 255;
                const uint32_t lum = (uint32_t)(r * kLumR + g * kLumG + b * kLumB) >> 8;
                TexCell& c = row[x * gw / job.w];
                ++c.n;
                c.maxLum = std::max(c.maxLum, lum);
                c.sat += (float)(std::max(r, std::max(g, b)) - std::min(r, std::min(g, b)));
                if (lum > 220) {
                    ++c.bright;
                    c.rgb[0] += r, c.rgb[1] += g, c.rgb[2] += b;
                }
                const int hiC = std::max(r, std::max(g, b));
                if (hiC >= 180 && hiC - std::min(r, std::min(g, b)) >= 90) {
                    ++c.vivid;
                    c.vrgb[0] += r, c.vrgb[1] += g, c.vrgb[2] += b;
                }
            }
        }
    }
    // lamps painted into the texture (paintedLamps): compact nearly white patches of a dark texture
    {
        const uint32_t gw = std::min<uint32_t>(128, job.w), gh = std::min<uint32_t>(128, job.h);
        std::vector<uint32_t> hot((size_t)gw * gh, 0), all((size_t)gw * gh, 0);
        uint64_t n = 0, lumSum = 0, hotAll = 0, lumHist[256] = {};
        auto isHot = [](uint32_t q, uint32_t* lumOut) {
            const int r = (q >> 16) & 255, g = (q >> 8) & 255, b = q & 255;
            const uint32_t lum = (uint32_t)(r * kLumR + g * kLumG + b * kLumB) >> 8;
            *lumOut = lum;
            return lum > 235 && std::max(r, std::max(g, b)) - std::min(r, std::min(g, b)) < 60;
        };
        for (uint32_t y = 0; y < job.h; ++y) {
            const uint32_t* px = &top[(size_t)y * job.w];
            const size_t row = (size_t)(y * gh / job.h) * gw;
            for (uint32_t x = 0; x < job.w; ++x) {
                if ((px[x] >> 24) <= kTransparentAlpha) continue;
                uint32_t lum;
                const bool h = isHot(px[x], &lum);
                const size_t cell = row + x * gw / job.w;
                ++all[cell], ++n, lumSum += lum, ++lumHist[std::min<uint32_t>(lum, 255)];
                if (h) ++hot[cell], ++hotAll;
            }
        }
        // a dark texture with a little white in it: between 0.02 % and 15 % of it
        if (n && hotAll * 5000 >= n && hotAll * 100 < n * 15 && lumSum < n * 120) {
            std::vector<uint8_t> seen((size_t)gw * gh, 0);
            std::vector<uint32_t> stack;
            struct Blob {
                uint32_t cells, x0, y0, x1, y1;
            };
            std::vector<Blob> blobs;
            for (uint32_t y = 0; y < gh; ++y)
                for (uint32_t x = 0; x < gw; ++x) {
                    const size_t c0 = (size_t)y * gw + x;
                    if (seen[c0] || !all[c0] || hot[c0] * 2 < all[c0]) continue;
                    Blob b{0, x, y, x, y};
                    stack.assign(1, (uint32_t)c0);
                    seen[c0] = 1;
                    while (!stack.empty()) {
                        const uint32_t c = stack.back();
                        stack.pop_back();
                        const uint32_t cx = c % gw, cy = c / gw;
                        ++b.cells;
                        b.x0 = std::min(b.x0, cx), b.x1 = std::max(b.x1, cx), b.y0 = std::min(b.y0, cy), b.y1 = std::max(b.y1, cy);
                        const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
                        for (int k = 0; k < 4; ++k) {
                            const int nx = (int)cx + dx[k], ny = (int)cy + dy[k];
                            if (nx < 0 || ny < 0 || nx >= (int)gw || ny >= (int)gh) continue;
                            const size_t nc = (size_t)ny * gw + nx;
                            if (seen[nc] || !all[nc] || hot[nc] * 2 < all[nc]) continue;
                            seen[nc] = 1;
                            stack.push_back((uint32_t)nc);
                        }
                    }
                    blobs.push_back(b);
                }
            std::sort(blobs.begin(), blobs.end(), [](const Blob& a, const Blob& b) { return a.cells > b.cells; });
            const double total = (double)gw * gh;
            // the brightest the texture gets (99.9th percentile): a lamp is the brightest thing of its
            // photograph, so most of its patch is that bright; a white sign or a vending machine is a
            // little less white than the lamps and has letters (for lamps and lit signs, most of the
            // patch lies within 6 of it; for signs and reflections, far less)
            uint32_t peak = 255;
            for (uint64_t above = 0; peak > 0 && (above + lumHist[peak]) * 1000 < n; --peak) above += lumHist[peak];
            // and its median, for the glow below (the mean is pulled up by other bright parts of the picture)
            uint32_t median = 0;
            for (uint64_t below = lumHist[0]; median < 255 && below * 2 < n; below += lumHist[++median]) {}
            for (const Blob& b : blobs) {
                if (done.spots.size() >= 6) break;
                const double box = (double)(b.x1 - b.x0 + 1) * (b.y1 - b.y0 + 1);
                // a patch of its own: not a speck, not a large area, and filling most of its bounding box
                if (b.cells < total * 0.0003 || b.cells > total * 0.06 || b.cells < box * 0.45) continue;
                TexSpot sp;
                sp.u0 = (float)b.x0 / gw, sp.u1 = (float)(b.x1 + 1) / gw, sp.v0 = (float)b.y0 / gh, sp.v1 = (float)(b.y1 + 1) / gh;
                double c[3] = {0, 0, 0};
                uint64_t inBox = 0, core = 0;
                for (uint32_t y = (uint32_t)(sp.v0 * job.h); y < std::min<uint32_t>(job.h, (uint32_t)(sp.v1 * job.h)); ++y)
                    for (uint32_t x = (uint32_t)(sp.u0 * job.w); x < std::min<uint32_t>(job.w, (uint32_t)(sp.u1 * job.w)); ++x) {
                        const uint32_t q = top[(size_t)y * job.w + x];
                        uint32_t lum;
                        if ((q >> 24) <= kTransparentAlpha) continue;
                        const bool h = isHot(q, &lum);
                        ++inBox;
                        if (lum + 6 >= peak) ++core;
                        if (!h) continue;
                        c[0] += (q >> 16) & 255, c[1] += (q >> 8) & 255, c[2] += q & 255;
                    }
                if (core * 100 < inBox * 40) continue;  // a sign, a poster, a reflection: not a lamp
                {
                    // the glow around it: a ring as wide as the patch's short side (paintedLamps wants one
                    // unless the patch is a long line - a white sign hanging from a ceiling has none)
                    const uint32_t bx0 = (uint32_t)(sp.u0 * job.w), bx1 = std::min<uint32_t>(job.w, (uint32_t)(sp.u1 * job.w));
                    const uint32_t by0 = (uint32_t)(sp.v0 * job.h), by1 = std::min<uint32_t>(job.h, (uint32_t)(sp.v1 * job.h));
                    const uint32_t mrg = std::max<uint32_t>(2, std::min(bx1 - bx0, by1 - by0));
                    uint64_t rn = 0, rs = 0;
                    for (uint32_t y = by0 > mrg ? by0 - mrg : 0; y < std::min<uint32_t>(job.h, by1 + mrg); ++y)
                        for (uint32_t x = bx0 > mrg ? bx0 - mrg : 0; x < std::min<uint32_t>(job.w, bx1 + mrg); ++x) {
                            if (x >= bx0 && x < bx1 && y >= by0 && y < by1) continue;
                            const uint32_t q = top[(size_t)y * job.w + x];
                            if ((q >> 24) <= kTransparentAlpha) continue;
                            rs += (((q >> 16) & 255) * kLumR + ((q >> 8) & 255) * kLumG + (q & 255) * kLumB) >> 8;
                            ++rn;
                        }
                    sp.glow = rn ? (float)(((double)rs / rn) / std::max(1.0, (double)median)) : 0.0f;
                }
                const double hi = std::max(c[0], std::max(c[1], c[2]));
                for (int a = 0; a < 3; ++a) sp.rgb[a] = hi > 0 ? (float)(c[a] / hi) : 1.0f;
                done.spots.push_back(sp);
            }
        }
    }
}

void dropLooks(TexLooks& done) {
    // The looks are kept only where a lamp can be found with them: lampTexture needs a cell whose
    // brightest texel reaches kLampMaxLum, signalLamp a cell with a vivid texel. Walls, ballast and
    // buildings have neither, and their 16 x 16 cells were most of what the looks held (review
    // 2026-12-04, uelink C3: up to 82.6 MB). The painted lamps (spots) were found above from the pixels.
    {
        bool lampCell = false;
        for (const TexCell& c : done.grid) lampCell = lampCell || c.maxLum >= kLampMaxLum || c.vivid > 0;
        if (!lampCell) {
            std::vector<TexCell>().swap(done.grid);
            done.looksDropped = true;
        }
    }
}

void reducePicture(const std::vector<uint32_t>& top, uint32_t w, uint32_t h, uint32_t most, uint32_t& rw, uint32_t& rh, std::vector<uint8_t>& rgba) {
    rw = rh = 0;
    rgba.clear();
    if (!w || !h || !most || top.size() < (size_t)w * h) return;
    const uint32_t k = (std::max(w, h) + most - 1) / most;  // texels a block is wide and high
    rw = (w + k - 1) / k, rh = (h + k - 1) / k;
    rgba.resize((size_t)rw * rh * 4);
    for (uint32_t by = 0; by < rh; ++by)
        for (uint32_t bx = 0; bx < rw; ++bx) {
            const uint32_t x1 = std::min(w, (bx + 1) * k), y1 = std::min(h, (by + 1) * k);
            uint64_t n = 0, all = 0, c[3] = {0, 0, 0};
            for (uint32_t y = by * k; y < y1; ++y) {
                const uint32_t* px = &top[(size_t)y * w];
                for (uint32_t x = bx * k; x < x1; ++x) {
                    ++all;
                    const uint32_t q = px[x];
                    if ((q >> 24) <= kTransparentAlpha) continue;  // as the looks: transparent texels do not count
                    ++n;
                    c[0] += (q >> 16) & 255, c[1] += (q >> 8) & 255, c[2] += q & 255;
                }
            }
            uint8_t* o = &rgba[((size_t)by * rw + bx) * 4];
            for (int a = 0; a < 3; ++a) o[a] = n ? (uint8_t)((c[a] + n / 2) / n) : 0;
            o[3] = (uint8_t)((n * 255 + all / 2) / all);
        }
}

}  // namespace lamps
}  // namespace bl
