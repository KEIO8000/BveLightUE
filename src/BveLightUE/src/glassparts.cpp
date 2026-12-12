// The water on the cab's glass in the panel's own space, the CPU half: see glassparts.h and docs/GLASS_RAIN_DESIGN.md
// 2.2, 2.5.
#include "glassparts.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace bl {

namespace {

// A float's rounding: a result off by at most this share of itself (round to nearest)
const double kFloatRound = std::ldexp(1.0, -std::numeric_limits<float>::digits);

// a 4 x 4 product in double of a float world matrix and a double view x projection (row vectors: world first)
void worldViewProj(const GlassDrawTransform& t, double M[16]) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            double s = 0;
            for (int k = 0; k < 4; ++k) s += (double)t.world[r * 4 + k] * t.viewProj[k * 4 + c];
            M[r * 4 + c] = s;
        }
}

// Where a draw puts clip (0, 0) on the screen - the viewport's middle and the renderer's half pixel
// (kGlassDrawShift); a point at clip c lands at (sx + width / 2 x c.x / c.w, sy - height / 2 x c.y / c.w).
void drawOrigin(const GlassDrawTransform& t, double& sx, double& sy) {
    sx = t.x0 + 0.5 * t.width + kGlassDrawShift, sy = t.y0 + 0.5 * t.height + kGlassDrawShift;
}

bool finite3(const GlassMat3& a) {
    for (const auto& row : a.m)
        for (double v : row)
            if (!std::isfinite(v)) return false;
    return true;
}

// The panel pixel the default view puts at the screen point (x, y) (glassDefaultPanelView has no turn).
void panelOfDefault(const GlassPanelPlace& p, double W, double H, double x, double y, double& X, double& Y) {
    const GlassMat3 d = glassDefaultPanelView(p, W, H);
    X = (x - d.m[0][2]) / d.m[0][0], Y = (y - d.m[1][2]) / d.m[1][1];
}

}  // namespace

// ------------------------------------------------------------------ the panel's place

GlassMat3 glassMat3Mul(const GlassMat3& a, const GlassMat3& b) {
    GlassMat3 o;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) o.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c];
    return o;
}

bool glassMat3Invert(const GlassMat3& a, GlassMat3& out) {
    const auto& m = a.m;
    const double c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1], c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2], c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
    const double det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
    if (!(det != 0) || !std::isfinite(det)) return false;
    const double k = 1 / det;
    out.m[0][0] = c00 * k, out.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * k, out.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * k;
    out.m[1][0] = c01 * k, out.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * k, out.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * k;
    out.m[2][0] = c02 * k, out.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * k, out.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * k;
    return finite3(out);
}

bool glassMat3Apply(const GlassMat3& m, double x, double y, double& ox, double& oy) {
    const double w = m.m[2][0] * x + m.m[2][1] * y + m.m[2][2];
    if (!(w > 0)) return false;
    ox = (m.m[0][0] * x + m.m[0][1] * y + m.m[0][2]) / w;
    oy = (m.m[1][0] * x + m.m[1][1] * y + m.m[1][2]) / w;
    return std::isfinite(ox) && std::isfinite(oy);
}

GlassMat3 glassDefaultPanelView(const GlassPanelPlace& p, double W, double H) {
    GlassMat3 v;
    const double k = W / p.resolution;
    v.m[0][0] = k, v.m[0][1] = 0, v.m[0][2] = 0.5 * W + kGlassDrawShift - k * p.center[0];
    v.m[1][0] = 0, v.m[1][1] = k, v.m[1][2] = 0.5 * H + kGlassDrawShift - k * p.center[1];
    return v;
}

