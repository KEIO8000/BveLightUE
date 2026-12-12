// Camera tracking: from "everything moves past a fixed camera" (what BVE draws) to "a camera moves through a
// fixed world" (what the application needs). docs/TRACKING_REDESIGN.md is the design; the stages named in the
// comments (A to E) are its section 3.3.
#include "uelink.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bl {

namespace {

void mul4(const double* a, const double* b, double* out) {
    double r[16];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
    memcpy(out, r, sizeof r);
}

// inverse of an affine matrix (row vectors: last column 0,0,0,1)
bool invAffine(const double* m, double* out) {
    const double a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
    const double A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
    const double det = a * A + b * B + c * C;
    if (std::fabs(det) < 1e-18) return false;
    const double inv = 1.0 / det;
    const double r[9] = {A * inv, -(b * i - c * h) * inv, (b * f - c * e) * inv,
                         B * inv, (a * i - c * g) * inv,  -(a * f - c * d) * inv,
                         C * inv, -(a * h - b * g) * inv, (a * e - b * d) * inv};
    const double t[3] = {m[12], m[13], m[14]};
    out[0] = r[0], out[1] = r[1], out[2] = r[2], out[3] = 0;
    out[4] = r[3], out[5] = r[4], out[6] = r[5], out[7] = 0;
    out[8] = r[6], out[9] = r[7], out[10] = r[8], out[11] = 0;
    out[12] = -(t[0] * r[0] + t[1] * r[3] + t[2] * r[6]);
    out[13] = -(t[0] * r[1] + t[1] * r[4] + t[2] * r[7]);
    out[14] = -(t[0] * r[2] + t[1] * r[5] + t[2] * r[8]);
    out[15] = 1;
    return true;
}

void toDouble(const float* f, double* d) {
    for (int i = 0; i < 16; ++i) d[i] = f[i];
}

// makes the rotation part of a rigid matrix orthonormal again (after a mean of several)
void orthonormalize(double* m) {
    auto norm = [](double* v) {
        const double l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (l > 1e-12) v[0] /= l, v[1] /= l, v[2] /= l;
    };
    double* x = m;
    double* y = m + 4;
    double* z = m + 8;
    norm(x);
    const double d = x[0] * y[0] + x[1] * y[1] + x[2] * y[2];
    for (int k = 0; k < 3; ++k) y[k] -= d * x[k];
    norm(y);
    z[0] = x[1] * y[2] - x[2] * y[1];
    z[1] = x[2] * y[0] - x[0] * y[2];
    z[2] = x[0] * y[1] - x[1] * y[0];
}

uint64_t cellKey(uint32_t mesh, int x, int y, int z) {
    uint64_t h = mesh;
    h = h * 1099511628211ull ^ (uint32_t)x;
    h = h * 1099511628211ull ^ (uint32_t)y;
    h = h * 1099511628211ull ^ (uint32_t)z;
    return h;
}

constexpr double kId[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
constexpr double kCell = 2.0;  // metres

// ---- the widths (docs/TRACKING_REDESIGN.md 3.4). All grow with the distance from the camera: BVE makes its
// matrices in single precision relative to the camera, so what is far is known less exactly, and an error of
// the camera's turn moves a far object more than a near one.
// A fixed object stays fixed while it is this close to where the map has it ...
constexpr double kFixPos = 0.0005, kFixPosPerM = 5e-6, kFixRot = 2e-5;
// ... and a draw is the object the map has at its place within this (wider: the camera it is tried with is a
// candidate, not yet the camera of the frame; what is beyond the width above but within this one has begun to move).
constexpr double kMatchPos = 0.005, kMatchPosPerM = 2e-5, kMatchRot = 2e-3;
// Two estimates of a motion are "the same motion" within this (wide: it only has to tell a ride from a jump) ...
constexpr double kVotePos = 0.02, kVoteRot = 0.002;
// ... and of those, the ones at the middle value within this are averaged (what stands still agrees up to the
// rounding of the game's matrices; what creeps along beside it - a train pulling in - does not).
constexpr double kMidPos = 0.001, kMidPosPerM = 2e-6, kMidRot = 2e-5;
constexpr double kRestSec = 0.25;    // a moving object that has stood still this long is a fixed one again
// A fixed object has begun to move when it is found beyond its width in this many draws in a row - not in one.
// Far from the origin of BVE's coordinates a matrix is off by one or more steps of its last bit now and then
// (the widths, below), each object by itself and anew in every frame; the widths follow what nine in ten show,
// and with thousands of objects sixty times a second the tenth is somebody every frame: each was taken for a
// moving object for a quarter of a second (one route's underground part: 1,700 a minute, each one a component of its
// own in the UE application and back). It is a count of draws, not a time: what it sets aside is scatter that is
// new with every draw. What moves is beyond its width in every frame from then on - or beyond the width it is
// looked for with, and then it is taken at once, as before.
// After that many draws in a row it is asked whether it goes on from where it was in the first of them (it
// moves) or stays there for kRestSec (its matrix is that coarse here: its own width is raised, kLooseMost) -
// placeFrame. Until one of the two is known the object is drawn where it stood.
constexpr int kOffFrames = 3;
// The map is the scenery, and the scenery is most of what is drawn: other trains and the own train's parts are a
// few hundred draws among thousands (the most seen in the tests: one draw in ten). When more than three in four of
// the draws have been moving objects for this long, the log says so ([Test] TrackLog) - and nothing else is done.
// (For a few hours on 2026-12-09 a new world was started then, against a tracker that has taken the wrong thing
// for standing. No such state has been seen since the rules of stage C were completed, and the rule has a price
// where it is wrong: with a train of more draws than the scenery it passes, or the own train's parts in a place
// with little scenery, a world that was right is replaced by one that takes the train for standing - in which the
// sun does not turn with the track - and back when the train has gone. The reviews of that day found it.)
constexpr double kLostSec = 4 * kRestSec;
constexpr double kForgetSec = 2.0;   // an object not drawn for this long is forgotten (a fixed one: only far away)
constexpr double kKeepM = 600.0;     // fixed objects within this of the camera are kept although they are not drawn
constexpr double kMovedM = 2.0;      // a fixed object found this far from its place has moved there (stage E)
constexpr uint32_t kNoObj = UINT32_MAX;

// The widths above are for matrices as exact as BVE makes them near the origin of its own coordinates. It works
// in single precision with the positions of the whole route: where those are large, what it sends is coarse by
// their last bit (1 mm at 8 to 16 km), whatever the distance from the camera. Fixed objects can be found within
// a few thousandths of a millimetre of their place near the origin, and tenths of a millimetre to a few millimetres
// off far from it, more in some places than in others and not growing steadily. The tracker
// cannot see BVE's coordinates, but it sees that scatter: every frame, how far nine in ten of the fixed objects are
// off their places at most (noisePos_, metres), and the middle value of their turn (noiseRot_) - placeFrame. The
// part of a width that does not depend on the distance is never narrower than kNoiseK times that (the largest
// value of a second is about 4 times it), and at most kNoiseMost times its own size (20 mm for a fixed object;
// beyond that nothing slow could be told from standing). A width that is too wide costs nothing that can be
// seen (an object creeping within it is drawn that far off, millimetres); one that is too narrow has fixed
// objects taken for moving ones and back, hundreds a second.
// (First version, the same day: the middle value of the scatter as a share of the width at the object's distance.
// Most objects are far away, where the width is generous, so the share stayed under 0.14 and nothing widened
// while near objects were up to 4 widths off.)
constexpr double kNoiseK = 6.0, kNoiseMost = 40.0;
// That covers what all objects have in common. Some are coarser than the rest by themselves: far from the origin
// a few in a thousand are found 1, 2 or 4 steps of 0.98 mm off (the last bit of a number between 8 and 16 km - BVE
// places them from further away than the others) while nine in ten are within 0.25 mm; they were taken for moving
// ones and came to rest again several times a second, hundreds of them a second. No width for all
// follows a few in a thousand. But each of them shows it by itself: an object that is beyond its width and stays
// where it is for kRestSec, without ever having been further than kLooseMost from where it stood, has not
// moved - what was seen is how coarse its own matrix is. Its own width (Obj::loose) is raised to kLooseK times
// the furthest it was seen from its place, kLooseMost at most. (Asked of a fixed object in its place since
// 2026-12-09, placeFrame; before, and still for one that was found away from its place, it was a moving object
// for that quarter of a second.) What does move by less than kLooseMost and stops in between - nothing known
// of in a route - would be drawn standing from then on.
constexpr double kLooseMost = 0.02, kLooseK = 1.5;
// A draw is "surely" a moving object when it is this near to where the object's speed leads: within this part of
// the way it went since its last draw (the frame's time is known to 13 % in 99 frames of 100, 25 % at the worst
// measured: UeLink::finishFrame), and within this many metres at least (placeFrame).
constexpr double kSureOfWay = 0.3, kSureM = 0.03;
// In a frame that comes this long after the one before, no draw is "surely" a moving object by its place: BVE
// was not drawing the scene in between (a menu, a pause: frames without a scene are not handed on) or stalled,
// and how far it has moved things in that time is not known (paused: not at all). Which object a draw is, the
// list's order says then. (A quarter of a second - four frames a second: the time in which a thing counts as
// resting, kRestSec. 2026-12-09: with the reach cut down as well after such a gap, a stall of a third of a
// second had 68 of a departing train's 107 parts entered anew.)
constexpr double kGapSec = 0.25;
// The same for an object's turn (Obj::looseRot): at most half the turn it is looked for with.
constexpr double kLooseRotMost = kMatchRot / 2;
inline double matchBase(double d) { return kMatchPos + kMatchPosPerM * d; }
// distance of an object's origin from the camera: BVE's matrix is the object in camera space
inline double camDist(const float* w) { return std::sqrt((double)w[12] * w[12] + (double)w[13] * w[13] + (double)w[14] * w[14]); }

// how far two placements are apart: metres between their origins, and the largest difference of a number of the 3x3 part
inline void deviation(const double* a, const double* b, double& pos, double& rot) {
    const double x = a[12] - b[12], y = a[13] - b[13], z = a[14] - b[14];
    pos = std::sqrt(x * x + y * y + z * z);
    rot = 0;
    for (int k = 0; k < 11; ++k)
        if (k != 3 && k != 7) rot = std::max(rot, std::fabs(a[k] - b[k]));
}

// One estimate of a rigid motion, with the distance from the camera of the object it comes from.
struct Xf {
    double m[16];
    double dist;
};

// the widths of a vote, with the scatter of the frame in them (UeLink::trackFrame fills it)
struct Widths {
    double votePos, voteRot, midScale, midRot;
};

bool agree(const Xf& a, const Xf& b, const Widths& w) {
    for (int k = 12; k < 15; ++k)
        if (std::fabs(a.m[k] - b.m[k]) > w.votePos) return false;
    for (int k = 0; k < 11; ++k)
        if (std::fabs(a.m[k] - b.m[k]) > w.voteRot) return false;
    return true;
}

// The mean of the estimates that are at the middle value of each of the twelve numbers; returns how many those
// were (0: no mean). all: when fewer than half are at the middle value, the mean of all of them instead (the
// matrices are then not as exact as assumed).
uint32_t meanAtMiddle(const std::vector<const Xf*>& g, bool all, const Widths& wd, double* out) {
    if (g.empty()) return 0;
    double mid[16] = {};
    std::vector<double> col(g.size());
    for (int k = 0; k < 15; ++k) {
        if (k == 3 || k == 7 || k == 11) continue;
        for (size_t i = 0; i < g.size(); ++i) col[i] = g[i]->m[k];
        std::nth_element(col.begin(), col.begin() + col.size() / 2, col.end());
        mid[k] = col[col.size() / 2];
    }
    auto atMid = [&](const Xf& c) {
        const double w = kMidPos * wd.midScale + kMidPosPerM * c.dist;
        for (int k = 12; k < 15; ++k)
            if (std::fabs(c.m[k] - mid[k]) > w) return false;
        for (int k = 0; k < 11; ++k)
            if (k != 3 && k != 7 && std::fabs(c.m[k] - mid[k]) > wd.midRot) return false;
        return true;
    };
    uint32_t tight = 0;
    for (const Xf* c : g) tight += atMid(*c) ? 1 : 0;
    const bool useAll = all && !(tight >= 3 && tight * 2 > g.size());
    if (!useAll && tight == 0) return 0;
    double d[16] = {};
    for (const Xf* c : g) {
        if (!useAll && !atMid(*c)) continue;
        for (int k = 0; k < 16; ++k) d[k] += c->m[k];
    }
    for (double& v : d) v /= useAll ? (double)g.size() : (double)tight;
    d[3] = d[7] = d[11] = 0;
    d[15] = 1;
    orthonormalize(d);
    memcpy(out, d, sizeof d);
    return useAll ? (uint32_t)g.size() : tight;
}

// The largest groups of estimates that agree (at most `most` of them), each as one motion.
void topGroups(const std::vector<Xf>& xs, int most, const Widths& wd, std::vector<std::array<double, 16>>& out, std::vector<uint32_t>* votes = nullptr) {
    std::vector<char> gone(xs.size(), 0);
    std::vector<const Xf*> group;
    for (int r = 0; r < most; ++r) {
        size_t best = SIZE_MAX, left = 0;
        uint32_t bestVotes = 0;
        for (char g : gone) left += g ? 0 : 1;
        for (size_t i = 0; i < xs.size(); ++i) {
            if (gone[i]) continue;
            uint32_t v = 0;
            for (size_t j = 0; j < xs.size(); ++j) v += (!gone[j] && agree(xs[i], xs[j], wd)) ? 1 : 0;
            if (v > bestVotes) bestVotes = v, best = i;
            if ((size_t)bestVotes * 2 > left) break;  // more than half of what is left: no larger group can follow
        }
        if (best == SIZE_MAX) return;
        group.clear();
        for (size_t j = 0; j < xs.size(); ++j)
            if (!gone[j] && agree(xs[best], xs[j], wd)) group.push_back(&xs[j]), gone[j] = 1;
        std::array<double, 16> m;
        if (meanAtMiddle(group, true, wd, m.data())) {
            out.push_back(m);
            if (votes) votes->push_back((uint32_t)group.size());
        }
    }
}

}  // namespace

double UeLink::noiseScale() const { return std::clamp(kNoiseK * noisePos_ / kFixPos, 1.0, kNoiseMost); }
double UeLink::fixPos(double d) const { return kFixPos * noiseScale() + kFixPosPerM * d; }
double UeLink::fixRot() const { return std::clamp(kNoiseK * noiseRot_, kFixRot, kMatchRot * 0.5); }
double UeLink::matchPos(double d) const { return std::max(matchBase(d), 3.0 * fixPos(d)); }

void UeLink::startNewWorld(const char* why, bool scenarioStart) {
    ++trackResets;
    // one line per new world, with the rule that found it (the application logs the same number when
    // it drops what it kept: blf::Frame::world)
    log("track: world %u starts - %s", trackResets + 1, why);
    // the new world starts looking where the camera looked: its compass direction is the old
    // one plus how far the camera had turned (right after a view change; a guess after a jump
    // to another station, where nothing tells the heading). The world of a scenario just loaded
    // starts with the heading that scenario gives (ensureScenario has set it).
    if (!scenarioStart) worldHeading_ += std::atan2(viewInv_[8], viewInv_[10]) * 180.0 / 3.14159265358979323846;
    // (the measured scatter stays across a new world of the same scenario: it belongs to where the train is in
    // BVE's coordinates, not to the map; after a jump it falls by itself within a second or two)
    else noisePos_ = noiseRot_ = 0;
    objs_.clear();
    freeObjs_.clear();
    grid_.clear();
    movers_.clear();
    slot_.clear();
    meshCount_.clear();
    meshOne_.clear();
    nextObjId_ = 1;  // (the application drops what it has when Frame::world changes: the numbers start anew)
    worldFresh_ = true;
    mapEmptied_ = false;
    trackSinceNew_ = 0;
    trackStepLast_ = 0;
    lostSince_ = -1;
    mapSize = 0;
    memcpy(view_, kId, sizeof kId);
    memcpy(viewInv_, kId, sizeof kId);
    memcpy(viewPrev_, kId, sizeof kId);
}

// ---------------------------------------------------------------- the map

void UeLink::gridAdd(uint32_t i) {
    Obj& o = objs_[i];
    o.cell = cellKey(o.mesh, (int)std::floor(o.M[12] / kCell), (int)std::floor(o.M[13] / kCell), (int)std::floor(o.M[14] / kCell));
    grid_[o.cell].push_back(i);
    if (meshCount_.size() <= o.mesh) meshCount_.resize((size_t)o.mesh + 1, 0), meshOne_.resize((size_t)o.mesh + 1, kNoObj);
    ++meshCount_[o.mesh];
    meshOne_[o.mesh] = i;
}

void UeLink::gridRemove(uint32_t i) {
    const Obj& o = objs_[i];
    auto it = grid_.find(o.cell);
    if (it != grid_.end()) {
        auto& v = it->second;
        for (size_t k = 0; k < v.size(); ++k)
            if (v[k] == i) {
                v[k] = v.back();
                v.pop_back();
                break;
            }
        if (v.empty()) grid_.erase(it);
    }
    if (o.mesh < meshCount_.size()) {
        if (meshCount_[o.mesh]) --meshCount_[o.mesh];
        if (meshOne_[o.mesh] == i) meshOne_[o.mesh] = kNoObj;  // (which one is left is found by the next sweep)
    }
}

void UeLink::moverRemove(uint32_t i) {
    auto it = movers_.find(objs_[i].mesh);
    if (it == movers_.end()) return;
    auto& v = it->second;
    for (size_t k = 0; k < v.size(); ++k)
        if (v[k] == i) {
            v[k] = v.back();
            v.pop_back();
            break;
        }
    if (v.empty()) movers_.erase(it);
}

uint32_t UeLink::objAlloc(const Seen& s, const double* C, uint8_t state, double now) {
    uint32_t i;
    if (!freeObjs_.empty()) {
        i = freeObjs_.back();
        freeObjs_.pop_back();
    } else {
        i = (uint32_t)objs_.size();
        objs_.emplace_back();
    }
    Obj& o = objs_[i];
    o = Obj{};
    o.mesh = s.mesh;
    o.material = s.material;
    o.id = nextObjId_++;
    if (nextObjId_ > 0x7FFFFFFFu) nextObjId_ = 1;  // (blf::Instance::id; 400 objects a second reach this after two months in one world)
    o.usedFrame = trackFrame_;
    o.state = state;
    o.seenAt = o.restSince = now;
    memcpy(o.M, C, sizeof o.M);
    memcpy(o.rest, C, sizeof o.rest);
    for (int k = 0; k < 16; ++k) o.m[k] = (float)C[k];
    memcpy(o.raw, s.w, sizeof o.raw);
    if (state == kObjMoving) movers_[o.mesh].push_back(i);
    else gridAdd(i);
    return i;
}

void UeLink::objFree(uint32_t i) {
    Obj& o = objs_[i];
    if (o.state == kObjMoving) moverRemove(i);
    else if (o.state != kObjFree) gridRemove(i);
    o.state = kObjFree;
    o.mesh = o.material = blf::kNone;
    freeObjs_.push_back(i);
}

// The tentative or fixed object of this draw's kind at the placement C: the one of this place in the draw list
// if it fits (BVE draws in a stable order), otherwise the nearest one of the map within the width.
uint32_t UeLink::findPlaced(const Seen& s, const double* C, double posWidth, double rotWidth, size_t slot, bool unusedOnly, bool fixedOnly) const {
    auto fits = [&](uint32_t i, double& d2) {
        const Obj& o = objs_[i];
        if (o.mesh != s.mesh || o.material != s.material) return false;
        if (o.state != kObjFixed && (fixedOnly || o.state != kObjTentative)) return false;
        if (unusedOnly && o.usedFrame == trackFrame_) return false;
        const double x = C[12] - o.M[12], y = C[13] - o.M[13], z = C[14] - o.M[14];
        d2 = x * x + y * y + z * z;
        if (d2 > posWidth * posWidth) return false;
        for (int k = 0; k < 11; ++k)
            if (k != 3 && k != 7 && std::fabs(C[k] - o.M[k]) > rotWidth) return false;
        return true;
    };
    double d2 = 0;
    if (slot < slot_.size() && slot_[slot]) {
        const uint32_t i = slot_[slot] - 1;
        if (i < objs_.size() && fits(i, d2)) return i;
    }
    if (s.mesh >= meshCount_.size() || !meshCount_[s.mesh]) return kNoObj;  // the map has none of this mesh
    uint32_t best = kNoObj;
    double bestD2 = 1e300;
    const int x0 = (int)std::floor((C[12] - posWidth) / kCell), x1 = (int)std::floor((C[12] + posWidth) / kCell);
    const int y0 = (int)std::floor((C[13] - posWidth) / kCell), y1 = (int)std::floor((C[13] + posWidth) / kCell);
    const int z0 = (int)std::floor((C[14] - posWidth) / kCell), z1 = (int)std::floor((C[14] + posWidth) / kCell);
    for (int x = x0; x <= x1; ++x)
        for (int y = y0; y <= y1; ++y)
            for (int z = z0; z <= z1; ++z) {
                auto it = grid_.find(cellKey(s.mesh, x, y, z));
                if (it == grid_.end()) continue;
                for (uint32_t i : it->second)
                    if (fits(i, d2) && d2 < bestD2) bestD2 = d2, best = i;
            }
    return best;
}

// A tentative or fixed object is found away from its place: from here on it is a moving one (same number).
// A moving object that was a fixed one: how far it has been from where it stood (-1 from the first time it is
// further than kLooseMost: it does move).
void UeLink::strayFrom(Obj& o, const double* C) {
    const double x = C[12] - o.home[0], y = C[13] - o.home[1], z = C[14] - o.home[2];
    const double d = std::sqrt(x * x + y * y + z * z);
    o.strayed = d > kLooseMost ? -1.f : std::max(o.strayed, (float)d);
}

void UeLink::toMoving(uint32_t i, const Seen& s, const double* C, double now) {
    Obj& o = objs_[i];
    gridRemove(i);
    // where it stood, for when it comes to rest again (kLooseMost; a tentative one had no place yet)
    o.strayed = -1;
    if (o.state == kObjFixed) {
        for (int k = 0; k < 3; ++k) o.home[k] = o.M[12 + k];
        strayFrom(o, C);
    }
    // its speed, if it was drawn in the frame before (where to look for it in the next one): from where it was
    // then - or, when it has been beyond its width for some draws already (placeFrame: off), from where it was in
    // the first of them and the time since. (Its place on the map is where it stood before those draws: the way
    // from there, over one frame's time, is not a speed.)
    const bool lastFrame = o.usedFrame + 1 == trackFrame_;
    const bool watched = lastFrame && o.off > 0;
    const double* from = watched ? o.rest : o.M;
    const double since = now - (watched ? o.restSince : o.seenAt);
    for (int k = 0; k < 3; ++k) o.vel[k] = (lastFrame && since > 1e-4) ? (float)((C[12 + k] - from[12 + k]) / since) : 0.f;
    o.off = 0;
    o.state = kObjMoving;
    o.usedFrame = trackFrame_;
    o.seenAt = o.restSince = now;
    memcpy(o.M, C, sizeof o.M);
    memcpy(o.rest, C, sizeof o.rest);
    for (int k = 0; k < 16; ++k) o.m[k] = (float)C[k];
    memcpy(o.raw, s.w, sizeof o.raw);
    movers_[o.mesh].push_back(i);
    ++trackMoved;
    ++diag_.moved;
}

// Forgets what has not been drawn for a while, and brings the per-mesh counts up to date.
void UeLink::sweepObjects(double now) {
    sweepAt_ = now;
    const double cx = viewInv_[12], cy = viewInv_[13], cz = viewInv_[14];
    for (uint32_t i = 0; i < objs_.size(); ++i) {
        Obj& o = objs_[i];
        if (o.state == kObjFree || now - o.seenAt <= kForgetSec) continue;
        if (o.state == kObjFixed) {
            // A fixed object stays known while the application may still hold its copy (it keeps what is behind
            // the camera until it is KeepBehindM away - 250 m unless -BlKeepBehind= says otherwise, BveSceneActor.h -
            // and kKeepM lies beyond that default): drawn again, it is the same object at the same place, bit for bit.
            const double x = o.M[12] - cx, y = o.M[13] - cy, z = o.M[14] - cz;
            if (x * x + y * y + z * z <= kKeepM * kKeepM) continue;
        }
        objFree(i);
    }
    std::fill(meshCount_.begin(), meshCount_.end(), 0u);
    std::fill(meshOne_.begin(), meshOne_.end(), kNoObj);
    size_t n = 0;
    for (uint32_t i = 0; i < objs_.size(); ++i) {
        const Obj& o = objs_[i];
        if (o.state != kObjFixed && o.state != kObjTentative) continue;
        ++n;
        ++meshCount_[o.mesh];  // (gridAdd has made the tables long enough)
        meshOne_[o.mesh] = i;
    }
    mapSize = n;
    // Nothing left, of the map or of what moves (a loading screen that drew a few objects once, then only the sky
    // for seconds): whatever is drawn next has nothing to be compared with - trackFrame starts a new world for it.
    if (!n && movers_.empty() && !worldFresh_ && !mapEmptied_) {
        if (trackLog_) log("track: the map is empty (what it held has not been drawn for %.0f s): what is drawn next starts a new world", kForgetSec);
        mapEmptied_ = true;
        trackStepLast_ = 0;
    }
}

// ---------------------------------------------------------------- stages A to D: the camera of the frame

void UeLink::trackFrame(const std::vector<Seen>& cur, double now) {
    ++trackFrame_;
    still_ = false;
    trackKind = '-';
    trackScore = trackSample = 0;
    trackInliers = trackCandidates = 0;
    ++diag_.frames;

    // The train's own step along the track, as BVE tells its safety system plugin (when the vehicle has one).
    bool atsOk = false;
    {
        const AtsClock ck = atsClock();
        if (ck.valid && atsLastValid_) {
            atsStep_[1] = atsStep_[0];
            atsStep_[0] = ck.calls != atsLastCalls_ ? ck.location - atsLastLoc_ : 0.0;
            atsOk = true;
        }
        atsLastValid_ = ck.valid;
        atsLastLoc_ = ck.location;
        atsLastCalls_ = ck.calls;
    }

    // ---- stage A: is it still the same world?
    // Every mesh drawn is newer than all meshes of the last frame that drew anything: another
    // scenario (or the same one loaded again). This also holds when the frames in between drew
    // nothing (a loading screen): then prev_ is empty and the check below has nothing to compare.
    size_t objects = 0;
    {
        uint32_t lo = UINT32_MAX, hi = 0;
        countCur_.assign(nextMesh_, 0);
        for (const Seen& s : cur) {
            if ((s.flags & blf::INST_SKY) || s.mesh >= nextMesh_) continue;
            ++objects;
            ++countCur_[s.mesh];
            lo = std::min(lo, s.mesh), hi = std::max(hi, s.mesh);
        }
        const uint32_t last = lastDrawnMaxMesh_;
        if (objects) lastDrawnMaxMesh_ = hi;
        // What is already decided is settled here, whatever follows: a scenario was loaded
        // (ensureScenario, at the start of this frame - a scenario loaded again may come with the
        // meshes already known and at the same place, so nothing below would see it).
        const char* const forced = forceNewWorld_;
        const bool scenarioStart = forcedByScenario_;
        forceNewWorld_ = nullptr;
        forcedByScenario_ = false;
        if (forced) {
            startNewWorld(forced, scenarioStart);
            return;
        }
        // (A world that has taken nothing into its map yet is not replaced, here or below: there is nothing of
        // another scene in it. Until 2026-12-09 the world a scenario's loading had just started was started once
        // more, 50 to 180 ms later, by the first frame that drew the new scenario - "every object drawn is new".)
        if (!worldFresh_ && objects >= 8 && last && lo > last) {
            startNewWorld("every object drawn is new (another scenario?)");
            return;
        }
    }
    const bool havePrev = !prev_.empty();
    if (havePrev) {
        // meshes drawn in both frames (mesh ids are small consecutive numbers)
        countPrev_.assign(nextMesh_, 0);
        bool prevObjects = false;
        for (size_t i = 0; i < prev_.size(); ++i) {
            const Seen& s = prev_[i];
            if ((s.flags & blf::INST_SKY) || s.mesh >= nextMesh_) continue;
            prevObjects = true;
            ++countPrev_[s.mesh];
        }
        // ... and in the order they were drawn in, mesh by mesh (prevOrder_ from prevStart_[mesh] on): stage B4
        prevStart_.assign((size_t)nextMesh_ + 1, 0);
        for (uint32_t m = 0; m < nextMesh_; ++m) prevStart_[m + 1] = prevStart_[m] + countPrev_[m];
        prevOrder_.resize(prevStart_[nextMesh_]);
        occCur_.assign(prevStart_.begin(), prevStart_.end() - 1);
        for (size_t i = 0; i < prev_.size(); ++i) {
            const Seen& s = prev_[i];
            if (!(s.flags & blf::INST_SKY) && s.mesh < nextMesh_) prevOrder_[occCur_[s.mesh]++] = (uint32_t)i;
        }
        size_t shared = 0;
        for (const Seen& s : cur)
            if (!(s.flags & blf::INST_SKY) && s.mesh < nextMesh_ && countPrev_[s.mesh]) ++shared;
        // Not one mesh of the previous frame drawn again: another scenario (or the same one loaded
        // again) - its meshes are all new. Without this the world went on as the old one: the new
        // scenario's heading, clock, rules and signals were never read (review 2026-11-30). (Only
        // when nothing at all is shared: in a tunnel of repeated pieces no mesh is unique, but many are shared.)
        if (!worldFresh_ && objects >= 8 && shared == 0 && prevObjects) {
            startNewWorld("no object of the last frame is drawn any more (another scenario?)");
            return;
        }
    }
    // Nothing that was drawn before is left on the map (sweepObjects), and objects are drawn again: a new scene
    // as far as anything here can tell (a loading screen's few objects, drawn once, and seconds later the
    // scenery). The application has to hear of it like of any other: what it holds of the old scene goes, and what
    // is drawn now is there at once instead of fading in as if it had come into range. (For a day, 2026-12-09, the
    // world just went on with the emptied map: at the start of a scenario the far scenery dissolved in.)
    if (mapEmptied_ && objects) {
        startNewWorld("the map was empty: what is drawn now is a new scene");
        return;
    }
    if (worldFresh_ || !objects) return;  // nothing in the map yet: the camera stays at the origin of the new world
    ++trackSinceNew_;
    // what the candidates were made from, for the event lines ([Test] TrackLog)
    struct {
        size_t b3Eligible = 0, b3Xs = 0, b4Uniques = 0, b4Xs = 0;
        std::vector<uint32_t> b3Votes, b4Votes;
        uint32_t invFail = 0;
    } ev;
    // the widths of this frame's votes: as wide as BVE's matrices are coarse here (noiseScale)
    const Widths wd{std::max(kVotePos, 4.0 * fixPos(0)), kVoteRot, noiseScale(), std::max(kMidRot, fixRot())};

    auto slotObj = [&](size_t i, const Seen& s) -> const Obj* {
        if (i >= slot_.size() || !slot_[i]) return nullptr;
        const uint32_t j = slot_[i] - 1;
        if (j >= objs_.size()) return nullptr;
        const Obj& o = objs_[j];
        return (o.state != kObjFree && o.mesh == s.mesh && o.material == s.material) ? &o : nullptr;
    };

    // ---- standing still (or paused): BVE sends the fixed objects' matrices bit for bit as before. The camera is
    // then the last one, bit for bit: any estimate would add noise that shows as a trembling picture when zoomed
    // in. (A few may differ - what begins to move is found by placeFrame - but while nearly all are the same,
    // the camera has not moved by more than the rounding of the game's matrices.)
    {
        const size_t step = std::max<size_t>(objects / 400, 1);
        size_t n = 0;
        uint32_t same = 0, changed = 0;
        for (size_t i = 0; i < cur.size(); ++i) {
            const Seen& s = cur[i];
            if (s.flags & blf::INST_SKY) continue;
            if (n++ % step) continue;
            const Obj* o = slotObj(i, s);
            if (!o || o->state != kObjFixed) continue;
            if (memcmp(o->raw, s.w, sizeof s.w) == 0) ++same;
            else ++changed;
        }
        if (same >= 8 && changed * 8 <= same) {
            still_ = true;
            trackKind = '=';
            trackCandidates = same + changed;
            trackInliers = same;
            memcpy(viewPrev_, view_, sizeof view_);  // (the step of this frame is none: the next frame's "constant speed" is standing)
            trackStepLast_ = 0;
            ++diag_.stillFrames;
            return;
        }
    }

    // ---- stage B: candidates for the camera of this frame (world -> camera)
    struct Cand {
        double v[16], inv[16];
        char kind;
        uint32_t score = 0;
        uint32_t tight = 0;  // of the score, the draws it leaves where the map has them (stage C)
        uint32_t last = 0;   // of the score, the draws at objects that were drawn in the last frame
        uint32_t mover = 0;  // of the draws that are not on the map, those of a kind that has moving objects
        double step = 0;  // how far its camera is from the last frame's
    };
    std::vector<Cand> cands;
    auto addCand = [&](const double* v, char kind) {
        Cand c;
        memcpy(c.v, v, sizeof c.v);
        if (!invAffine(c.v, c.inv)) return;
        for (const Cand& o : cands) {  // the same camera again (standing: all of them are)
            double pos, rot;
            deviation(o.inv, c.inv, pos, rot);
            if (pos < 1e-5 && rot < 1e-7) return;
        }
        c.kind = kind;
        const double x = c.inv[12] - viewInv_[12], y = c.inv[13] - viewInv_[13], z = c.inv[14] - viewInv_[14];
        c.step = std::sqrt(x * x + y * y + z * z);
        cands.push_back(c);
    };
    {
        // B1: the step of the last frame once more (constant speed). B2: no step (standing).
        double pinv[16], dlast[16], v1[16];
        if (invAffine(viewPrev_, pinv)) {
            mul4(pinv, view_, dlast);  // D = V(t-2)^-1 V(t-1)
            mul4(view_, dlast, v1);    // V(t-1) D
            orthonormalize(v1);
            addCand(v1, '1');
        }
        addCand(view_, '2');
    }
    std::vector<Xf> xs;
    std::vector<std::array<double, 16>> groups;
    {
        // B3: objects that can be told apart - drawn once in this frame, and the map has one of that mesh. Each
        // says where the camera is by itself (camera -> world = W^-1 M), whatever the last frame was: this is the
        // candidate that is right after the view was turned quickly.
        auto one = [&](const Seen& s) -> const Obj* {
            if ((s.flags & blf::INST_SKY) || s.mesh >= nextMesh_ || countCur_[s.mesh] != 1) return nullptr;
            if (s.mesh >= meshCount_.size() || meshCount_[s.mesh] != 1 || meshOne_[s.mesh] == kNoObj) return nullptr;
            const Obj& o = objs_[meshOne_[s.mesh]];
            return (o.mesh == s.mesh && o.material == s.material && (o.state == kObjFixed || o.state == kObjTentative)) ? &o : nullptr;
        };
        size_t eligible = 0;
        for (const Seen& s : cur) eligible += one(s) ? 1 : 0;
        const size_t step = std::max<size_t>(eligible / 160, 1);
        size_t n = 0;
        for (const Seen& s : cur) {
            const Obj* o = one(s);
            if (!o || n++ % step) continue;
            double w[16], winv[16];
            toDouble(s.w, w);
            if (!invAffine(w, winv)) {
                ++ev.invFail;
                continue;
            }
            Xf x;
            mul4(winv, o->M, x.m);
            x.dist = camDist(s.w);
            xs.push_back(x);
            if (xs.size() >= 200) break;
        }
        ev.b3Eligible = eligible;
        ev.b3Xs = xs.size();
        topGroups(xs, 2, wd, groups, &ev.b3Votes);
        for (const auto& g : groups) {
            double v[16];
            if (invAffine(g.data(), v)) addCand(v, '3');
        }
    }
    if (havePrev) {
        // B4: the motion since the last frame, D = W(t-1)^-1 W(t) - the same for everything that stands still, and
        // it needs no map. Which draw of the last frame was this draw's object? BVE draws in a stable order, so the
        // n-th draw of a mesh was about the n-th one of that mesh in the last frame - not exactly, when one of them
        // came into or went out of the list before it. Of those near it in that order, it was the one that the
        // last frame's motion would have brought closest to where the draw is now: the step of a frame differs
        // from the last one by centimetres, the pieces of a kind stand metres apart.
        // (Until 2026-12-05 only meshes drawn once in both frames were asked. A tunnel of repeated pieces has
        // none. There the camera was found only by B1, that is while two frames in a row took equally long, and
        // was lost the first time they did not (after some minutes of running), and then a new world every
        // frame, since a new world's second frame had nothing but "standing" to try.)
        // What cannot be told this way: after a frame that took very long (the step many times the last one),
        // in a place where every piece repeats at the same distance, the motion may be taken a whole number of
        // pieces short or long. With an object that occurs once (B3), or the train's own step from its safety
        // system plugin, that is found out.
        // Objects known to move say nothing about the camera and are left out - unless hardly anything else
        // is there (the second pass).
        // kNear: how far off in the order of its mesh the draw of the last frame is looked for. At 0.6 m a frame
        // one piece comes and one goes per frame at most; the width only bounds the work (a mesh may be drawn
        // thousands of times: trees).
        constexpr uint32_t kNear = 24;
        double pinv[16], dlast[16];
        if (invAffine(viewPrev_, pinv)) mul4(pinv, view_, dlast);  // D of the last frame: V(t-2)^-1 V(t-1)
        else memcpy(dlast, kId, sizeof dlast);
        size_t pairs = 0;
        for (const Seen& s : cur) pairs += (!(s.flags & blf::INST_SKY) && s.mesh < nextMesh_ && countPrev_[s.mesh]) ? 1 : 0;
        const size_t step = std::max<size_t>(pairs / 160, 1);
        xs.clear();
        for (int pass = 0; pass < 2 && xs.size() < 3; ++pass) {
            xs.clear();
            occCur_.assign(nextMesh_, 0);
            size_t n = 0;
            for (size_t i = 0; i < cur.size(); ++i) {
                const Seen& s = cur[i];
                if ((s.flags & blf::INST_SKY) || s.mesh >= nextMesh_) continue;
                const uint32_t k = occCur_[s.mesh]++;  // this is the k-th draw of its mesh
                const uint32_t had = countPrev_[s.mesh];
                if (!had) continue;
                if (pass == 0) {
                    const Obj* o = slotObj(i, s);
                    if (o && o->state == kObjMoving) continue;
                }
                if (n++ % step) continue;
                const uint32_t from = k > kNear ? k - kNear : 0, to = std::min(had, k + kNear + 1);
                const Seen* was = nullptr;
                double nearest = 1e300;
                for (uint32_t q = from; q < to; ++q) {
                    const Seen& c = prev_[prevOrder_[prevStart_[s.mesh] + q]];
                    if (c.material != s.material) continue;
                    // the origin of W(t-1) D: where the last frame's motion brings it
                    double at[3];
                    for (int a = 0; a < 3; ++a) at[a] = c.w[12] * dlast[a] + c.w[13] * dlast[4 + a] + c.w[14] * dlast[8 + a] + dlast[12 + a];
                    const double x = at[0] - s.w[12], y = at[1] - s.w[13], z = at[2] - s.w[14];
                    const double d2 = x * x + y * y + z * z;
                    if (d2 < nearest) nearest = d2, was = &c;
                }
                if (!was) continue;
                double wp[16], wc[16], inv[16];
                toDouble(was->w, wp);
                toDouble(s.w, wc);
                if (!invAffine(wp, inv)) {
                    ++ev.invFail;
                    continue;
                }
                Xf x;
                mul4(inv, wc, x.m);
                x.dist = 0;  // (a motion in camera space: the same for near and far)
                xs.push_back(x);
                if (xs.size() >= 200) break;
            }
        }
        ev.b4Uniques = pairs;
        ev.b4Xs = xs.size();
        groups.clear();
        topGroups(xs, 3, wd, groups, &ev.b4Votes);
        for (const auto& g : groups) {
            double v[16];
            mul4(view_, g.data(), v);  // V(t) = V(t-1) D
            orthonormalize(v);
            addCand(v, '4');
        }
    }

    // ---- stage C: which candidate puts most of what is drawn onto the map? Draws of every kind count, not
    // only the meshes that can be told apart: a place made of repeated pieces is judged as well, and a train
    // with more parts than the scenery has distinct meshes cannot take the camera with it.
    std::vector<uint32_t> sample;
    bool askedAll;
    {
        const size_t step = std::max<size_t>(objects / 300, 1);
        size_t n = 0;
        for (size_t i = 0; i < cur.size(); ++i)
            if (!(cur[i].flags & blf::INST_SKY) && n++ % step == 0) sample.push_back((uint32_t)i);
        askedAll = step == 1;
    }
    // A point is a draw found within the width it is looked for with; of those, `tight` counts the ones the candidate
    // leaves within the width that tells a fixed object from one that has begun to move (placeFrame): with a camera a
    // few millimetres off, all of them are found, but the near ones would be taken for moving ones.
    const double rotFix = fixRot();
    uint32_t bestScore = 0;
    std::unordered_map<uint64_t, uint32_t> offMap;  // per kind (mesh, material) that has moving objects: the draws of it that are not on the map
    auto scoreCands = [&]() {
        bestScore = 0;
        for (Cand& c : cands) {
            c.score = c.tight = c.last = c.mover = 0;
            offMap.clear();
            for (uint32_t i : sample) {
                const Seen& s = cur[i];
                double w[16], C[16];
                toDouble(s.w, w);
                mul4(w, c.inv, C);
                const double d = camDist(s.w);
                const uint32_t j = findPlaced(s, C, matchPos(d), kMatchRot, i, false, false);
                if (j == kNoObj) {
                    if (movers_.count(s.mesh)) ++offMap[(uint64_t)s.mesh << 32 | s.material];
                    continue;
                }
                ++c.score;
                if (objs_[j].usedFrame == lastStaticsFrame_) ++c.last;  // (the frame lastStatics_ counts)
                double pos, rot;
                deviation(C, objs_[j].M, pos, rot);
                if (pos <= std::min(fixPos(d) + objs_[j].loose, matchPos(d)) && rot <= rotFix + objs_[j].looseRot) ++c.tight;
            }
            // (no more of a kind than it has moving objects: one rail that moves for a moment does not make every
            // rail of another place "a moving object's kind")
            for (const auto& [kind, n] : offMap) {
                uint32_t have = 0;
                if (auto it = movers_.find((uint32_t)(kind >> 32)); it != movers_.end())
                    for (uint32_t k : it->second)
                        if (objs_[k].material == (uint32_t)kind) ++have;
                c.mover += std::min(n, have);
            }
            bestScore = std::max(bestScore, c.score);
        }
    };
    scoreCands();
    // Not one of the draws asked is on the map: before that is taken for "none at all" (below), all draws are
    // asked. A map of 20 objects in a frame of 900 draws - a scenario that loads - can lie between the draws asked.
    if (bestScore == 0 && !askedAll) {
        sample.clear();
        for (size_t i = 0; i < cur.size(); ++i)
            if (!(cur[i].flags & blf::INST_SKY)) sample.push_back((uint32_t)i);
        askedAll = true;
        scoreCands();
    }
    trackSample = (uint32_t)sample.size();
    trackScore = bestScore;
    // [Test] TrackLog: one line for a frame worth looking at (a new world, the frames after one, a camera that
    // steps much further than before), with what each candidate was and a few of the draws asked.
    auto tell = [&](const char* why, const Cand* taken) {
        if (!trackLog_ || !trackEvLeft_) return;
        --trackEvLeft_;
        char list[400];
        size_t at = 0;
        list[0] = 0;
        for (const Cand& c : cands) {
            const int k = snprintf(list + at, sizeof list - at, " %c:%u/%u/%u:%.4fm", c.kind, c.score, c.tight, c.last, c.step);
            if (k < 0 || (size_t)k >= sizeof list - at) break;
            at += (size_t)k;
        }
        auto votes = [](const std::vector<uint32_t>& v) { return v.empty() ? 0u : v[0]; };
        log("trackev: %s | frame %u, %u since the new world | objects %zu draws %zu last frame %zu asked %zu | cameras (kind:points/fitting/at last frame's:step)%s | took %c | "
            "told apart on the map: %zu, used %zu, largest group %u of %zu groups | drawn once in both frames: %zu, used %zu, largest group %u of %zu groups | "
            "matrices not invertible %u | last step %.4f m | fixed last frame %u map %zu",
            why, trackFrame_, trackSinceNew_, objects, cur.size(), prev_.size(), sample.size(), list, taken ? taken->kind : '-',
            ev.b3Eligible, ev.b3Xs, votes(ev.b3Votes), ev.b3Votes.size(), ev.b4Uniques, ev.b4Xs, votes(ev.b4Votes), ev.b4Votes.size(),
            ev.invFail, trackStepLast_, lastStatics_, mapSize);
        // a few of the draws asked: where BVE has them (camera space), and the object of that place in the list
        for (size_t k = 0; k < sample.size() && k < 5; ++k) {
            const size_t i = sample[k * (sample.size() / 5 ? sample.size() / 5 : 1) % sample.size()];
            const Seen& d = cur[i];
            const Obj* o = slotObj(i, d);
            const uint32_t inMap = d.mesh < meshCount_.size() ? meshCount_[d.mesh] : 0;
            const float* pw = (havePrev && i < prev_.size()) ? prev_[i].w : nullptr;
            log("trackev:   draw %zu mesh %u (drawn %u times, the map has %u) at %.4f %.4f %.4f | the draw of this place last frame: %s%.4f %.4f %.4f | its object: %s at %.4f %.4f %.4f",
                i, d.mesh, d.mesh < countCur_.size() ? countCur_[d.mesh] : 0, inMap, d.w[12], d.w[13], d.w[14],
                pw ? (prev_[i].mesh == d.mesh ? "" : "(another mesh) ") : "(none) ", pw ? pw[12] : 0.f, pw ? pw[13] : 0.f, pw ? pw[14] : 0.f,
                !o ? "none" : o->state == kObjFixed ? "fixed" : o->state == kObjTentative ? "tentative" : "moving", o ? o->M[12] : 0.0, o ? o->M[13] : 0.0, o ? o->M[14] : 0.0);
        }
    };
    // Hardly anything is where the map has it, with any camera: the scene was replaced (a jump to another place, a
    // change of the view). The known ones must be few against the last frame as well: while a scenario loads the
    // list grows many times over within a few frames, where everything
    // of the frame before is still there. (Small scenes: only when nothing at all is known.)
    {
        const size_t n = sample.size();
        const bool few = n >= 50 && bestScore * 5 < n && (uint64_t)bestScore * objects * 5 < (uint64_t)lastStatics_ * n && lastStatics_ >= 50;
        // Nothing at all is where the map has anything: no camera has any support, whatever the last frame knew.
        // (Until 2026-12-09 this, too, was asked only when the last frame had fixed objects. A jump by distance
        // on one route, vehicle without a plugin, went through one frame of 11 objects, of which a candidate
        // 760 m away found 2; in the next frame nothing was known, the last frame had nothing fixed, so the world
        // went on - with the constant-speed candidate, the first of the list, taken without a single point: a
        // camera running away by 760 m a frame, all 2,000 objects of the new place moving ones, and no way back,
        // since from then on no frame had a fixed object. A camera nothing supports is not a camera.)
        const bool none = n >= 8 && bestScore == 0;
        // (For some hours on 2026-12-05 this was not done in the 30 frames after a new world, against a new
        // world every frame. That was the wrong end: while a scenario loads, the small scene of the first frames
        // is replaced by the real one within a second, and without a new world all thousands of objects of it
        // were taken for moving ones and stayed that for tens of seconds. What had made a new world every frame was that a
        // new world's second frame had no candidate; stage B4 gives one now.)
        if (few || none) {
            log("track: the scene does not go on - the best of %zu cameras puts %u of %zu draws asked onto the map (%zu objects drawn, the last frame had %u fixed ones)",
                cands.size(), bestScore, n, objects, lastStatics_);
            tell("new world", nullptr);
            startNewWorld(none ? "no object drawn is where the map has it (a jump, or the scene was replaced)"
                               : "hardly any object drawn is where the map has it (a jump or a change of the view)");
            return;
        }
    }
    // Among those within a tenth of the best. With the train's own step (atsOk): every candidate whose step is the
    // train's within `width` is the train's own motion, and of those the one that fits best is taken - the one that
    // leaves the most draws where the map has them (tight) - and only then the one whose step is nearest to the
    // train's. The train's step only tells the camera's motion from another train's; it does not rank the
    // candidates that agree with it: after a jump the camera still sinks by 8 to 9 mm a frame while the train stands,
    // and "nearest to the train's step" took the candidate without a step, 9 mm off, which made 10,000 to 20,000
    // fixed objects moving ones for a quarter of a second (until 2026-12-07). Without the train's step (a vehicle
    // without a safety system plugin) all of them are asked the same way: the one that fits best, and among equals
    // the one nearest to the step of the last frame (the first candidate). (Until 2026-12-09 only that nearness was
    // asked then, for fear of another train's consensus - but the train's step does not keep that out either: its
    // width is centimetres, and a candidate that still has nine tenths of the points is millimetres from the
    // camera's. What keeps it out, with or without the plugin, is that the scenery has more draws than a train.)
    auto atsDiff = [&](const Cand& c) { return std::min(std::fabs(c.step - std::fabs(atsStep_[0])), std::fabs(c.step - std::fabs(atsStep_[1]))); };
    const double ds = std::min(std::fabs(atsStep_[0]), std::fabs(atsStep_[1]));
    const double width = std::max(0.05, 0.3 * ds);
    const Cand* take = nullptr;
    {
        const double b1[3] = {cands[0].inv[12], cands[0].inv[13], cands[0].inv[14]};
        double bestKey = 1e300;
        bool bestOwn = false;
        for (const Cand& c : cands) {
            if ((uint64_t)c.score * 10 < (uint64_t)bestScore * 9) continue;
            const double x = c.inv[12] - b1[0], y = c.inv[13] - b1[1], z = c.inv[14] - b1[2];
            const double key = atsOk ? atsDiff(c) : std::sqrt(x * x + y * y + z * z);
            const bool own = !atsOk || key <= width;
            bool better = !take || key < bestKey;
            if (take && own != bestOwn) better = own;
            else if (take && own && c.tight != take->tight) better = c.tight > take->tight;
            if (better) bestKey = key, bestOwn = own, take = &c;
        }
    }
    if (atsOk) {
        // The camera rides with the train: a candidate whose step is not the train's is something else's motion
        // (the consensus of another train's parts). Another one that fits and still has half the points is taken.
        if (atsDiff(*take) > width) {
            const Cand* fit = nullptr;
            for (const Cand& c : cands)
                if (atsDiff(c) <= width && c.score * 2 >= take->score && (!fit || c.score > fit->score)) fit = &c;
            if (fit) {
                static int told = 0;
                if (told++ < 20)
                    log("track: the consensus moved %.3f m but the train %.3f m - took the candidate that fits (%u points against %u)", take->step, atsStep_[0], fit->score, take->score);
                take = fit;
                ++diag_.took;
            }
        }
        diag_.atsDiffMax = std::max(diag_.atsDiffMax, atsDiff(*take));
    }
    // A step no ride makes from one frame to the next - longer than a metre and four times the last one - is a
    // jump, or a frame that took long. The world goes on over it only if the map is still this scene: of the fixed
    // objects of the last frame, at least a fifth must be found (as many as the candidate's share of the draws
    // asked says). After a frame that took long, and after a jump by a few hundred metres, most of them are;
    // after a jump to another place the candidate's points are coincidence - the same rails and poles at the same
    // spacing (seen on a jump of some tens of kilometres: a quarter of the draws "found" some tens of metres on), or two
    // objects of the few that BVE draws in the frame in the middle of a jump (seen as well). Both
    // went on as the old world until 2026-12-09: the first rule above asks for fewer than a fifth of the draws,
    // and for 50 draws asked. (What that left: the new place stood somewhere in the old world's coordinates, the
    // UE application was not told that the scene had been replaced, and the world's heading went on from the
    // old place.)
    // Both sides are asked: few of the last frame's objects are found (the draws at objects that were drawn in
    // the last frame - not at ones the map has kept from further back), and not all that is drawn now is on the
    // map - all: nine in ten, the measure the candidates are compared by; what comes into range in a frame is a
    // few in a hundred. A frame that took long where BVE stops drawing most of the scene - all that is still
    // drawn is where it was - is no jump. (Half of the draws would not do as the measure: of the handful of draws
    // of a frame in the middle of a jump, half can lie on pieces that repeat.) Draws of a kind that has moving
    // objects are left out of "all that is drawn", as many as the kind has moving objects: the map cannot have
    // them, a train that is passing is no sign of another scene.
    const bool longStep = take->step > 1.0 && take->step > 4.0 * trackStepLast_;
    if (longStep && lastStatics_ >= 8 && sample.size() >= 8 &&
        (uint64_t)take->last * objects * 5 < (uint64_t)lastStatics_ * sample.size() && (uint64_t)take->score * 10 < (uint64_t)(sample.size() - take->mover) * 9) {
        log("track: a step of %.1f m, and of the %u fixed objects of the last frame about %llu are found (%u of %zu draws asked are on the map, %u of them at objects of the last frame; %zu objects drawn)",
            take->step, lastStatics_, (unsigned long long)((uint64_t)take->last * objects / sample.size()), take->score, sample.size(), take->last, objects);
        tell("new world", take);
        startNewWorld("a jump: a long step, and hardly any fixed object of the last frame is found");
        return;
    }
    if (trackSinceNew_ <= 3) tell("after a new world", take);
    else if (longStep) tell("a long step", take);
    trackStepLast_ = take->step;
    trackKind = take->kind;
    ++diag_.kinds[take->kind >= '1' && take->kind <= '4' ? take->kind - '1' : 4];
    if (bestScore < diag_.scoreMin) diag_.scoreMin = bestScore, diag_.sampleAtMin = (uint32_t)sample.size();

    // ---- stage D: the camera from the map. Every fixed object that is drawn says where the camera is
    // (camera -> world = W^-1 M: the object's distance from the camera is the lever its rounding works on, not its
    // distance from the origin of the world); the mean of those at the middle value is the camera of this frame.
    // Nothing is carried over from the frame before, so nothing adds up: the place and the turn cannot drift.
    double oldView[16];
    memcpy(oldView, view_, sizeof view_);
    {
        const size_t step = std::max<size_t>(objects / 400, 1);
        size_t n = 0;
        xs.clear();
        for (size_t i = 0; i < cur.size(); ++i) {
            const Seen& s = cur[i];
            if ((s.flags & blf::INST_SKY) || n++ % step) continue;
            double w[16], C[16], winv[16];
            toDouble(s.w, w);
            mul4(w, take->inv, C);
            const double d = camDist(s.w);
            const uint32_t j = findPlaced(s, C, matchPos(d), kMatchRot, i, false, true);
            if (j == kNoObj || !invAffine(w, winv)) continue;
            Xf x;
            mul4(winv, objs_[j].M, x.m);
            x.dist = d;
            xs.push_back(x);
        }
        std::vector<const Xf*> all(xs.size());
        for (size_t i = 0; i < xs.size(); ++i) all[i] = &xs[i];
        double p[16];
        const uint32_t tight = xs.size() >= 8 ? meanAtMiddle(all, false, wd, p) : 0;
        trackCandidates = (uint32_t)xs.size();
        trackInliers = tight;
        if (tight >= 8) {
            memcpy(viewInv_, p, sizeof p);
            invAffine(viewInv_, view_);
        } else {
            // the start of a world, or all of the scenery replaced: the candidate itself
            memcpy(view_, take->v, sizeof view_);
            memcpy(viewInv_, take->inv, sizeof viewInv_);
        }
    }
    memcpy(viewPrev_, oldView, sizeof oldView);
    {
        // step of the camera since the last frame; not counted across a new world (and not on the first frame).
        // r: largest change of an element of the rotation (about the angle in radians for small turns);
        // t: how far the camera itself moved, metres - its position is the inverse view's translation.
        // (Until 2026-12-06 t was the change of the view matrix's own translation, which is the camera's
        // position turned by its rotation: far from our world's origin a small turn made it 20-300 m.)
        double r = 0;
        for (int k = 0; k < 11; ++k) r = std::max(r, std::fabs(view_[k] - camLast_[k]));
        const double dx = viewInv_[12] - camPosLast_[0], dy = viewInv_[13] - camPosLast_[1], dz = viewInv_[14] - camPosLast_[2];
        const double t = std::sqrt(dx * dx + dy * dy + dz * dz);
        memcpy(camLast_, view_, sizeof camLast_);
        for (int k = 0; k < 3; ++k) camPosLast_[k] = viewInv_[12 + k];
        if (camLastWorld_ == trackResets) {
            jitterRot = std::max(jitterRot, r);
            jitterPos = std::max(jitterPos, t);
        }
        camLastWorld_ = trackResets;
    }
}

// ---------------------------------------------------------------- stage E: every draw gets its object

void UeLink::placeFrame(const std::vector<Seen>& cur, double now) {
    placed_.assign(cur.size(), Placed{});
    if (slot_.size() < cur.size()) slot_.resize(cur.size(), 0);
    unplaced_.clear();
    mapNew = 0;
    const bool measure = trackLog_ && !still_;
    // how far the fixed objects are found off their places this frame, metres and turn (noisePos_, noiseRot_)
    noiseSeen_.clear();
    noiseSeenRot_.clear();
    uint32_t noiseAsked = 0;
    const uint32_t noiseEvery = std::max<uint32_t>(lastStatics_ / 1000, 1);  // (about a thousand of them, from all of the list)
    const double rotFix = fixRot();
    uint32_t drawsAll = 0, drawsMoving = 0;  // (kLostSec)
    auto matched = [&](size_t i, uint32_t j, bool dynamic) {
        placed_[i].obj = j;
        placed_[i].dynamic = dynamic;
        slot_[i] = j + 1;
        drawsMoving += dynamic ? 1 : 0;
    };
    for (size_t i = 0; i < cur.size(); ++i) {
        const Seen& s = cur[i];
        if (s.flags & blf::INST_SKY) {
            slot_[i] = 0;
            continue;
        }
        ++drawsAll;
        // Standing: the fixed object of this place in the list, when BVE's matrix has the same bits, is where it was.
        if (still_ && slot_[i]) {
            const uint32_t j = slot_[i] - 1;
            if (j < objs_.size()) {
                Obj& o = objs_[j];
                // (not one that is beyond its width and being asked whether it moves - o.off, below: its matrix of the
                // last frame is not where the map has it)
                if (o.state == kObjFixed && !o.off && o.usedFrame != trackFrame_ && o.mesh == s.mesh && o.material == s.material && memcmp(o.raw, s.w, sizeof s.w) == 0) {
                    o.usedFrame = trackFrame_;
                    o.seenAt = now;
                    placed_[i].obj = j;
                    continue;
                }
            }
        }
        double w[16], C[16];
        toDouble(s.w, w);
        mul4(w, viewInv_, C);  // where the draw is in the world: C = W V^-1
        const double d = camDist(s.w);
        // an object of the map at this place (one draw an object: the same model twice at one place is two objects)
        uint32_t j = findPlaced(s, C, matchPos(d), kMatchRot, i, true, false);
        if (j != kNoObj) {
            Obj& o = objs_[j];
            double pos, rot;
            deviation(C, o.M, pos, rot);
            if (measure && o.state == kObjFixed) {
                std::vector<float>& e = diag_.err[d < 50 ? 0 : d < 200 ? 1 : d < 1000 ? 2 : 3];
                if (e.size() < 400000) e.push_back((float)pos);
                diag_.rotMax = std::max(diag_.rotMax, rot);
            }
            // (its own width on top, but never beyond the width it is looked for with)
            const double wp = std::min(fixPos(d) + o.loose, matchPos(d)), wr = rotFix + o.looseRot;
            const bool within = pos <= wp && rot <= wr;
            // Beyond its width, but found (within the width it is looked for with): the draws in a row it has
            // been so (in a row: not drawn in the frame before, the count starts anew), where it was in the
            // first of them and when (rest, restSince), and the furthest it was off since (offPos, offRot).
            const int off = within ? 0 : std::min((o.usedFrame + 1 == trackFrame_ ? o.off : 0) + 1, 255);
            if (off == 1) {
                memcpy(o.rest, C, sizeof o.rest);
                o.restSince = now;
                o.offPos = (float)pos, o.offRot = (float)rot;
            } else if (off > 1)
                o.offPos = std::max(o.offPos, (float)pos), o.offRot = std::max(o.offRot, (float)rot);
            // the scatter of the fixed objects (noisePos_): the draws within their width and the first one beyond
            // it - not the ones watched below, which may be something that creeps away
            if (o.state == kObjFixed && !still_ && off <= 1 && noiseAsked++ % noiseEvery == 0 && noiseSeen_.size() < 2048) {
                noiseSeen_.push_back((float)pos);
                noiseSeenRot_.push_back((float)rot);
            }
            // What it is, beyond its width:
            // - not yet for kOffFrames draws in a row: one coarse matrix, not motion - it stays what it is, where
            //   the map has it;
            // - from then on it is asked the way a moving object is asked whether it has come to rest, only
            //   without making it one: has it gone on from where it was in the first of those draws, by more
            //   than its width? Then it moves, and is a moving object from this draw on (a train that departs:
            //   after two to three widths, 1 to 3 mm). Does it stay there for kRestSec? Then that is how coarse
            //   its matrix is where the camera is now: its own width is raised to cover the furthest it was seen
            //   off, and it stays the fixed object it is - as an object that came to rest without having left
            //   its place has it raised, but without a quarter of a second as a moving object (a component of
            //   its own in the UE application, and back). Unless it stands further off than a matrix can be
            //   coarse (kLooseMost): then it has moved there and stopped.
            // (2026-12-09, one route, vehicle without a plugin, 27 km from the origin of BVE's coordinates,
            // where the last bit of a position is 1.95 mm: objects were found 1.6 to 2.0 mm off - one step - for
            // many frames in a row, against a width of 1.0 to 1.9 mm, six times what nine in ten show. A
            // thousand of them a minute were taken for moving objects, with the three draws in a row alone.
            // First answer, the same day: the width raised at once after the three draws. But a width that
            // follows what is seen follows a slow motion as well - a departing train stayed "fixed", drawn
            // where it had stood, until it was beyond the width it is looked for with, 5 mm or more.)
            bool stays = within, widened = false;
            if (!within) {
                if (off < kOffFrames) stays = true;
                else {
                    double p2, r2;
                    deviation(C, o.rest, p2, r2);
                    if (p2 > wp || r2 > wr) stays = false;                   // it goes on: it moves
                    else if (now - o.restSince < kRestSec) stays = true;     // (it may yet go on)
                    else if (o.offPos <= kLooseMost && o.offRot <= kLooseRotMost) {
                        if (o.offPos > fixPos(d) + o.loose) o.loose = (float)std::min(kLooseMost, std::max((double)o.loose, kLooseK * o.offPos));
                        if (o.offRot > wr) o.looseRot = (float)std::min(kLooseRotMost, std::max((double)o.looseRot, kLooseK * o.offRot));
                        stays = widened = true;
                        ++diag_.loosened;
                    }
                }
            }
            o.off = widened ? 0 : (uint8_t)off;
            if (stays && !within && !widened) ++diag_.doubted;
            if (stays) {
                // where the map has it: the registered placement goes out, the same bits every frame
                if (within && o.state == kObjFixed) trackErrPos = std::max(trackErrPos, pos), trackErrRot = std::max(trackErrRot, rot);
                if (within) o.state = kObjFixed;  // (a tentative one is confirmed)
                o.usedFrame = trackFrame_;
                o.seenAt = now;
                memcpy(o.raw, s.w, sizeof o.raw);
                matched(i, j, false);
            } else {
                if (trackLog_) {
                    // which width it has passed and by how much ([Test] TrackLog: the counts of the second, a few lines)
                    const bool overPos = pos > wp, overRot = rot > wr;
                    ++(overPos && overRot ? diag_.movedBoth : overPos ? diag_.movedPos : diag_.movedRot);
                    if (o.state == kObjTentative) ++diag_.movedTent;
                    if (overPos) ++diag_.movedOver[pos <= 1.5 * wp ? 0 : pos <= 2 * wp ? 1 : pos <= 4 * wp ? 2 : 3];
                    if (diag_.movedTold < 6) {
                        ++diag_.movedTold;
                        log("trackmove: mesh %u material %u (%s, drawn %u times) %.1f m from the camera, %.1f m from the world's origin: off by %.3f mm (width %.3f, of it its own %.3f), turn %.2e (width %.2e)",
                            s.mesh, s.material, o.state == kObjTentative ? "tentative" : "fixed", s.mesh < countCur_.size() ? countCur_[s.mesh] : 0, d,
                            std::sqrt(C[12] * C[12] + C[13] * C[13] + C[14] * C[14]), pos * 1000.0, wp * 1000.0, o.loose * 1000.0, rot, wr);
                    }
                }
                toMoving(j, s, C, now);  // it has begun to move
                matched(i, j, true);
            }
            continue;
        }
        // a moving object of this kind, where its speed leads
        if (!movers_.empty()) {
            bool sure = false;  // (of the object reach() was last asked about)
            auto reach = [&](const Obj& o, double& d2) {
                sure = false;
                if (o.state != kObjMoving || o.mesh != s.mesh || o.material != s.material || o.usedFrame == trackFrame_) return false;
                // Where it is by now at the speed it had: by the time since its last draw, not by its last step. (By the
                // step until 2026-12-09: after one frame that took four times as long - a picture written to the
                // disk - a train at 60 km/h was half a metre past "one more step", none of its 107 parts was
                // reached, and all of them were entered as new objects under new numbers.)
                const double dt = now - o.seenAt;
                const double x = C[12] - (o.M[12] + o.vel[0] * dt), y = C[13] - (o.M[13] + o.vel[1] * dt), z = C[14] - (o.M[14] + o.vel[2] * dt);
                const double v = std::sqrt((double)o.vel[0] * o.vel[0] + (double)o.vel[1] * o.vel[1] + (double)o.vel[2] * o.vel[2]) * dt;
                // Within twice that way, when it was drawn in the frame before (how far BVE moved it in a frame
                // and the time the frame took need not agree to better than that). One that has not been drawn
                // for a while is only itself where its speed leads: after two seconds "twice the way" of a train
                // is a hundred metres, in which the next car of the same kind would be taken for it.
                const bool prev = o.usedFrame + 1 == trackFrame_;
                const double lim = prev ? std::max(0.5, 2.0 * v) : 0.5;
                d2 = x * x + y * y + z * z;
                // (sure only of one that was drawn in the frame before, and that frame not long ago - kGapSec: of
                // one that has been away, "three tenths of the way" grows with the time and would be more than the
                // reach; and after a gap - BVE stood in a menu, or stalled - nobody knows how far BVE has moved
                // things in it. Then the list's order decides.)
                sure = prev && dt <= kGapSec && d2 <= std::max(kSureM * kSureM, kSureOfWay * kSureOfWay * v * v);
                return d2 <= lim * lim;
            };
            // Two things say which object a draw is: where the object's speed leads, and BVE's list, which keeps
            // its order from frame to frame. The speed says it when the draw is right where it leads ("sure":
            // within what the clock is off by, three tenths of the way - finishFrame - and 3 cm at least). The
            // object of this place in the list is asked first, and when it is that, nothing else is looked at: the
            // usual case. Otherwise all of the kind are gone through, and one that is right where its speed leads
            // is taken (the nearest of them); when none is - the time of this frame was off, and then it was off
            // for every part of a train alike - the object of this place in the list if it is within reach at all,
            // and only without one the nearest.
            // (Until 2026-12-09 the object of this place in the list was taken whenever it was within reach: two
            // cars of a kind that changed places in BVE's list changed numbers. Then, for a day, always the
            // nearest: in a tunnel of one route a train passing at 45 frames a second was 30 cm off where
            // the time of a frame put it, its parts were taken for their neighbours of the same kind, the speeds
            // worked out from that were wrong by as much again, and within seconds 607 moving parts were 2,399
            // objects. Order is the better witness when the place is not sure.)
            j = kNoObj;
            double d2 = 0, bestD2 = 1e300;
            const uint32_t inList = slot_[i] && slot_[i] - 1 < objs_.size() && reach(objs_[slot_[i] - 1], d2) ? slot_[i] - 1 : kNoObj;
            if (inList != kNoObj && sure) j = inList;
            else {
                uint32_t nearest = kNoObj, nearestSure = kNoObj;
                double sureD2 = 1e300;
                if (auto it = movers_.find(s.mesh); it != movers_.end())
                    for (uint32_t k : it->second) {
                        if (!reach(objs_[k], d2)) continue;
                        if (d2 < bestD2) bestD2 = d2, nearest = k;
                        if (sure && d2 < sureD2) sureD2 = d2, nearestSure = k;
                    }
                j = nearestSure != kNoObj ? nearestSure : inList != kNoObj ? inList : nearest;
            }
            if (j != kNoObj) {
                Obj& o = objs_[j];
                // (its speed is not worked out over a gap - kGapSec: BVE may have stood in a menu, and the object would
                // be taken to stand; it keeps the speed it had)
                if (const double since = now - o.seenAt; since > 1e-4 && since <= kGapSec)
                    for (int k = 0; k < 3; ++k) o.vel[k] = (float)((C[12 + k] - o.M[12 + k]) / since);
                memcpy(o.M, C, sizeof o.M);
                for (int k = 0; k < 16; ++k) o.m[k] = (float)C[k];
                memcpy(o.raw, s.w, sizeof o.raw);
                o.usedFrame = trackFrame_;
                o.seenAt = now;
                if (o.strayed >= 0) strayFrom(o, C);
                double pos, rot;
                deviation(C, o.rest, pos, rot);
                bool dynamic = true;
                if (pos > std::min(fixPos(d) + o.loose, matchPos(d)) || rot > rotFix + o.looseRot) {
                    memcpy(o.rest, C, sizeof o.rest);  // it goes on moving
                    o.restSince = now;
                    if (o.strayed >= 0) ++diag_.jitter;  // (... without having left where it stood)
                } else if (now - o.restSince >= kRestSec) {
                    // it has come to rest: from here on a fixed object of the world, where it stands now
                    moverRemove(j);
                    o.state = kObjFixed;
                    if (o.strayed >= 0) {
                        // it never left its place: its matrix is that coarse (kLooseMost)
                        o.loose = (float)std::min(kLooseMost, std::max((double)o.loose, kLooseK * o.strayed));
                        o.strayed = -1;
                        ++diag_.loosened;
                    } else
                        o.loose = o.looseRot = 0;  // it stands somewhere else: how coarse its matrix was where it stood says nothing here
                    o.vel[0] = o.vel[1] = o.vel[2] = 0;
                    gridAdd(j);
                    dynamic = false;
                    ++trackRested;
                    ++diag_.rested;
                }
                matched(i, j, dynamic);
                continue;
            }
        }
        unplaced_.push_back((uint32_t)i);
    }
    // What is at no known place, now that every draw at a known place has taken its object:
    for (uint32_t i : unplaced_) {
        const Seen& s = cur[i];
        double w[16], C[16];
        toDouble(s.w, w);
        mul4(w, viewInv_, C);
        // A fixed object of this kind nearby that no draw of this frame is at: it has moved here (a train that
        // stood still and was a fixed object; the own train's parts when the view was turned quickly).
        uint32_t j = worldFresh_ ? kNoObj : findPlaced(s, C, kMovedM, 1e9, i, true, false);
        if (j != kNoObj) {
            ++diag_.movedFar;
            toMoving(j, s, C, now);
            matched(i, j, true);
            continue;
        }
        // new: entered where it is, to be confirmed by the next frame
        j = objAlloc(s, C, kObjTentative, now);
        ++mapNew;
        ++diag_.entered;
        matched(i, j, false);
    }
    if (mapNew) worldFresh_ = false;
    // most of what is drawn moves against the map, for longer than a mistake about fixed objects lasts: said in
    // the log, once each time (kLostSec)
    if (drawsAll >= 8 && (uint64_t)drawsMoving * 4 > (uint64_t)drawsAll * 3) {
        if (lostSince_ < 0) lostSince_ = now, lostTold_ = false;
        else if (now - lostSince_ >= kLostSec && !lostTold_) {
            lostTold_ = true;
            if (trackLog_) log("track: %u of %u draws have been moving objects for %.2f s", drawsMoving, drawsAll, now - lostSince_);
        }
    } else
        lostSince_ = -1;
    if (noiseSeen_.size() >= 32) {
        // Taken up at once when it is larger and let go slowly when it is smaller (a width that follows too late
        // lets fixed objects be taken for moving ones; one that stays wide a second longer costs nothing).
        auto at = [](std::vector<float>& v, size_t share10) {
            const size_t k = std::min(v.size() - 1, v.size() * share10 / 10);
            std::nth_element(v.begin(), v.begin() + k, v.end());
            return (double)v[k];
        };
        const double p = at(noiseSeen_, 9), r = at(noiseSeenRot_, 5);
        noisePos_ += (p - noisePos_) * (p > noisePos_ ? 0.5 : 0.02);
        noiseRot_ += (r - noiseRot_) * (r > noiseRot_ ? 0.5 : 0.02);
    }
    if (now - sweepAt_ > 0.5) sweepObjects(now);
    if (trackLog_ && now - diag_.at >= 1.0) trackDiagLine(now);
}

void UeLink::trackDiagLine(double now) {
    char part[4][96];
    static const char* const kRange[4] = {"<50m", "<200m", "<1km", ">1km"};
    for (int b = 0; b < 4; ++b) {
        std::vector<float>& e = diag_.err[b];
        if (e.empty()) {
            snprintf(part[b], sizeof part[b], "%s n=0", kRange[b]);
            continue;
        }
        auto at = [&](double q) {
            const size_t k = std::min(e.size() - 1, (size_t)(q * e.size()));
            std::nth_element(e.begin(), e.begin() + k, e.end());
            return e[k] * 1000.0;
        };
        const double p50 = at(0.5), p999 = at(0.999);
        const double mx = *std::max_element(e.begin(), e.end()) * 1000.0;
        snprintf(part[b], sizeof part[b], "%s n=%zu p50=%.4f p99.9=%.4f max=%.4f", kRange[b], e.size(), p50, p999, mx);
        e.clear();
    }
    size_t movers = 0;
    for (const auto& m : movers_) movers += m.second.size();
    log("trackdiag: frames=%u still=%u cameras 1/2/3/4=%u/%u/%u/%u last=%c score min=%u/%u from=%u/%u | fixed objects off the map (mm): %s | %s | %s | %s | rot max=%.2e | "
        "began to move=%u came to rest=%u new=%u map=%zu moving=%zu | train step off by max %.3f m, took the fitting one %u times | scatter %.4f mm (nine in ten), turn %.1e: widths x%.2f, turn %.1e | own width raised for %u | "
        "began by place/turn/both=%u/%u/%u (tentative %u, found elsewhere %u), past the place's width up to 1.5/2/4/more times=%u/%u/%u/%u, in place but not at rest=%u, beyond the width and left fixed=%u",
        diag_.frames, diag_.stillFrames, diag_.kinds[0], diag_.kinds[1], diag_.kinds[2], diag_.kinds[3], trackKind, diag_.scoreMin == UINT32_MAX ? 0u : diag_.scoreMin,
        diag_.sampleAtMin, trackInliers, trackCandidates, part[0], part[1], part[2], part[3], diag_.rotMax, diag_.moved, diag_.rested, diag_.entered, mapSize, movers,
        diag_.atsDiffMax, diag_.took, noisePos_ * 1000.0, noiseRot_, noiseScale(), fixRot(), diag_.loosened,
        diag_.movedPos, diag_.movedRot, diag_.movedBoth, diag_.movedTent, diag_.movedFar, diag_.movedOver[0], diag_.movedOver[1], diag_.movedOver[2], diag_.movedOver[3], diag_.jitter, diag_.doubted);
    diag_.movedPos = diag_.movedRot = diag_.movedBoth = diag_.movedTent = diag_.movedFar = diag_.jitter = diag_.movedTold = diag_.doubted = 0;
    memset(diag_.movedOver, 0, sizeof diag_.movedOver);
    for (auto& e : diag_.err) e.clear();
    diag_.rotMax = diag_.atsDiffMax = 0;
    diag_.frames = diag_.stillFrames = diag_.moved = diag_.rested = diag_.entered = diag_.took = diag_.loosened = 0;
    diag_.scoreMin = UINT32_MAX;
    diag_.sampleAtMin = 0;
    memset(diag_.kinds, 0, sizeof diag_.kinds);
    diag_.at = now;
}

}  // namespace bl
