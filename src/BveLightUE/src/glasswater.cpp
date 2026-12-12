// Rain on the cab's front glass, the CPU half: see glasswater.h and docs/GLASS_RAIN_DESIGN.md.
#include "glasswater.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

namespace bl {

namespace {

constexpr double kPi = 3.14159265358979;
const GlassRainParams kParams{};

// the drops' vectors are "safely" made unit length: zero when shorter than this, squared
constexpr double kTinySquared = 1e-8;

bool sameName(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b)
        if (std::tolower((unsigned char)*a) != std::tolower((unsigned char)*b)) return false;
    return *a == *b;
}

// The map's place on the picture and the wiper mask: glasswiper.hlsl as C++ (the glass shader compiles the same text).
namespace wipermask {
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
#include "glasswiper.hlsl"
}  // namespace wipermask

}  // namespace

const GlassRainParams& glassRainParams() { return kParams; }

float glassWeatherIntensity(const GlassRainParams& p, const char* weather) {
    if (!weather) return 0;
    if (sameName(weather, "heavyrain")) return p.intensityHeavyRain;
    if (sameName(weather, "rain")) return p.intensityRain;
    return 0;
}

float glassSkyShare(const GlassRainParams& p, float skyOpen) {
    if (!(p.skyOpenRange > 0)) return skyOpen >= p.skyOpenMin ? 1.0f : 0.0f;
    const float x = std::min(std::max((skyOpen - p.skyOpenMin) / p.skyOpenRange, 0.0f), 1.0f);
    return x * x * (3 - 2 * x);
}

float glassLookFade(const GlassRainParams& p) {
    const float x = std::min(std::max((p.eyeToGlassCm - p.fadeStartCm) / (p.fadeEndCm - p.fadeStartCm), 0.0f), 1.0f);
    return 1 - std::pow(x, p.fadePower);
}

float glassRefractionShift(const GlassRainParams& p) { return (p.refraction - 1) * p.refractionFudge * p.refractionViewWidthPx * p.refractionViewScale; }

GlassPoint glassPictureOfMap(float u, float v, const GlassMapPlace& m) {
    const wipermask::float2 r = wipermask::GlassPictureOfMap(wipermask::float2(u, v), m.width, m.wide, m.aspect, wipermask::float2(m.at[0], m.at[1]));
    return {r.x, r.y};
}

GlassPoint glassMapOfPicture(float x, float y, const GlassMapPlace& m) {
    const wipermask::float2 r = wipermask::GlassMapOfPicture(wipermask::float2(x, y), m.width, m.wide, m.aspect, wipermask::float2(m.at[0], m.at[1]));
    return {r.x, r.y};
}

void glassMapOfPictureMatrix(const GlassMapPlace& m, double out[2][3]) {
    // GlassMapOfPicture: u = (x / width - middle) / wide + at.u, v = y / (width x wide) x aspect + at.v
    const double k = 1.0 / ((double)m.width * (double)m.wide);
    out[0][0] = k, out[0][1] = 0, out[0][2] = (double)m.at[0] - wipermask::kGlassMiddle / (double)m.wide;
    out[1][0] = 0, out[1][1] = k * m.aspect, out[1][2] = m.at[1];
}

// ------------------------------------------------------------------ random numbers (PCG32)

void GlassRng::reseed(uint64_t seed) {
    state_ = 0;
    inc_ = (seed << 1) | 1;
    next();
    state_ += 0x853C49E6748FEA9Bull ^ seed;
    next();
}

uint32_t GlassRng::next() {
    const uint64_t old = state_;
    state_ = old * 6364136223846793005ull + inc_;
    const uint32_t x = (uint32_t)(((old >> 18) ^ old) >> 27);
    const uint32_t rot = (uint32_t)(old >> 59);
    return (x >> rot) | (x << ((32 - rot) & 31));
}

// ------------------------------------------------------------------ our own wiper

float ownWiperPosition(double tau, double stroke) {
    // (the rest is the part of the cycle after the two strokes)
    if (!(stroke > 0) || !(tau > 0) || tau >= 2.0 * stroke) return 0;
    return (float)(1.0 - std::fabs(tau / stroke - 1.0));
}

double ownWiperRebase(double tau, double stroke0, double stroke1, double pause1) {
    double t;
    if (tau < stroke0) t = tau / stroke0 * stroke1;                                   // going up: the same share of the stroke
    else if (tau < 2.0 * stroke0) t = stroke1 + (tau - stroke0) / stroke0 * stroke1;  // coming back
    else t = 2.0 * stroke1 + std::min(tau - 2.0 * stroke0, pause1);                   // resting
    const double per = 2.0 * stroke1 + pause1;
    return per > 0 ? std::fmod(t, per) : 0;
}

// ------------------------------------------------------------------ the glass clock and the blade

void GlassBlade::reset() {
    pos_ = -1;
    dir_ = 0;
    dirPos_ = -1;
    anew_ = true;
}

void GlassBlade::frame(const GlassBladeIn& in) {
    const bool follows = in.continuous && haveTime_ && in.clock == clock_ && in.resets == resets_ && in.time >= time_;
    const double dt = follows ? in.time - time_ : 0.0;
    haveTime_ = true, time_ = in.time, clock_ = in.clock, resets_ = in.resets;
    continued_ = follows;
    t_ += dt;
    float p = -1;
    if (in.mode == GlassWiperMode::On) {
        // its own phase, not the glass clock modulo the period: a stroke or rest changed while it runs (another
        // OwnWiperSpeed, rain turning heavy) keeps the blade where it is in its cycle instead of jumping across
        // glass it never passed
        if (wipeStroke_ != in.stroke || wipePause_ != in.pause) {
            if (wipeStroke_ > 0) wipeT_ = ownWiperRebase(wipeT_, wipeStroke_, in.stroke, in.pause);
            wipeStroke_ = in.stroke, wipePause_ = in.pause;
        }
        const double period = 2.0 * in.stroke + in.pause;
        wipeT_ = period > 0 ? std::fmod(wipeT_ + dt, period) : 0.0;
        p = ownWiperPosition(wipeT_, in.stroke);
    }
    // a blade that was not on the glass in the last frame is followed anew
    if (p >= 0 && pos_ < 0) anew_ = true, dir_ = 0, dirPos_ = p;
    // its direction changes, for the log (a small dead band: a value that trembles is no sweep)
    if (p >= 0 && std::fabs(p - dirPos_) > p_.sweepDeadBand) {
        const int dir = p > dirPos_ ? 1 : -1;
        if (dir_ != 0 && dir != dir_) ++sweeps_;
        dir_ = dir;
        dirPos_ = p;
    }
    pos_ = p;
}