GlassMapOnPanel glassMapOnPanel(const GlassPanelPlace& p, const GlassRainParams& P, double W, double H) {
    GlassMapOnPanel o;
    // a glass unit on the panel, both axes (square texels)
    const double unit = (double)P.glassWidthInPictures * p.resolution;
    const int most = glassMapTexelsMost(P);
    // (what the default view shows: the panel pixels at the screen's corners)
    panelOfDefault(p, W, H, 0, 0, o.shown[0][0], o.shown[1][0]);
    panelOfDefault(p, W, H, W, H, o.shown[0][1], o.shown[1][1]);
    for (int a = 0; a < 2; ++a) {
        o.fromView[a] = !p.ranged[a];
        o.lo[a] = p.ranged[a] ? p.lo[a] : o.shown[a][0];
        o.hi[a] = p.ranged[a] ? p.hi[a] : o.shown[a][1];
        const double s0 = o.shown[a][0], s1 = o.shown[a][1];
        // 0. the size: the map covers the hull of the range and what the default view shows (the view may reach past
        // the range: then too), and rangeMarginPx past it on both sides - the fewest whole texels whose length is not
        // short of that by 1e-3 panel pixel or more (the count is taken in the middle of that band: the unit's float
        // rounding, some 1e-5 texel, never adds a texel to a length of a whole number of them), one unit at least
        const double h0 = std::min(o.lo[a], s0), h1 = std::max(o.hi[a], s1);
        const double need = (h1 - h0) + 2 * (double)P.rangeMarginPx;
        const double texels = std::max(std::ceil((double)P.unitTexels * (need - 0.5e-3) / unit), (double)P.unitTexels);
        o.capped[a] = !(texels <= most);
        o.texels[a] = o.capped[a] ? most : (int)texels;
        o.extent[a] = unit * o.texels[a] / P.unitTexels;
        const double half = 0.5 * o.extent[a];
        if (!o.capped[a]) {
            // 1. not capped: centred on the hull - the range, the default view and both margins on the map
            o.centre[a] = 0.5 * (h0 + h1);
        } else {
            // 1. capped: Center, moved in as far as the range needs; 2. then the default view wholly on the map
            // where it fits, else the map centred on it
            o.centre[a] = o.extent[a] >= o.hi[a] - o.lo[a] ? 0.5 * (o.lo[a] + o.hi[a]) : std::min(std::max(p.center[a], o.lo[a] + half), o.hi[a] - half);
            o.centre[a] = o.extent[a] >= s1 - s0 ? std::min(std::max(o.centre[a], s1 - half), s0 + half) : 0.5 * (s0 + s1);
        }
    }
    return o;
}

GlassMapPlace glassMapPlace(const GlassPanelPlace& p, const GlassRainParams& P, float W, float H) {
    GlassMapPlace m;
    const GlassMapOnPanel o = glassMapOnPanel(p, P, W, H);
    m.texels[0] = o.texels[0], m.texels[1] = o.texels[1];
    // the map's width in pictures (a unit is glassWidthInPictures) and its aspect, from its texels
    m.width = W, m.wide = P.glassWidthInPictures * glassExtent(m, P, 0), m.aspect = (float)m.texels[0] / (float)m.texels[1];
    // the map's share at a panel pixel is (X - centre) / extent + 1/2 on each axis; here at the panel pixel the
    // default view puts at the picture's top middle
    double X, Y;
    panelOfDefault(p, W, H, 0.5 * W, 0, X, Y);
    m.at[0] = (float)(0.5 + (X - o.centre[0]) / o.extent[0]);
    m.at[1] = (float)(0.5 + (Y - o.centre[1]) / o.extent[1]);
    return m;
}

void glassPanelToMap(const GlassPanelPlace& p, const GlassMapPlace& m, double height, double out[2][3]) {
    double pic[2][3];
    glassMapOfPictureMatrix(m, pic);
    const GlassMat3 d = glassDefaultPanelView(p, m.width, height);
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 3; ++c) out[r][c] = pic[r][0] * d.m[0][c] + pic[r][1] * d.m[1][c] + pic[r][2] * d.m[2][c];
}

bool glassReferenceView(const GlassDrawTransform& t, double lx, double ly, GlassMat3& H) {
    // clip_j = (X - lx) M0j - (Y - ly) M1j + M3j: a row (M0j, -M1j, M3j - lx M0j + ly M1j) on (X, Y, 1); then where
    // the draw lands (drawOrigin): x w = sx c3 + width / 2 c0, y w = sy c3 - height / 2 c1, w = c3
    double M[16], sx, sy;
    worldViewProj(t, M);
    drawOrigin(t, sx, sy);
    double c[4][3];
    for (int j = 0; j < 4; ++j) c[j][0] = M[j], c[j][1] = -M[4 + j], c[j][2] = M[12 + j] - lx * M[j] + ly * M[4 + j];
    for (int k = 0; k < 3; ++k) {
        H.m[0][k] = sx * c[3][k] + 0.5 * t.width * c[0][k];
        H.m[1][k] = sy * c[3][k] - 0.5 * t.height * c[1][k];
        H.m[2][k] = c[3][k];
    }
    GlassMat3 inv;
    return finite3(H) && glassMat3Invert(H, inv);
}

