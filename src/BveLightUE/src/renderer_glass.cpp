// Direct3D 12 renderer: the rain on the front glass and the wipers, and the Unreal Engine picture drawn under them (blitUe).
#include "renderer12.h"
#include "renderer_internal.h"
#include "scenario.h"
#include "shaders.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace bl {

namespace {
constexpr float kDegToRad = 3.14159265358979f / 180.0f;
// the vertical field of view until BVE's first 3D frame tells it (BVE's default view on a 16:9 screen)
const float kGlassFovDefault = 2.0f * std::atan(0.5f * 9.0f / 16.0f);
}  // namespace

// Settings and pipeline of the rain on the front glass and the wipers. Off unless it rains (or our own
// wiper runs, a test tool); every setting but [Glass] GlassRain (config().glassRain, read with the
// settings) goes through iniSetting, so tests can give them as environment variables
// (BVELIGHTUE_TEST_OWNWIPER=1, ...).
void Renderer::readGlassSettings() {
    // [UE] Weather rains on the glass when it is one of the two rains (GlassRainParams) and [Glass] GlassRain is on
    const GlassRainParams& P = glassRainParams();
    const std::string weather = narrow(iniSetting(L"UE", L"Weather", L""));
    const float rain = glassWeatherIntensity(P, weather.c_str());
    glassRainKey_ = config().glassRain;
    glassWeather_ = glassRainKey_ ? rain : 0.0f;
    // [Glass] Wiper: auto (empty too) - the vehicle's own wiper wipes where BVE draws it (device.cpp
    // setUpVehicleWiper, glassparts.h), and nothing does without one; off: none. Any other value is not one of them: auto,
    // said once in the log per value. Our own wiper with its drawn blades is a test tool ([Test] OwnWiper = 1):
    // it runs on its clock in place of either.
    const std::wstring w = iniSetting(L"Glass", L"Wiper", L"auto");
    const bool off = _wcsicmp(w.c_str(), L"off") == 0, known = off || w.empty() || _wcsicmp(w.c_str(), L"auto") == 0;
    if (!known && w != glassWiperUnknown_)
        log("r12: [Glass] Wiper = %s is not a value of the key (auto | off): auto is used (our own wiper is a test tool: [Test] OwnWiper = 1)",
            narrow(w).c_str());
    glassWiperUnknown_ = known ? L"" : w;
    // [Glass] WiperImages: which of the vehicle's wiper images wipe (empty: all; glassparts.h)
    const std::wstring images = iniSetting(L"Glass", L"WiperImages", L"");
    if (images != glassWiperImagesKey_) {
        glassWiperImagesKey_ = images;
        applyGlassWiperImagesKey();
    }
    glassMode_ = iniInt(L"Test", L"OwnWiper", 0) != 0 ? WiperMode::On : off ? WiperMode::Off : WiperMode::Auto;
    // our own wiper ([Test] OwnWiperSpeed): auto takes the weather's speed (rain intermittent, heavy rain fast:
    // about 55 wipes a minute), slow without rain
    std::string sp = narrow(iniSetting(L"Test", L"OwnWiperSpeed", L"auto"));
    if (_stricmp(sp.c_str(), "auto") == 0) sp = rain >= P.intensityHeavyRain ? "fast" : rain > 0 ? "intermittent" : "slow";
    if (_stricmp(sp.c_str(), "fast") == 0) glassStroke_ = P.wiperStrokeFast, glassPause_ = 0.0f;
    else if (_stricmp(sp.c_str(), "slow") == 0) glassStroke_ = P.wiperStroke, glassPause_ = 0.0f;
    else glassStroke_ = P.wiperStroke, glassPause_ = P.wiperRest;
    // our own wiper's blades ([Test] OwnWiperBlades ... OwnWiperAngles; the vehicle's drawn wiper has its own shape)
    const GlassWiperSetup def;
    glassSetup_.blades = std::max(0, std::min(kMaxBlades, _wtoi(iniSetting(L"Test", L"OwnWiperBlades", L"0").c_str())));
    {
        // also read while BVE runs (applySettings): a key taken out goes back to its default
        float a = -1, b = -1;
        swscanf_s(iniSetting(L"Test", L"OwnWiperPivots", L"").c_str(), L"%f,%f", &a, &b);
        glassSetup_.pivotX[0] = a, glassSetup_.pivotX[1] = b;
        float rest = 0, end = 0;
        if (!(swscanf_s(iniSetting(L"Test", L"OwnWiperAngles", L"").c_str(), L"%f,%f", &rest, &end) == 2 && rest != end))
            rest = def.restDeg, end = def.endDeg;
        glassSetup_.restDeg = rest, glassSetup_.endDeg = end;
    }
    const float py = (float)_wtof(iniSetting(L"Test", L"OwnWiperPivotY", L"").c_str());
    glassSetup_.pivotY = py > 0 ? py : def.pivotY;
    const float len = (float)_wtof(iniSetting(L"Test", L"OwnWiperLength", L"").c_str());
    glassSetup_.length = len > 0 ? len : def.length;
    glassTestRain_ = iniInt(L"Test", L"GlassDump", 0) != 0;
}

const char* Renderer::glassWiperModeName() const { return glassMode_ == WiperMode::On ? "on" : glassMode_ == WiperMode::Off ? "off" : "auto"; }

// The seed of the water's random numbers: another rain every time - but
// the same one in a test that dumps the water, whose runs are compared.
uint64_t Renderer::glassSeed() const {
    if (glassTestRain_) return kGlassTestSeed;
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return (uint64_t)t.QuadPart;
}

bool Renderer::initGlass() {
    glassFovY_ = kGlassFovDefault;  // (until BVE's first 3D frame)
    std::fill(std::begin(glassDepthSrv_), std::end(glassDepthSrv_), UINT32_MAX);
    readGlassSettings();
    resetGlassBlade();
    // (in auto the vehicle's wiper only wipes drops: nothing to draw without them)
    if (!(glassWeather_ > 0) && glassMode_ != WiperMode::On) return true;
    return makeGlassPipeline();
}

// The pipeline of the rain on the glass, made when it is first needed: when BVE starts in the rain, or when
// the weather (or the wiper) is changed to it while BVE runs (applySettings).
bool Renderer::makeGlassPipeline() {
    const std::wstring weather = iniSetting(L"UE", L"Weather", L"");
    glassOn_ = false;
    if (!glassGpu_.makePass(dev_.Get(), glassHost_)) return false;
    // the motion vectors of what is on the glass, when frame generation was started (frame generation's
    // R16G16 target; without them the glass takes the scene's motion there)
    if (fg_ && fg_->ok() && !glassGpu_.motionMade() && !glassGpu_.makeMotion(dev_.Get(), glassHost_))
        log("r12: glass: its motion vectors not available - under frame generation the glass takes the scene's motion");
    glassOn_ = glassAwake_ || glassMode_ == WiperMode::On;
    glassScnSerial_ = ue_ ? ue_->scenarioSerial() : 0;  // (made while a scenario runs: that scenario is not new to it)
    log("r12: rain on the glass: weather=%s rain=%.2f wiper=%s (own wiper: stroke %.2f s, rest %.1f s) blades=%d", narrow(weather).c_str(), glassWeather_,
        glassWiperModeName(), glassStroke_, glassPause_, glassSetup_.blades);
    if (glassWeather_ > 0) makeRain();
    return true;
}

// The water on the glass: its half on the card (the pipelines of its updates, its map with the twin and the wipe
// mask at the size of the map's place - glassMapPlace_.texels, unitTexels x its extent in glass units on each axis -,
// the drop pattern and the running drops' dot: GlassGpu::makeWater) and its CPU half (rain_). rain_ is there exactly
// while the textures are, at the place's size: nothing of the water runs without them.
// Made with the place, which gives the size: when it rains (with the glass pipeline, or when the weather turns to rain
// while BVE runs) and the place is made for this screen and panel - else the place's next make does it
// (updateGlassSpace calls this whenever it makes a place). A place of another size makes the textures anew, once the
// card is through with every frame that drew with them (their views are written anew in the same slots; the frame
// being recorded has not used them yet: updateGlassSpace comes before every use of the water in a frame), and the
// water starts anew on both halves (restartRain: the new map is dry, no running drop is left over it). A place of the
// same size keeps them, and the water (the map survives a resize that does not change it). Textures that cannot be
// made take the CPU half with them: the rain is off, as when its first make failed (the glass sleeps), and is tried
// again with the next place made or the next change of the settings - not frame by frame.
void Renderer::makeRain() {
    if (!glassSpaceCurrent()) return;
    const GlassRainParams& P = glassRainParams();
    const uint32_t tx = (uint32_t)glassMapPlace_.texels[0], ty = (uint32_t)glassMapPlace_.texels[1];
    if (rain_ && glassGpu_.mapTexels(0) == tx && glassGpu_.mapTexels(1) == ty) return;
    const bool again = rain_ != nullptr;
    // (not made: no frame since has drawn with them - the pass binds no map without them; a card that did not finish
    // in time keeps them: the renderer is lost)
    if (glassGpu_.waterMade() && !waitIdle("its work before the water map is made anew")) return;
    if (const char* failed = glassGpu_.makeWater(dev_.Get(), glassHost_, P, tx, ty)) {
        log("r12: glass rain: not available (%s) - the glass goes on without rain until the map's next place or the next change of the settings",
            failed);
        if (again) {
            rain_.reset();
            setGlassAwake(false, "no water map");
        }
        return;
    }
    log("r12: glass rain: map %ux%u %s (%.4f x %.4f glass units of %d texels), its twin and its wipe mask (%.0f MB), dry (%s)", tx, ty,
        texelInfo(glassGpu_.waterFormat()).name, glassExtent(glassMapPlace_, P, 0), glassExtent(glassMapPlace_, P, 1), P.unitTexels,
        glassGpu_.waterBytes() / 1048576.0, again ? "made anew for the map's new place: the water starts anew" : "the rain began");
    if (again) {
        restartRain();
        return;
    }
    rain_ = std::make_unique<GlassRain>(P, glassSeed());
    rainUpdates_ = 0;
    memset(rainTotals_, 0, sizeof rainTotals_);
    const GlassPattern& pattern = glassGpu_.pattern();
    log("r12: glass rain: at most %.0f updates a second; drop pattern %dx%d with %d drops (%.0f %% of it); the pattern's textures read with anisotropy %d",
        P.maxFps, pattern.size, pattern.size, pattern.drops, 100.0f * pattern.cover, P.textureAnisotropy);
}