// ------------------------------------------------------------------ the wiper mask

GlassWiperGeo glassWiperGeo(const GlassRainParams& p, const GlassWiperSetup& s, const float window[4], const GlassMapPlace& map, float height) {
    GlassWiperGeo g;
    const float width = map.width;
    const float left = window[0] * width, top = window[1] * height, vw = window[2] * width - left, vh = window[3] * height - top;
    g.blades = s.blades ? s.blades : (vw > s.twoBladesAspect * vh ? 2 : 1);
    g.map = map;
    for (int b = 0; b < kMaxBlades; ++b) {
        const float x = s.pivotX[b] >= 0 ? s.pivotX[b] : b == 0 && g.blades == 1 ? s.pivotXOne : s.pivotXTwo[b];
        g.pivot[b][0] = left + x * vw;
        g.pivot[b][1] = top + s.pivotY * vh;
    }
    g.length = s.length * vh;
    g.rubberStart = p.bladeRubberStart;
    g.angle0 = (float)(s.restDeg * kPi / 180), g.angle1 = (float)(s.endDeg * kPi / 180);
    return g;
}

GlassWiperMask glassWiperMask(const GlassWiperGeo& g, double u, double v) {
    GlassWiperMask m;
    const GlassPoint at = glassPictureOfMap((float)u, (float)v, g.map);
    for (int b = 0; b < g.blades && b < kMaxBlades; ++b) {
        const wipermask::float2 q(at.x - g.pivot[b][0], at.y - g.pivot[b][1]);
        const wipermask::float2 r = wipermask::WiperBladeMask(q, g.length, g.rubberStart, g.angle0, g.angle1);
        m.pass[b] = r.x;
        m.area[b] = r.y > 0.5f;
    }
    return m;
}

bool glassWiped(const GlassWiperMask& m, int blade, float lo, float hi) { return m.area[blade] && lo < m.pass[blade] && m.pass[blade] < hi; }

// ------------------------------------------------------------------ the drop pattern

namespace {

// how far beyond the rim (as a share of it) the dome reaches: where (1 - (s / s0)^2)^power, one half at s = 1, ends
double patternDomeEnd(const GlassRainParams& p) { return 1.0 / std::sqrt(1.0 - std::pow(0.5, 1.0 / p.patternDomePower)); }

// the id of the drop at the share u (0..1) of all drops in the order of their ids: the shares per tenth
// (patternIdShares), evenly within a tenth
float patternId(const GlassRainParams& p, double u) {
    double total = 0;
    for (const float share : p.patternIdShares) total += std::max(share, 0.0f);
    if (!(total > 0)) return (float)u;
    double want = u * total;
    for (int i = 0; i < 10; ++i) {
        const double share = std::max(p.patternIdShares[i], 0.0f);
        if (want < share || i == 9) return std::max(p.patternIdMin, (float)((i + (share > 0 ? std::min(want / share, 1.0) : 0.0)) * 0.1));
        want -= share;
    }
    return 1;
}

}  // namespace

float glassPatternRim(const GlassPattern::Drop& d, float angle) {
    // an oval of the circle's area (half axes r x sqrt(axis) and r / sqrt(axis)), its rim made uneven
    const float along = std::sqrt(d.axis), c = std::cos(angle - d.turn), s = std::sin(angle - d.turn);
    return d.r / std::sqrt(c * c / (along * along) + s * s * (along * along)) * (1 + d.bean * std::cos(3 * (angle - d.beanAt)));
}

float glassPatternHeight(const GlassRainParams& p, float dist, float rim) {
    const double s = dist / (rim * patternDomeEnd(p));
    return s < 1 ? (float)std::pow(1 - s * s, (double)p.patternDomePower) : 0.0f;
}