namespace {
// The slack of one draw at the panel point (X, Y), screen pixels across and down (glassReferenceSlack). The draw's
// world matrix is BVE's float product of the element's scale and place and the cab's motion: the coordinate j of a
// point's world place p x world is off the exact one by at most e_j = kPoseRoundings x 2^-24 x sum_i |p_i world_ij|
// (its translation counts here: each element's is rounded on its own) - but for the last column of an affine
// matrix, (0, 0, 0, 1) exactly: nothing BVE computes lands there, so nothing is charged to it. A world error moves
// the point on the screen by the projection's derivative there, d x / d q_j = width / 2 x (VP_j0 c3 - c0 VP_j3) /
// c3^2 and d y / d q_j = -height / 2 x (VP_j1 c3 - c1 VP_j3) / c3^2 (c = q x VP), so by at most the sum of |d / d
// q_j| e_j. Second-order terms are some 1e-7 of these.
void referenceSlackAt(const GlassDrawTransform& t, double lx, double ly, double X, double Y, double& sx, double& sy) {
    const double p[4] = {X - lx, -(Y - ly), 0, 1};
    const bool affine = t.world[3] == 0 && t.world[7] == 0 && t.world[11] == 0 && t.world[15] == 1;
    double q[4], e[4], c[4];
    for (int j = 0; j < 4; ++j) {
        q[j] = e[j] = 0;
        for (int i = 0; i < 4; ++i) q[j] += p[i] * (double)t.world[i * 4 + j], e[j] += std::fabs(p[i] * (double)t.world[i * 4 + j]);
        e[j] *= j == 3 && affine ? 0.0 : kPoseRoundings * kFloatRound;
    }
    for (int k = 0; k < 4; ++k) c[k] = q[0] * t.viewProj[k] + q[1] * t.viewProj[4 + k] + q[2] * t.viewProj[8 + k] + q[3] * t.viewProj[12 + k];
    const double c3 = c[3] * c[3];
    sx = sy = 0;
    for (int j = 0; j < 4; ++j) {
        const double* vp = t.viewProj + j * 4;
        sx += std::fabs(0.5 * t.width * (vp[0] * c[3] - c[0] * vp[3]) / c3) * e[j];
        sy += std::fabs(0.5 * t.height * (vp[1] * c[3] - c[1] * vp[3]) / c3) * e[j];
    }
}
}  // namespace

double glassReferenceSlack(const GlassDrawTransform& t, double lx, double ly, const double (*pts)[2], int n) {
    double most = 0;
    for (int i = 0; i < n; ++i) {
        double sx, sy;
        referenceSlackAt(t, lx, ly, pts[i][0], pts[i][1], sx, sy);
        most = std::max(most, std::hypot(sx, sy));
    }
    return most;
}

double glassReferencesDisagree(const GlassDrawTransform& a, double ax, double ay, const GlassDrawTransform& b, double bx, double by, const double (*pts)[2],
                               int n, double& bound) {
    bound = 0;
    // (the premise of the bound: one view x projection and viewport for both - no difference there)
    if (std::memcmp(a.viewProj, b.viewProj, sizeof a.viewProj) != 0 || a.x0 != b.x0 || a.y0 != b.y0 || a.width != b.width || a.height != b.height)
        return kGlassRefOtherPass;
    GlassMat3 Ha, Hb;
    if (!glassReferenceView(a, ax, ay, Ha) || !glassReferenceView(b, bx, by, Hb)) return kGlassRefNoH;
    // the bound: each draw's slack at the point (referenceSlackAt), the two added on each axis
    double worst = 0;
    for (int i = 0; i < n; ++i) {
        double xa, ya, xb, yb;
        if (!glassMat3Apply(Ha, pts[i][0], pts[i][1], xa, ya) || !glassMat3Apply(Hb, pts[i][0], pts[i][1], xb, yb)) return kGlassRefNoH;
        worst = std::max(worst, std::hypot(xa - xb, ya - yb));
        double sax, say, sbx, sby;
        referenceSlackAt(a, ax, ay, pts[i][0], pts[i][1], sax, say);
        referenceSlackAt(b, bx, by, pts[i][0], pts[i][1], sbx, sby);
        bound = std::max(bound, std::hypot(sax + sbx, say + sby));
    }
    return worst;
}