// The panel's place for this load (DeviceProxy::setUpGlassPanel): its reference images looked for anew, the
// self-check from its first frame again, and the map's place in it made anew at the next frame (updateGlassSpace,
// which starts the track over and brings the water's textures to the place's size). Until a frame has a reference
// draw the panel lies where the default view puts it.
void Renderer::setGlassPanel(GlassPanelSetup setup) {
    glassPanel_ = std::move(setup);
    glassRefOf_.clear();
    glassRefChecks_ = 0, glassRefWarned_ = false;
    glassRefStateLines_ = 0, glassRefSeen_ = false;
    glassNoRefWarned_[0] = glassNoRefWarned_[1] = glassBentWarned_ = glassUnwipedWarned_ = false;
    ++glassPanelSerial_;
}

GlassPanelPlace Renderer::glassPanelPlace() const {
    if (glassPanel_.placed) return glassPanel_.place;
    GlassPanelPlace p;
    p.resolution = width_, p.center[0] = 0.5 * width_, p.center[1] = 0.5 * height_;
    return p;
}

// The map's place on the panel and the fixed panel -> map transform for this load and screen (glassparts.h:
// glassMapPlace, glassPanelToMap), made when either changed; with them, in the log, where the map lies on the panel,
// its texels and extent in glass units, whether that is capped (mapTexelsMost), and how much of the range it is placed
// over and of what the default view shows it covers on each axis (the latter always all: glassMapOnPanel). A panel
// without Resolution and Center is the screen itself (the default view the identity but for the draw's half pixel).
// The water then follows the place (makeRain: made when it rains, or made anew when the size is another).
bool Renderer::updateGlassSpace() {
    if (glassSpaceCurrent()) return false;
    glassSpaceW_ = width_, glassSpaceH_ = height_, glassSpacePanel_ = glassPanelSerial_;
    const GlassRainParams& P = glassRainParams();
    const GlassPanelPlace place = glassPanelPlace();
    const float W = (float)width_, H = (float)height_;
    glassMapPlace_ = glassMapPlace(place, P, W, H);
    glassPanelToMap(place, glassMapPlace_, H, glassSpace_.panelToMap);
    glassSpace_.mapWidth = glassMapPlace_.texels[0], glassSpace_.mapHeight = glassMapPlace_.texels[1];
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 3; ++c) glassPanelToMap_[r][c] = (float)glassSpace_.panelToMap[r][c];
    // the map's edges (shares 0 and 1) in panel pixels: the transform has no turn (glassPanelToMap)
    const double(*A)[3] = glassSpace_.panelToMap;
    const double edge[2][2] = {{-A[0][2] / A[0][0], (1 - A[0][2]) / A[0][0]}, {-A[1][2] / A[1][1], (1 - A[1][2]) / A[1][1]}};
    const GlassMapOnPanel on = glassMapOnPanel(place, P, W, H);
    char axis[2][320];
    auto share = [&](int a, double lo, double hi) {
        const double in = std::max(0.0, std::min(edge[a][1], hi) - std::max(edge[a][0], lo));
        return hi > lo ? 100.0 * in / (hi - lo) : 0.0;
    };
    for (int a = 0; a < 2; ++a)
        snprintf(axis[a], sizeof axis[a], "%s %.0f..%.0f (%d texels, %.4f glass units%s) covers %.0f %% of %s %g..%g and %.0f %% of the default view's %.0f..%.0f",
                 a ? "y" : "x", edge[a][0], edge[a][1], glassMapPlace_.texels[a], glassExtent(glassMapPlace_, P, a),
                 on.capped[a] ? ", capped: at most mapTexelsMost" : "", share(a, on.lo[a], on.hi[a]), on.fromView[a] ? "the default view's" : "[This]'s range",
                 on.lo[a], on.hi[a], share(a, on.shown[a][0], on.shown[a][1]), on.shown[a][0], on.shown[a][1]);
    log("glass: the water map on the panel (screen %ux%u), panel pixels: %s, %s%s", width_, height_, axis[0], axis[1],
        glassPanel_.placed ? "" : " (no Resolution and Center: the screen is taken as the panel)");
    glassTrack_.restart();  // (the last H seen is in another space's pixels)
    if (rain_ || glassWeather_ > 0) makeRain();
    return true;
}

void Renderer::resetGlassBlade() {
    glassBlade_.reset();
    glassParts_.reset();
}

bool Renderer::takeGlassClockMoved() {
    const double before = glassClockLogged_;
    glassClockLogged_ = glassBlade_.clock();
    return glassClockLogged_ != before;
}

Renderer::GlassStats Renderer::takeGlassStats() {
    const GlassStats s = glassStats_;
    glassStats_ = GlassStats{};
    glassStats_.maxDrops = (uint32_t)glassDrops();  // (the next span's most starts with those there now: no update may come to count them)
    glassStats_.parts = s.parts, glassStats_.partDraws = s.partDraws;  // (those of the last frame drawn: kept until another is)
    glassStats_.refDraws = s.refDraws;
    return s;
}

// Asleep, the glass pass is not drawn (the plain copy, nothing on the card) but for our own blades; the map
// is dry when it wakes.
void Renderer::setGlassAwake(bool awake, const char* why) {
    if (awake != glassAwake_) {
        log("r12: glass rain: %s (%s)", awake ? "awake" : "asleep", why);
        // (asleep, the map is made dry: what the drawn wiper had not wiped yet has nothing left to wipe)
        if (!awake) glassGpu_.dryNext(), glassParts_.reset();
        glassAwake_ = awake;
    }
    glassOn_ = glassGpu_.passMade() && (glassAwake_ || glassMode_ == WiperMode::On);
}

// A scenario loaded (another cab, or the same again): the water off the glass. (The panel's place comes with the
// load: setGlassPanel.)
void Renderer::newScenarioGlass() {
    glassScnSerial_ = ue_->scenarioSerial();
    clearGlassWater("scenario loaded");
}

// The water anew, on the CPU and on the card alike: no drop, another rain, the counts from zero - and no stamp
// of the drawn wiper waiting (what it would wipe is gone). The one path of every new start: a scenario loaded,
// [Glass] GlassRain switched off, a failed upload, the map made anew for its place (makeRain).
void Renderer::restartRain() {
    rain_->clear(glassSeed());
    glassGpu_.dryNext();
    glassParts_.dropStamps();
    rainUpdates_ = 0;
    memset(rainTotals_, 0, sizeof rainTotals_);
}

// An upload for an update failed: the CPU half has made the update, the map has not, so both start anew
// (logged once a run). Not for want of room for the drawn wiper's stamps (the map's update takes as many as fit
// and leaves the rest): the update's constants, the strips or the water's textures did not fit.
void Renderer::rainFailed(const char* what) {
    if (!rainFailLogged_) {
        rainFailLogged_ = true;
        log("r12: glass rain: %s failed (no upload memory) - the water cleared on the CPU and on the card alike (logged once)", what);
    }
    restartRain();
}

void Renderer::clearGlassWater(const char* why) {
    if (!rain_) return;
    if (rainUpdates_ > 0) log("r12: glass rain cleared (%s)", why);
    restartRain();
}