GlassPattern makeGlassPattern(const GlassRainParams& p) {
    GlassPattern out;
    const int S = p.patternSize;
    if (S <= 0 || p.patternDrops <= 0 || !(p.patternDiameterMin > 0) || !(p.patternDiameterMax >= p.patternDiameterMin) || !(p.patternAxisMin >= 1) ||
        !(p.patternAxisRange >= 0) || !(p.patternBeanMax >= 0 && p.patternBeanMax < 1) || !(p.patternDomePower > 0) || !(p.patternIdScaleMin >= 1) ||
        !(p.patternIdScaleMax >= p.patternIdScaleMin) || p.patternCandidates <= 0)
        return out;
    out.size = S;
    GlassRng rng(p.patternSeed);
    auto u01 = [&rng]() { return (rng.next() >> 8) * (1.0 / 16777216.0); };  // [0, 1)
    auto wrapped = [S](double d) {
        d = std::fabs(d);
        return std::min(d, S - d);
    };
    // drop by drop: its size and shape, then its place - of patternCandidates random places the one farthest
    // from the drops before it (how far: beyond the distance the two must keep, which is the spacing or what
    // keeps their red blobs, domes' skirts included, (double)p.patternGap texels apart). A drop for which no place is
    // free in patternRounds rounds is left out.
    const double domeEnd = patternDomeEnd(p);
    auto reach = [domeEnd](const GlassPattern::Drop& d) { return d.r * std::sqrt(d.axis) * (1 + d.bean) * domeEnd; };
    for (int i = 0; i < p.patternDrops; ++i) {
        GlassPattern::Drop d{};
        d.r = 0.5f * (float)(p.patternDiameterMin + u01() * (p.patternDiameterMax - p.patternDiameterMin));
        const double u = u01();
        d.axis = (float)(p.patternAxisMin + p.patternAxisRange * u * u), d.turn = (float)(u01() * kPi);
        d.bean = (float)(u01() * p.patternBeanMax), d.beanAt = (float)(u01() * 2 * kPi);
        d.idScale = (float)(p.patternIdScaleMin + u01() * (p.patternIdScaleMax - p.patternIdScaleMin));
        double best = -1, bestX = 0, bestY = 0;
        for (int round = 0; round < p.patternRounds && best < 0; ++round)
            for (int k = 0; k < p.patternCandidates; ++k) {
                const double x = u01() * S, y = u01() * S;
                double clear = std::numeric_limits<double>::infinity();
                for (const GlassPattern::Drop& e : out.list) {
                    const double dx = wrapped(x - e.x), dy = wrapped(y - e.y);
                    clear = std::min(clear, std::sqrt(dx * dx + dy * dy) - std::max((double)p.patternSpacingMin, reach(d) + reach(e) + (double)p.patternGap));
                }
                if (clear >= 0 && clear > best) best = clear, bestX = x, bestY = y;
            }
        if (best < 0) continue;
        d.x = (float)bestX, d.y = (float)bestY;
        out.list.push_back(d);
    }
    const int n = (int)out.list.size();
    out.drops = n;
    // the ids: in random order
    std::vector<int> order(n);
    for (int i = 0; i < n; ++i) order[i] = i;
    for (int i = n - 1; i > 0; --i) std::swap(order[i], order[(int)(u01() * (i + 1))]);
    for (int i = 0; i < n; ++i) out.list[i].id = patternId(p, (order[i] + 0.5) / n);
    // the texels. Where id blobs overlap, a texel takes the id of the drop whose red blob's rim it is nearest
    // to (beyond: how far outside that rim it lies along the line from the centre, negative inside): with the
    // gap kept above, every texel of a red blob and the texels next to it have its drop's id.
    out.rgba.assign((size_t)S * S * 4, 0);
    for (size_t i = 3; i < out.rgba.size(); i += 4) out.rgba[i] = 255;
    std::vector<float> beyond((size_t)S * S, std::numeric_limits<float>::infinity());
    for (const GlassPattern::Drop& d : out.list) {
        const float far = d.r * std::sqrt(d.axis) * (1 + d.bean) * d.idScale;
        const int x0 = (int)std::floor(d.x - far), x1 = (int)std::ceil(d.x + far);
        const int y0 = (int)std::floor(d.y - far), y1 = (int)std::ceil(d.y + far);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float dx = x + 0.5f - d.x, dy = y + 0.5f - d.y, dist = std::sqrt(dx * dx + dy * dy);
                const float rim = glassPatternRim(d, std::atan2(dy, dx));
                if (dist >= rim * d.idScale) continue;
                const size_t at = (size_t)((y % S + S) % S) * S + (size_t)((x % S + S) % S);
                if (dist - rim >= beyond[at]) continue;
                beyond[at] = dist - rim;
                uint8_t* t = &out.rgba[at * 4];
                t[0] = (uint8_t)std::lround(255.0f * glassPatternHeight(p, dist, rim));
                t[2] = (uint8_t)std::lround(255.0f * d.id);
            }
    }
    size_t inside = 0;
    for (size_t i = 0; i < out.rgba.size(); i += 4) inside += out.rgba[i] >= 128;
    out.cover = (float)inside / ((float)S * S);
    return out;
}

// ------------------------------------------------------------------ a running drop's strip

void glassStrip(double x0, double y0, double x1, double y1, float size, int unit, int w, int h, std::vector<GlassStripVertex>& out) {
    // the direction taken, in units; straight down when it hardly moved
    double dx = x1 - x0, dy = y1 - y0;
    const double len2 = dx * dx + dy * dy;
    if (len2 > kTinySquared) {
        const double inv = 1.0 / std::sqrt(len2);
        dx *= inv, dy *= inv;
    } else {
        dx = 0, dy = 1;
    }
    // in texels of the map (a unit is `unit` texels on both axes): half the width across (hx, hy) and along (tx, ty);
    // each vertex handed over in the map's shares (its texels over the map's)
    const double half = 0.5 * size;
    const double hx = unit * half * dy, hy = -unit * half * dx, tx = unit * half * dx, ty = unit * half * dy;
    const double ox = x0 * unit, oy = y0 * unit, nx = x1 * unit, ny = y1 * unit;
    auto put = [&](double px, double py, float u, float v) { out.push_back({(float)(px / w), (float)(py / h), u, v}); };
    auto quad = [&](double ax, double ay, float av, double bx, double by, float bv) {
        // from the line a (both sides of it) to the line b
        put(ax + hx, ay + hy, 0, av), put(ax - hx, ay - hy, 1, av), put(bx + hx, by + hy, 0, bv);
        put(bx + hx, by + hy, 0, bv), put(ax - hx, ay - hy, 1, av), put(bx - hx, by - hy, 1, bv);
    };
    quad(ox - tx, oy - ty, 0.0f, ox, oy, 0.5f);  // the cap behind where it was
    quad(ox, oy, 0.5f, nx, ny, 0.5f);            // the body: the profile's middle row all along
    quad(nx, ny, 0.5f, nx + tx, ny + ty, 1.0f);  // the cap ahead of where it is
}

float glassStripValue(const GlassRainParams& p, float u, float v) {
    const float x = 2 * u - 1, y = 2 * v - 1;
    return wipermask::GlassStripProfile(std::sqrt(x * x + y * y), p.stripDotInner, p.stripDotOuter);
}

float glassDropKept(const GlassRainParams& p, float id, float start, float end) { return wipermask::GlassDropKept(id, start, end, p.dropKeepSharp); }

const float kGlassDryTexel[4] = {wipermask::kGlassDryHeight, wipermask::kGlassFlatNormal, wipermask::kGlassFlatNormal, wipermask::kGlassMapAlpha};

float glassBladeReach(const GlassRainParams& p, float length) {
    return wipermask::GlassBladeReach(p.bladeHubRadius * length, p.bladeArmWidth * length, p.bladeRubberWidth * length, p.bladeSmearMax);
}

float glassSrgbOfLinear(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f; }