bool glassMakeReference(const GlassDrawTransform& t, double lx, double ly, GlassReference& r) {
    r.t = t, r.lx = lx, r.ly = ly;
    if (!glassReferenceView(t, lx, ly, r.H) || !glassMat3Invert(r.H, r.toPanel)) return false;
    r.scale = std::sqrt((double)t.world[0] * t.world[0] + (double)t.world[1] * t.world[1] + (double)t.world[2] * t.world[2]);
    return r.scale > 0 && std::isfinite(r.scale);
}

void glassViewOf(const double panelToMap[2][3], const GlassMat3& H, const GlassMat3& fallback, const GlassMat3* previous, GlassView& out) {
    GlassMat3 inv, toPrevious;  // (the identity where nothing else is put)
    const bool own = glassMat3Invert(H, inv);
    if (!own && !glassMat3Invert(fallback, inv)) inv = GlassMat3{};
    GlassMat3 A;
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 3; ++c) A.m[r][c] = panelToMap[r][c];
    const GlassMat3 toMap = glassMat3Mul(A, inv);
    if (own && previous && std::memcmp(previous->m, H.m, sizeof H.m) != 0) toPrevious = glassMat3Mul(*previous, inv);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) out.toMap[r][c] = (float)toMap.m[r][c], out.toPrevious[r][c] = (float)toPrevious.m[r][c];
}

void GlassPanelTrack::restart() {
    state_ = GlassRefState::Never;
    follows_ = true;
}

bool GlassPanelTrack::frame(const GlassMat3* reference, const GlassMat3& defaultView) {
    const GlassRefState before = state_;
    if (reference) state_ = GlassRefState::Have, H_ = *reference;
    else if (state_ != GlassRefState::Never && follows_) state_ = GlassRefState::Kept;  // (H_ as it was)
    else state_ = GlassRefState::Never, H_ = defaultView;
    const bool changed = follows_ && state_ != before;
    follows_ = true;
    return changed;
}

// ------------------------------------------------------------------ the wiper

void glassPartPose(const GlassReference& ref, const GlassDrawTransform& part, const float v[4][3], GlassPartDraw& d) {
    d.seen = false;
    double terms = 0, reach = 0, sx, sy;
    drawOrigin(part, sx, sy);
    for (int k = 0; k < 4; ++k) {
        double q[4], c[4];
        for (int j = 0; j < 4; ++j) q[j] = v[k][0] * (double)part.world[j] + v[k][1] * (double)part.world[4 + j] + v[k][2] * (double)part.world[8 + j] + part.world[12 + j];
        for (int j = 0; j < 4; ++j) c[j] = q[0] * part.viewProj[j] + q[1] * part.viewProj[4 + j] + q[2] * part.viewProj[8 + j] + q[3] * part.viewProj[12 + j];
        if (!(c[3] > 0) || !(q[3] != 0)) return;
        const double x = sx + 0.5 * part.width * (c[0] / c[3]), y = sy - 0.5 * part.height * (c[1] / c[3]);
        if (!glassMat3Apply(ref.toPanel, x, y, d.corner[k][0], d.corner[k][1])) return;
        // the part's turn and scale entries (its translation moves all four corners alike: no rest), world units
        for (int j = 0; j < 3; ++j)
            terms = std::max(terms, (std::fabs(v[k][0] * (double)part.world[j]) + std::fabs(v[k][1] * (double)part.world[4 + j]) +
                                     std::fabs(v[k][2] * (double)part.world[8 + j])) / std::fabs(q[3]));
        reach = std::max(reach, std::fabs(d.corner[k][0] - ref.lx) + std::fabs(d.corner[k][1] - ref.ly));
    }
    // The rounding of a pose, per coordinate of a corner, off a rigid image of the part (what tells two poses of one
    // part apart where it did not move, and the rest a rigid fit may leave). A pose is (world_ref)^-1 x world_part
    // applied to the vertex, in the panel's plane. world_part's turn and scale entries carry kPoseRoundings x 2^-24 x
    // terms world units, which world_ref^-1 makes terms / scale panel pixels. world_ref's own turn and scale entries
    // (each off by that share of its size, about scale) move the inverse's image of a point by kPoseRoundings x 2^-24
    // x (|X - lx| + |Y - ly|) pixels - the point's reach from the reference's Location in the reference's pixels. The
    // translations of both move all four corners alike.
    d.round = kPoseRoundings * kFloatRound * (terms / ref.scale + reach);
    d.seen = std::isfinite(d.round);
}

