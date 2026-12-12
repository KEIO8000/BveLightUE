// Rain on the cab's front glass, the CPU half (docs/GLASS_RAIN_DESIGN.md). The scheme was designed with an
// existing screen-space rain effect as a guide: a water map over the glass (height and a normal) is updated at
// most 20 times a second - new still drops stamped from a tiling pattern, a few running drops moved here and
// drawn as strips, the old map carried over a little drier, the wiper's band cleared - and the picture is
// seen refracted through it. This file holds what is not Direct3D: every number of the scheme
// (GlassRainParams), the update's clock, the sleep timer, the running drops with the wiper's push, the wiper
// mask (the same function as the shader's, glasswiper.hlsl), the drop pattern, the running drops' dot, and the
// glass clock with our own wiper's blade frame by frame (GlassBlade; the vehicle's drawn wiper is
// glassparts.h's). The renderer draws what each update hands back (GlassTickOut); the offline tests
// (test/glasssim.cpp, test/glasswarp.cpp) run it without BVE.
//
// Coordinates: the scheme's formulas work in one glass's UV, (0,0) top left .. (1,1) bottom right. That glass is
// one glass UNIT (glassWidthInPictures pictures, GlassRainParams::unitTexels map texels across, square texels), and
// the map of a panel is (ex, ey) units, ex, ey >= 1 - as many as its range, the default view and a margin need (GlassMapPlace::texels, glassExtent;
// glassparts.h, glassMapOnPanel). The running drops live in units, (0, 0) .. (ex, ey); what is a share of the map -
// the wipe stamps, the wiper mask, a strip's vertices, GlassMapPlace's at - is converted where it meets them (shares
// = units / extent). The map lies fixed to the cab's panel where the panel's range puts it (GlassMapPlace; the cab
// panel is drawn over it and hides what is not glass): the picture shows a part of the map only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "blformat.h"
#include "glasswipe.h"