std::vector<std::vector<uint8_t>> glassBoxLevels(const std::vector<uint8_t>& top, int size) {
    std::vector<std::vector<uint8_t>> levels;
    const std::vector<uint8_t>* up = &top;
    for (int s = size / 2; s > 0; s /= 2) {
        std::vector<uint8_t> level((size_t)s * s * 4);
        for (int y = 0; y < s; ++y)
            for (int x = 0; x < s; ++x)
                for (int c = 0; c < 4; ++c) {
                    const size_t a = ((size_t)(2 * y) * (2 * s) + 2 * x) * 4 + c, b = a + (size_t)(2 * s) * 4;
                    level[((size_t)y * s + x) * 4 + c] = (uint8_t)(((*up)[a] + (*up)[a + 4] + (*up)[b] + (*up)[b + 4] + 2) / 4);
                }
        levels.push_back(std::move(level));
        up = &levels.back();
    }
    return levels;
}

GlassDot makeGlassDot(const GlassRainParams& p) {
    GlassDot d;
    d.size = std::max(p.stripDotSize, 1);
    // the levels in linear light, each the mean of 2 x 2 of the one before; kept as 8 bits of display gamma
    d.displayGamma = true;
    std::vector<float> light((size_t)d.size * d.size);
    for (int y = 0; y < d.size; ++y)
        for (int x = 0; x < d.size; ++x) light[(size_t)y * d.size + x] = glassStripValue(p, (x + 0.5f) / d.size, (y + 0.5f) / d.size);
    for (int s = d.size; s > 0; s /= 2) {
        std::vector<uint8_t> level((size_t)s * s * 4);
        for (size_t i = 0; i < (size_t)s * s; ++i) {
            const uint8_t v = (uint8_t)std::lround(std::min(std::max(glassSrgbOfLinear(light[i]), 0.0f), 1.0f) * 255.0f);
            level[i * 4] = level[i * 4 + 1] = level[i * 4 + 2] = v, level[i * 4 + 3] = 255;
        }
        d.levels.push_back(std::move(level));
        const int h = s / 2;
        std::vector<float> next((size_t)h * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < h; ++x) {
                const size_t a = (size_t)(2 * y) * s + 2 * x;
                next[(size_t)y * h + x] = 0.25f * (light[a] + light[a + 1] + light[a + s] + light[a + s + 1]);
            }
        light = std::move(next);
    }
    return d;
}

// ------------------------------------------------------------------ the update

GlassRain::GlassRain(const GlassRainParams& p, uint64_t seed) : p_(p) {
    texels_[0] = texels_[1] = p.unitTexels;
    // (the most a map may hold: maxDynamicDrops per unit area on the largest map, mapTexelsMost on both axes)
    const double most = (double)glassMapTexelsMost(p) / (double)p.unitTexels;
    const size_t drops = (size_t)std::ceil((double)std::max(p.maxDynamicDrops, 0) * most * most);
    drops_.reserve(drops + 1);
    out_.strips.reserve(drops * kGlassStripVertices);
    clear(seed);
}

void GlassRain::clear(uint64_t seed) {
    rng_.reseed(seed);
    drops_.clear();
    spawnDue_ = 0;
    haveLast_ = false;
    last_ = 0;
    sleepTimer_ = 0;
    asleep_ = false;
    dropTime_ = 0;
    havePrevWiper_ = false;
    prevWiper_ = 0;
}

namespace {
bool usableWiper(const GlassTickIn& in) {
    const GlassWiperGeo& g = in.geo;
    if (!in.wiper || g.blades <= 0) return false;
    const GlassMapPlace& m = g.map;
    bool ok = std::isfinite(in.wiperPos) && std::isfinite(m.width) && std::isfinite(m.wide) && std::isfinite(m.aspect) && std::isfinite(m.at[0]) &&
              std::isfinite(m.at[1]) && std::isfinite(g.length) && std::isfinite(g.rubberStart) && std::isfinite(g.angle0) && std::isfinite(g.angle1);
    for (int b = 0; b < kMaxBlades; ++b) ok = ok && std::isfinite(g.pivot[b][0]) && std::isfinite(g.pivot[b][1]);
    return ok && m.width > 0 && m.wide > 0 && m.aspect > 0 && g.length > 0 && g.angle0 != g.angle1;
}
}  // namespace