double glassFitRest(const double a[4][2], const double b[4][2]) {
    const GlassRigidPath r = glassRigidPath(a, b);
    if (!r.ok) return INFINITY;
    double most = 0;
    for (int k = 0; k < 4; ++k) most = std::max(most, std::hypot(r.rest[k][0], r.rest[k][1]));
    return most;
}

double glassRoundRest(double roundA, double roundB) {
    // Each coordinate of a corner is off a rigid image of the part by at most roundA in one pose and roundB in the
    // other: e = roundA + roundB between the two, so a true rigid motion leaves at each corner at most sqrt 2 e, at
    // the four corners at most 8 e^2 in squares; the fit is the least-squares best, so it leaves no more in sum, and
    // no corner more than sqrt 8 e.
    return std::sqrt(8.0) * (roundA + roundB);
}

GlassRigidPath glassRigidPath(const double a[4][2], const double b[4][2]) {
    GlassRigidPath r;
    std::memcpy(r.a, a, sizeof r.a);
    // least squares over the four corners: the centroids, and the angle that turns a's spokes onto b's best
    double ca[2] = {0, 0}, cb[2] = {0, 0};
    for (int k = 0; k < 4; ++k) ca[0] += 0.25 * a[k][0], ca[1] += 0.25 * a[k][1], cb[0] += 0.25 * b[k][0], cb[1] += 0.25 * b[k][1];
    double sc = 0, sd = 0;
    for (int k = 0; k < 4; ++k) {
        const double ax = a[k][0] - ca[0], ay = a[k][1] - ca[1], bx = b[k][0] - cb[0], by = b[k][1] - cb[1];
        sc += ax * by - ay * bx, sd += ax * bx + ay * by;
    }
    r.angle = (sc == 0 && sd == 0) ? 0.0 : std::atan2(sc, sd);
    r.centreA[0] = ca[0], r.centreA[1] = ca[1];
    r.move[0] = cb[0] - ca[0], r.move[1] = cb[1] - ca[1];
    // what the fit leaves (b minus a turned about its centroid and moved to b's)
    const double c = std::cos(r.angle), s = std::sin(r.angle);
    r.ok = std::isfinite(r.angle);
    for (int k = 0; k < 4; ++k) {
        const double ax = a[k][0] - ca[0], ay = a[k][1] - ca[1];
        r.rest[k][0] = b[k][0] - (cb[0] + c * ax - s * ay);
        r.rest[k][1] = b[k][1] - (cb[1] + s * ax + c * ay);
        r.ok = r.ok && std::isfinite(r.rest[k][0]) && std::isfinite(r.rest[k][1]);
    }
    return r;
}

void glassRigidPose(const GlassRigidPath& r, double s, double out[4][2]) {
    // The share s of the rigid motion: a's corners turned by s x angle about a's centroid, and the centroid moved
    // along the arc the whole motion takes it on. That arc is centre + R(s angle)(centroid - centre) for the
    // motion's fixed point; written with the whole move m = (R(angle) - I)(centroid - centre) it is, as complex
    // numbers, m x e^(i (s - 1) angle / 2) x sin(s angle / 2) / sin(angle / 2) - no centre is ever found, nothing
    // is divided by a small number alone: the ratio of the two sines goes smoothly to s as the angle goes to 0 (a
    // small turn about a far centre, an upright blade crossing the window, becomes a translation; a turn of
    // exactly 0 is one). s = 0 gives a, s = 1 the fit to b; what the fit left is added in shares of s.
    const double half = 0.5 * r.angle;
    const double ratio = r.angle == 0 ? s : std::sin(s * half) / std::sin(half);
    const double ph = (s - 1) * half, pc = std::cos(ph) * ratio, ps = std::sin(ph) * ratio;
    const double mx = r.move[0] * pc - r.move[1] * ps, my = r.move[0] * ps + r.move[1] * pc;
    const double c = std::cos(s * r.angle), sn = std::sin(s * r.angle);
    for (int k = 0; k < 4; ++k) {
        const double ax = r.a[k][0] - r.centreA[0], ay = r.a[k][1] - r.centreA[1];
        out[k][0] = r.centreA[0] + c * ax - sn * ay + mx + s * r.rest[k][0];
        out[k][1] = r.centreA[1] + sn * ax + c * ay + my + s * r.rest[k][1];
    }
}