// The glass clock and our blade (GlassBlade, glasswater.h), then the vehicle's drawn wiper parts (glassparts.h)
// by the same rule of what follows what: this frame follows the one before when the glass was drawn in it - the
// frame before by its number - and the picture was not hidden since (and the clock went on: GlassBlade).
void Renderer::updateGlass() {
    glassContinuous_ = !glassGap_ && frameNo_ > 0 && glassMv_.frame == frameNo_ - 1;
    GlassBladeIn in;
    in.time = glassTime, in.clock = glassClock, in.resets = glassResets;
    in.continuous = glassContinuous_;
    in.mode = glassMode_;
    in.stroke = glassStroke_, in.pause = glassPause_;
    const double clockBefore = glassBlade_.clock();
    glassBlade_.frame(in);
    glassGap_ = false;
    const float before = glassAngle_;
    glassAngle_ = (glassSetup_.restDeg + (glassSetup_.endDeg - glassSetup_.restDeg) * std::max(glassBlade_.position(), 0.0f)) * kDegToRad;
    glassMoved_ = std::fabs(glassAngle_ - before);
    // The panel's place this frame: what the track made of this frame's panel draws (collectGlassDraws, earlier in
    // the frame). The view's toPrevious: from the H the previous presented frame was drawn with, when this frame
    // follows it (it drew the glass, nothing hid it) in one map space - else the identity.
    ++glassStats_.frames;
    glassStats_.refFrames += glassRefNow_ ? 1 : 0;
    const GlassMat3& H = glassTrack_.H();
    const bool previous = glassContinuous_ && !glassSpaceNew_;
    glassViewOf(glassSpace_.panelToMap, H, glassDefaultPanelView(glassPanelPlace(), width_, height_), previous ? &glassHDrawn_ : nullptr, glassView_);
    glassHDrawn_ = H;
    if (glassMode_ == WiperMode::Auto) {
        // (here only while the water is awake: glassOn_ in auto; asleep, setGlassAwake forgot the parts and stamps.
        // A frame without a reference has no poses: a gap for the parts; another map space drops their stamps)
        const GlassPartsFrame& pf =
            glassParts_.frame(glassPartDraws_, glassBlade_.continued() && glassRefNow_, glassBlade_.clock() != clockBefore, glassSpace_);
        glassStats_.parts = pf.parts, glassStats_.partDraws = pf.draws;
        glassStats_.paths += pf.paths, glassStats_.wipeStamps += pf.stamps;
        glassStats_.partSteps = std::max(glassStats_.partSteps, pf.steps);
        glassStats_.partsUnseen += pf.unseen, glassStats_.partJumps += pf.jumps, glassStats_.partBent += pf.bent;
        if (pf.bent && !glassBentWarned_) {
            glassBentWarned_ = true;
            log("glass: a wiper part's shape changed between two poses by %.4f panel px, more than float rounding explains (but within a stamp step, "
                "wipeStampStep map texels): stamped all the same, the change spread over its path; [glass] bent= counts such paths (told once a load)",
                pf.bentMost);
        }
    }
}

void Renderer::setGlassWiperImages(std::vector<GlassWiperImage> images, std::vector<std::pair<uint32_t, uint32_t>> dayNight) {
    glassWiperImages_ = std::move(images);
    glassTexImage_.clear();
    glassPartKey_.clear(), glassPartAlpha_.clear(), glassPartImages_.clear(), glassPartTexOf_.clear();
    // the wiper images' textures copied to the card already (BVE loads the panel before the vehicle's wiper is
    // set up): copied again at their next draw, where their alpha is read (readGlassPartAlpha) - that comes
    // before the frame's parts are collected and its update pushes the drops, so the first update pushes too
    if (!glassWiperImages_.empty())
        mirror::forEach(
            [](MirrorRes& m, void* ctx) {
                Renderer& self = *static_cast<Renderer*>(ctx);
                if (m.kind == ResKind::Tex && m.res && self.glassImageOf(m) >= 0) m.dirty = true;
            },
            this);
    glassPartDraws_.clear();
    glassPartWarned_.assign(glassWiperImages_.size(), false);
    glassParts_.setTwins(std::move(dayNight));
    applyGlassWiperImagesKey();
}

// [Glass] WiperImages over the vehicle's wiper images (glassWiperImagesWiping): which of them wipe, said in the
// log with every image as the panel file writes it (names to copy into the key), and each entry that is no
// image of this vehicle. Nothing to say before a vehicle's wiper is set up.
void Renderer::applyGlassWiperImagesKey() {
    std::vector<std::string> written, unmatched;
    for (const GlassWiperImage& im : glassWiperImages_) written.push_back(im.name);
    const std::string key = narrow(glassWiperImagesKey_);
    std::vector<bool> wiping = glassWiperImagesWiping(written, key, unmatched);
    if (!written.empty()) {
        std::string list;
        for (size_t i = 0; i < written.size(); ++i) list += (i ? "; " : "") + written[i] + (wiping[i] ? " wipes" : " does not wipe");
        log("glass: wiper images: %s ([Glass] WiperImages = %s)", list.c_str(), key.empty() ? "empty: every wiper image wipes" : key.c_str());
        for (const std::string& e : unmatched)
            log("glass: [Glass] WiperImages: %s is no wiper image of this vehicle (the images are the ones above): it does nothing", e.c_str());
    }
    glassParts_.setWiping(std::move(wiping));
}

namespace {
// The file a texture was loaded from (m.tag: TextureFile) as D3DX was given it, made full against the process's
// folder as D3DX itself does, in normalizePath's form - the form of panelImagePath
std::wstring textureFilePath(const MirrorRes& m) {
    wchar_t full[MAX_PATH * 2];
    const DWORD n = GetFullPathNameW(m.tag.name.c_str(), (DWORD)(sizeof full / sizeof full[0]), full, nullptr);
    return normalizePath(n > 0 && n < sizeof full / sizeof full[0] ? std::wstring(full, n) : m.tag.name);
}

// The one of `images` a texture was loaded from (-1: none), compared once per texture: its file (textureFilePath)
// against the images' paths, the first that is the same. Only textures loaded from a file are compared and kept in
// `of` by their mirror's id (onMirrorDestroyed takes a texture's entry with it), and only while there are images.
template <typename Image>
int32_t textureImageOf(const MirrorRes& m, const std::vector<Image>& images, std::unordered_map<uint64_t, int32_t>& of) {
    if (images.empty() || m.tag.kind != TagKind::TextureFile || m.tag.name.empty()) return -1;
    const auto it = of.find(m.id);
    if (it != of.end()) return it->second;
    int32_t image = -1;
    const std::wstring path = textureFilePath(m);
    for (size_t i = 0; i < images.size() && image < 0; ++i)
        if (images[i].path == path) image = (int32_t)i;
    of.emplace(m.id, image);
    return image;
}
}  // namespace

// The reference image a texture was loaded from (-1: none), compared once per texture (textureImageOf).
int32_t Renderer::glassRefImageOf(const MirrorRes& m) { return textureImageOf(m, glassPanel_.images, glassRefOf_); }

GlassDrawTransform Renderer::glassDrawTransform(const FrameRecord& rec, size_t i) const {
    const Cmd& c = rec.cmds[i];
    const PassState& ps = rec.passes[c.pass];
    GlassDrawTransform t;
    memcpy(t.world, rec.draws[c.drawConst].world, sizeof t.world);
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) {
            double s = 0;
            for (int j = 0; j < 4; ++j) s += (double)ps.cb.view[r * 4 + j] * ps.cb.proj[j * 4 + k];
            t.viewProj[r * 4 + k] = s;
        }
    t.x0 = ps.vp.X, t.y0 = ps.vp.Y, t.width = ps.vp.Width, t.height = ps.vp.Height;
    return t;
}

// The wiper image a texture was loaded from (-1: none), compared once per texture (textureImageOf), only while a
// vehicle's wiper images are known.
int32_t Renderer::glassImageOf(const MirrorRes& m) { return textureImageOf(m, glassWiperImages_, glassTexImage_); }

// The part texture of a wiper image's texture object (glassPartTexOf_; its number is the stamps' texture): made at
// its first use (the alpha read, or a draw), kept until the next set-up - its alpha too, after BVE releases the
// texture, so that stamps made with it still wipe. One per texture object of a wiper image since the set-up.
uint32_t Renderer::glassPartTexture(const MirrorRes& m) {
    const auto it = glassPartTexOf_.find(m.id);
    if (it != glassPartTexOf_.end()) return it->second;
    const uint32_t t = (uint32_t)glassPartAlpha_.size();
    glassPartKey_.push_back(0);
    glassPartAlpha_.emplace_back();
    glassPartImages_.emplace_back();
    glassPartTexOf_.emplace(m.id, t);
    return t;
}