const GlassTickOut& GlassRain::tick(const GlassTickIn& in) {
    out_.updated = out_.fellAsleep = out_.newGlass = out_.stamp = out_.wipe = false;
    out_.dt = out_.dropStart = out_.dropEnd = out_.dropRandom = out_.dry = out_.wipeFrom = out_.wipeTo = 0;
    out_.spawned = out_.pushed = out_.pushedOff = out_.expired = out_.leftArea = 0;
    out_.strips.clear();
    if (!std::isfinite(in.now) || !std::isfinite(in.intensity) || !std::isfinite(in.speedMs)) return out_;
    // the glass the drops live on: the map's texels. Another one (the map made anew for another range or screen) in
    // any tick, also one that makes no update: the drops were on the old glass - they are gone, the map is dry, and
    // our own wiper's last position was on the old glass too (the next update wipes from where the blade is then).
    // (A map of no texels - no place made yet - or of more than the most there can be is no input.)
    const int* texels = in.geo.map.texels;
    const int most = glassMapTexelsMost(p_);
    if (!(texels[0] > 0 && texels[1] > 0 && texels[0] <= most && texels[1] <= most)) return out_;
    if (texels[0] != texels_[0] || texels[1] != texels_[1]) {
        texels_[0] = texels[0], texels_[1] = texels[1];
        drops_.clear();
        spawnDue_ = 0;
        havePrevWiper_ = false;
        out_.newGlass = true;
    }
    // rain wakes the glass in the tick that brings it - also one that makes no update (the limiter, a clock
    // that stands): whoever follows fellAsleep is awake from the same frame on as this
    const bool rain = in.intensity > p_.sleepIntensity;
    if (rain) asleep_ = false;

    // the limiter: the first tick only sets the time; then an update once 1 / maxFps has passed, with the
    // time since the last one, at most two such intervals (a clock set back starts it anew)
    if (!haveLast_ || in.now < last_) {
        haveLast_ = true;
        last_ = in.now;
        return out_;
    }
    const double since = in.now - last_;
    if (since < 1.0 / p_.maxFps) return out_;
    const float dt = (float)std::min(since, 2.0 / p_.maxFps);
    last_ = in.now;

    // no rain: the timer runs down, and at its end the glass sleeps (the update goes on until then: the
    // water dries); rain sets the timer
    if (!rain) {
        sleepTimer_ -= dt;
        if (sleepTimer_ <= 0) {
            sleepTimer_ = 0;
            out_.fellAsleep = !asleep_;
            asleep_ = true;
            // (asleep, the water does not follow the blade: the update that wakes it wipes nothing across the sleep)
            havePrevWiper_ = false;
            return out_;
        }
    } else {
        sleepTimer_ = p_.drySleepFactor / p_.drySpeed;
    }
    out_.updated = true;
    out_.dt = dt;

    // new still drops: the pattern's ids between the last "drop time" and the new one. The time is
    // folded back below 1 only by an update that stamps, and the band is handed over as it is - where it
    // reaches past 1 (or, after many updates too small to stamp, starts there) it holds no id
    const float before = dropTime_;
    const float advance = dt * p_.dropsSpeed * in.intensity;
    dropTime_ += advance;
    if (advance > p_.dropGate) {
        out_.stamp = true;
        out_.dropStart = before;
        out_.dropEnd = dropTime_;
        out_.dropRandom = rng_.unit();
        dropTime_ = std::fmod(dropTime_, 1.0f);
    }

    // the wiper: the band between its position at the last update and now
    if (usableWiper(in)) {
        const float cur = in.wiperPos;
        const float prev = havePrevWiper_ && !in.wiperAnew ? prevWiper_ : cur;
        out_.wipe = true;
        out_.wipeFrom = prev;
        out_.wipeTo = cur;
        out_.pushed = pushDrops(in.geo, prev, cur, out_.pushedOff);
        prevWiper_ = cur;
        havePrevWiper_ = true;
    } else {
        havePrevWiper_ = false;
    }
    // the vehicle's drawn wiper: the stamps not pushed with yet (each stamp pushes once, in the update that first
    // has it - the renderer moves stampsNew on after every update)
    if (in.stamps && in.motion && in.starts && in.partImages && in.stampsNew < in.stamps->size()) {
        int lost = 0;
        out_.pushed += pushDropsStamped(*in.stamps, *in.motion, *in.starts, *in.partImages, in.stampsNew, lost);
        out_.pushedOff += lost;
    }

    // the running drops, in their order: (the wiper's push, above,) the new ones, all moved and their strips
    // drawn, then the ended ones taken out - so a drop that leaves the map still draws its last strip, and one the
    // push moved draws from its new place in the next update. New ones: one try an update per unit area - the
    // glass's area is owed every update and each whole one owed is a try (one an update on a map of one unit)
    if (p_.maxDynamicDrops != 0) {
        spawnDue_ += extent(0) * extent(1);
        for (; spawnDue_ >= 1; spawnDue_ -= 1) out_.spawned += spawnDrop(in.intensity) ? 1 : 0;
        moveDrops(dt, in.speedMs, out_.strips);
        removeDrops(out_.expired, out_.leftArea);
        out_.expired -= out_.pushedOff;  // (a drop the push found no place for ended by the wiper, not by its life)
    }
    out_.dry = dt * p_.drySpeed;
    return out_;
}

template <class Free> bool GlassRain::placePushed(GlassDrop& d, Free free) {
    // random directions, further out with every try (the step a length in units)
    const float step = p_.pushStep / (float)p_.wiperMaskWidth;
    for (int i = 0; i < p_.pushTries; ++i) {
        const double r1 = rng_.twoUnits() - 1.0f;
        const double r2 = rng_.twoUnits() - 1.0f;
        const double len2 = r1 * r1 + r2 * r2;
        double dx = 0, dy = 0;
        if (len2 > kTinySquared) {
            const double inv = 1.0 / std::sqrt(len2);
            dx = r2 * inv, dy = r1 * inv;
        }
        const double radius = (float)i * step;
        const double cx = d.x + radius * dx, cy = d.y + radius * dy;
        if (free(cx, cy)) {
            d.x = cx, d.y = cy;
            return true;
        }
    }
    // no place: the drop ends (its life 0: removeDrops takes it)
    d.life = 0;
    return false;
}

int GlassRain::pushDrops(const GlassWiperGeo& g, float prev, float cur, int& lost) {
    const float lo = std::min(prev, cur), hi = std::max(prev, cur);
    const bool down = cur <= prev;  // towards lower positions (or standing): ahead of the blade is below lo, else above hi
    // the mask is in the shares of g's map: a drop's units over that map's extent
    const double ex = glassExtent(g.map, p_, 0), ey = glassExtent(g.map, p_, 1);
    int moved = 0;
    for (GlassDrop& d : drops_) {
        // wiped where it is or where it was before its last move, by which blade
        const GlassWiperMask at = glassWiperMask(g, d.x / ex, d.y / ey), was = glassWiperMask(g, d.px / ex, d.py / ey);
        bool by[kMaxBlades];
        for (int b = 0; b < kMaxBlades; ++b) by[b] = glassWiped(at, b, lo, hi) || glassWiped(was, b, lo, hi);
        if (!by[0] && !by[1]) continue;
        // a place near it that the blade which wiped it has not reached yet (or does not reach at all)
        const bool placed = placePushed(d, [&](double cx, double cy) {
            const GlassWiperMask m = glassWiperMask(g, cx / ex, cy / ey);
            for (int b = 0; b < kMaxBlades; ++b)
                if (by[b] && (!m.area[b] || (down ? m.pass[b] < lo : m.pass[b] > hi))) return true;
            return false;
        });
        placed ? ++moved : ++lost;
    }
    return moved;
}