void GlassParts::setTwins(std::vector<std::pair<uint32_t, uint32_t>> dayNight) {
    twins_ = std::move(dayNight);
    reset();
}

void GlassParts::setWiping(std::vector<bool> wiping) {
    wiping_ = std::move(wiping);
    reset();
}

std::vector<bool> glassWiperImagesWiping(const std::vector<std::string>& written, const std::string& list,
                                         std::vector<std::string>& unmatched) {
    unmatched.clear();
    // the form compared: lower case (ASCII; a file name in another script is compared as it is), / as \.
    auto form = [](std::string s) {
        for (char& c : s) c = c == '/' ? '\\' : (c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c);
        return s;
    };
    std::vector<std::string> entries;
    for (size_t a = 0; a <= list.size();) {
        size_t b = list.find(',', a);
        if (b == std::string::npos) b = list.size();
        size_t x = a, y = b;
        while (x < y && (list[x] == ' ' || list[x] == '\t')) ++x;
        while (y > x && (list[y - 1] == ' ' || list[y - 1] == '\t')) --y;
        if (y > x) entries.push_back(list.substr(x, y - x));
        a = b + 1;
    }
    std::vector<bool> wiping(written.size(), entries.empty());
    for (const std::string& e : entries) {
        const std::string f = form(e);
        bool any = false;
        for (size_t i = 0; i < written.size(); ++i) {
            const std::string w = form(written[i]);
            const bool match = w == f || (w.size() > f.size() && w.compare(w.size() - f.size(), f.size(), f) == 0 && w[w.size() - f.size() - 1] == '\\');
            if (match) wiping[i] = true, any = true;
        }
        if (!any) unmatched.push_back(e);
    }
    return wiping;
}

void GlassParts::reset() {
    parts_.clear();
    shown_.clear();
    dropStamps();
}

void GlassParts::pushed() {
    pushed_ = stamps_.size();
    starts_.clear();
    for (Part& p : parts_) p.started = false;  // (where each stands now is the next push's start)
}

void GlassParts::taken(size_t n) {
    n = std::min(n, stamps_.size());
    stamps_.erase(stamps_.begin(), stamps_.begin() + (ptrdiff_t)n);
    motion_.erase(motion_.begin(), motion_.begin() + (ptrdiff_t)n);
    pushed_ = pushed_ > n ? pushed_ - n : 0;
}

void GlassParts::dropStamps() {
    stamps_.clear();
    motion_.clear();
    starts_.clear();
    pushed_ = 0;
    for (Part& p : parts_) p.started = p.stamped = false;
}