namespace bl {

// Every number of the rain on the glass: what it is and what it does, and the reason where a value is not
// obvious.
struct GlassRainParams {
    // ---- the update
    float maxFps = 20;                  // at most this many updates a second; dt is the time since the last, at most 2 / maxFps
    // The glass unit: one glass with one map of unitTexels x unitTexels, glassWidthInPictures pictures across. The
    // map of a panel whose range is wider is more units of the same glass (GlassMapPlace::texels; glassparts.h,
    // glassMapOnPanel): the lengths below that are shares of a glass are lengths in units, the counts are per unit
    // area, so drops keep their size, speed and number per area on every panel.
    int unitTexels = 2048;
    // the map's texture is at most this many texels on an axis (memory: three textures of 8 bytes a texel);
    // a range wider than that is not covered to its ends (the log says how much is)
    int mapTexelsMost = 4096;
    // panel pixels: the map reaches this far past [This]'s range on each side (on an axis without a range: past
    // what the default view shows), for the cab's sway. Measured 12/10: at a view limit the screen's edge is at the
    // range's edge (within 0.7 px), but the sway at speed carries it up to 18.4 panel px past the range (one vehicle
    // +17.7, another +18.4 at 82 - 91 km/h; the sway's span about 26 px on both, whatever the Resolution); this is
    // 3.5 times that. Frames that still read outside the map are counted in the log (the renderer)
    float rangeMarginPx = 64;
    // a glass unit is this many pictures wide - the map that times its extent across (where it lies on the panel:
    // glassparts.h, glassMapPlace). Tuned by eye in a zoomed driver's view, where running drops are to move up to
    // 45 - 54 % of the picture's height a second; a glass as wide as the picture allows 35.6 % (the fastest drop,
    // dynamicDropSpeedMax units a second): 1.3 - 1.5
    float glassWidthInPictures = 1.4f;
    // ---- new still drops (the pattern stamped into the map)
    float dropsSpeed = 1;               // the "drop time" advances by dt x dropsSpeed x intensity
    float dropGate = 0.0001f;           // an update whose advance is not above this stamps nothing
    // the pattern is repeated this many times across a unit, by the update's random number, so a map of more units
    // has more repetitions at the same density
    float dropScaleMin = 3, dropScaleMax = 10;
    float dropOffsetU = 423.48f, dropOffsetV = 54.48f;  // added to the pattern's coordinate with the random number
    // the pattern is turned by random x this (rad) about (0.5, 0.5) units, the same point on every map (not its
    // middle), so a still drop at a point is the same on every extent
    float dropRotateSpeed = 0.25f;
    float dropTileStep = 0.1f;          // the ids of each repetition of the pattern are shifted by frac((column + row) x this)
    float dropKeepSharp = 1000;         // how sharply the band of ids is cut
    float dropExp = 2;                  // the pattern's height to this power is what is stamped
    // the pattern is read with this bias on the level of detail. The pattern repeats 3 to 10
    // times over a unit of 2048 map texels, 0.75 to 2.5 pattern texels a map texel: without the bias most updates read
    // between level 0 and 1.3, blurring the small drops' domes and mixing neighbours' ids at their rims; with it
    // they stay at level 0 up to 8 repetitions.
    float dropMipBias = -1;
    // the anisotropy of the sampler of the two textures (the pattern and the running drops' dot): an anisotropic
    // filter, linear between the levels as well, repeating.
    // (For the pattern it matters little: the stamp's read is the same in every direction, where an
    // anisotropic filter is the linear one. For the dot it decides what a running drop leaves behind.)
    int textureAnisotropy = 8;
    // ---- carrying the old map over, drying, sleep
    float drySpeed = 0.1f;              // the height falls by dt x drySpeed of itself per update
    float drySleepFactor = 30;          // without rain for drySleepFactor / drySpeed seconds the glass sleeps
    float sleepIntensity = 0.005f;      // an intensity not above this is no rain
    // ---- the map's new height and normal
    float eraseStill = 1;               // a new still drop takes this much of the old height per unit of its stamp ...
    float eraseMoving = 10;             // ... and a running drop this much
    float coreExpStill = 5;             // saturate(2 stamp - 1) to this power is the still drop's new height ...
    float coreExpMoving = 10;           // ... and the running drop's
    float normalIntensity = 5;          // the normal is the height's difference to the next sample times this
    float normalOffset = 0.0005f;       // ... taken this far away, in units (on the map, normalOffset / extent of it)
    float wipeSharp = 50;               // the wiped band fades out over 1 / wipeSharp of the blade's travel at its two ends
    // ---- running drops
    // at most this many x intensity per unit area, and one new drop tried an update per unit area - at most this x
    // intensity x ex x ey on a map of ex x ey units, and ex x ey new ones tried an update (the fraction carried to
    // the next update: on a map of one unit one an update), so the drops are as many per area on every panel,
    // standing (the limit) and at speed (the drops new per second and area)
    int maxDynamicDrops = 60;
    float dynamicDropSize = 0.005f;     // the strip's width, units
    float dynamicDropSpeedMin = 0.01f, dynamicDropSpeedMax = 0.2f;   // units a second, under gravity
    float dynamicDropLifetimeMin = 5, dynamicDropLifetimeMax = 10;   // seconds
    // where they start and live: shares of the map, 0..ex x 0..ey units
    float dropAreaMinU = 0, dropAreaMinV = 0, dropAreaMaxU = 1, dropAreaMaxV = 1;
    float gravitySway = 0.3f;           // straight down with a random sideways part of at most this
    float windSway = 0.2f;              // the wind's direction with a random part of at most this on each axis
    // the wind blows away from here: U a share of the map's width, V units - (ex / 2, -0.5) units, above the middle
    // of the wider glass and half a unit above it, so the field is mirror-symmetric on every map. The wind's speed
    // is the direction away from it times maxVehicleSpeedDropSpeed, whatever the distance
    float forceCenterU = 0.5f, forceCenterV = -0.5f;
    float maxVehicleSpeedMs = 27.7f;    // from this speed on the wind alone moves the drops
    float maxVehicleSpeedDropSpeed = 0.3f;  // how fast the wind moves them, units a second
    int pushTries = 200;                // random places tried for a pushed drop ...
    float pushStep = 0.1f;              // ... the i-th at most i x pushStep / wiperMaskWidth away (units)
    // the wiper mask's width in texels as the push counts it (there is no mask texture: glassWiperMask works the
    // mask out); it sets the push's reach
    int wiperMaskWidth = 512;
    // ---- the picture seen through the water
    float lookMul = 0.7f;               // the strength of the map's normal
    float lookMinMul = 0.2f;            // ... at least this share of it where the scene is close behind the glass
    float maxRefractionDistanceCm = 2000;  // ... all of it where the scene is this far behind the glass
    float refraction = 1.3f;            // the engine's "pixel normal offset" refraction value
    float refractionFudge = 0.00023f;   // the engine's own constant in its refraction offset
    // the view the shift is fixed in. The engine's shift is a share of the picture that grows
    // with the view's width in pixels and with its projection's scale (1 / tan of half the horizontal field of
    // view). Our glass is the picture and our drops grow with it, so the shift is the fixed share the engine
    // gives in a view of this size: 1920 x 1080
    float refractionViewWidthPx = 1920, refractionViewHeightPx = 1080;
    // the view's projection scale, tuned by eye (lower bound 15 % of the height): drops in the open sky a seventh
    // of the picture's height away from anything dark are to stay dark, so the shift per unit of the normal is at
    // least 15 % of the height; 60 degrees across (1 / tan 30) with the glass's distance below gives 16.1 %
    float refractionViewScale = 1.732f;
    // the engine's default offset buffer: the offset is kept times refractionBufferScale in a
    // channel of refractionBufferLevels steps that holds at most 1 - so a quarter of the picture at most
    float refractionBufferScale = 4, refractionBufferLevels = 255;
    float fadeStartCm = 100, fadeEndCm = 1500, fadePower = 0.2f;  // the effect fades with the glass's distance from the eye
    float rainOpacity = 0.002f;         // the water's own opacity at height 1
    float atmosphereShare = 0.25f;      // the share of the sun's colour in the water's own colour
    // there is no glass mesh: every point of the glass counts as this far from the eye. A driver's eye is within
    // a metre of the glass: no fade yet (it begins at fadeStartCm)
    float eyeToGlassCm = 100;
    // ---- the weather: the rain's intensity 0..1, from the scenario's two rains. heavyrain is the full rain; rain
    // is the share of falling drops the Unreal application draws for it
    // (blformat.h, the header both sides are built with: 12000 of heavyrain's 30000, 0.4).
    float intensityHeavyRain = 1.0f;
    float intensityRain = intensityHeavyRain * (float)blf::kRainDrops / (float)blf::kHeavyRainDrops;
    // the rain's shelter: no rain where the sky is open
    // less than skyOpenMin (a tunnel, deep under a roof), all of it from skyOpenMin + skyOpenRange on
    float skyOpenMin = 0.05f, skyOpenRange = 0.30f;
    // ---- the drop pattern, made at start-up to these figures. Red: a small bright blob per drop, a dome with a
    // nearly flat core, an uneven rounded oval turned any way. Blue: a blob two to three times as wide filled with
    // the drop's id, touching and overlapping its neighbours'. The figures can be checked on the pattern with
    // test/glass-pattern.py (docs/GLASS_RAIN_DESIGN.md 2.9). It tiles; the channels that are not read stay
    // empty.
    int patternSize = 512;              // texels a side
    int patternDrops = 173;             // drops in the pattern
    float patternDiameterMin = 12.4f, patternDiameterMax = 14.7f;  // texels: the width of the red blob at half height (of the circle of its area), drawn evenly between the two
    float patternAxisMin = 1.19f, patternAxisRange = 0.62f;  // the blob's length over its width: min + range x u^2, u drawn evenly from 0..1
    float patternBeanMax = 0.16f;       // for the uneven outline: the oval's rim x (1 + bean x cos 3(a - a3)), bean drawn between 0 and this
    float patternDomePower = 0.35f;     // for the dome: the height at s rim radii from the centre is (1 - (s / s0)^2) to this power, s0 such that it is one half at the rim
    float patternIdScaleMin = 2.35f, patternIdScaleMax = 3.45f;  // the id blob is the red blob this many times as wide, drawn evenly between the two
    // how many of the 173 drops have their id in each tenth of 0..1 - none below
    // patternIdMin, more of them bright. (The ids are not spread evenly, so the drops a time window lets
    // through are not the same number each time.)
    float patternIdShares[10] = {0, 1, 14, 17, 15, 10, 26, 14, 42, 34};
    float patternIdMin = 50.0f / 255;
    float patternSpacingMin = 18.4f;    // no two drops' centres nearer than this (texels)
    float patternGap = 2;               // ... and their red blobs, the domes' skirts included, this many texels apart
    int patternRounds = 200;            // a drop that finds no free place in this many rounds of candidates is left out
    int patternCandidates = 12;         // for the even spread: each drop takes the one of this many random places that is farthest from the drops before it
    uint64_t patternSeed = 20261208;
    // ---- the running drop's strip: drawn white and added, so it goes into all three channels of
    // the temp target - into the red one too, which the new normal is taken from: the strip of this update
    // shows at once, as wide as it is (the dark bead at a running drop's head), and what it leaves in the map
    // is only its core (the trail). What the strip holds is a soft dot: a texture of stripDotSize texels
    // with all its levels, kept in display gamma, drawn through the sampler above over a strip
    // dynamicDropSize x unitTexels = 10.24 map texels wide - 12.5 of the dot's texels a map texel, so every map
    // texel gets the dot averaged over its footprint. The body reads the dot's middle row all along (v = 0.5):
    // its footprint is 12.5 texels across and none along, so the anisotropic filter takes its taps across the
    // strip, at about level log2(12.5 / textureAnisotropy) = 0.6; the caps (half the width long, v 0..0.5) read
    // it 12.5 texels both ways, at level log2(12.5) = 3.6. (Direct3D leaves the filter's taps to the card.) The
    // dot is round, centred, the linear value (1 - r^stripDotInner)^stripDotOuter
    // (half at r = 0.30, 0 at the edge; GlassStripProfile, makeGlassDot). The temp target is of a 16 bit float
    // format (display gamma 1), so the draw writes the texture's value as sampled.
    // The core this leaves is the averaged dot's, so the card's own anisotropic filter and the drop's speed
    // decide it: measured with the real passes (test/glasswarp.cpp; docs/GLASS_RAIN_DESIGN.md 7.1), not worked
    // out here
    int stripDotSize = 128;             // texels a side
    float stripDotInner = 1.24f, stripDotOuter = 2.75f;
    // ---- the blades of our own wiper as drawn, shares of the
    // blade's length with its arm
    float bladeRubberStart = 0.18f;     // the rubber starts here from the pivot (also the wiped area's inner edge)
    float bladeRubberWidth = 0.0196f, bladeArmWidth = 0.0125f, bladeHubRadius = 0.0357f, bladeSoftEdge = 0.008f;
    // the rubber is smeared across by its own motion in a frame, at most this many times its width (a blade
    // that jumps far in one long frame stays a blade)
    float bladeSmearMax = 1.5f;
    // ---- our own wiper (a test tool, [Test] OwnWiper = 1). The seconds a stroke takes one way - fast (about 55 wipes
    // a minute) and else - and the rest between two wipes when it is intermittent
    float wiperStrokeFast = 0.55f, wiperStroke = 0.8f, wiperRest = 2.5f;
    // ---- our own wiper's blade (GlassBlade). A change of its position smaller than this is no change of
    // its direction (the log's sweep count)
    float sweepDeadBand = 1e-3f;
    // ---- the vehicle's drawn wiper (glassparts.h). The stamps of a part's path between two frames lie at
    // most this many map texels apart at every corner: half a texel, so that a feature of the part one texel
    // thick leaves no texel centre unwiped between two stamps (the GPU half's test proves it with a thin line).
    // Between two stamps a corner leaves its straight step by at most the step times the angle turned in it over
    // 8 (the sagitta), far below a texel for any wiper. It is also when a part stamps at all: once a corner has
    // gone this far from the pose last stamped (glassparts.h) - the resolution its path has anyway
    float wipeStampStep = 0.5f;
};
// the numbers in use
const GlassRainParams& glassRainParams();
// The most texels a map has on an axis: mapTexelsMost, never below one unit
inline int glassMapTexelsMost(const GlassRainParams& p) { return p.mapTexelsMost > p.unitTexels ? p.mapTexelsMost : p.unitTexels; }

// The rain intensity of a [UE] Weather name: 0 when it is not a rain.
float glassWeatherIntensity(const GlassRainParams& p, const char* weather);
// The share of the rain that reaches the glass under a sky this open (0 in a tunnel .. 1 in the open).
float glassSkyShare(const GlassRainParams& p, float skyOpen);
// The fade of the effect with the glass's distance from the eye (for eyeToGlassCm).
float glassLookFade(const GlassRainParams& p);
// The picture's shift per unit of the normal by the engine's refraction, in the view of refractionViewWidthPx x
// refractionViewHeightPx: a share of the picture, the same of its width and of its height.
float glassRefractionShift(const GlassRainParams& p);

// The water map's place on the picture in the default view (glasswiper.hlsl: GlassMapOfPicture, the text the
// shader shares; the "glass pixels"): the picture's width, the map's width in pictures, the map's aspect, the map's
// shares at the picture's top middle, and the map's texels. Made once per load and screen size (glassparts.h:
// glassMapPlace) - the one value the CPU's stamps, mask and running drops, the update's constants and the glass pass
// all take it from.
struct GlassMapPlace {
    float width = 1;    // the picture's width, pixels
    float wide = 1;     // the map's width, pictures: glassWidthInPictures x its extent across (texels[0] / unitTexels)
    float aspect = 1;   // the map's width over its height, texels (texels[0] / texels[1])
    float at[2] = {};   // the map's (u, v) at the picture's top middle (x = width / 2, y = 0)
    // the map's texture, texels: unitTexels x its extent in glass units on each axis (never below one unit); 0 x 0:
    // no place made yet (a tick with it does nothing - glassMapPlace makes every place)
    int texels[2] = {0, 0};
};
// The map's extent in glass units on an axis (0: across, 1: down): 1 for a panel whose range fits in one unit.
inline float glassExtent(const GlassMapPlace& m, const GlassRainParams& p, int axis) { return (float)m.texels[axis] / (float)p.unitTexels; }
// The point of the picture under the map's (u, v), in pixels from its top left corner, and the map's point under a
// pixel.
struct GlassPoint {
    float x, y;
};
GlassPoint glassPictureOfMap(float u, float v, const GlassMapPlace& m);
GlassPoint glassMapOfPicture(float x, float y, const GlassMapPlace& m);
// glassMapOfPicture as the affine transform it is, in double: (u, v) = out x (x, y, 1) (rows u and v)
void glassMapOfPictureMatrix(const GlassMapPlace& m, double out[2][3]);
// How much of a pattern drop of the given id an update stamps whose drop time went from start to end
// (glasswiper.hlsl, the text the stamp pass shares).
float glassDropKept(const GlassRainParams& p, float id, float start, float end);
// The water map where there is no water - height, the normal's x and y as stored, alpha - the value the final
// pass writes under the wiper (glasswiper.hlsl).
extern const float kGlassDryTexel[4];
// The farthest our blades of `length` pixels as drawn reach from a blade's line or pivot before their soft edge
// (pixels; glasswiper.hlsl, the text the blade pass shares).
float glassBladeReach(const GlassRainParams& p, float length);

// A small generator of its own: the same seed gives the same rain. rand15() gives 15 random bits, 0 .. 32767.
class GlassRng {
public:
    explicit GlassRng(uint64_t seed = 1) { reseed(seed); }
    void reseed(uint64_t seed);
    uint32_t next();
    uint32_t rand15() { return next() >> 17; }                 // 0 .. 32767
    float unit() { return (float)rand15() * (1.0f / 32767.0f); }  // 0 .. 1, both ends possible
    float twoUnits() { return (float)rand15() * (2.0f / 32767.0f); }  // 0 .. 2, both ends possible

private:
    uint64_t state_ = 0, inc_ = 1;
};

// Our own wiper (a test tool, [Test] OwnWiper = 1): the blade goes up (position 0 -> 1) and back at constant speed
// (position = 1 - |2 x - 1| over a cycle x of 0..1), then rests at 0. tau is the time into its cycle
// of 2 stroke + pause seconds (from 2 stroke on it rests).
float ownWiperPosition(double tau, double stroke);
// The time into the cycle after the stroke changed from stroke0 to stroke1 (and the rest to pause1) that
// keeps the blade where it is, going the same way (or resting as long as it already did, at most the new
// rest): the cycle's time alone would jump.
double ownWiperRebase(double tau, double stroke0, double stroke1, double pause1);

// The glass clock and the blade's position, frame by frame: for every frame the glass is drawn in, frame() is
// told the time and whether the glass was drawn in the frame before. The water and the wiper live in the
// simulation's time: the time given is the scenario's clock where it has one - BVE's time of day as it hands
// it to the vehicle's plug-in every frame, which stands while BVE is paused and, through a frame of any length
// (a slow frame, a process that stood still), moves on by what BVE's own simulation moved on - and the wall
// clock only where the scenario has none (a vehicle without a plug-in: nothing tells its time). The glass
// clock (seconds) gains the time between two frames when the second follows the first: the glass was drawn in
// the frame before, both times are of the same clock, the vehicle was not set anew between them, and the clock
// was not set back. Any other frame is one after a gap - the first one, the picture hidden, the water asleep
// without our own wiper, no picture of the application, another clock, a jump (BVE sets the vehicle anew and
// calls its plug-in's Initialize: its clock jumps forward or back with it, and the jump is no time that
// passed), a clock set back - and brings no time, however long the gap was; nothing is wiped across it (our
// blade and the vehicle's drawn wiper parts, glassparts.h, alike: continued()). (A clock set back without a
// jump seen: the guard for a plug-in whose Initialize the DLL did not see; a step back is never time.) (The
// update's own time step is cut by the limiter.) The blade is our own wiper's only (the test tool):
// its position p: 0 = the first of [Test] OwnWiperAngles, 1 = the second, < 0 = no blade on the glass. The
// vehicle's wiper has no blade here: BVE draws it, and its drawn parts wipe (glassparts.h). All numbers given
// are finite.
enum class GlassWiperMode {
    Auto,  // the vehicle's wiper wipes where BVE draws it (glassparts.h), and nothing does without one
    On,    // our own wiper, on the glass clock (a test tool)
    Off
};
enum class GlassClock { Wall, Scenario };
struct GlassBladeIn {
    double time = 0;                      // now, seconds ...
    GlassClock clock = GlassClock::Wall;  // ... of this clock
    uint32_t resets = 0;                  // how often the vehicle was set anew so far (AtsClock::inits): another count, a gap
    bool continuous = false;              // the glass was drawn in the frame before this one and nothing hid it since
    GlassWiperMode mode = GlassWiperMode::Auto;
    // on: the seconds a stroke takes one way and the rest between two wipes
    float stroke = 0, pause = 0;
};
class GlassBlade {
public:
    explicit GlassBlade(const GlassRainParams& p) : p_(p) {}
    // The blade off the glass (another vehicle, another wiper setting): where it next is, it is followed anew.
    void reset();
    void frame(const GlassBladeIn& in);
    double clock() const { return t_; }
    // The last frame followed the one before (it brought time; a wiper may be followed across it): the one rule
    // of what is continuous, for our blade and for the vehicle's drawn wiper parts (glassparts.h).
    bool continued() const { return continued_; }
    float position() const { return pos_; }
    // The blade jumped or was not on the glass: the next update of the water follows it from where it is and
    // wipes nothing across (GlassTickIn::wiperAnew), then calls followed().
    bool anew() const { return anew_; }
    void followed() { anew_ = false; }
    // direction changes of the blade since the last call (the log)
    uint32_t takeSweeps() {
        const uint32_t n = sweeps_;
        sweeps_ = 0;
        return n;
    }

private:
    const GlassRainParams& p_;
    double t_ = 0;
    bool continued_ = false;
    // the frame before: its time and clock (haveTime_ false: there was none)
    bool haveTime_ = false;
    double time_ = 0;
    GlassClock clock_ = GlassClock::Wall;
    uint32_t resets_ = 0;
    // our own wiper: the time into its cycle, and the stroke and rest that time was counted with
    double wipeT_ = 0;
    float wipeStroke_ = 0, wipePause_ = 0;
    float pos_ = -1;
    bool anew_ = true;
    // the direction it last moved in (0: none yet) and the position that was taken from
    int dir_ = 0;
    float dirPos_ = -1;
    uint32_t sweeps_ = 0;
};

// The blades on the picture, for the wiper mask (glasswiper.hlsl): the mask is worked out in pixels of the
// picture, where the blades are; a point of the map is taken there by glassPictureOfMap.
constexpr int kMaxBlades = 2;  // (the renderer's [Test] OwnWiperBlades allows 1 or 2)
struct GlassWiperGeo {
    int blades = 0;                 // 0: no wiper on the glass
    GlassMapPlace map;              // the map's place on the picture the blades are given in
    float pivot[kMaxBlades][2] = {};  // pixels
    float length = 0;               // the blade with its arm, pixels
    float rubberStart = 0;          // share of the length
    float angle0 = 0, angle1 = 0;   // the angle at position 0 and 1 (rad, counter-clockwise from pointing right)
};
// The wiper mask at a point of the map (u, v), per blade: the position at which the blade
// passes it, and whether it lies in the blade's wiped area (pass is 0 outside it).
struct GlassWiperMask {
    float pass[kMaxBlades] = {};
    bool area[kMaxBlades] = {};
};
GlassWiperMask glassWiperMask(const GlassWiperGeo& g, double u, double v);
// Whether an update in which the blades went between the positions lo and hi wiped the point with mask m
// under that blade (strictly between the two, inside the area).
bool glassWiped(const GlassWiperMask& m, int blade, float lo, float hi);

// A wiper part's texture as the CPU reads it (the vehicle's drawn wiper): the alpha of level 0, row by row from
// the top, 0..255 - the bytes the GPU half wipes with (glasswipe.h: GlassWipeTexture) and the push reads alike.
// Empty: not read (yet) - its stamps wipe nothing and reach no drop.
struct GlassPartAlpha {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> alpha;
};
// The same image as the push reads it: pooled for the wipe rule (glasswipe.h: glassOpaqueMips), and its opaque
// extent - the convex hull of the squares of its opaque texels, in texture coordinates (u, v pairs around it):
// "ahead of the part" is measured from there, not from the quad, which may be mostly clear. Empty: nothing opaque.
struct GlassPartImage {
    GlassOpaqueMips mips;
    std::vector<double> hullU, hullV;
};
GlassPartImage glassPartImage(const GlassPartAlpha& a);
// What the CPU keeps beside each stamp of the drawn wiper for the running drops' push (glassparts.h makes them;
// the card does not get them). Every stamp is a pose on a part's path in this update. part: which part (an id the
// part keeps while it is followed). dx, dy: how far each corner moved on the map at the step of the path this
// stamp ends (its first pose: the step it begins), texels - the rigid motion's velocity across the quad, for the
// direction the part moved at a point under it (glassStampVelocity).
struct GlassStampMotion {
    uint32_t part = 0;
    double dx[4] = {}, dy[4] = {};
};
// The motion at the map point (u, v) (shares) of the stamp s: the corners' steps of m weighted as the point lies in
// the triangle 0-1-2 or 0-2-3 on the map - a rigid motion in the part's plane moves its points by a field linear
// in the plane, and the map is an affine image of that plane, so this is its velocity there. Texels per step.
void glassStampVelocity(const GlassWipeStamp& s, const GlassStampMotion& m, double u, double v, int mapW, int mapH, double& vx, double& vy);
// The farthest the opaque extent of the image reaches along the unit direction (nx, ny) on the map (texels) as
// the stamp s draws it: the hull cut to each triangle's texture coordinates and taken to the map (affinely, as the
// GPU half draws it: glasswipe.h). False: none of it is drawn by the stamp.
bool glassStampLead(const GlassWipeStamp& s, const GlassPartImage& image, double nx, double ny, int mapW, int mapH, double& lead);
// Where a part stood when the update began (its last stamped pose before its first path of the update, on the
// map): a drop under it was not crossed by the part in this update.
struct GlassPartStart {
    GlassWipeStamp pose;
    uint32_t part = 0;
};
// The alpha of a block-compressed level 0 as the card decodes it (the Direct3D block layouts: BC1 = DXT1, BC2 =
// DXT2/3, BC3 = DXT4/5; 4x4 texels a block, little endian, the texels of a block row by row): BC1 0 where a
// block's colours are in the order c0 <= c1 and the texel takes the fourth colour, else 255; BC2 the texel's 4
// bits times 17; BC3 its 3-bit index into the block's 8 alpha values (a0 > a1: a0, a1 and 6 between; else a0,
// a1, 4 between, 0 and 255), the values between rounded to the nearest. width and height are multiples of 4
// (ensureTexture copies no other); pitch = bytes from one row of blocks to the next.
enum class GlassBlocks { BC1, BC2, BC3 };
void glassBlockAlpha(GlassBlocks kind, const uint8_t* bits, ptrdiff_t pitch, uint32_t width, uint32_t height, GlassPartAlpha& out);

// Our own wiper's blades ([Test] OwnWiperBlades ... OwnWiperAngles), here with their defaults (the blades
// of a train cab's wiper seen from the driver's seat), and the window they are placed in.
struct GlassWiperSetup {
    int blades = 0;                    // OwnWiperBlades; 0: by the window's shape - two when it is more than twoBladesAspect times as wide as high
    float twoBladesAspect = 1.6f;
    float pivotX[kMaxBlades] = {-1, -1};  // OwnWiperPivots: across the window, shares of its width; < 0: pivotXOne or pivotXTwo
    float pivotXOne = 0.5f, pivotXTwo[kMaxBlades] = {0.27f, 0.73f};
    float pivotY = 1.03f;              // OwnWiperPivotY: share of the window's height from its top
    float length = 0.78f;              // OwnWiperLength: the blade with its arm, share of the window's height
    float restDeg = 175, endDeg = 75;  // OwnWiperAngles: the angles of positions 0 and 1, degrees counter-clockwise from pointing right
};
// The window our own blades are placed in: left, top, right, bottom, shares of the picture in the DEFAULT view
// (glasswiper.hlsl: the glass pixels) - so the blades are fixed to the cab's panel as the water map is, and the
// keys keep their meaning in the default view (docs/GLASS_RAIN_DESIGN.md 2.4)
constexpr float kGlassOwnWiperWindow[4] = {0.0f, 0.0f, 1.0f, 0.72f};
// The blades on a picture map.width x height pixels with the map at `map` on it, from the cab's window on it (left,
// top, right, bottom: shares of the picture): their pivots and length belong to the window as it is seen.
GlassWiperGeo glassWiperGeo(const GlassRainParams& p, const GlassWiperSetup& s, const float window[4], const GlassMapPlace& map, float height);

// The drop pattern: size x size texels of R, G, B, A (8 bits each): R the drop's height (a dome over its
// blob), B its id over a wider blob - where id blobs overlap, a texel has the id of the drop whose red blob's
// rim it is nearest to, so the whole red blob of a drop and the texels around it read that drop's id - G 0,
// A 255. It tiles: drops across an edge go on at the opposite one.
struct GlassPattern {
    int size = 0;
    int drops = 0;       // drops placed
    float cover = 0;     // the share of the pattern inside their red blobs (half height and more)
    std::vector<uint8_t> rgba;
    struct Drop {
        float x, y, r, id;                // centre (texels), radius of the circle of the red blob's area at half height, id (0..1)
        float axis, turn, bean, beanAt;   // the shape: length over width, the long axis' angle, the unevenness and its angle
        float idScale;                    // the id blob's width over the red blob's
    };
    std::vector<Drop> list;  // (for the tests)
};
// The radius of a drop's red blob at half height in the direction of `angle` (texels).
float glassPatternRim(const GlassPattern::Drop& d, float angle);
// The height (0..1) at `dist` texels from a drop's centre where its rim is at `rim`.
float glassPatternHeight(const GlassRainParams& p, float dist, float rim);
GlassPattern makeGlassPattern(const GlassRainParams& p);

// One running drop: where it is and where it was before its last move (glass units), its own speed (units a second) and the seconds it has left.
struct GlassDrop {
    double x, y, px, py;
    float speed, life;
};
// A vertex of a running drop's strip: where on the map (shares of the map: the strip pass draws there) and where in
// the strip's profile (u across, v along: 0.5 in the body, 0 and 1 at the ends of its two caps).
struct GlassStripVertex {
    float x, y, u, v;
};
constexpr int kGlassStripVertices = 18;  // six triangles: the body and a cap at each end
// The strip of a drop that moved from (x0, y0) to (x1, y1) (units), `size` wide (units), on a map of w x h texels
// whose unit is `unit` texels: appended to out, in shares of the map. Laid out in texels along the direction
// taken in units.
void glassStrip(double x0, double y0, double x1, double y1, float size, int unit, int w, int h, std::vector<GlassStripVertex>& out);
// The running drops' dot at (u, v) of the strip's profile (GlassStripVertex; the linear value at that point,
// before any filter): the shader's own function (glasswiper.hlsl), for the dot texture and the offline tests.
float glassStripValue(const GlassRainParams& p, float u, float v);
// The dot as a texture: size x size texels of R, G, B, A (8 bits each, R = G = B the dot's value in
// display gamma (sRGB), A 255) and every smaller level down to one texel, each the mean of 2 x 2 texels of the
// one before taken in linear light (as the engine makes the levels of a texture kept in display gamma).
struct GlassDot {
    int size = 0;
    std::vector<std::vector<uint8_t>> levels;
    bool displayGamma = false;  // the levels' values are kept in display gamma (sRGB), not as light: the texture's format follows it
};
GlassDot makeGlassDot(const GlassRainParams& p);
// Light (0..1) as the value kept in display gamma (sRGB: the standard's curve).
float glassSrgbOfLinear(float v);
// The levels of a texture of size x size texels of four 8-bit values not kept in display gamma, below the one
// given: each the mean of 2 x 2 texels of the one before, rounded (as the engine makes them: the pattern's).
std::vector<std::vector<uint8_t>> glassBoxLevels(const std::vector<uint8_t>& top, int size);

struct GlassTickIn {
    double now = 0;        // the glass clock, seconds (it stands while BVE is paused)
    float intensity = 0;   // the rain on the glass, 0..1
    float speedMs = 0;     // the vehicle's speed, m/s
    // a wiper is on the glass: geo is its blades, wiperPos its position now. wiperAnew: it is followed anew
    // from this position (it jumped, or was not there before): nothing between is wiped
    bool wiper = false;
    bool wiperAnew = false;
    float wiperPos = 0;
    // the blades (used with wiper only) and, always, the map's place: geo.map.texels is the glass the running
    // drops live on (GlassTickOut::newGlass)
    GlassWiperGeo geo;
    // the vehicle's drawn wiper (Wiper = auto): the stamps the renderer hands to the map's update - the same list
    // (GlassWipeStamp::texture indexes partImages). Only the push reads them here, and only those from stampsNew
    // on: the ones before were pushed with by an earlier update and are kept because its upload took them not all
    // (they still keep the pushed drops off them)
    const std::vector<GlassWipeStamp>* stamps = nullptr;
    const std::vector<GlassStampMotion>* motion = nullptr;  // one per stamp
    const std::vector<GlassPartStart>* starts = nullptr;
    const std::vector<GlassPartImage>* partImages = nullptr;
    size_t stampsNew = 0;
};

// What a tick hands to the map's passes.
struct GlassTickOut {
    bool updated = false;     // an update was made: its passes are to be drawn, in the order below
    // no rain for long enough, in this tick: the map is to be cleared to "dry" and the glass sleeps (no tick is
    // needed while it does; the first one with rain wakes it)
    bool fellAsleep = false;
    // the map's texels (GlassTickIn::geo.map.texels) are not the last tick's: the running drops were on another
    // glass and are gone (started anew, none left), and the map is to be dry - this tick's update, if any, is made on
    // the dry map of the new size
    bool newGlass = false;
    float dt = 0;             // the update's time step, seconds (statistics and the tests)
    // 1. the temporary target is cleared; with stamp, the pattern's drops of the ids between dropStart and
    //    dropEnd are stamped into it, the pattern placed by dropRandom
    bool stamp = false;
    float dropStart = 0, dropEnd = 0, dropRandom = 0;
    // 2. the running drops' strips are added (kGlassStripVertices each)
    std::vector<GlassStripVertex> strips;
    // 3. the old map is added, its height times 1 - dry
    float dry = 0;
    // 4. the new map is made from it; with wipe, the band the blades passed from position wipeFrom to wipeTo is
    //    cleared (equal: the blades stand, and the band is the line under them)
    bool wipe = false;
    float wipeFrom = 0, wipeTo = 0;
    // what happened to the running drops in this update (statistics)
    int spawned = 0, pushed = 0, pushedOff = 0, expired = 0, leftArea = 0;
};

// The seed of a rain that is to be the same in every run: the tests' (the renderer outside a test makes
// another rain every time).
constexpr uint64_t kGlassTestSeed = 20261208;

class GlassRain {
public:
    GlassRain(const GlassRainParams& p, uint64_t seed);
    const GlassRainParams& params() const { return p_; }
    // As at the start: no running drop, the clocks at zero, awake, the generator from `seed` (the glass stays the
    // last tick's: a unit of one before the first).
    void clear(uint64_t seed);
    // One frame. Another glass (in.geo.map.texels) starts the running drops anew (GlassTickOut::newGlass); rain
    // wakes a sleeping glass at once; then the update's limiter, the sleep timer and one update's CPU work, in
    // their order. Input that is not finite, or a map of no texels or more than mapTexelsMost: nothing happens.
    const GlassTickOut& tick(const GlassTickIn& in);
    bool asleep() const { return asleep_; }
    float sleepTimer() const { return sleepTimer_; }  // seconds without rain left until it sleeps
    const std::vector<GlassDrop>& drops() const { return drops_; }