// The vehicle wiper's parts (glasswipe.h), for pushDropsStamped: their images, a stamp's motion and lead, a block-compressed texture's alpha.
GlassPartImage glassPartImage(const GlassPartAlpha& a) {
    GlassPartImage im;
    if (a.width == 0 || a.height == 0 || a.alpha.size() < (size_t)a.width * a.height) return im;
    glassOpaqueMips(a.alpha.data(), a.width, a.height, im.mips);
    // the opaque texels' squares as the rule takes them (glasswipe.h: a level-0 texel opaque over its whole
    // square): per row the outer corners of its first and last opaque texel, then their convex hull (Andrew's
    // monotone chain) - the hull of the opaque area, since every opaque square lies between those two of its row
    std::vector<std::pair<double, double>> pts;
    for (uint32_t y = 0; y < a.height; ++y) {
        const uint8_t* row = a.alpha.data() + (size_t)y * a.width;
        uint32_t x0 = a.width, x1 = 0;
        for (uint32_t x = 0; x < a.width; ++x)
            if (row[x] >= kGlassOpaqueAlpha) x0 = std::min(x0, x), x1 = x;
        if (x0 == a.width) continue;
        for (double yy : {(double)y, y + 1.0}) pts.push_back({(double)x0, yy}), pts.push_back({x1 + 1.0, yy});
    }
    if (pts.empty()) return im;
    std::sort(pts.begin(), pts.end());
    pts.erase(std::unique(pts.begin(), pts.end()), pts.end());
    auto turn = [](const std::pair<double, double>& o, const std::pair<double, double>& p, const std::pair<double, double>& q) {
        return (p.first - o.first) * (q.second - o.second) - (p.second - o.second) * (q.first - o.first);
    };
    std::vector<std::pair<double, double>> hull(2 * pts.size());
    size_t k = 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        while (k >= 2 && turn(hull[k - 2], hull[k - 1], pts[i]) <= 0) --k;
        hull[k++] = pts[i];
    }
    for (size_t i = pts.size() - 1, lower = k + 1; i-- > 0;) {
        while (k >= lower && turn(hull[k - 2], hull[k - 1], pts[i]) <= 0) --k;
        hull[k++] = pts[i];
    }
    hull.resize(k > 1 ? k - 1 : k);  // (the last point is the first again)
    for (const auto& p : hull) im.hullU.push_back(p.first / a.width), im.hullV.push_back(p.second / a.height);
    return im;
}

namespace {
// The triangle 0-1-2 (t = 0) or 0-2-3 (t = 1) of a stamp: its corners' numbers.
void stampTriangle(int t, int k[3]) { k[0] = 0, k[1] = 1 + t, k[2] = 2 + t; }
}  // namespace

void glassStampVelocity(const GlassWipeStamp& s, const GlassStampMotion& m, double u, double v, int mapW, int mapH, double& vx, double& vy) {
    vx = vy = 0;
    // the triangle on the point's side of the diagonal 0-2 (the card's split of the quad), its weights there
    const double px = u * mapW, py = v * mapH;
    double X[4], Y[4];
    for (int k = 0; k < 4; ++k) X[k] = (double)s.x[k] * mapW, Y[k] = (double)s.y[k] * mapH;
    const double side = (X[2] - X[0]) * (py - Y[0]) - (Y[2] - Y[0]) * (px - X[0]);
    const double side1 = (X[2] - X[0]) * (Y[1] - Y[0]) - (Y[2] - Y[0]) * (X[1] - X[0]);
    int k[3];
    stampTriangle(side * side1 >= 0 ? 0 : 1, k);
    const double bx = X[k[1]] - X[k[0]], by = Y[k[1]] - Y[k[0]], cx = X[k[2]] - X[k[0]], cy = Y[k[2]] - Y[k[0]];
    const double den = bx * cy - by * cx;
    if (!(std::fabs(den) > 0)) return;  // (a triangle of no area: nothing of the stamp is there)
    const double qx = px - X[k[0]], qy = py - Y[k[0]];
    const double l1 = (qx * cy - qy * cx) / den, l2 = (bx * qy - by * qx) / den, l0 = 1 - l1 - l2;
    vx = l0 * m.dx[k[0]] + l1 * m.dx[k[1]] + l2 * m.dx[k[2]];
    vy = l0 * m.dy[k[0]] + l1 * m.dy[k[1]] + l2 * m.dy[k[2]];
}

bool glassStampLead(const GlassWipeStamp& s, const GlassPartImage& image, double nx, double ny, int mapW, int mapH, double& lead) {
    bool any = false;
    lead = -std::numeric_limits<double>::infinity();  // (the identity of max: no point of it yet)
    for (int t = 0; t < 2; ++t) {
        int k[3];
        stampTriangle(t, k);
        // the triangle in texture coordinates, turned counter-clockwise
        double tu[3], tv[3];
        for (int i = 0; i < 3; ++i) tu[i] = s.u[k[i]], tv[i] = s.v[k[i]];
        const double signedArea = (tu[1] - tu[0]) * (tv[2] - tv[0]) - (tv[1] - tv[0]) * (tu[2] - tu[0]);
        if (!(std::fabs(signedArea) > 0)) continue;
        if (signedArea < 0) std::swap(tu[1], tu[2]), std::swap(tv[1], tv[2]), std::swap(k[1], k[2]);
        const double area = std::fabs(signedArea);
        // the hull cut to it (Sutherland-Hodgman: a convex polygon cut by the triangle's three edges)
        std::vector<double> pu = image.hullU, pv = image.hullV;
        for (int e = 0; e < 3 && !pu.empty(); ++e) {
            const double au = tu[e], av = tv[e], eu = tu[(e + 1) % 3] - au, ev = tv[(e + 1) % 3] - av;
            auto in = [&](double u, double v) { return eu * (v - av) - ev * (u - au); };  // >= 0: inside
            std::vector<double> ou, ov;
            for (size_t i = 0; i < pu.size(); ++i) {
                const size_t j = (i + 1) % pu.size();
                const double di = in(pu[i], pv[i]), dj = in(pu[j], pv[j]);
                if (di >= 0) ou.push_back(pu[i]), ov.push_back(pv[i]);
                if ((di >= 0) != (dj >= 0)) {
                    const double f = di / (di - dj);
                    ou.push_back(pu[i] + f * (pu[j] - pu[i])), ov.push_back(pv[i] + f * (pv[j] - pv[i]));
                }
            }
            pu.swap(ou), pv.swap(ov);
        }
        // each point to the map: its weights in the triangle of texture coordinates are those of the part's own
        // plane (texture coordinates are linear there), and the map is an affine image of the panel's plane
        // (glassparts.h), so the point lands at the corners' places so weighted
        for (size_t i = 0; i < pu.size(); ++i) {
            const double qu = pu[i] - tu[0], qv = pv[i] - tv[0];
            const double bu = tu[1] - tu[0], bv = tv[1] - tv[0], cu = tu[2] - tu[0], cv = tv[2] - tv[0];
            const double l1 = (qu * cv - qv * cu) / area, l2 = (bu * qv - bv * qu) / area;
            const double l[3] = {1 - l1 - l2, l1, l2};
            double x = 0, y = 0;
            for (int j = 0; j < 3; ++j) x += l[j] * s.x[k[j]] * mapW, y += l[j] * s.y[k[j]] * mapH;
            lead = std::max(lead, x * nx + y * ny);
            any = true;
        }
    }
    return any;
}