// A draw of a wiper image as a part: its four corners around the quad as drawn (local, before its world matrix) and
// their texture coordinates. Whether the quad's corners or its matrix carry the needle's turn does not matter: the
// pose is taken through both (glassPartPose). False (why: the reason): not a quad of four corners drawn as two
// triangles in the panel's space - nothing of it is taken.
bool Renderer::glassPartOf(const FrameRecord& rec, size_t i, float corner[4][3], float u[4], float v[4], const char*& why) {
    const Cmd& c = rec.cmds[i];
    const VertexLayout& l = layouts_[rec.pipes[c.pipe].layout];
    if (l.posFloat4) return why = "its vertices are on the screen already (XYZRHW)", false;
    if (l.uvOff < 0) return why = "its vertices have no texture coordinates", false;
    if (c.topology != D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST && c.topology != D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP) return why = "not drawn as triangles", false;
    DrawVertices dv;
    if (!readDrawVertices(rec, i, dv, why)) return false;
    if ((size_t)l.uvOff + 8 > c.stride) return why = "its texture coordinates lie outside its vertex", false;
    const std::vector<uint32_t>& order = dv.order;
    // the corners: vertices of equal position and texture coordinates are one corner
    struct Corner {
        float p[3], uv[2];
    };
    std::vector<Corner> corners;
    std::vector<int> cornerOf(order.size());
    for (size_t k = 0; k < order.size(); ++k) {
        const uint8_t* at = dv.at(k, c.stride);
        if (!at) return why = "its vertices lie outside its buffer", false;
        Corner v;
        memcpy(v.p, at + l.posOff, 12), memcpy(v.uv, at + l.uvOff, 8);
        int found = -1;
        for (size_t j = 0; j < corners.size() && found < 0; ++j)
            if (memcmp(&corners[j], &v, sizeof v) == 0) found = (int)j;
        if (found < 0) {
            if (corners.size() == 4) return why = "it has more than four corners", false;
            found = (int)corners.size();
            corners.push_back(v);
        }
        cornerOf[k] = found;
    }
    // its triangles (a strip's every three in a row; those with two equal corners draw nothing)
    std::vector<std::array<int, 3>> tris;
    const bool strip = c.topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    for (size_t k = 0; k + 2 < cornerOf.size(); k += strip ? 1 : 3) {
        const std::array<int, 3> t{cornerOf[k], cornerOf[k + 1], cornerOf[k + 2]};
        if (t[0] != t[1] && t[1] != t[2] && t[0] != t[2]) tris.push_back(t);
    }
    if (corners.size() != 4 || tris.size() != 2) return why = "it is not one quad (four corners, two triangles)", false;
    // around the quad: the corner only the first triangle has, a shared one, the corner only the second has, the
    // other shared one
    auto has = [](const std::array<int, 3>& t, int v) { return t[0] == v || t[1] == v || t[2] == v; };
    int a = -1, b = -1, s0 = -1, s1 = -1;
    for (int v : tris[0]) {
        if (!has(tris[1], v)) a = v;
        else if (s0 < 0) s0 = v;
        else s1 = v;
    }
    for (int v : tris[1])
        if (!has(tris[0], v)) b = v;
    if (a < 0 || b < 0 || s1 < 0) return why = "its two triangles do not share an edge", false;
    const int around[4] = {a, s0, b, s1};
    for (int k = 0; k < 4; ++k) {
        const Corner& q = corners[around[k]];
        memcpy(corner[k], q.p, sizeof q.p);
        u[k] = q.uv[0], v[k] = q.uv[1];
    }
    return true;
}

// The vertices a draw reads, in the order drawn: copied into the record (drawn from memory), or of the managed
// buffer the span the draw reads (lo .. hi: a panel may keep all its quads in one buffer).
bool Renderer::readDrawVertices(const FrameRecord& rec, size_t i, DrawVertices& dv, const char*& why) {
    const Cmd& c = rec.cmds[i];
    const VertexLayout& l = layouts_[rec.pipes[c.pipe].layout];
    // the vertex numbers in the order drawn
    std::vector<uint32_t>& order = dv.order;
    order.assign(c.count, 0);
    if (c.geo & GF_IDX_ARENA) {
        const uint8_t* ip = rec.arena.data() + c.arenaIdx;
        for (uint32_t k = 0; k < c.count; ++k)
            order[k] = (uint32_t)c.baseVertex + ((c.geo & GF_IDX32) ? ((const uint32_t*)ip)[c.start + k] : ((const uint16_t*)ip)[c.start + k]);
    } else if (c.geo & GF_IDX_MIRROR) {
        MirrorRes* m = mirror::find(c.ib);
        if (!m || m->kind != ResKind::IB) return why = "its index buffer is not known", false;
        const UINT size = m->format == D3DFMT_INDEX32 ? 4 : 2;
        if ((uint64_t)(c.start + c.count) * size > m->bytes) return why = "its indices lie outside the index buffer", false;
        mirror::InternalScope internal;
        void* p = nullptr;
        auto* buf = static_cast<IDirect3DIndexBuffer9*>(c.ib);
        if (FAILED(buf->Lock(c.start * size, c.count * size, &p, D3DLOCK_READONLY)) || !p) return why = "its index buffer cannot be read", false;
        for (uint32_t k = 0; k < c.count; ++k) order[k] = (uint32_t)c.baseVertex + (size == 4 ? ((const uint32_t*)p)[k] : ((const uint16_t*)p)[k]);
        buf->Unlock();
    } else {
        for (uint32_t k = 0; k < c.count; ++k) order[k] = c.start + k;
    }
    if (order.empty() || l.posOff < 0 || (size_t)l.posOff + 12 > c.stride) return why = "it draws no vertex with a place", false;
    const uint32_t lo = *std::min_element(order.begin(), order.end()), hi = *std::max_element(order.begin(), order.end());
    dv.base = 0;
    dv.own.clear();
    if (c.geo & GF_VTX_ARENA) {
        dv.vb = rec.arena.data() + c.arenaVtx, dv.bytes = c.arenaVtxBytes;
    } else {
        dv.base = lo;
        MirrorRes* m = mirror::find(c.vb);
        const uint64_t from = c.vbOffset + (uint64_t)lo * c.stride, span = (uint64_t)(hi - lo + 1) * c.stride;
        if (!m || m->kind != ResKind::VB || from + span > m->bytes) return why = "its vertices lie outside its vertex buffer (or it is not known)", false;
        mirror::InternalScope internal;
        void* p = nullptr;
        auto* buf = static_cast<IDirect3DVertexBuffer9*>(c.vb);
        if (FAILED(buf->Lock((UINT)from, (UINT)span, &p, D3DLOCK_READONLY)) || !p) return why = "its vertex buffer cannot be read", false;
        dv.own.assign((const uint8_t*)p, (const uint8_t*)p + span);
        buf->Unlock();
        dv.vb = dv.own.data(), dv.bytes = dv.own.size();
    }
    return true;
}

