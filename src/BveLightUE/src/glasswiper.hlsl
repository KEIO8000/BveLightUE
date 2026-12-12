// What the two halves of the rain on the front glass (docs/GLASS_RAIN_DESIGN.md) must answer alike: where the
// water map lies on the picture, the wiper mask, the band of ids an update stamps, how far our blades are
// smeared, the map's new height, and the profile the running drops' dot texture is made from. The glass shader
// draws and wipes the map with them and the CPU half pushes the running drops, makes the dot and checks itself
// with them (the offline tests), so this one text is compiled twice, as HLSL (the glass shader takes it with
// `#include "glasswiper.hlsl"`, served from the string wiper-header.ps1 writes - build.ps1 and
// build-glasswarp.ps1 call it) and as C++, with float2 declared, in two places: glasswater.cpp (its own namespace
// wipermask) and glasswipe.h (the namespace glasswiperule, for every file that includes it; a translation unit
// that has both gets two copies in two namespaces, which do not meet). Only what both languages read the
// same way may be used here: float, float2 with .x and .y, sqrt, atan2, floor, pow, abs, min, max, constants
// declared as float.

// The water map's place on the picture - its size tuned by eye: the map lies on a
// glass `wide` pictures wide, as wide as it, with square texels, so the picture's width is 1 / wide of the map's
// u and its height (width x height pixels) height / (width x wide) x aspect of the map's v (0.40 at 16:9, 1.4 and a
// square map of one glass unit). The rest of the map is there and is updated like the part seen, but is not shown.
// (Running drops are to move up to 1.3 - 1.5 times as fast as a map of the picture's width allows:
// docs/GLASS_RAIN_DESIGN.md 2.2.) The map is fixed to the cab's panel: these two are its place in the DEFAULT VIEW
// (the cab at rest, zoom 1) - the "glass pixels" in which our own wiper's fan is given and the refraction's shift
// is measured. Where it lies there is `at`, chosen per load from the panel's range (glassparts.h: glassMapPlace).
// Where the map lies on the screen in a frame is that frame's view (GlassViewPoint below).
//
//   px      a point of the picture in the default view, pixels from its top left corner (y down)
//   uv      the same point on the map
//   width   the picture's width, pixels
//   wide    the glass's width, pictures (glassWidthInPictures x the map's extent across, glass units)
//   aspect  the map's width over its height, texels (square texels)
//   at      the map's shares at the picture's top middle (x = width / 2, y = 0)
static const float kGlassMiddle = 0.5f;
float2 GlassMapOfPicture(float2 px, float width, float wide, float aspect, float2 at) {
    return float2((px.x / width - kGlassMiddle) / wide + at.x, px.y / (width * wide) * aspect + at.y);
}
float2 GlassPictureOfMap(float2 uv, float width, float wide, float aspect, float2 at) {
    return float2(((uv.x - at.x) * wide + kGlassMiddle) * width, (uv.y - at.y) / aspect * wide * width);
}

// A point through one of a frame's views (glassview.h: a 3 x 3 matrix m<row><column> acting on the column
// (x, y, 1)): the screen's pixels to the map's shares (toMap), back (its inverse), or a pixel to the same glass
// point's pixel in the frame before (toPrevious). Everything that goes between the screen and the map in a
// frame goes through this one. A point the plane does not reach (w not above 0: beyond the panel plane's
// horizon) gives kGlassNowhere on both axes - outside the map, the screen and every window.
static const float kGlassNowhere = -1.0e9f;
float2 GlassViewPoint(float2 p, float m00, float m01, float m02, float m10, float m11, float m12, float m20, float m21, float m22) {
    float w = m20 * p.x + m21 * p.y + m22;
    if (!(w > 0)) return float2(kGlassNowhere, kGlassNowhere);
    return float2((m00 * p.x + m01 * p.y + m02) / w, (m10 * p.x + m11 * p.y + m12) / w);
}

// The water map where there is no water (the value the map is cleared to and the wiped band is
// set to): no height, a flat normal (n x 0.5 + 0.5 of n = 0), alpha 1. The final pass writes it under the
// wiper; the renderer clears the map to it (glasswater.h: kGlassDryTexel).
static const float kGlassDryHeight = 0.0f;
static const float kGlassFlatNormal = 0.5f;
static const float kGlassMapAlpha = 1.0f;