void glassBlockAlpha(GlassBlocks kind, const uint8_t* bits, ptrdiff_t pitch, uint32_t width, uint32_t height, GlassPartAlpha& out) {
    out.width = width, out.height = height;
    out.alpha.assign((size_t)width * height, 0);
    const size_t blockBytes = kind == GlassBlocks::BC1 ? 8 : 16;
    for (uint32_t by = 0; by < height / 4; ++by) {
        const uint8_t* row = bits + (ptrdiff_t)by * pitch;
        for (uint32_t bx = 0; bx < width / 4; ++bx) {
            const uint8_t* b = row + bx * blockBytes;
            uint8_t a[16];
            if (kind == GlassBlocks::BC1) {
                const unsigned c0 = b[0] | (unsigned)b[1] << 8, c1 = b[2] | (unsigned)b[3] << 8;
                const uint32_t idx = b[4] | (uint32_t)b[5] << 8 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 24;
                for (int k = 0; k < 16; ++k) a[k] = c0 <= c1 && ((idx >> (2 * k)) & 3) == 3 ? 0 : 255;
            } else if (kind == GlassBlocks::BC2) {
                for (int k = 0; k < 16; ++k) a[k] = (uint8_t)(((b[k / 2] >> (4 * (k & 1))) & 15) * 17);
            } else {
                const int a0 = b[0], a1 = b[1];
                int pal[8] = {a0, a1};
                if (a0 > a1) {
                    for (int i = 2; i < 8; ++i) pal[i] = ((8 - i) * a0 + (i - 1) * a1 + 3) / 7;
                } else {
                    for (int i = 2; i < 6; ++i) pal[i] = ((6 - i) * a0 + (i - 1) * a1 + 2) / 5;
                    pal[6] = 0, pal[7] = 255;
                }
                uint64_t idx = 0;
                for (int i = 0; i < 6; ++i) idx |= (uint64_t)b[2 + i] << (8 * i);
                for (int k = 0; k < 16; ++k) a[k] = (uint8_t)pal[(idx >> (3 * k)) & 7];
            }
            for (int k = 0; k < 16; ++k) out.alpha[(size_t)(by * 4 + k / 4) * width + bx * 4 + (k & 3)] = a[k];
        }
    }
}

int GlassRain::pushDropsStamped(const std::vector<GlassWipeStamp>& stamps, const std::vector<GlassStampMotion>& motion,
                                const std::vector<GlassPartStart>& starts, const std::vector<GlassPartImage>& images, size_t from, int& lost) {
    // the map's texels; the stamps are in its shares, the drops in units (a share is units over the extent)
    const int mw = texels_[0], mh = texels_[1];
    const double ex = extent(0), ey = extent(1);
    // the stamps' boxes (texels), so that most points are passed over at once - the corners in float, as the rule
    // has them (glassStampWipesTexel: GlassWipeTouches' box), so that the box passes over no texel the rule wipes (in
    // double a corner on a texel's edge, 0.1f x 2560 = 256 in float, could lie past it and drop the texel the edge touches)
    struct Box {
        double x0, y0, x1, y1;
    };
    auto boxOf = [&](const GlassWipeStamp& s) {
        const float fw = (float)mw, fh = (float)mh;
        Box b{s.x[0] * fw, s.y[0] * fh, s.x[0] * fw, s.y[0] * fh};
        for (int k = 1; k < 4; ++k) {
            b.x0 = std::min(b.x0, (double)(s.x[k] * fw)), b.x1 = std::max(b.x1, (double)(s.x[k] * fw));
            b.y0 = std::min(b.y0, (double)(s.y[k] * fh)), b.y1 = std::max(b.y1, (double)(s.y[k] * fh));
        }
        return b;
    };
    std::vector<Box> boxes(stamps.size()), startBoxes(starts.size());
    for (size_t i = 0; i < stamps.size(); ++i) boxes[i] = boxOf(stamps[i]);
    for (size_t i = 0; i < starts.size(); ++i) startBoxes[i] = boxOf(starts[i].pose);
    // whether a stamp wipes the map texel the point (u, v) lies in - the one rule of the GPU half (glasswipe.h)
    auto wipes = [&](const GlassWipeStamp& s, const Box& b, double u, double v) {
        const double x = std::floor(u * mw), y = std::floor(v * mh);
        if (x + 1 < b.x0 || x > b.x1 || y + 1 < b.y0 || y > b.y1) return false;  // (the texel's square off the quad's box)
        return s.texture < images.size() && glassStampWipesTexel(s, images[s.texture].mips, (int)x, (int)y, mw, mh);
    };
    // any stamp the map will take (a place for a pushed drop must be free of them all)
    auto wiped = [&](double u, double v) {
        for (size_t i = 0; i < stamps.size(); ++i)
            if (wipes(stamps[i], boxes[i], u, v)) return true;
        return false;
    };
    // the first new stamp (in the order they were made: frame by frame, part by part) that crossed the point: it
    // wipes it, and its part's pose at the update's start does not (-1: none)
    auto crossedBy = [&](double u, double v) -> int {
        for (size_t i = from; i < stamps.size() && i < motion.size(); ++i) {
            if (!wipes(stamps[i], boxes[i], u, v)) continue;
            bool under = false;
            for (size_t j = 0; j < starts.size() && !under; ++j)
                under = starts[j].part == motion[i].part && wipes(starts[j].pose, startBoxes[j], u, v);
            if (!under) return (int)i;
        }
        return -1;
    };
    // A motion at the drop below the resolution of a stamp's place as the card gets it (a share of the map as a
    // float: steps of 2^-24 of the map at most) is no motion the card can show: no direction to be ahead in.
    const double still = std::ldexp(1.0, -std::numeric_limits<float>::digits) * std::max(mw, mh);
    int moved = 0;
    for (GlassDrop& d : drops_) {
        double cu = d.x / ex, cv = d.y / ey;
        int by = crossedBy(cu, cv);
        if (by < 0) cu = d.px / ex, cv = d.py / ey, by = crossedBy(cu, cv);
        if (by < 0) continue;
        // Ahead of the part that crossed it, as pushDrops' place is one the blade has not passed yet: with n the
        // direction the part moved at the drop (the rigid motion's velocity there at the stamp that crossed it,
        // glassStampVelocity), a place p is ahead when it lies beyond the farthest point of that stamp's opaque
        // extent along n (glassStampLead) - p.n > lead. Measured from the first stamp that crossed the drop and free
        // of every stamp, the place lies beyond where the part got to in this update. A drop crossed by two parts
        // moving opposite ways in one update goes ahead of the first in that order (and free of the other's
        // stamps), or is lost. Where the part did not move (at its pivot), or the stamp draws nothing of its
        // opaque extent, there is no ahead: the drop is lost.
        const GlassWipeStamp& s = stamps[(size_t)by];
        double vx = 0, vy = 0, lead = 0;
        glassStampVelocity(s, motion[(size_t)by], cu, cv, mw, mh, vx, vy);
        const double speed = std::hypot(vx, vy);
        const double nx = speed > still ? vx / speed : 0, ny = speed > still ? vy / speed : 0;
        const bool hasAhead = speed > still && s.texture < images.size() && glassStampLead(s, images[s.texture], nx, ny, mw, mh, lead);
        bool placed = false;
        if (hasAhead)
            placed = placePushed(d, [&](double gx, double gy) {
                const double px = gx / ex, py = gy / ey;  // (units to shares)
                return px * mw * nx + py * mh * ny > lead && !wiped(px, py);
            });
        else d.life = 0;  // (as placePushed's drop that found no place)
        placed ? ++moved : ++lost;
    }
    return moved;
}

