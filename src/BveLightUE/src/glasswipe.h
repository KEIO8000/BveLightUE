// What the two halves of the wiping by the vehicle's drawn wiper hand each other (docs/GLASS_RAIN_DESIGN.md):
// the CPU half (the renderer: the wiper's parts as BVE draws them, their path between two frames) gives the
// GPU half (glassgpu.h: the update's wipe mask) the stamps of the parts' poses, the parts' alpha, and for the
// test dump where each part stands on the screen now - and the one rule of which map texels a stamp wipes
// (glasswiper.hlsl, compiled here as C++ and in the stamp pass as HLSL), which the running drops' push asks too.
#pragma once

#include <cmath>
#include <algorithm>
#include <cstdint>
#include <vector>

namespace bl {

// One stamped pose of one wiper part, for the next update of the water map. The four corners go AROUND the
// part's quad (0-1-2-3 each next to the one before, either way round; the quad drawn as the triangles 0-1-2
// and 0-2-3), in shares of the water map (0..1, x to the right, y down), with the part's texture coordinates at
// the same corners, interpolated linearly across each triangle (the map is fixed to the cab's panel, and a part
// lies in the panel's plane: on the map it is an affine image of itself). Which map texels it wipes:
// glassStampWipesTexel.
struct GlassWipeStamp {
    float x[4], y[4];
    float u[4], v[4];
    uint32_t texture;  // index into the update's list of part textures (GlassWipeTexture)
};

// A wiper part's image as the wiping reads it: its alpha, one byte a texel (colour-key transparency is 0), the
// same bytes the CPU's push reads (block-compressed images decoded). key: equal keys are equal bytes - the
// GPU half keeps its pooled copy of an image (GlassOpaqueMips) by its key and builds it once; another image, or
// the same image's bytes changed, needs another key. alpha is read during GlassGpu::update and writeGlassDump only.
struct GlassWipeTexture {
    uint64_t key;
    const uint8_t* alpha;  // width x height bytes, row after row
    uint32_t width, height;
};

// For the test dump: a part as it stands in the frame of the dump - its texture and its four corners in shares of
// the water map (as its stamps), in the same order around the quad, with its texture coordinates there; path: 1
// when it made a path in that frame (it moved half a map texel or more from its last stamped pose: its stamps of
// the frame end at this pose), 0 when it did not (within half a texel of its last stamped pose, or new: no stamp
// at this exact pose).
struct GlassWipePartShown {
    uint32_t texture;  // index into the same list of part textures
    float x[4], y[4];
    float u[4], v[4];
    uint32_t path;
};

// ---- the rule

// An alpha byte at or above this is opaque: the middle (0.5), where the linear filter's value crosses between
// an opaque and a clear texel. Colour-keyed images (every wiper image found) hold 0 and 255 only, which any
// threshold above 0 parts alike.
constexpr uint8_t kGlassOpaqueAlpha = 128;

// A part image pooled for the rule: level 0 one byte a texel, 1 where its alpha is opaque; each further level
// half as large on each axis (at least 1), a texel 1 when one of the texels of the level below under it is (the
// last texel of a row or column also takes what is left when that level's size is odd), down to 1 x 1.
struct GlassOpaqueMips {
    uint32_t width = 0, height = 0;
    std::vector<std::vector<uint8_t>> level;
    uint32_t levelWidth(size_t l) const { return std::max<uint32_t>(width >> l, 1u); }
    uint32_t levelHeight(size_t l) const { return std::max<uint32_t>(height >> l, 1u); }
};

namespace glasswiperule {
// glasswiper.hlsl as C++ (the stamp pass compiles the same text)
struct float2 {
    float x, y;
    float2(float x_, float y_) : x(x_), y(y_) {}
};
using std::abs;
using std::atan2;
using std::floor;
using std::max;
using std::min;
using std::pow;
using std::sqrt;
namespace {
#include "glasswiper.hlsl"
}  // namespace
}  // namespace glasswiperule

// (each translation unit its own copy, as of the shared text they call)
namespace {

inline void glassOpaqueMips(const uint8_t* alpha, uint32_t width, uint32_t height, GlassOpaqueMips& out) {
    out.width = width, out.height = height;
    out.level.clear();
    if (!alpha || !width || !height) return;
    std::vector<uint8_t> l0((size_t)width * height);
    for (size_t i = 0; i < l0.size(); ++i) l0[i] = alpha[i] >= kGlassOpaqueAlpha ? 1 : 0;
    out.level.push_back(std::move(l0));
    for (size_t l = 1; out.levelWidth(l - 1) > 1 || out.levelHeight(l - 1) > 1; ++l) {
        const uint32_t pw = out.levelWidth(l - 1), ph = out.levelHeight(l - 1), w = out.levelWidth(l), h = out.levelHeight(l);
        const std::vector<uint8_t>& below = out.level[l - 1];
        std::vector<uint8_t> next((size_t)w * h, 0);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                // (the level below's texels 2x .. 2x + 1, and for the last one up to the row's end)
                const uint32_t x1 = x + 1 == w ? pw - 1 : std::min(2 * x + 1, pw - 1), y1 = y + 1 == h ? ph - 1 : std::min(2 * y + 1, ph - 1);
                uint8_t any = 0;
                for (uint32_t j = std::min(2 * y, ph - 1); j <= y1 && !any; ++j)
                    for (uint32_t i = std::min(2 * x, pw - 1); i <= x1 && !any; ++i) any = below[(size_t)j * pw + i];
                next[(size_t)y * w + x] = any;
            }
        out.level.push_back(std::move(next));
    }
}

// Whether the stamp wipes the map texel (tx, ty) of a map mapW x mapH texels (glasswiper.hlsl's rule; m: the
// stamp's image pooled). The running drops' push asks this for the texel a point lies in.
inline bool glassStampWipesTexel(const GlassWipeStamp& s, const GlassOpaqueMips& m, int tx, int ty, int mapW, int mapH) {
    using namespace glasswiperule;
    if (m.level.empty()) return false;
    const float fw = (float)mapW, fh = (float)mapH;
    const float2 p0(s.x[0] * fw, s.y[0] * fh), p1(s.x[1] * fw, s.y[1] * fh), p2(s.x[2] * fw, s.y[2] * fh), p3(s.x[3] * fw, s.y[3] * fh);
    const float2 t0(s.u[0], s.v[0]), t1(s.u[1], s.v[1]), t2(s.u[2], s.v[2]), t3(s.u[3], s.v[3]);
    const float2 c((float)tx, (float)ty);
    if (GlassWipeValid(p0, p1, p2, p3) < 0.5f || GlassWipeTouches(c, p0, p1, p2, p3) < 0.5f) return false;
    const float2 lo = GlassWipeFoot(0, c, p0, p1, p2, p3, t0, t1, t2, t3);
    const float2 hi = GlassWipeFoot(1, c, p0, p1, p2, p3, t0, t1, t2, t3);
    if (lo.x > hi.x || lo.y > hi.y) return false;
    const float2 size((float)m.width, (float)m.height);
    const float level = GlassWipeLevel(lo, hi, size, (float)m.level.size());
    const float2 a = GlassWipeTexel(lo, level, size), b = GlassWipeTexel(hi, level, size);
    const size_t l = (size_t)level;
    const uint32_t w = m.levelWidth(l);
    for (int y = (int)a.y; y <= (int)b.y; ++y)
        for (int x = (int)a.x; x <= (int)b.x; ++x)
            if (m.level[l][(size_t)y * w + (size_t)x]) return true;
    return false;
}

}  // namespace

}  // namespace bl