// How much of a pattern drop of the given id an update stamps whose "drop time" went from start to end: all
// of it inside the band, none outside, cut `sharp` steep: a band as wide again around the
// middle, the id compared as it is. (The comparison is not folded at 1: an update whose band
// reaches past 1 leaves the ids just above 0 out, for that turn of the drop time.)
float GlassDropKept(float id, float start, float end, float sharp) {
    float off = (id - (start + end) * kGlassMiddle) / (end - start);
    return min(max((1 - abs(off)) * sharp, 0.0f), 1.0f);
}

// The wiper mask: for one blade and one point of the glass, the blade position at which the blade passes that
// point, and whether its rubber reaches the point at all.
//
//   q       the point relative to the blade's pivot, in pixels of the picture (x to the right, y down)
//   len     the blade with its arm, pixels
//   rubber  the rubber starts this share of len from the pivot
//   a0, a1  the blade's angle at position 0 and at position 1 (radians, counter-clockwise from pointing
//           right; not equal)
// Returns x: the position 0..1 at which the blade passes q; y: 1 where the rubber wipes q, else 0 (and x 0).
static const float kWiperTwoPi = 6.2831853f;

float2 WiperBladeMask(float2 q, float len, float rubber, float a0, float a1) {
    float r = sqrt(q.x * q.x + q.y * q.y);
    if (!(r > 0) || r < len * rubber || r > len) return float2(0, 0);
    float a = atan2(-q.y, q.x);
    // the turn of a nearest the middle of the sweep
    float mid = (a0 + a1) * kGlassMiddle;
    a = a - kWiperTwoPi * floor((a - mid) / kWiperTwoPi + kGlassMiddle);
    float p = (a - a0) / (a1 - a0);
    if (!(p >= 0 && p <= 1)) return float2(0, 0);
    return float2(p, 1);
}

// Our own blades as drawn: the rubber is smeared across by half the
// angle the blade moved in the frame at that point, at most smearMax of its width
// (GlassRainParams::bladeSmearMax). The blade pass (BladeCover) draws with GlassBladeSmear; the box the
// blades' motion vectors are drawn in is as wide as GlassBladeReach, the farthest BladeCover draws from a
// blade's line or pivot before its soft edge: the hub's radius, half the smeared rubber, half the arm with the
// smear beside it. (Pixels.)
float GlassBladeSmear(float along, float moved, float rubber, float smearMax) { return min(abs(along) * moved * 0.5f, smearMax * rubber); }
float GlassBladeReach(float hub, float arm, float rubber, float smearMax) {
    float smear = smearMax * rubber;
    return max(hub, max((rubber + smear) * 0.5f, (arm + smear) * 0.5f));
}

// x to the power e, 0 for x not above 0 (as the engine's material Power)
float GlassPow(float x, float e) {
    if (!(x > 0)) return 0;
    return pow(abs(x), e);
}
float GlassUnit(float x) { return min(max(x, 0.0f), 1.0f); }

// The soft dot of a running drop's strip at r of its radius from its middle (0: the middle, 1: its edge): the
// linear value the strip pass writes there: round, centred, 0 at its edge, (1 - r^inner)^outer (with 1.24 and
// 2.75: GlassRainParams::stripDotInner, stripDotOuter). The dot texture is made from this
// (glasswater.cpp: makeGlassDot); the strip pass samples that texture.
float GlassStripProfile(float r, float inner, float outer) { return GlassPow(1 - GlassPow(r, inner), outer); }

// The map's new height from a texel of the temp target (r: the old height, a little drier, and the strips;
// g: the new still drops and the strips; b: the strips): a new drop takes the old water away where it lies and
// leaves its own core.
float GlassNewHeight(float r, float g, float b, float eraseStill, float eraseMoving, float coreStill, float coreMoving) {
    return GlassUnit(r - g * eraseStill - b * eraseMoving) + GlassPow(GlassUnit(2 * g - 1), coreStill) + GlassPow(GlassUnit(2 * b - 1), coreMoving);
}