bool GlassRain::spawnDrop(float intensity) {
    // (the limit is per unit area: x the glass's area in units)
    const double ex = extent(0), ey = extent(1);
    if (!((float)drops_.size() < (float)p_.maxDynamicDrops * intensity * (float)(ex * ey))) return false;
    const float rv = rng_.unit(), ru = rng_.unit(), rs = rng_.unit(), rl = rng_.unit();
    GlassDrop d;
    // the area in shares of the map, taken to units
    d.x = d.px = ((double)ru * ((double)p_.dropAreaMaxU - p_.dropAreaMinU) + p_.dropAreaMinU) * ex;
    d.y = d.py = ((double)rv * ((double)p_.dropAreaMaxV - p_.dropAreaMinV) + p_.dropAreaMinV) * ey;
    d.speed = rs * (p_.dynamicDropSpeedMax - p_.dynamicDropSpeedMin) + p_.dynamicDropSpeedMin;
    d.life = rl * (p_.dynamicDropLifetimeMax - p_.dynamicDropLifetimeMin) + p_.dynamicDropLifetimeMin;
    drops_.push_back(d);
    return true;
}

void GlassRain::moveDrops(float dt, float speedMs, std::vector<GlassStripVertex>& strips) {
    // how much of the motion is the wind's: the vehicle's speed over the speed at which it is all
    const float f = speedMs / p_.maxVehicleSpeedMs;
    const double t = f > 0 ? std::min(f, 1.0f) : 0.0;
    // the force centre in units: its U a share of the glass's width, its V units (glasswater.h, forceCenterU)
    const double centreX = p_.forceCenterU * extent(0);
    for (GlassDrop& d : drops_) {
        d.life -= dt;
        if (!(d.life > 0)) continue;
        d.px = d.x, d.py = d.y;
        // away from the force centre
        double wx = d.x - centreX, wy = d.y - p_.forceCenterV;
        const double wl2 = wx * wx + wy * wy;
        if (wl2 > kTinySquared) {
            const double inv = 1.0 / std::sqrt(wl2);
            wx *= inv, wy *= inv;
        } else {
            wx = wy = 0;
        }
        const float ra = (float)rng_.rand15(), rb = (float)rng_.rand15(), rc = (float)rng_.rand15();
        // gravity: down the glass, a little to one side, at the drop's own speed
        double gx = rc * (2.0f * p_.gravitySway / 32767.0f) - p_.gravitySway;
        const double gl = 1.0 / std::sqrt(gx * gx + 1.0);
        gx *= gl * d.speed;
        const double gy = gl * d.speed;
        // the wind: away from the centre, a little off on each axis
        const double vx = (wx + (rb * (2.0f * p_.windSway / 32767.0f) - p_.windSway)) * p_.maxVehicleSpeedDropSpeed;
        const double vy = (wy + (ra * (2.0f * p_.windSway / 32767.0f) - p_.windSway)) * p_.maxVehicleSpeedDropSpeed;
        d.x += (double)dt * ((vx - gx) * t + gx);
        d.y += (double)dt * ((vy - gy) * t + gy);
        glassStrip(d.px, d.py, d.x, d.y, p_.dynamicDropSize, p_.unitTexels, texels_[0], texels_[1], strips);
    }
}

void GlassRain::removeDrops(int& expired, int& leftArea) {
    // the area in units (spawnDrop)
    const double ex = extent(0), ey = extent(1);
    const double x0 = p_.dropAreaMinU * ex, x1 = p_.dropAreaMaxU * ex, y0 = p_.dropAreaMinV * ey, y1 = p_.dropAreaMaxV * ey;
    size_t n = 0;
    for (const GlassDrop& d : drops_) {
        if (!(d.life > 0)) {
            ++expired;
        } else if (!(d.x >= x0 && d.x <= x1 && d.y >= y0 && d.y <= y1)) {
            ++leftArea;
        } else {
            drops_[n++] = d;
        }
    }
    drops_.resize(n);
}

}  // namespace bl
