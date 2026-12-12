// The water on the cab's glass in the panel's own space, the CPU half (docs/GLASS_RAIN_DESIGN.md 2.2, 2.5): where
// the panel lies on the screen in a frame, and the vehicle's drawn wiper in the panel. No Direct3D here: the
// offline test (test/glasssim.cpp) runs it.
//
// THE PANEL'S PLACE. The water map is fixed to the cab's panel - its plane, measured in panel pixels - not to the
// screen: the cab sways, zooms and turns on the screen and the drops ride with it. Where the panel lies on the
// screen in a frame comes from BVE's own draw of a panel element in that frame (its world x view x projection x
// viewport, and the renderer's half pixel: kGlassDrawShift): exact, no estimate, no delay. BVE draws every element as one quad whose local coordinates are panel
// pixels, y up, from the element's Location, with world = (the element's scale and place) x (the cab's motion, the
// same for every element of a frame) - measured 12/10 on two vehicles. So a draw of an element BVE places unturned at
// its Location ([PilotLamp], [DigitalNumber], and [This]'s image at panel pixel (0, 0)) gives the homography H of
// the frame: panel pixel -> screen pixel (glassReferenceView). Every such draw of a frame must give the same H up to
// rounding: the self-check (glassReferencesDisagree) says so in the log.
//
// The map's place in the panel is fixed per load (glassMapOnPanel): the glass is the panel's range. A glass unit is
// glassWidthInPictures x Resolution panel pixels across and down (square texels, unitTexels of them); the map is as
// many units on each axis as cover [This]'s range there and what the default view shows, with a margin past both
// (at least one, at most mapTexelsMost texels), and lies centred on them; a map capped at mapTexelsMost lies as near
// [This]'s Center as lies wholly inside the range, with the default view on it. In
// the DEFAULT view (the cab at rest, zoom 1: glassDefaultPanelView) that is glassMapOfPicture with glassMapPlace's
// place; the fixed panel -> map transform (glassPanelToMap) is that after the default view, and a frame's view
// (glassview.h) that transform after H's inverse.
//
// THE WIPER. A part is one draw of the cab panel whose texture came from a file that is an image of a wiper needle
// of the vehicle's panel file (the renderer finds those draws). BVE has already moved the needle by the plug-in's
// value, its range and its spring when it draws: nothing of that is ours. A part's POSE is its four corners in panel
// pixels: where its draw puts them on the screen, taken back through the frame's H (glassPartPose) - for a part in
// the panel's plane that is its world matrix after the reference's inverse, so the cab's motion cancels, and only
// the wiper's own motion moves it there. Its stamps are made in panel pixels and put on the map by the fixed
// transform: an affine image of the part, its texture coordinates affine (glasswipe.h).
//
// A PART STAMPS AGAINST ITS LAST STAMPED POSE. Once a corner has gone wipeStampStep map texels (half a texel) from
// the pose the part was last stamped at, the rigid motion in its plane that takes the corners there best is taken in
// equal steps, what the fit leaves spread evenly over them, and every pose of that path is stamped (a rest beyond
// rounding is counted, not refused: GlassPartsFrame::bent; one beyond wipeStampStep texels at a corner is no longer
// the same part at the path's own resolution - its corners came in another order, a mirror image, another part drawn
// in its place - and is not stamped);
// the steps are as many as keep every corner within wipeStampStep texels of where it was at the step before, so the
// path has no holes at any frame rate. Before that nothing: rounding, and a needle creeping by a thousandth of a
// pixel a frame, make no stamp; real motion is stamped every half texel. What this leaves unstamped is the last half
// texel before a part stops - under the part's own picture, which BVE's panel draws over the water there. A new
// part, and every part after a frame that does not follow the one before, is remembered where it is first seen, not
// stamped. A path is bounded (GlassParts::stampPart): one whose corner goes further on the map than the map's
// diagonal (its texels: the extent in units on both axes) is no wipe across the glass (a part that jumped) and is not
// stamped (GlassPartsFrame::jumps). A frame
// without a reference draw has no poses: it is a gap like any other (the renderer says so in the log, and counts
// such frames where wiper parts are drawn). While the
// glass clock stands no update can take stamps: the parts are held where they were when it stopped, and the path
// from there is stamped when it goes on.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "glassview.h"
#include "glasswater.h"
#include "glasswipe.h"