GlassParts::Path GlassParts::stampPart(const Part& last, const GlassPartDraw& now, const GlassMapSpace& space, bool& started) {
    const double(*A)[3] = space.panelToMap;
    const double W = space.mapWidth, Hm = space.mapHeight;
    // a pose on the map, in texels
    auto onMap = [&](const double pose[4][2], double* tx, double* ty) {
        for (int k = 0; k < 4; ++k) {
            tx[k] = (A[0][0] * pose[k][0] + A[0][1] * pose[k][1] + A[0][2]) * W;
            ty[k] = (A[1][0] * pose[k][0] + A[1][1] * pose[k][1] + A[1][2]) * Hm;
        }
    };
    double bx[4], by[4], nx[4], ny[4];
    onMap(last.corner, bx, by), onMap(now.corner, nx, ny);
    const double step = p_.wipeStampStep;
    double chord = 0;
    for (int k = 0; k < 4; ++k) chord = std::max(chord, std::hypot(nx[k] - bx[k], ny[k] - by[k]));
    // not a step from the last stamped pose yet: nothing (rounding, a creep - the path has this resolution anyway)
    if (chord < step) return Path::None;
    // What the rigid fit leaves. Within rounding: one rigid part. Beyond it but within a stamp step on the map: still
    // the part - its shape changed by less than the path's own resolution (a needle matrix rounded more than
    // kPoseRoundings allows, a slightly non-rigid draw), so the rest is spread over the path and counted (bent).
    // Beyond a step (or no fit at all): not the same part at that resolution - its corners came in another order, a
    // mirror image, another part drawn in its place - so no path. (The map's scales: no turn, glassPanelToMap.)
    const double rest = glassFitRest(last.corner, now.corner), texelsPerPx = std::max(std::fabs(A[0][0]) * W, std::fabs(A[1][1]) * Hm);
    if (!(rest * texelsPerPx <= step)) return Path::Jump;
    const bool bent = rest > glassRoundRest(last.round, now.round);
    // The bound of a path: the map covers the panel's range, and a wiper's stroke across it takes a corner at most
    // across the map - its diagonal (in texels: unitTexels x the diagonal of its ex x ey units). A corner that went
    // further did not wipe across the glass (a part that jumped): no path.
    const double diagonal = std::hypot(W, Hm);
    if (!(chord <= diagonal)) return Path::Jump;
    const GlassRigidPath r = glassRigidPath(last.corner, now.corner);
    // The steps: as many as keep every corner within wipeStampStep texels of where it was at the step before. The
    // chord is where to start; the path is not straight (the turn), so the steps are made finer until it holds -
    // each try at least one step more. A corner's arc is at most pi / 2 times its chord in the panel (the fit turns
    // by half a turn at most: atan2), which the map's affine transform keeps for a square texel (and stretches by at
    // most the ratio of the map's two scales otherwise), so a path within the bound above needs fewer than pi / 2 x
    // diagonal / step steps; 2 x diagonal / step leaves room for the rest, and a path that needs still more is no
    // wipe across the glass either. So K stays far inside uint32_t and the loop ends.
    const double most = std::ceil(2 * diagonal / step);
    double K = std::max(1.0, std::ceil(chord / step));
    std::vector<double> px, py;
    for (;;) {
        if (K > most) return Path::Jump;
        const size_t n = (size_t)K;
        px.assign((n + 1) * 4, 0), py.assign((n + 1) * 4, 0);
        double widest = 0;
        for (size_t i = 0; i <= n; ++i) {
            double pose[4][2];
            glassRigidPose(r, (double)i / (double)n, pose);
            onMap(pose, &px[i * 4], &py[i * 4]);
            for (int k = 0; k < 4 && i > 0; ++k)
                widest = std::max(widest, std::hypot(px[i * 4 + k] - px[(i - 1) * 4 + k], py[i * 4 + k] - py[(i - 1) * 4 + k]));
        }
        if (widest <= step) break;
        if (!std::isfinite(widest)) return Path::Jump;
        K = std::max(K + 1, std::ceil(K * widest / step));
    }
    const size_t n = (size_t)K;
    auto pose = [&](size_t i) {
        GlassWipeStamp st{};
        for (int k = 0; k < 4; ++k) {
            st.x[k] = (float)(px[i * 4 + k] / W), st.y[k] = (float)(py[i * 4 + k] / Hm);
            st.u[k] = now.u[k], st.v[k] = now.v[k];
        }
        st.texture = now.texture;
        return st;
    };
    // Where the part stood when the stamps not pushed with yet began is its last stamped pose before its first path
    // since then: a drop under it was not crossed by it (the push, glasswater.h).
    if (!started) {
        starts_.push_back({pose(0), last.id});
        started = true;
    }
    // Every pose of the path: the first is the last stamped one, so it is stamped only when it was not (the part was
    // new, or its stamps were dropped). Beside each stamp the corners' step it ends (the first pose: the step it
    // begins), for the push's direction.
    const size_t first = last.stamped ? 1 : 0;
    for (size_t i = first; i <= n; ++i) {
        stamps_.push_back(pose(i));
        GlassStampMotion m;
        m.part = last.id;
        const size_t a = i > 0 ? i - 1 : 0, b = i > 0 ? i : 1;
        for (int k = 0; k < 4; ++k) m.dx[k] = px[b * 4 + k] - px[a * 4 + k], m.dy[k] = py[b * 4 + k] - py[a * 4 + k];
        motion_.push_back(m);
        ++last_.stamps;
    }
    ++last_.paths;
    last_.steps = std::max(last_.steps, (uint32_t)n);
    if (bent) ++last_.bent, last_.bentMost = std::max(last_.bentMost, rest);
    return Path::Stamped;
}