    // The stages of an update's running drops (tick calls them in this order; the tests one by one), on the glass
    // of the last tick. pushDrops: the blades went from position prev to cur in this update (the mask in the shares
    // of g's map). Returns the drops moved; lost counts those that found no place (their life is 0: removeDrops
    // takes them).
    int pushDrops(const GlassWiperGeo& g, float prev, float cur, int& lost);
    // ... the same for the vehicle's drawn wiper (design 2.6), the blades' rule carried over to drawn parts: a drop is
    // reached when a stamp of a part's path from `from` on wipes the map texel it is in or was in
    // (glassStampWipesTexel), and that part's pose at the update's start does not (the part crossed it: a part
    // that stands has no path and crosses nothing, as the blades' band between two equal positions is empty). It is
    // moved to a place that no stamp wipes and that lies ahead of the part's opaque extent along the part's motion
    // at the drop - the blades' tries and steps, lost when none does or the part did not move there.
    int pushDropsStamped(const std::vector<GlassWipeStamp>& stamps, const std::vector<GlassStampMotion>& motion,
                         const std::vector<GlassPartStart>& starts, const std::vector<GlassPartImage>& images, size_t from, int& lost);
    // one new drop anywhere in the area while there are fewer than maxDynamicDrops x intensity x the glass's area
    bool spawnDrop(float intensity);
    void moveDrops(float dt, float speedMs, std::vector<GlassStripVertex>& strips);
    void removeDrops(int& expired, int& leftArea);

private:
    // a pushed drop moved to the first of pushTries random places (pushStep further out each, units) that free(x, y)
    // (units) accepts; false: none did, and the drop ends
    template <class Free> bool placePushed(GlassDrop& d, Free free);
    // the glass's extent on an axis, units (0: across, 1: down)
    double extent(int axis) const { return (double)texels_[axis] / (double)p_.unitTexels; }

    const GlassRainParams& p_;
    GlassRng rng_;
    GlassTickOut out_;
    std::vector<GlassDrop> drops_;
    int texels_[2];           // the glass the drops live on: the map's texels of the last tick
    double spawnDue_ = 0;     // the new drops owed: the glass's area added every update, one taken by each try
    bool haveLast_ = false;   // the limiter: the first tick only sets the time
    double last_ = 0;
    float sleepTimer_ = 0;
    bool asleep_ = false;
    float dropTime_ = 0;
    bool havePrevWiper_ = false;
    float prevWiper_ = 0;
};

}  // namespace bl