// This frame's reference draws, and its wiper parts while the glass is drawn: BVE's draws after the 3D scene - the
// cab panel and what is drawn over it. A reference draw is the only draw in the frame of a reference image
// (glassparts.h; DeviceProxy::setUpGlassPanel); only its texture's file and its matrices are needed (no copy of the
// texture on the card). The frame's reference is the one whose world matrix's float rounding moves the panel least
// over what the default view shows (glassReferenceSlack: what H is built from decides, not a quad's size), of equal
// ones the first in the panel file. The track (GlassPanelTrack) takes it, or none, every frame this is called. The
// wiper parts (Wiper = auto): the draws with a texture loaded from one of the wiper images, in the frame's order,
// posed in the panel by the reference - none without one (the frame is a gap for them: counted, and told once a
// load). Their textures are the renderer's own copies, made ready for this frame by now.
void Renderer::collectGlassDraws(const FrameRecord& rec, size_t from, bool drawn) {
    glassPartDraws_.clear();
    glassRefDraws_.clear();
    glassRefNow_ = false, glassRefImage_ = -1;
    glassSpaceNew_ = updateGlassSpace();
    const bool wantParts = drawn && glassMode_ == WiperMode::Auto && !glassWiperImages_.empty();
    std::vector<uint32_t> times(glassPanel_.images.size(), 0);
    std::vector<size_t> drawnAt(glassPanel_.images.size(), 0), parts;
    for (size_t i = from; i < rec.cmds.size(); ++i) {
        const Cmd& c = rec.cmds[i];
        if (c.type != CMD_DRAW || !c.tex) continue;
        const Resolved& r = resolved_[i];
        MirrorRes* m = r.texM ? r.texM : mirror::find(c.tex);  // (a texture not copied to the card still names its file)
        if (!m || m->kind != ResKind::Tex) continue;
        const int32_t ref = glassRefImageOf(*m);
        if (ref >= 0) ++times[ref], drawnAt[ref] = i;
        if (wantParts && r.ok && r.texM && r.texM->res && glassImageOf(*r.texM) >= 0) parts.push_back(i);
    }
    // the reference draws (drawn once, with matrices: not on the screen already) and the frame's reference
    const GlassMat3 D = glassDefaultPanelView(glassPanelPlace(), width_, height_);
    GlassMat3 Dinv;
    glassMat3Invert(D, Dinv);  // (a scale and a shift: always)
    double shown[4][2];
    const double corners[4][2] = {{0, 0}, {(double)width_, 0}, {0, (double)height_}, {(double)width_, (double)height_}};
    for (int k = 0; k < 4; ++k) glassMat3Apply(Dinv, corners[k][0], corners[k][1], shown[k][0], shown[k][1]);
    double least = INFINITY;
    for (size_t k = 0; k < times.size(); ++k) {
        if (times[k] != 1 || layouts_[rec.pipes[rec.cmds[drawnAt[k]].pipe].layout].posFloat4) continue;
        glassRefDraws_.push_back({(int32_t)k, drawnAt[k]});
        const GlassRefImage& im = glassPanel_.images[k];
        const GlassDrawTransform t = glassDrawTransform(rec, drawnAt[k]);
        const double slack = glassReferenceSlack(t, im.x, im.y, shown, 4);
        GlassReference candidate;
        if (!(slack < least) || !glassMakeReference(t, im.x, im.y, candidate)) continue;  // (images in file order: the first of equals stays)
        least = slack, glassRef_ = candidate, glassRefNow_ = true, glassRefImage_ = (int32_t)k;
    }
    glassStats_.refDraws = (uint32_t)glassRefDraws_.size();
    if (glassRefNow_ && glassRefDraws_.size() > 1 && (glassRefChecks_ == 0 || nowSec() - glassRefCheckAt_ >= config().statsIntervalSec)) checkGlassReferences(rec);
    // where the panel lies this frame
    const bool changed = glassTrack_.frame(glassRefNow_ ? &glassRef_.H : nullptr, D);
    glassRefSeen_ = glassRefSeen_ || glassRefNow_;
    if (changed && glassRefStateLines_ < kGlassRefStateLines) {
        ++glassRefStateLines_;
        const char* more = glassRefStateLines_ == kGlassRefStateLines ? " (no more such lines this load; [glass] ref= counts the frames)" : "";
        if (glassTrack_.state() == GlassRefState::Have)
            log("glass: the panel's place from BVE's draw of %s (%zu reference draws in frame %llu)%s", glassPanel_.images[glassRefImage_].label.c_str(),
                glassRefDraws_.size(), (unsigned long long)frameNo_, more);
        else
            log("glass: frame %llu has no reference draw: %s (the water stands on the screen, the wiper's parts start anew)%s", (unsigned long long)frameNo_,
                glassTrack_.state() == GlassRefState::Kept ? "the panel's last place kept" : "the panel where the default view puts it", more);
    }
    if (!wantParts) return;
    if (!glassRefNow_) {
        // the wiper is drawn, but nothing poses its parts: a gap - no pose is made up
        if (!parts.empty()) {
            ++glassStats_.partsNoRef;
            bool& told = glassNoRefWarned_[glassRefSeen_ ? 1 : 0];
            if (!told) {
                told = true;
                log(glassRefSeen_ ? "glass: frame %llu draws the vehicle's wiper but no reference draw of the panel: its parts have no pose there and are "
                                    "followed anew after it - what the blade passes in such frames is not wiped (gaps; a panel whose only reference blinks, "
                                    "a pilot lamp, leaves bands). [glass] noref= counts such frames (told once a load)"
                                  : "glass: frame %llu draws the vehicle's wiper but no frame of this load had a reference draw of the panel: its parts have "
                                    "no pose - nothing is wiped while this lasts. [glass] noref= counts such frames (told once a load)",
                    (unsigned long long)frameNo_);
            }
        }
        return;
    }
    for (size_t i : parts) {
        const Resolved& r = resolved_[i];
        const int32_t image = glassImageOf(*r.texM);
        float v[4][3];
        GlassPartDraw d;
        const char* why = "";
        if (!glassPartOf(rec, i, v, d.u, d.v, why)) {
            if ((size_t)image < glassPartWarned_.size() && !glassPartWarned_[image]) {
                glassPartWarned_[image] = true;
                log("r12: glass: a draw of the wiper image %s is not a wiper part: %s - it wipes nothing (told once per image)", glassWiperImages_[image].name.c_str(), why);
            }
            continue;
        }
        d.image = (uint32_t)image;
        d.texture = glassPartTexture(*r.texM);
        glassPartPose(glassRef_, glassDrawTransform(rec, i), v, d);
        glassPartDraws_.push_back(d);
    }
}

// The self-check of the frame's reference draws (glassparts.h: glassReferencesDisagree): the frame's reference
// against each other reference draw at that draw's corners. Since the last [glass] line the pair with the least room
// under its bound (off - bound the largest: a pair past its bound shows before any within it) goes into it with that
// bound, and the pairs drawn in another pass (the bound's premise does not hold: not compared) are counted; one past
// its bound is told once a load, naming the two images - their section type or file breaks what the panel's place
// assumes, and the water keeps the frame's reference's place.
void Renderer::checkGlassReferences(const FrameRecord& rec) {
    // a draw's quad is two triangles: its four corners are among the first six vertices drawn (a list) or the first
    // four (a strip)
    constexpr int kQuadVertices = 6;
    ++glassRefChecks_, glassRefCheckAt_ = nowSec();
    ++glassStats_.refChecks;
    for (const GlassRefDraw& r : glassRefDraws_) {
        if (r.image == glassRefImage_) continue;
        const Cmd& c = rec.cmds[r.cmd];
        const VertexLayout& l = layouts_[rec.pipes[c.pipe].layout];
        DrawVertices dv;
        const char* why = "";
        if (!readDrawVertices(rec, r.cmd, dv, why)) continue;
        const GlassRefImage& im = glassPanel_.images[r.image];
        double pts[kQuadVertices][2];
        int n = 0;
        for (size_t k = 0; k < dv.order.size() && n < kQuadVertices; ++k) {
            const uint8_t* at = dv.at(k, c.stride);
            if (!at) continue;
            float p[2];
            memcpy(p, at + l.posOff, sizeof p);
            pts[n][0] = im.x + p[0], pts[n][1] = im.y - p[1];  // (local y is up: panel pixels are y down)
            ++n;
        }
        double bound = 0;
        const double off = glassReferencesDisagree(glassRef_.t, glassRef_.lx, glassRef_.ly, glassDrawTransform(rec, r.cmd), im.x, im.y, pts, n, bound);
        if (off == kGlassRefOtherPass) ++glassStats_.refOtherPass;
        if (off < 0) continue;
        if (!glassStats_.refPair || off - bound > glassStats_.refOff - glassStats_.refBound)
            glassStats_.refPair = true, glassStats_.refOff = off, glassStats_.refBound = bound;
        if (off > bound && !glassRefWarned_) {
            glassRefWarned_ = true;
            log("glass: SELF-CHECK: BVE's draws of %s and %s put the panel %.4f px apart on the screen, rounding explains %.4f px - that section type or "
                "file breaks what the panel's place assumes (docs/GLASS_RAIN_DESIGN.md 2.2); the water keeps the place of the first (told once a load)",
                glassPanel_.images[glassRefImage_].label.c_str(), im.label.c_str(), off, bound);
        }
    }
}

// The alpha of a wiper image's texture, read where ensureTexture reads its pixels anyway - from the very copy it
// puts on the card: the bytes the map's update wipes with and the push reads (one source), under a new key
// (GlassWipeTexture::key: the bytes changed), and the image pooled for the push.
void Renderer::readGlassPartAlpha(const MirrorRes& m, D3DFORMAT format, UINT width, UINT height, const uint8_t* bits, INT pitch) {
    if (glassImageOf(m) < 0) return;
    const uint32_t t = glassPartTexture(m);
    glassPartKey_[t] = ++glassPartKeys_;
    GlassPartAlpha& a = glassPartAlpha_[t];
    a = GlassPartAlpha{};
    if (formatInfo(format).blockBytes) {
        // (ensureTexture copies a block-compressed texture only when its size is a multiple of 4, as the card needs)
        const DWORD f = (DWORD)format;
        glassBlockAlpha(f == D3DFMT_DXT1 ? GlassBlocks::BC1 : f == D3DFMT_DXT2 || f == D3DFMT_DXT3 ? GlassBlocks::BC2 : GlassBlocks::BC3, bits, pitch, width,
                        height, a);
    } else {
        a.width = width, a.height = height;
        a.alpha.resize((size_t)width * height);
        std::vector<uint32_t> row(width);
        for (UINT y = 0; y < height; ++y) {
            const uint8_t* s = bits + (size_t)y * pitch;
            uint8_t* d = a.alpha.data() + (size_t)y * width;
            switch ((DWORD)format) {
            case D3DFMT_A8R8G8B8:
                for (UINT x = 0; x < width; ++x) d[x] = s[x * 4 + 3];
                break;
            case D3DFMT_X8R8G8B8: memset(d, 255, width); break;  // (the card's B8G8R8X8 reads alpha 1)
            default:  // the formats converted for the card (formatInfo: convert, every other format): the alpha they get there
                convertRow(format, s, row.data(), width);
                for (UINT x = 0; x < width; ++x) d[x] = (uint8_t)(row[x] >> 24);
                break;
            }
        }
    }
    glassPartImages_[t] = glassPartImage(a);
}