// ---- The wiping by the vehicle's drawn wiper (glasswipe.h): which map texels one stamp wipes. The one
// definition: the stamp pass (shaders.h: PSWipeStamp) and the CPU (glasswipe.h: glassStampWipesTexel, which the
// running drops' push asks) both go through these functions.
//
// A map texel is wiped by a stamp when the part is opaque anywhere in the texel: the texel's square touches the
// stamp's quad, and the box its square takes in the part's texture - its four corners through the part's
// mapping, cut to the part's texture coordinates - meets an opaque texel of the part's
// pooled image (glasswipe.h: GlassOpaqueMips; a texel of level L is opaque when one of the level-0 texels under it
// is) at GlassWipeLevel's level. So nothing opaque in a texel is missed however thin it is drawn (a level-0
// texel is taken as opaque over its whole square: for an image with only alpha 0 and 1 - colour-keyed, as every
// wiper image found - that holds the drawn part, whose alpha the linear filter takes to 0.5 at the texel's
// edge at most), and the mask grows past the part's opaque texels by the box's excess over the square's image
// (at most half a map texel for a part turned and scaled alike on both axes; more for one stretched unevenly
// and turned, by its shear) and, where the image is shrunk on the map more than 2 : 1, by less than one texel of
// that level on each axis (less than one map texel while the box is at most 3 times longer than wide). The quad
// is drawn as BVE draws it: the triangles 0-1-2 and 0-2-3, the texture coordinates linear across each (the map
// is fixed to the panel's plane, in which the parts lie: a part is an affine image of itself on the map). Map
// texels everywhere (the map's x right, y down).
//
//   p0..p3  the corners, map texels     t0..t3  their texture coordinates (0..1)

// a x b of two vectors given by their parts (the cross product's z)
float GlassWipeCross(float ax, float ay, float bx, float by) { return ax * by - ay * bx; }

// 1 when the stamp can wipe at all: both triangles of area, turning the same way (a part squeezed to a line has
// no area, as on the card); else 0
float GlassWipeValid(float2 p0, float2 p1, float2 p2, float2 p3) {
    float a = GlassWipeCross(p1.x - p0.x, p1.y - p0.y, p2.x - p0.x, p2.y - p0.y);
    float b = GlassWipeCross(p2.x - p0.x, p2.y - p0.y, p3.x - p0.x, p3.y - p0.y);
    if (!(a * b > 0)) return 0;
    return 1;
}

// 1 when the square [c, c + 1] touches the quad (the quad valid: GlassWipeValid), else 0 - no axis of the square or
// edge of the quad has the other wholly on its far side
float GlassWipeEdgeOut(float2 a, float2 b, float turn, float2 c) {
    // all four of the square's corners beyond the edge a -> b of a quad turning `turn` (1 or -1): 1, else 0
    float ex = b.x - a.x, ey = b.y - a.y;
    float m = max(max(turn * GlassWipeCross(ex, ey, c.x - a.x, c.y - a.y), turn * GlassWipeCross(ex, ey, c.x + 1 - a.x, c.y - a.y)),
                  max(turn * GlassWipeCross(ex, ey, c.x - a.x, c.y + 1 - a.y), turn * GlassWipeCross(ex, ey, c.x + 1 - a.x, c.y + 1 - a.y)));
    if (m < 0) return 1;
    return 0;
}
float GlassWipeTouches(float2 c, float2 p0, float2 p1, float2 p2, float2 p3) {
    if (max(max(p0.x, p1.x), max(p2.x, p3.x)) < c.x || min(min(p0.x, p1.x), min(p2.x, p3.x)) > c.x + 1 ||
        max(max(p0.y, p1.y), max(p2.y, p3.y)) < c.y || min(min(p0.y, p1.y), min(p2.y, p3.y)) > c.y + 1)
        return 0;
    float turn = 1;
    if (GlassWipeCross(p1.x - p0.x, p1.y - p0.y, p2.x - p0.x, p2.y - p0.y) < 0) turn = -1;
    if (GlassWipeEdgeOut(p0, p1, turn, c) + GlassWipeEdgeOut(p1, p2, turn, c) + GlassWipeEdgeOut(p2, p3, turn, c) + GlassWipeEdgeOut(p3, p0, turn, c) > 0)
        return 0;
    return 1;
}