const GlassPartsFrame& GlassParts::frame(const std::vector<GlassPartDraw>& draws, bool continuous, bool clockWent, const GlassMapSpace& space) {
    last_ = GlassPartsFrame{};
    last_.draws = (uint32_t)draws.size();
    // another map space: the stamps waiting are in the old place's shares - they would wipe beside the parts now
    last_.spaceChanged = spaceKnown_ && std::memcmp(&space_, &space, sizeof space) != 0;
    if (last_.spaceChanged) dropStamps(), continuous = false;
    space_ = space, spaceKnown_ = true;
    if (!continuous) parts_.clear();  // (after a gap every part is new: nothing is wiped across it)
    shown_.clear();
    // The parts: the draws of images that wipe (the user leaves images out with [Glass] WiperImages: neither wipe
    // nor push), but a night image drawn at the very pose of its day image in this frame (one part, the day's).
    std::vector<size_t> kept;
    for (size_t i = 0; i < draws.size(); ++i) {
        const GlassPartDraw& d = draws[i];
        if (!wipes(d.image)) continue;
        bool twin = false;
        for (size_t j = 0; j < draws.size() && !twin && d.seen; ++j) {
            if (j == i || !draws[j].seen || !wipes(draws[j].image) || std::memcmp(draws[j].corner, d.corner, sizeof d.corner) != 0) continue;
            for (const auto& t : twins_) twin = twin || (t.first == draws[j].image && t.second == d.image);
        }
        if (!twin) kept.push_back(i);
    }
    last_.parts = (uint32_t)kept.size();
    // the clock stands (BVE paused): the parts held where they were when it stopped - followed parts only
    const bool hold = continuous && !clockWent;
    const double(*A)[3] = space.panelToMap;
    next_.clear();
    for (size_t i : kept) {
        const GlassPartDraw& d = draws[i];
        // its identity: the nth of the count draws of its texture
        uint32_t nth = 0, count = 0;
        for (size_t j : kept) {
            count += draws[j].texture == d.texture;
            nth += j < i && draws[j].texture == d.texture;
        }
        const Part* before = nullptr;
        for (const Part& p : parts_)
            if (p.texture == d.texture && p.nth == nth && p.count == count) before = &p;
        Path path = Path::None;
        if (!d.seen) {
            ++last_.unseen;  // (no pose: forgotten, new where next seen - unless held)
            continue;
        }
        if (!hold) {
            Part now{d.texture, nth, count, {}, d.round, before ? before->id : 0, before && before->started, false};
            std::memcpy(now.corner, d.corner, sizeof now.corner);
            if (before) path = stampPart(*before, d, space, now.started);
            if (before && path == Path::None) {
                // not a step yet: the part keeps its last stamped pose
                std::memcpy(now.corner, before->corner, sizeof now.corner);
                now.round = before->round, now.stamped = before->stamped;
            }
            if (!before || path == Path::Jump) now.id = nextId_++, now.started = false;  // (new, or another part than before)
            if (path == Path::Stamped) now.stamped = true;
            last_.jumps += path == Path::Jump;
            next_.push_back(now);
        }
        GlassWipePartShown s{};
        s.texture = d.texture;
        s.path = path == Path::Stamped ? 1 : 0;
        for (int k = 0; k < 4; ++k) {
            s.x[k] = (float)(A[0][0] * d.corner[k][0] + A[0][1] * d.corner[k][1] + A[0][2]);
            s.y[k] = (float)(A[1][0] * d.corner[k][0] + A[1][1] * d.corner[k][1] + A[1][2]);
            s.u[k] = d.u[k], s.v[k] = d.v[k];
        }
        shown_.push_back(s);
    }
    if (!hold) parts_.swap(next_);
    return last_;
}

}  // namespace bl