namespace bl {

// ------------------------------------------------------------------ the panel's place

// A 3 x 3 matrix acting on column vectors (x, y, 1), m[row][column].
struct GlassMat3 {
    double m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
};
GlassMat3 glassMat3Mul(const GlassMat3& a, const GlassMat3& b);  // a x b: b first
// The inverse; false: singular, or not a finite number.
bool glassMat3Invert(const GlassMat3& a, GlassMat3& out);
// The point (x, y) through m; false: its w not above 0 (behind the eye, for a view) or not a finite number.
bool glassMat3Apply(const GlassMat3& m, double x, double y, double& ox, double& oy);

// What places the panel, from its [This] (panel.h: PanelThis): Resolution = panel pixels across the screen's width
// at zoom 1, Center = the panel pixel at the screen's centre in the default view, and the range on each axis (x:
// Left..Right, y: Top..Bottom, panel pixels; ranged: given there, hi above lo).
struct GlassPanelPlace {
    double resolution = 1;
    double center[2] = {};
    bool ranged[2] = {};
    double lo[2] = {}, hi[2] = {};
};
// The default view on a screen W x H pixels: where BVE's draws put the panel with the cab at rest and zoom 1, the
// renderer's half pixel included - the panel pixel (X, Y) at (W / 2 + kGlassDrawShift + (X - Cx) W / Res, H / 2 +
// kGlassDrawShift + (Y - Cy) W / Res) (measured 12/10: the projection's p11 x H / 2 = W, its vertical offset puts
// Center.y at the screen's middle). So with the cab at rest a frame's H is this view, and its toMap is
// glassMapOfPicture of the screen pixel as the screen shows it.
GlassMat3 glassDefaultPanelView(const GlassPanelPlace& p, double W, double H);
// The water map on the panel (docs/GLASS_RAIN_DESIGN.md 2.2), per axis (0: x, 1: y), panel pixels: what the default
// view of a W x H screen shows (shown: Resolution across, Resolution x H / W down, about Center), the range the map is
// placed over - [This]'s, or where the panel gives none on that axis what the default view shows (fromView) - the
// map's texels and extent, and its centre:
// 0. the size: a glass unit is U = glassWidthInPictures x Resolution panel pixels on both axes (square texels). The
//    length to cover, need, is that of the hull I of the range and what the default view shows (which may reach past
//    the range), and rangeMarginPx past it on both sides (the cab's sway). The map is the fewest whole texels whose
//    length U x texels / unitTexels is not short of need by 1e-3 panel pixel or more, at least unitTexels (one unit:
//    every need not above U), at most mapTexelsMost (capped: I and its margins are not covered to their ends).
//    extent = U x texels / unitTexels;
// 1. not capped: the centre is I's - the map covers the range, the default view and the margins on both sides;
// 2. capped: the range's centre when the extent covers the range, else Center moved by as little as puts the map
//    wholly inside the range; then moved by as little as puts what the default view shows wholly inside the map
//    (else the map centred on what it shows). The format's Left .. Bottom are the limits of what moving the view
//    can show, so the picture at rest comes before them: no pixel of the default view lies off the water.
// One rule for every panel: a panel without Resolution and Center is the screen itself (Resolution W, Center its
// middle, no range), so the picture lies in the map's middle.
struct GlassMapOnPanel {
    double extent[2] = {}, shown[2][2] = {}, lo[2] = {}, hi[2] = {}, centre[2] = {};
    int texels[2] = {};
    bool capped[2] = {};
    bool fromView[2] = {};
};
GlassMapOnPanel glassMapOnPanel(const GlassPanelPlace& p, const GlassRainParams& P, double W, double H);
// That place as the map's place on the default view's picture (glasswiper.hlsl: GlassMapOfPicture), the one value
// the CPU and the shaders take it from: the map's texels, its width in pictures and aspect from them, and its shares
// at the picture's top middle (the panel pixel the default view puts there), stored as float.
GlassMapPlace glassMapPlace(const GlassPanelPlace& p, const GlassRainParams& P, float W, float H);
// The fixed panel -> map transform (rows u and v of the map's shares; acting on (X, Y, 1)): glassMapOfPicture with
// the place m after the default view of an m.width x height screen. No turn: a scale and a shift on each axis.
void glassPanelToMap(const GlassPanelPlace& p, const GlassMapPlace& m, double height, double out[2][3]);

// How far right and down of the viewport's place every draw lands, screen pixels: the renderer's vertex shader
// (shaders.h, kFfpShader's VSMain, "Direct3D 9 puts pixel centres on integer coordinates") shifts each vertex by
// this, so that what Direct3D 9 puts at pixel coordinate i lands on the centre of pixel i (i + 0.5 in Direct3D 12).
// Both BVE's panel and its 3D scene go through that line. Every place the glass works out from a draw's matrices
// (the reference view H, the parts' poses, the default view) adds it, so that H is where the panel really is.
constexpr double kGlassDrawShift = 0.5;

// One draw's transform as the renderer records it: BVE's world matrix (float, row vectors as Direct3D 9: p x world),
// its pass's view x projection (double, the same convention) and the viewport. A point at clip c lands at x = x0 +
// (c.x / c.w + 1) / 2 x width + kGlassDrawShift, y = y0 + (1 - c.y / c.w) / 2 x height + kGlassDrawShift (a pixel's
// centre at i + 0.5).
struct GlassDrawTransform {
    float world[16] = {};
    double viewProj[16] = {};
    double x0 = 0, y0 = 0, width = 1, height = 1;
};

// The homography H of a reference element drawn at Location (lx, ly), panel pixels: the panel pixel (X, Y) is its
// local point (X - lx, -(Y - ly), 0, 1), which the draw puts on the screen. Built from the matrices (not fitted from
// corners). False: degenerate, or not a finite number.
bool glassReferenceView(const GlassDrawTransform& t, double lx, double ly, GlassMat3& H);

// How far, screen pixels, the float rounding of a reference draw's world matrix may move where its H puts the panel
// points pts[0 .. n-1] (the largest over them; glassparts.cpp has the derivation). The frame's reference is the
// draw with the least of it over what the default view shows (the renderer); the self-check adds two draws' own.
double glassReferenceSlack(const GlassDrawTransform& t, double lx, double ly, const double (*pts)[2], int n);
// The self-check of two reference draws (a at Location (ax, ay), b at (bx, by)): the largest distance, screen
// pixels, between where their H put the panel points pts[0 .. n-1] (b's corners); bound: what float rounding of the
// two world matrices explains there (glassReferenceSlack of each, added at each point). That bound holds only where
// both draws went through the same view, projection and viewport (BVE's panel is drawn in one pass): two draws
// that differ there are not compared. Returns kGlassRefNoH when either has no H, kGlassRefOtherPass when their view,
// projection or viewport differ.
constexpr double kGlassRefNoH = -1, kGlassRefOtherPass = -2;
double glassReferencesDisagree(const GlassDrawTransform& a, double ax, double ay, const GlassDrawTransform& b, double bx, double by, const double (*pts)[2],
                               int n, double& bound);

// The frame's reference: its draw, Location, H and H's inverse, and the scale of its world matrix (world units per
// panel pixel: the length of its first row).
struct GlassReference {
    GlassDrawTransform t;
    double lx = 0, ly = 0;
    GlassMat3 H, toPanel;
    double scale = 0;
};
// False: no H (glassReferenceView) or none to invert.
bool glassMakeReference(const GlassDrawTransform& t, double lx, double ly, GlassReference& r);

// A frame's view (glassview.h) from its H, the fixed panel -> map transform and the H the previous presented frame
// was drawn with (null: none): toMap = panel -> map x H^-1, toPrevious = H_previous x H^-1, in double, stored as
// float. toPrevious is EXACTLY the identity when there is no previous H, and when it is H bit for bit (the view did
// not move: the motion is 0, not a float product near the identity). An H without an inverse (none of the renderer's
// is: glassMakeReference and the default view have one) is replaced by `fallback` - the default view - and the
// identity after it, with toPrevious the identity: toMap always has an inverse, as panelToMap has (glassPanelToMap:
// a scale above 0 on each axis), which glassview.h promises the card's half.
void glassViewOf(const double panelToMap[2][3], const GlassMat3& H, const GlassMat3& fallback, const GlassMat3* previous, GlassView& out);

// Where the panel lies on the screen frame by frame (docs/GLASS_RAIN_DESIGN.md 2.2): the frame's reference H (Have),
// else the last one seen while every frame since was looked at (Kept: the water stands on the screen), else the
// default view (Never). Fed every frame whose panel draws are looked at - whenever the glass pass is made, the water
// awake or asleep, so the H the water wakes with is that frame's - and told of every frame that is not (lost: the
// picture hidden, no picture of the application): the last H seen may be of any view since, it is dropped.
enum class GlassRefState { Never, Have, Kept };
class GlassPanelTrack {
public:
    // A new load or another map space (the last H seen is in another screen's pixels): nothing seen. The frame
    // after it counts as following (its state is logged).
    void restart();
    // One frame looked at: its reference H (null: none) and this screen's default view. True: the state is not the
    // frame before's, and that frame was looked at too - a change in BVE's draws (the log; a frame after lost() is
    // not one).
    bool frame(const GlassMat3* reference, const GlassMat3& defaultView);
    void lost() { follows_ = false; }
    GlassRefState state() const { return state_; }
    const GlassMat3& H() const { return H_; }

private:
    GlassRefState state_ = GlassRefState::Never;
    GlassMat3 H_;
    bool follows_ = true;
};

// ------------------------------------------------------------------ the wiper

// One draw of a wiper part as BVE drew it in a frame, in the frame's order.
struct GlassPartDraw {
    uint32_t image = 0;     // the wiper image its texture came from (the owner's list): day and night twins, [Glass] WiperImages
    uint32_t texture = 0;   // the texture object it drew with (the owner's number for it): the part's identity, the stamps' texture
    bool seen = false;      // its pose was had (glassPartPose); else it counts for the identities only
    double corner[4][2] = {};  // panel pixels, AROUND the quad (each corner next to the one before)
    // how far rounding may have put each coordinate of a corner off a rigid image of the part, panel pixels
    // (glassPartPose): what a path's rest beyond it is counted against (GlassPartsFrame::bent)
    double round = 0;
    float u[4] = {}, v[4] = {};  // the texture coordinates there
};
// The units of rounding (2^-24, a float's) a coordinate of a world matrix's product with a point may carry, relative
// to the sum of the magnitudes of its terms. Each entry is a float BVE made from its own numbers - the turn's cosine
// or sine, a product with the needle's and the panel's scale, the cab's motion - every one rounded once (4 roundings),
// doubled for the product of a few such matrices. test/glasssim.cpp checks it against matrices made by float chains.
// It decides nothing a wipe depends on: it feeds the self-check's bound (glassReferenceSlack) and what a path counts as
// bent (GlassPartsFrame::bent) - both for the log.
constexpr double kPoseRoundings = 8;
// A part's pose from its draw: the vertices v (its quad's corners around it, local, as drawn) through its world
// matrix, view, projection and viewport to the screen, then back through the reference's inverse to panel pixels.
// round: kPoseRoundings x 2^-24 x (what the part's turn and scale entries carry, in the reference's pixels, plus what
// the reference's do at the corners) - the derivation is in glassparts.cpp. d.seen false: a corner not in front of
// the eye, or not a finite number (no return value: an unseen draw still counts for the parts' identities, so the
// caller keeps it either way).
void glassPartPose(const GlassReference& ref, const GlassDrawTransform& part, const float v[4][3], GlassPartDraw& d);

// Where the stamps go: the fixed panel -> map transform (glassPanelToMap) and the map's size in texels (its texture:
// GlassMapPlace::texels).
struct GlassMapSpace {
    double panelToMap[2][3] = {{1, 0, 0}, {0, 1, 0}};
    int mapWidth = 1, mapHeight = 1;
};

// What the last frame did (the log).
struct GlassPartsFrame {
    uint32_t draws = 0;   // draws of wiper images seen
    uint32_t parts = 0;   // parts after a night image drawn over its day image at the same pose was left out
    uint32_t paths = 0;   // parts that went wipeStampStep texels from their last stamped pose (stamped along their path)
    uint32_t stamps = 0;  // stamps added
    uint32_t steps = 0;   // the most steps one part's path took (0: no path)
    uint32_t unseen = 0;  // parts whose pose could not be had (not in front of the eye): forgotten, new where next seen
    // paths not stamped: not the same part (the rigid fit leaves more than wipeStampStep texels at a corner), or a
    // corner went further than the map's diagonal (texels)
    uint32_t jumps = 0;
    // paths stamped whose rigid fit left more than rounding explains (but within wipeStampStep texels): the rest is
    // spread over the path; bentMost the largest such rest, panel pixels
    uint32_t bent = 0;
    double bentMost = 0;
    bool spaceChanged = false;  // the map space was not the last frame's: the stamps waiting were dropped
};

// Which wiper images wipe by [Glass] WiperImages (docs/GLASS_RAIN_DESIGN.md 2.5): written = each image as the
// panel file writes it, list = the key's value - image files separated by commas. Empty (or only blanks): every
// image wipes. Else an image wipes when an entry is its written path or its end after a folder separator
// (Wiper3.bmp is sub\Wiper3.bmp), letters compared without case, / and \ the same. unmatched: the entries
// that are no image of the list. The panel data cannot tell a blade from an arm or a nut drawn as a needle of
// its own; the user (or the vehicle's author) says which images are the rubber.
std::vector<bool> glassWiperImagesWiping(const std::vector<std::string>& written, const std::string& list,
                                         std::vector<std::string>& unmatched);

class GlassParts {
public:
    explicit GlassParts(const GlassRainParams& p) : p_(p) {}
    // The images whose draws are one part when both are drawn at the same pose in a frame: the day and the night
    // image of a needle (pairs of the owner's image numbers, day first). The parts are forgotten.
    void setTwins(std::vector<std::pair<uint32_t, uint32_t>> dayNight);
    // Which images wipe (glassWiperImagesWiping; an image past the end wipes). The draws of the others are no
    // part. The parts are forgotten (the nth draw of a texture counts the parts only).
    void setWiping(std::vector<bool> wiping);
    // Every part and stamp forgotten (another scenario, another set of images, the glass asleep): each part is new
    // where it is next seen.
    void reset();
    // One frame: the wiper parts' draws seen in it, whether it follows the frame before (GlassBlade::continued:
    // the glass was drawn in it, nothing hid it, the clock did not jump - and the renderer's own: the frame had a
    // reference, the map's place did not change), whether the glass clock went on in it (false: no update can come
    // before it does - nothing is stamped, the parts are held), and where the stamps go. Called only while the water
    // is awake (the renderer): asleep, nothing collects stamps. Another map space than the last frame's (the map's
    // place on the panel moved): the stamps waiting are dropped - they are in the old place's shares - and every
    // part is new.
    const GlassPartsFrame& frame(const std::vector<GlassPartDraw>& draws, bool continuous, bool clockWent, const GlassMapSpace& space);
    // The stamps waiting for the map (GlassWipeStamp::texture: the owner's texture number), oldest first: the
    // map's update takes them from the front (taken), the push takes the new ones (from pushedUpTo on).
    const std::vector<GlassWipeStamp>& stamps() const { return stamps_; }
    // Beside each stamp, what the push needs (glasswater.h), and where each part that moved stood when the
    // stamps not pushed with yet began - the CPU's only.
    const std::vector<GlassStampMotion>& motion() const { return motion_; }
    const std::vector<GlassPartStart>& starts() const { return starts_; }
    size_t pushedUpTo() const { return pushed_; }
    // An update pushed the drops with every stamp (GlassTickIn::stampsNew on): the next push starts after them,
    // from where each part stands now.
    void pushed();
    // The map's update took the first n stamps (it takes them from the front, as many as its upload memory
    // allowed); the rest wait for the next update.
    void taken(size_t n);
    // The water started anew (dry): what the stamps would wipe is gone, they are dropped; the parts are kept.
    void dropStamps();
    // The parts of the last frame as they stand, in the map's shares (the test dump; texture: the owner's texture
    // number; path: it made a path in that frame).
    const std::vector<GlassWipePartShown>& shown() const { return shown_; }

private:
    struct Part {
        // its identity: the texture object it draws with, and that it is the nth of the count draws of that
        // texture in the frame (after the twins are left out) - another count, and every part of it is new
        uint32_t texture, nth, count;
        double corner[4][2];  // its LAST STAMPED pose (a new part: where it was first seen)
        double round;         // GlassPartDraw::round of that pose
        uint32_t id;          // GlassStampMotion::part: kept while the part is followed
        bool started;         // its pose at the push's start is in starts_ (it moved since)
        bool stamped;         // corner is stamped (else it is only remembered: a new part, or its stamps dropped)
    };
    enum class Path { None, Stamped, Jump };
    // The stamps of one part from its last stamped pose to now, once a corner has gone a stamp step from it.
    // started as Part's.
    Path stampPart(const Part& last, const GlassPartDraw& now, const GlassMapSpace& space, bool& started);
    bool wipes(uint32_t image) const { return image >= wiping_.size() || wiping_[image]; }
    const GlassRainParams& p_;
    std::vector<std::pair<uint32_t, uint32_t>> twins_;
    std::vector<bool> wiping_;
    std::vector<Part> parts_, next_;
    std::vector<GlassWipeStamp> stamps_;
    std::vector<GlassStampMotion> motion_;
    std::vector<GlassPartStart> starts_;
    size_t pushed_ = 0;
    uint32_t nextId_ = 0;
    std::vector<GlassWipePartShown> shown_;
    GlassPartsFrame last_;
    GlassMapSpace space_;   // the last frame's (spaceKnown_: there was one)
    bool spaceKnown_ = false;
};

// The tools of the path, for the offline test.
// What the rigid fit from pose a to pose b leaves at the corner it leaves most at (panel pixels; infinite: no fit),
// and what float rounding explains of it (round: GlassPartDraw::round of each; glassparts.cpp has the bound).
double glassFitRest(const double a[4][2], const double b[4][2]);
double glassRoundRest(double roundA, double roundB);
// The rigid motion in the plane that takes the corners a to b best, and the poses between: share s (0..1) of the way.
struct GlassRigidPath {
    bool ok = false;             // the numbers are finite (else no path, and no stamp)
    double angle = 0;            // the rotation, rad
    double centreA[2] = {}, move[2] = {};  // a's centroid and where the fit takes it (b's centroid minus a's)
    double a[4][2] = {};         // a's corners
    double rest[4][2] = {};      // what is left of b after the fit, per corner
};
GlassRigidPath glassRigidPath(const double a[4][2], const double b[4][2]);
void glassRigidPose(const GlassRigidPath& r, double s, double out[4][2]);

}  // namespace bl