void Renderer::glassWipeList(const std::vector<GlassWipeStamp>& stamps, std::vector<GlassWipeStamp>& wipes, std::vector<GlassWipeTexture>& textures,
                             std::vector<uint32_t>& images) {
    wipes.clear(), textures.clear(), images.clear();
    std::vector<int32_t> slot(glassPartAlpha_.size(), -1);  // (-1: not in the list yet)
    for (const GlassWipeStamp& s : stamps) {
        // (every stamp's texture is a part texture: they live until the next set-up, which drops the stamps too)
        int32_t& at = slot[s.texture];
        if (at < 0) {
            const GlassPartAlpha& a = glassPartAlpha_[s.texture];
            at = (int32_t)textures.size();
            textures.push_back({glassPartKey_[s.texture], a.alpha.empty() ? nullptr : a.alpha.data(), a.width, a.height});
            images.push_back(s.texture);
        }
        wipes.push_back(s);
        wipes.back().texture = (uint32_t)at;
    }
}

// Our own blades and their window (the same blades for the water and the picture), in the glass pixels: the default
// view's, which this frame's view puts on the screen with the panel.
Renderer::GlassGeo Renderer::glassGeometry() const {
    GlassGeo g{};
    const float W = (float)width_, H = (float)height_;
    const float* win = kGlassOwnWiperWindow;
    g.vl = win[0] * W, g.vt = win[1] * H, g.vr = win[2] * W, g.vb = win[3] * H;
    g.wiper = glassWiperGeo(glassRainParams(), glassSetup_, win, glassMapPlace_, H);
    return g;
}

// The slots of the views of the application's depth pictures, asked for until all are there. False: not yet
// (the heap is full) - the water is drawn without the scene's depth until then.
bool Renderer::glassDepthSlots() {
    bool all = true;
    for (uint32_t& v : glassDepthSrv_) {
        if (v == UINT32_MAX) v = allocSrv();
        all = all && v != UINT32_MAX;
    }
    if (!all && !glassDepthLogged_) {
        glassDepthLogged_ = true;
        log("r12: glass rain: no shader resource views left for the scene's depth - the water is drawn without it until some are free (logged once)");
    }
    return all;
}

float Renderer::glassFovDeg() const { return glassFovY_ / kDegToRad; }

// One frame of the water: the textures and the dry map made ready, then the CPU half's tick (with the blades and,
// always, the map's place: its texels are the glass the running drops live on) and, when it made an update, its
// passes on the map. (A map made anew for another place has started the water anew on both halves already:
// makeRain. The tick's newGlass then only says that its glass followed.)
void Renderer::updateRain(const GlassGeo& g) {
    if (!glassGpu_.prepare(cl_.Get(), glassHost_)) {
        rainFailed("the upload of the water's textures");
        return;
    }
    GlassTickIn in;
    in.now = glassBlade_.clock();
    in.intensity = glassIntensity_;
    in.speedMs = glassSpeedKmh / 3.6f;
    in.wiper = glassBlade_.position() >= 0;
    in.wiperAnew = glassBlade_.anew();
    in.wiperPos = std::max(glassBlade_.position(), 0.0f);
    in.geo = g.wiper;
    // the vehicle's drawn wiper: the very stamps the map's update gets (their texture: the part texture's number),
    // for the push - the new ones push, those kept over from an update that could not take them all do not again
    in.stamps = &glassParts_.stamps();
    in.motion = &glassParts_.motion();
    in.starts = &glassParts_.starts();
    in.partImages = &glassPartImages_;
    in.stampsNew = glassParts_.pushedUpTo();
    const double ts = nowSec();
    const GlassTickOut& o = rain_->tick(in);
    glassStats_.tickMs += (nowSec() - ts) * 1000.0;
    if (o.fellAsleep) {
        char why[64];
        snprintf(why, sizeof why, "no rain for %.0f s", rain_->params().drySleepFactor / rain_->params().drySpeed);
        setGlassAwake(false, why);
        return;
    }
    if (!o.updated) return;
    glassBlade_.followed();  // (this update has followed the blade from where it is)
    glassParts_.pushed();
    const RainCB r = glassUpdateConstants(rain_->params(), g.wiper, o);
    // the vehicle's drawn wiper: every stamp waiting, with the images they wipe with; the map takes them from the
    // front as far as the frame's upload memory goes, the rest wait for the next update
    glassWipeList(glassParts_.stamps(), glassWipes_, glassWipeTex_, glassWipeTexImage_);
    size_t taken = 0;
    if (!glassGpu_.update(cl_.Get(), glassHost_, r, o.stamp, o.strips, glassWipes_, glassWipeTex_, taken)) {
        // (the update is made on the CPU, not on the map: both start anew, the stamps dropped with the water)
        rainFailed("the upload of an update");
        return;
    }
    glassParts_.taken(taken);
    if (const uint64_t dropped = glassGpu_.wipesDropped(); dropped != glassWipesDroppedSeen_) {
        glassStats_.wipesUnwiped += (uint32_t)(dropped - glassWipesDroppedSeen_);
        glassWipesDroppedSeen_ = dropped;
        if (!glassUnwipedWarned_) {
            glassUnwipedWarned_ = true;
            log("glass: a wiper part's image could not be put on the card (its texture or its upload: no memory; %llu such tries so far): its stamps "
                "wipe nothing until it can - the water stays where that part went. [glass] unwiped= counts such stamps (told once a load)",
                (unsigned long long)glassGpu_.wipeImagesFailed());
        }
    }
    rainCbLast_ = r;
    ++rainUpdates_;
    const uint32_t n[6] = {o.stamp ? 1u : 0u, (uint32_t)o.spawned, (uint32_t)o.expired, (uint32_t)o.leftArea, (uint32_t)o.pushed, (uint32_t)o.pushedOff};
    for (int i = 0; i < 6; ++i) rainTotals_[i] += n[i];
    ++glassStats_.updates;
    glassStats_.stamps += n[0], glassStats_.spawned += n[1], glassStats_.expired += n[2], glassStats_.leftArea += n[3];
    glassStats_.pushed += n[4], glassStats_.pushedOff += n[5];
    glassStats_.maxDrops = std::max(glassStats_.maxDrops, (uint32_t)rain_->drops().size());
}

// Frame generation's motion vectors where this frame's glass shows something, over the scene's in mvTarget
// (a render target now): the water is fixed to the panel, so where it bends the picture the vector is the glass's
// own motion (the view's toPrevious; exactly 0 when the panel did not move); our blades turn about their pivots and
// move with the panel. Timed with the glass (part 1).
void Renderer::drawGlassMotion(FrameCtx& f, D3D12_CPU_DESCRIPTOR_HANDLE mvTarget) {
    if (glassMv_.frame != frameNo_ || !glassGpu_.motionMade()) return;
    gpuTimeBegin(f, 1);
    const D3D12_GPU_DESCRIPTOR_HANDLE picture = srvGpu(glassMv_.pictureSrv), depth = srvGpu(glassMv_.depthSrv);  // (the picture is not read)
    if (glassMv_.water)
        glassGpu_.draw(cl_.Get(), glassHost_, GlassGpu::Draw::WaterMotion, mvTarget, width_, height_, glassMv_.cb, picture, depth, true);
    const D3D12_RECT& box = glassMv_.bladeBox;
    if (glassMv_.blades && box.right > box.left && box.bottom > box.top)  // (the rest of the screen has no blade)
        glassGpu_.draw(cl_.Get(), glassHost_, GlassGpu::Draw::BladeMotion, mvTarget, width_, height_, glassMv_.cb, picture, depth, glassMv_.water, &box);
    gpuTimeEnd(f, 1);
}

// [Test] GlassDump: the water as it stands, written to the file src/BveLightUE/test/glass-dump.py reads
// (glassgpu.h: writeGlassDump has the layout). `data` is what copyGlassDump had copied, `planes` which of it.
void Renderer::dumpGlass(const uint8_t* data, int planes) {
    GlassDumpIn d;
    d.rain = rain_.get();
    d.bladesDrawn = (uint32_t)glassMv_.blades;
    d.width = width_, d.height = height_;
    d.intensity = glassIntensity_;
    d.clock = (float)glassBlade_.clock();
    d.fovDeg = glassFovDeg();
    memcpy(d.window, kGlassOwnWiperWindow, sizeof d.window);
    d.bladePos = glassBlade_.position();
    d.glass = glassCbLast_, d.update = rainCbLast_;
    // (the view is in d.glass, as the pass read it) the panel's place as read from its file, and its transform to the map
    memcpy(d.panelToMap, glassPanelToMap_, sizeof d.panelToMap);
    d.panelPlaced = glassPanel_.placed, d.panel = glassPanel_.place;
    d.updates = rainUpdates_;
    memcpy(d.totals, rainTotals_, sizeof d.totals);
    auto plane = [&](int i) { return GlassDumpPlane{data + glassDumpFp_[i].Offset, glassDumpFp_[i].Footprint.RowPitch, glassDumpFp_[i].Footprint.Format}; };
    // the map's texels as copied (copyGlassDump: the map's own size, whatever place came since; the wipe mask's too)
    d.mapWidth = glassDumpFp_[0].Footprint.Width, d.mapHeight = glassDumpFp_[0].Footprint.Height;
    d.map = plane(0);
    if (planes & kDumpPictures) d.picture = plane(1), d.target = plane(2);
    if (planes & kDumpDepth) d.depth = plane(3);
    if (planes & kDumpKeep) d.keep = plane(4);
    d.wipes = &glassDumpWipes_, d.pending = &glassDumpPending_, d.parts = &glassDumpParts_;
    for (const GlassPartAlpha& a : glassDumpAlpha_) {
        GlassDumpImage image;
        if (a.width && a.alpha.size() >= (size_t)a.width * a.height) image.alpha = a.alpha.data(), image.width = a.width, image.height = a.height;
        d.partImages.push_back(image);
    }
    const bool ok = writeGlassDump(glassDumpNext.c_str(), d);
    log("r12: glass rain %s %s (%llu updates, %d running drops, rain %.2f; the drawn wiper: %zu stamps in the last update, %zu pending, %zu parts shown, %zu textures%s%s)",
        ok ? "dumped to" : "NOT dumped (a plane not of the dump's format, or the file could not be written):", narrow(glassDumpNext).c_str(),
        (unsigned long long)rainUpdates_, (int)rain_->drops().size(), glassIntensity_, glassDumpWipes_.size(), glassDumpPending_.size(), glassDumpParts_.size(),
        glassDumpAlpha_.size(),
        planes & kDumpPictures ? ", with the picture before and after the glass pass" : ", without the pictures: the application's picture is not of the target's size and format",
        planes & kDumpDepth ? " and the scene's depth" : glassCbLast_.depth.given > 0.5f ? "; the scene's depth is not of the screen's size: not in the dump" : "; the pass read no depth");
}