// The texture coordinates at the point q, as BVE's draw has them there: in the triangle on q's side of the
// diagonal 0-2 (0-1-2 or 0-2-3; on it either), mixed linearly from its corners'. The weights are those of the
// triangle's plane outside it as well (q near the quad).
float GlassWipeSide(float2 q, float2 p0, float2 p1, float2 p2) {
    // 1: q on corner 1's side of the diagonal 0-2, else 0
    float s = GlassWipeCross(p2.x - p0.x, p2.y - p0.y, q.x - p0.x, q.y - p0.y);
    float s1 = GlassWipeCross(p2.x - p0.x, p2.y - p0.y, p1.x - p0.x, p1.y - p0.y);
    if (s * s1 >= 0) return 1;
    return 0;
}
float2 GlassWipeUv(float2 q, float2 p0, float2 p1, float2 p2, float2 p3, float2 t0, float2 t1, float2 t2, float2 t3) {
    float2 b = p3;
    float2 tb = t3;
    if (GlassWipeSide(q, p0, p1, p2) > 0) {
        b = p1;
        tb = t1;
    }
    float d = GlassWipeCross(p2.x - p0.x, p2.y - p0.y, b.x - p0.x, b.y - p0.y);
    float l2 = GlassWipeCross(q.x - p0.x, q.y - p0.y, b.x - p0.x, b.y - p0.y) / d;
    float lb = GlassWipeCross(p2.x - p0.x, p2.y - p0.y, q.x - p0.x, q.y - p0.y) / d;
    return float2(t0.x + (t2.x - t0.x) * l2 + (tb.x - t0.x) * lb, t0.y + (t2.y - t0.y) * l2 + (tb.y - t0.y) * lb);
}

// The box the square [c, c + 1] takes in the texture: its low corner (hi = 0) or its high corner (hi = 1), cut to
// the box of the corners' texture coordinates and to 0..1 (a part's coordinates outside 0..1 are not followed).
// The square's image is the box of its four corners' (one mapping of the plane: the part is a parallelogram on
// the map - a quad whose two triangles map differently is taken by the triangle each corner is in). Low above
// high on an axis: the square takes none of it.
float2 GlassWipeFoot(float hi, float2 c, float2 p0, float2 p1, float2 p2, float2 p3, float2 t0, float2 t1, float2 t2, float2 t3) {
    float2 dlo = float2(max(min(min(t0.x, t1.x), min(t2.x, t3.x)), 0.0f), max(min(min(t0.y, t1.y), min(t2.y, t3.y)), 0.0f));
    float2 dhi = float2(min(max(max(t0.x, t1.x), max(t2.x, t3.x)), 1.0f), min(max(max(t0.y, t1.y), max(t2.y, t3.y)), 1.0f));
    float2 a = GlassWipeUv(c, p0, p1, p2, p3, t0, t1, t2, t3);
    float2 b = GlassWipeUv(float2(c.x + 1, c.y), p0, p1, p2, p3, t0, t1, t2, t3);
    float2 e = GlassWipeUv(float2(c.x, c.y + 1), p0, p1, p2, p3, t0, t1, t2, t3);
    float2 f = GlassWipeUv(float2(c.x + 1, c.y + 1), p0, p1, p2, p3, t0, t1, t2, t3);
    if (hi > 0) return float2(min(max(max(a.x, b.x), max(e.x, f.x)), dhi.x), min(max(max(a.y, b.y), max(e.y, f.y)), dhi.y));
    return float2(max(min(min(a.x, b.x), min(e.x, f.x)), dlo.x), max(min(min(a.y, b.y), min(e.y, f.y)), dlo.y));
}

// The pooled image's level read for a box lo..hi (texture coordinates) of an image size.x x size.y texels with
// `levels` levels (down to 1 x 1): the first whose texels are at least half the box's shorter side and a sixth
// of its longer side (in level-0 texels), so that at most 4 x 8 of them span the box. Level 0 unless the image
// is shrunk on the map more than 2 : 1 (or 6 : 1 along a part stretched unevenly).
float GlassWipeLevel(float2 lo, float2 hi, float2 size, float levels) {
    float ex = (hi.x - lo.x) * size.x, ey = (hi.y - lo.y) * size.y;
    float level = 0;
    float s = 1;
    while ((s * 2 < min(ex, ey) || s * 6 < max(ex, ey)) && level < levels - 1) {
        s = s * 2;
        level = level + 1;
    }
    return level;
}
// The first (hi = 0) or last (hi = 1) texel of level `level` the box reaches on each axis: its corner at uv. A
// level's texel i holds the level-0 texels from i x 2^level on (the last one to the image's edge: GlassOpaqueMips).
float2 GlassWipeTexel(float2 uv, float level, float2 size) {
    float s = pow(2.0f, level);
    return float2(min(max(floor(uv.x * size.x / s), 0.0f), max(floor(size.x / s), 1.0f) - 1),
                  min(max(floor(uv.y * size.y / s), 0.0f), max(floor(size.y / s), 1.0f) - 1));
}