// [Test] GlassDump, right after the glass pass (before our blades): the map and - when the application's
// picture is one of the target's size and format - that picture and the target as the pass left it, and the
// application's depth when the pass read it (`depth`, else null), are copied, to be read back with this frame
// (dumpGlass writes them once the frame is through). A frame without water (asleep, or no update since it was
// cleared) has nothing to dump: the log says so.
void Renderer::copyGlassDump(UINT bb, uint32_t& bbState, ID3D12Resource* picture, uint32_t& pictureState, ID3D12Resource* depth, uint32_t& depthState) {
    if (!glassMv_.water || rainUpdates_ == 0) {
        log("r12: glass rain: nothing dumped to %s (%s)", narrow(glassDumpNext).c_str(),
            glassMv_.water ? "no update of the water since it was cleared" : "the water is asleep");
        return;
    }
    ID3D12Resource* const keep = glassGpu_.texture(GlassGpu::Texture::Keep);
    ID3D12Resource* const from[kGlassDumpPlanes] = {glassGpu_.texture(GlassGpu::Texture::Map), picture, backbuf_[bb].Get(), depth, keep};
    const D3D12_RESOURCE_DESC pd = picture->GetDesc(), td = backbuf_[bb]->GetDesc();
    int planes = kDumpMap;
    if (pd.Width == td.Width && pd.Height == td.Height && pd.Format == td.Format) planes |= kDumpPictures;
    if (depth) {
        const D3D12_RESOURCE_DESC dd = depth->GetDesc();
        if (dd.Width == td.Width && dd.Height == td.Height && dd.Format == DXGI_FORMAT_R32_FLOAT) planes |= kDumpDepth;
    }
    if (keep) planes |= kDumpKeep;
    const bool take[kGlassDumpPlanes] = {true, (planes & kDumpPictures) != 0, (planes & kDumpPictures) != 0, (planes & kDumpDepth) != 0, keep != nullptr};
    UINT64 bytes = 0;
    auto place = [&](const D3D12_RESOURCE_DESC& d, D3D12_PLACED_SUBRESOURCE_FOOTPRINT& fp) {
        const UINT64 at = (bytes + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1) & ~(UINT64)(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1);
        UINT64 size = 0;
        dev_->GetCopyableFootprints(&d, 0, 1, at, &fp, nullptr, nullptr, &size);
        bytes = at + size;
    };
    for (int i = 0; i < kGlassDumpPlanes; ++i)
        if (take[i]) place(from[i]->GetDesc(), glassDumpFp_[i]);
    // the wiping: the images the last update's stamps index (in their order), then those of the stamps made
    // since (pending: the next update wipes them) and of the parts shown now that are not among them; each one's
    // alpha as the wiping reads it (the CPU's copy, block-compressed images decoded), copied now
    glassDumpWipes_ = glassWipes_;
    glassDumpPending_ = glassParts_.stamps();
    glassDumpParts_ = glassParts_.shown();
    std::vector<uint32_t> images = glassWipeTexImage_;
    auto index = [&](uint32_t& texture) {  // (an image number into the dump's list)
        const size_t at = std::find(images.begin(), images.end(), texture) - images.begin();
        if (at == images.size()) images.push_back(texture);
        texture = (uint32_t)at;
    };
    for (GlassWipeStamp& s : glassDumpPending_) index(s.texture);
    for (GlassWipePartShown& s : glassDumpParts_) index(s.texture);
    glassDumpAlpha_.assign(images.size(), GlassPartAlpha{});
    for (size_t i = 0; i < images.size(); ++i)
        if (images[i] < glassPartAlpha_.size()) glassDumpAlpha_[i] = glassPartAlpha_[images[i]];
    if (!glassDumpRb_ || glassDumpRb_->GetDesc().Width < bytes) {
        glassDumpRb_.Reset();
        auto hp = heapProps(D3D12_HEAP_TYPE_READBACK);
        auto rd = bufferDesc(bytes);
        dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&glassDumpRb_));
    }
    if (!glassDumpRb_) return;
    auto to = [&](int i) {
        D3D12_TEXTURE_COPY_LOCATION t{glassDumpRb_.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        t.PlacedFootprint = glassDumpFp_[i];
        return t;
    };
    auto copy = [&](int i, uint32_t& state, D3D12_RESOURCE_STATES after) {
        transition(from[i], state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        const D3D12_TEXTURE_COPY_LOCATION t = to(i);
        D3D12_TEXTURE_COPY_LOCATION src{from[i], D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        cl_->CopyTextureRegion(&t, 0, 0, 0, &src, nullptr);
        transition(from[i], state, after);
    };
    glassGpu_.copy(cl_.Get(), GlassGpu::Texture::Map, to(0));
    if (planes & kDumpPictures) {
        copy(1, pictureState, (D3D12_RESOURCE_STATES)pictureState);
        copy(2, bbState, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    if (planes & kDumpDepth) copy(3, depthState, (D3D12_RESOURCE_STATES)depthState);
    if (planes & kDumpKeep) glassGpu_.copy(cl_.Get(), GlassGpu::Texture::Keep, to(4));
    glassDumpPlanes_ = planes;
}

// Draws the picture made by the Unreal Engine application over the whole target (with rain on the
// glass and the wipers when they are on). seq: the BVE frame the picture is of (its camera and depth).
// glassDump: [Test] GlassDump asks for this frame's water (target is back buffer bb).
void Renderer::blitUe(FrameCtx& f, D3D12_CPU_DESCRIPTOR_HANDLE target, uint32_t index, uint32_t seq, UINT bb, uint32_t& bbState, bool glassDump) {
    if (ueSrvGeneration_ != ue_->generation()) {
        ueSrvGeneration_ = ue_->generation();
        for (uint32_t i = 0; i < blf::kImageCount; ++i) dev_->CreateShaderResourceView(ue_->image(i), nullptr, srvCpu(ueSrv_[i]));
    }
    ID3D12Resource* img = ue_->image(index);
    uint32_t st = D3D12_RESOURCE_STATE_COMMON;
    transition(img, st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    const D3D12_GPU_DESCRIPTOR_HANDLE srv = srvGpu(ueSrv_[index]);
    // the rain on the glass now: the weather's, as far as the sky is open (none in a tunnel or under a roof)
    const GlassRainParams& P = glassRainParams();
    glassIntensity_ = glassWeather_ * glassSkyShare(P, glassSkyOpen);
    // asleep and it rains (again, or out of a tunnel), with the water there: awake (rain_ is there exactly while its
    // textures are, at the place's size: makeRain - which puts the glass to sleep when it loses them)
    if (!glassAwake_ && rain_ && glassGpu_.passMade() && glassIntensity_ > P.sleepIntensity) setGlassAwake(true, "rain");
    Upload cb;
    if (glassOn_) cb = allocUpload(f, (sizeof(GlassCB) + 255) & ~(size_t)255, 256);
    if (glassOn_ && cb.ptr) {
        const double tg = nowSec();
        glassHost_.frame = &f;
        updateGlass();
        glassStats_.bladeMs += (nowSec() - tg) * 1000.0;
        const GlassGeo g = glassGeometry();
        gpuTimeBegin(f, 0);
        if (glassAwake_) updateRain(g);  // (it may fall asleep here: no rain for long enough)
        // (the map is read only once it is made and its clear is done: a map made anew, or set dry, before prepare ran)
        const bool water = glassAwake_ && glassGpu_.waterReady();
        const float W = (float)width_, H = (float)height_;
        // the scene's depth, where the application shares it with this picture (while [Glass] GlassRain is on, and
        // under frame generation):
        // the look's "scene close behind the glass" (lookMinMul) and the refraction's "nothing in front of the glass"
        ID3D12Resource* depthTex = nullptr;
        float nearCm = 0;
        if (water) {
            blf::ImageCamera cam{};
            ID3D12Resource* d = ue_->depthImage(index);
            if (d && glassDepthSlots() && ue_->imageCamera(index, seq, &cam) && cam.proj[14] > 0) depthTex = d, nearCm = (float)cam.proj[14];
        }
        uint32_t depthSt = D3D12_RESOURCE_STATE_COMMON;
        if (depthTex) {
            if (!glassDepthViews_ || glassDepthGeneration_ != ue_->generation()) {
                glassDepthViews_ = true;
                glassDepthGeneration_ = ue_->generation();
                const D3D12_SHADER_RESOURCE_VIEW_DESC sd = ueDepthSrvDesc();
                for (uint32_t i = 0; i < blf::kImageCount; ++i)
                    if (ue_->depthImage(i)) dev_->CreateShaderResourceView(ue_->depthImage(i), &sd, srvCpu(glassDepthSrv_[i]));
            }
            transition(depthTex, depthSt, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        const uint32_t depthSrv = depthTex ? glassDepthSrv_[index] : ueSrv_[index];  // (the picture where no depth is read)
        // our blades are drawn only when our own wiper runs: a vehicle that drives the wiper draws its own on its panel
        const int blades = glassMode_ == WiperMode::On ? g.wiper.blades : 0;
        // our blades as drawn in the frame before (their smear and motion vectors): known only when this frame
        // follows it and it drew the same blades - else they start where they are, without motion
        const bool shownBefore = blades > 0 && glassContinuous_ && glassMv_.blades == blades;
        const GlassShown now{{{g.wiper.pivot[0][0], g.wiper.pivot[0][1]}, {g.wiper.pivot[1][0], g.wiper.pivot[1][1]}}, g.wiper.length, glassAngle_};
        GlassPassIn in;
        in.width = W, in.height = H;
        in.wiper = g.wiper;
        in.window[0] = g.vl, in.window[1] = g.vt, in.window[2] = g.vr, in.window[3] = g.vb;
        in.angle = glassAngle_;
        in.moved = shownBefore ? glassMoved_ : 0.0f;
        in.before = shownBefore ? glassShown_ : now;
        in.water = water;
        in.depth = depthTex != nullptr, in.nearCm = nearCm;
        in.sun = ue_->waterSun.load(std::memory_order_relaxed);
        in.view = glassView_;
        const GlassCB c = glassPassConstants(P, in);
        // (the place is made for this width before every pass - updateGlassSpace; said if that ever fails to hold)
        if (const bool fits = glassPassFits(in); fits == glassUnfitWarned_) {
            glassUnfitWarned_ = !fits;
            if (!fits)
                log("glass: the map's place was made for a picture %.0f px wide, the pass draws %u: no water and none of our blades are drawn until "
                    "they agree", in.wiper.map.width, width_);
            else
                log("glass: the map's place is of the pass's width again (%u px): the water is drawn", width_);
        }
        // the [glass] line's outside=: a frame whose pass draws the water and reads the map off its shares 0..1
        // somewhere - the pass draws no water there (shaders.h, Water: a point outside 0..1 on either axis, or beyond
        // the panel plane's horizon, has none). The pass reads each pixel at four points a quarter pixel either side of
        // its centre (PSGlass: px + float2(k & 1, k >> 1) * 0.5 - 0.25, a pixel's centre at i + 0.5), so the outermost
        // points it reads are a quarter pixel in from the screen's corners. Where the map lies on the screen is convex
        // (the view takes the map's square to a convex quad on the near side of the horizon, and a segment between two
        // points on that side stays there), so the pass reads off the map exactly when one of those four points does,
        // up to the card's own float rounding. Taken with the constants the pass is given (the rows toMap0..2) and the
        // shader's own function and test.
        if (c.look.water > 0.5f) {
            using glasswiperule::float2;
            constexpr float kReadInset = 0.25f;  // (PSGlass's outermost read from a pixel's edge; the two lines go together)
            bool outside = false;
            for (int k = 0; k < 4; ++k) {
                const float2 p(k & 1 ? W - kReadInset : kReadInset, k & 2 ? H - kReadInset : kReadInset);
                const float2 uv = glasswiperule::GlassViewPoint(p, c.toMap0.m0, c.toMap0.m1, c.toMap0.m2, c.toMap1.m0, c.toMap1.m1, c.toMap1.m2, c.toMap2.m0,
                                                                c.toMap2.m1, c.toMap2.m2);
                outside = outside || !(uv.x >= 0 && uv.x <= 1 && uv.y >= 0 && uv.y <= 1);
            }
            glassStats_.mapOutside += outside ? 1 : 0;
        }
        memcpy(cb.ptr, &c, sizeof c);
        glassCbLast_ = c;
        glassShown_ = now;
        glassMv_ = GlassMotion{};
        glassMv_.frame = frameNo_, glassMv_.cb = cb.va, glassMv_.water = water, glassMv_.blades = blades;
        if (blades > 0) {
            // each blade's line from its pivot at the angle shown, widened by the widest part BladeCover draws (the
            // hub, the rubber smeared by its motion, the arm beside it: glasswiper.hlsl, the text BladeCover uses)
            // and its soft edge - beyond that it covers nothing - in glass pixels, then on the screen through this
            // frame's view, and one pixel more there: the card works the view out in float (glassview.h: well under
            // a thousandth of a pixel off the CPU's), and the box's floor and ceiling take every pixel centre in it
            constexpr float kScreenSpare = 1;
            const float L = g.wiper.length;
            const float reach = glassBladeReach(P, L) + P.bladeSoftEdge * L;
            float x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
            for (int b = 0; b < blades; ++b) {
                const float px = g.wiper.pivot[b][0], py = g.wiper.pivot[b][1];
                const float tx = px + L * std::cos(glassAngle_), ty = py - L * std::sin(glassAngle_);
                x0 = std::min({x0, px, tx}), x1 = std::max({x1, px, tx}), y0 = std::min({y0, py, ty}), y1 = std::max({y1, py, ty});
            }
            const float glassBox[4] = {x0 - reach, y0 - reach, x1 + reach, y1 + reach};
            float s[4] = {0, 0, W, H};  // (a corner beyond the panel plane's horizon: the whole screen)
            if (glassBoxOnScreen(glassView_, g.wiper.map, glassBox, s)) s[0] -= kScreenSpare, s[1] -= kScreenSpare, s[2] += kScreenSpare, s[3] += kScreenSpare;
            else s[0] = 0, s[1] = 0, s[2] = W, s[3] = H;
            auto clampTo = [](float v, float hi) { return (LONG)std::min(std::max(v, 0.0f), hi); };
            glassMv_.bladeBox = {clampTo(std::floor(s[0]), W), clampTo(std::floor(s[1]), H), clampTo(std::ceil(s[2]), W), clampTo(std::ceil(s[3]), H)};
        }
        glassMv_.pictureSrv = ueSrv_[index], glassMv_.depthSrv = depthSrv;
        glassGpu_.draw(cl_.Get(), glassHost_, GlassGpu::Draw::Glass, target, width_, height_, cb.va, srv, srvGpu(depthSrv), water);
        if (glassDump) copyGlassDump(bb, bbState, img, st, depthTex, depthSt);  // (the water alone: before our blades)
        // then our blades over everything
        if (blades > 0) glassGpu_.draw(cl_.Get(), glassHost_, GlassGpu::Draw::Blades, target, width_, height_, cb.va, srv, srvGpu(depthSrv), water);
        gpuTimeEnd(f, 0);
        if (depthTex) transition(depthTex, depthSt, D3D12_RESOURCE_STATE_COMMON);
        transition(img, st, D3D12_RESOURCE_STATE_COMMON);
        lastGlassCpuMs += (nowSec() - tg) * 1000.0;
        glassHost_.frame = nullptr;  // (the frame's upload memory is this frame's only)
        return;
    }
    if (glassDump) log("r12: glass rain: nothing dumped to %s (the glass pass is not drawn: no water awake, no wiper of ours)", narrow(glassDumpNext).c_str());
    // (PSCopy reads t0 only; every parameter of the root signature is bound all the same)
    const PostCB c{};
    beginFullscreen(rootSigPost_.Get(), psoCopy_.Get(), target, 1, width_, height_);
    cl_->SetGraphicsRootDescriptorTable(0, srv);
    cl_->SetGraphicsRootDescriptorTable(1, srv);
    cl_->SetGraphicsRoot32BitConstants(2, sizeof c / 4, &c, 0);
    cl_->SetGraphicsRootDescriptorTable(3, srv);
    cl_->DrawInstanced(3, 1, 0, 0);
    transition(img, st, D3D12_RESOURCE_STATE_COMMON);
}

}  // namespace bl
