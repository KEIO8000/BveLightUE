// Rain on the cab's front glass, the half on the graphics card (docs/GLASS_RAIN_DESIGN.md): the pipelines of
// kGlassShader (shaders.h), the water map with its twin, the drop pattern and the running drops' dot, the
// passes of one update and the glass pass, with the constants each is given, and the test dump of the water.
// The renderer draws the glass with it inside its own frame; the offline test (test/glasswarp.cpp) runs the
// same code on Direct3D's software adapter, without BVE. The CPU half is glasswater.h.
#pragma once

#include "d3dutil.h"
#include "glassparts.h"
#include "glassview.h"
#include "glasswater.h"
#include "glasswipe.h"
#include "shaders.h"

#include <vector>

namespace bl {

// What the owner of the frame lends: slots of the shader-resource heap that is bound while the glass is drawn
// (UINT32_MAX: none left; a slot is never given back - the heap is filled from the front - so a slot once
// given stays this object's, also across a failed make and the next try), memory for this frame's uploads,
// and the full-screen vertex shader the owner compiled for its own passes (VSFull with uv, kHlslFullscreen;
// null: none), which the glass's full-screen passes share.
class GlassGpuHost {
public:
    virtual uint32_t allocSrv() = 0;
    virtual D3D12_CPU_DESCRIPTOR_HANDLE srvCpu(uint32_t slot) const = 0;
    virtual D3D12_GPU_DESCRIPTOR_HANDLE srvGpu(uint32_t slot) const = 0;
    virtual UploadSpan upload(size_t bytes, size_t align) = 0;
    virtual ID3DBlob* fullscreenVs() const = 0;

protected:
    ~GlassGpuHost() = default;
};

// The constants of an update's passes (RainCB) with the blades g, on the picture with the map's place g.map - its
// extent in glass units too (g.map.texels: the map the passes draw into must be of that size, GlassGpu::mapTexels).
RainCB glassUpdateConstants(const GlassRainParams& P, const GlassWiperGeo& g, const GlassTickOut& o);

// Our own blades as shown in a frame: their pivots (pixels), length (pixels) and angle (rad).
struct GlassShown {
    float pivot[kMaxBlades][2];
    float length;
    float angle;
};
// A frame's glass pass.
struct GlassPassIn {
    float width = 0, height = 0;  // the picture, pixels
    GlassWiperGeo wiper;          // the blades on it, and the map's place on its glass pixels (wiper.map, made for this picture's width)
    float window[4] = {};         // our wiper's window: left, top, right, bottom, glass pixels
    float angle = 0;              // the blades' angle now (rad) ...
    float moved = 0;              // ... the angle they moved since the frame before (0: not shown in it) ...
    GlassShown before{};          // ... and how they were shown in it (as now, when they were not)
    bool water = false;           // the water map is drawn
    bool depth = false;           // the scene's depth is given (t3) ...
    float nearCm = 0;             // ... and the scene's distance is this over its value, cm (the near plane)
    uint32_t sun = 0;             // the sun's colour, 0x00RRGGBB (the water's own colour is a share of it)
    // this frame's view (glassview.h): where the map lies on the screen, and the glass's motion since the frame
    // before. The blades (wiper, window, before) are in glass pixels: the default view's pixels, fixed to the map
    // (glasswiper.hlsl: GlassMapOfPicture), in which PSWipeBand wipes - the pass draws them through the view.
    GlassView view{};
};
// The constants of the glass pass, our blades and their motion vectors (GlassCB). The pass is drawn over a
// target of in.width x in.height (GlassGpu::draw's w and h, the motion vectors' target too).
GlassCB glassPassConstants(const GlassRainParams& P, const GlassPassIn& in);
// Whether the map's place (in.wiper.map) was made for this picture's width: the glass pixels are the screen's
// (one width in the pass's constants, screen.width). False: glassPassConstants draws no water and no blade -
// the caller is to say so (a place left over from another screen size).
inline bool glassPassFits(const GlassPassIn& in) { return in.wiper.map.width == in.width; }
// The inverse of a view's matrix, worked out in double: the true inverse times a positive number (so its w is
// above 0 exactly where the forward view's is), that number making the last element +1 or -1 where it can (-1:
// the point (0, 0) it is applied to lies beyond the horizon). False: it has none (out untouched or partly written).
bool glassInverse(const float m[3][3], float out[3][3]);
// The default view (the cab at rest, zoom 1) with the map's place m on its picture: toMap is GlassMapOfPicture as a
// matrix (its numbers worked out in double), toPrevious the identity.
GlassView glassDefaultView(const GlassMapPlace& m);
// A box in glass pixels (left, top, right, bottom) on the screen through the view (the map's place on the glass
// pixels: map): the box around its four corners' places (a homography takes a box to a quad and the quad's sides
// to straight lines). False: a corner lies beyond the panel plane's horizon, or the view has no inverse.
bool glassBoxOnScreen(const GlassView& view, const GlassMapPlace& map, const float glassBox[4], float screenBox[4]);

// [Test] GlassDump: the water as it stands, written to a file that test/glass-dump.py reads. A plane is read
// row by row, `pitch` bytes apart, its texels of `format` (data null: the plane is not there).
struct GlassDumpPlane {
    const uint8_t* data = nullptr;
    size_t pitch = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};
// A wiper part's image for the dump: the alpha the wiping read (GlassWipeTexture's bytes), width x height
// bytes row after row (null: not there).
struct GlassDumpImage {
    const uint8_t* alpha = nullptr;
    uint32_t width = 0, height = 0;
};
struct GlassDumpIn {
    const GlassRain* rain = nullptr;
    uint32_t bladesDrawn = 0;        // our blades drawn over the picture after the glass pass (0: none)
    uint32_t width = 0, height = 0;  // the screen
    float intensity = 0;             // the rain on the glass
    float clock = 0;                 // the glass clock, seconds
    float fovDeg = 0;                // the vertical field of view
    float window[4] = {};            // the cab's window: left, top, right, bottom, shares of the screen
    float bladePos = -1;             // the blade's position now (-1: none)
    GlassCB glass{};                 // this frame's glass pass ...
    RainCB update{};                 // ... and the last update, as the shaders were given them
    float panelToMap[2][3] = {};     // the fixed transform of the cab panel's pixels to the map's shares (m[row][column], on (x, y, 1))
    // The panel's place as read from its file (glassparts.h): placed - Resolution and Center given - and those with
    // the range on each axis. Not placed: the screen is taken as the panel (panel is not used). The test tool works
    // the map's place out of these on its own and holds panelToMap and the glass pass's map.atU / atV to it. (The
    // frame's view is in `glass`, as the pass read it: toMap, toPrevious, toScreen.)
    bool panelPlaced = false;
    GlassPanelPlace panel{};
    uint64_t updates = 0;            // updates since the water was cleared ...
    uint64_t totals[6] = {};         // ... of them with new still drops; running drops started, ended by their life, gone over the edge, pushed by the wiper, pushed without a place
    uint32_t mapWidth = 0, mapHeight = 0;  // the map's texture, texels (GlassGpu::mapTexels; 0: no dump)
    GlassDumpPlane map;              // map width x height, the water map's format (GlassGpu::waterFormat)
    GlassDumpPlane picture, target;  // screen width x height, B8G8R8A8: the application's picture as the glass pass read it, and the target as it left it (both or none)
    GlassDumpPlane depth;            // screen width x height, R32 float: the application's depth as the glass pass read it
    // The wiping (glasswipe.h): the last update's wipe mask (map width x height, R32 float, GlassGpu::copy of
    // Texture::Keep; data null: not there), the stamps that update was given, the stamps made since (pending: the
    // next update wipes them), the vehicle's wiper parts as they stand in this frame, and the images all three
    // index (in their order; one not there is written as 0 x 0).
    GlassDumpPlane keep;
    const std::vector<GlassWipeStamp>* wipes = nullptr;
    const std::vector<GlassWipeStamp>* pending = nullptr;
    const std::vector<GlassWipePartShown>* parts = nullptr;
    std::vector<GlassDumpImage> partImages;
};
// The dump's layout version, written after "BLGW" (test/glass-dump.py checks it).
constexpr uint32_t kGlassDumpVersion = 18;
// File: "BLGW", uint32 version kGlassDumpVersion = 18 (16: the map's place, map.atU / atV / aspect, among both buffers' constants; 17: the
// panel's place in place of the view, which the glass pass's constants hold; 18: the glass unit - "unitTexels" in the
// head, the map's extent in units being mapWidth / unitTexels and mapHeight / unitTexels, and the update's row
// extent), then eleven blocks of named values, each a uint32 count of bytes, that many
// bytes of names (ASCII, a space between two), a uint32 count of rows and that many rows of one value per
// name: "head" (uint32: the map's size, the texels of a glass unit, the running drops, our blades drawn, the screen's
// size, whether the two pictures, the depth and the wipe mask follow), "info" (float: the rain, the clock, the window, ...), the
// glass pass's constants and the last update's (float; the names are the table's, glasscb.hlsl:
// "<row>.<name>"), the panel (double: placed, resolution, centerX, centerY, rangedX, rangedY, loX, loY, hiX, hiY
// as GlassPanelPlace - 0 / 1 for the flags -, panelToMap.m00 .. m12), the totals (uint64), the running drops (float, a row each: where it is and where it
// was before its last move, as GlassDrop holds them, its speed, the seconds it has left), the last update's wipe stamps (float, a
// row each: x0..x3, y0..y3, u0..u3, v0..v3 as GlassWipeStamp, texture), the pending stamps (the same), the
// parts shown (float, a row each: texture, then the corners in map shares and their texture coordinates as
// GlassWipePartShown, path) and the part images (uint32, a row each: width, height of the image written; 0 0:
// none). Then the planes, rows without gaps: the map (four 16-bit floats a texel), the two pictures (B, G, R,
// A bytes), the depth (32-bit floats), the wipe mask (32-bit floats), each part image's alpha (one byte a texel). The readers take every value by its name.
// Written under a temporary name and renamed when whole. False: nothing was written (a plane is not of the
// layout's format, or the file could not be written).
bool writeGlassDump(const wchar_t* path, const GlassDumpIn& d);

class GlassGpu {
public:
    // ---- the glass pass (root signature: b0 GlassCB, t0 the application's picture, t1 the water map, t3 the
    // application's depth; s0 linear clamp, s1 linear repeating)
    // PSGlass and PSBlades for a B8G8R8A8 target. All or none.
    bool makePass(ID3D12Device* dev, const GlassGpuHost& host);
    bool passMade() const { return psoGlass_ != nullptr; }
    // PSGlassMotion and PSBladeMotion for an R16G16 float target (frame generation's motion vectors). Both or none.
    bool makeMotion(ID3D12Device* dev, const GlassGpuHost& host);
    bool motionMade() const { return psoWaterMv_ != nullptr; }
    enum class Draw { Glass, Blades, WaterMotion, BladeMotion };
    // One of the pass's draws over a target of w x h pixels with the constants at cb (GlassCB). picture and
    // depth: the views of the application's picture and depth (where none is read: any view). water: the map is
    // read (else it is not bound) - only while waterReady(): before that the map is not bound whatever is asked, so
    // the constants must have been made with GlassPassIn::water = waterReady() (look.water 0: the shader reads no
    // map). box: only inside it.
    void draw(ID3D12GraphicsCommandList* cl, const GlassGpuHost& host, Draw what, D3D12_CPU_DESCRIPTOR_HANDLE target, UINT w, UINT h,
              D3D12_GPU_VIRTUAL_ADDRESS cb, D3D12_GPU_DESCRIPTOR_HANDLE picture, D3D12_GPU_DESCRIPTOR_HANDLE depth, bool water,
              const D3D12_RECT* box = nullptr) const;

    // ---- the water (root signature: b1 RainCB, t1 the texture a pass reads, t2 the strips' vertices, t4 the dot,
    // t5 the wipe mask, t6 a wiper part's pooled image, t7 the wipe stamps; s0 linear clamp, s1 linear repeating,
    // s2 the pattern's and the dot's sampler)
    // The pipelines of an update's passes, the map with its twin and the wipe mask, texelsX x texelsY (the map's
    // place gives the size: GlassMapPlace::texels, unitTexels x its extent in glass units), the drop pattern and the
    // dot. Returns what failed, nullptr when all is made. Called again with the size the map has: nothing is done.
    // With another size: the map, its twin and the wipe mask are given up and made anew at it, in the render-target
    // state with undefined content (dryNext is set: the next prepare clears them and leaves them readable). Their
    // views are written anew in the same slots of the host's heap and of this object's target-view heap.
    // Precondition of a call that changes the size (the old textures are released inside it): no command list that
    // recorded any use of the old map, twin or mask, or of their views, is still to be executed or still executing -
    // every list submitted with them has passed its fence, and the list being recorded has recorded nothing of the
    // water since the last such wait (no prepare, update, copy or draw with water). After it: no use of the water
    // before the next prepare (waterReady() is false until then; draw binds no map). The pipelines, the drop
    // pattern, the dot and the pooled part images are kept. On a failure the textures made in
    // that call are released (with the old map: waterMade() is then false) and the next call tries again; what
    // stays is what a try can use again: the shader-resource slots (the host does not take them back), the
    // target-view heap, the pipelines once all of them were made, and the pattern and the dot once both were.
    // Pipelines that failed are not made again (their shaders do not change while BVE runs: the log has said why
    // once).
    const char* makeWater(ID3D12Device* dev, GlassGpuHost& host, const GlassRainParams& P, uint32_t texelsX, uint32_t texelsY);
    bool waterMade() const { return map_ != nullptr; }
    // The map may be read by the glass pass: made, and no clear pending (a new map, or dryNext: prepare has not run
    // since). Outside prepare, update and copy, a ready map is in the pixel-shader-resource state.
    bool waterReady() const { return map_ != nullptr && !mapClear_; }
    // The map's texture on an axis (0: across, 1: down), texels (0: not made) - what the place the passes are given
    // with (GlassMapPlace::texels) must say, and the size of the dump's map and mask planes.
    uint32_t mapTexels(int axis) const { return axis ? mapH_ : mapW_; }
    const GlassPattern& pattern() const { return pattern_; }  // (its texels are given up once they are on the card)
    // The water map's format and the bytes of the map with its twin and the wipe mask on the card.
    DXGI_FORMAT waterFormat() const;
    uint64_t waterBytes() const;
    // The map is set to "dry" before its next use.
    void dryNext() { mapClear_ = true; }
    // Before a frame's use of the water: the textures onto the card (once each) and a pending clear. False: no
    // upload memory - what was not uploaded yet (and the clear) is left for the next call.
    bool prepare(ID3D12GraphicsCommandList* cl, GlassGpuHost& host);
    // The passes of one update, in the scheme's order: temp cleared and (stamp) the new still drops stamped
    // into its green; the running drops' strips added to its three colours; the old map's height, a little
    // drier, added to its red; then the wipe mask ("keep": 1 = the water stays, 0 = dry) set to 1 and lowered
    // by what wipes in this update - the stamps of the vehicle's drawn wiper parts (wipes: 0 in every texel the
    // rule of glasswipe.h says a stamp wipes, with its image wipeTextures[stamp.texture]) and our own wiper's band
    // (the test tool: r.picture.blades > 0, the band between r.wipe.from and r.wipe.to); last the new map made
    // from temp, dry as far as the mask says. The pass that makes the map knows no wiper's shape.
    // How to call (once per update of the water, inside the frame, after prepare): every stamp collected since
    // the update before, with the images their indices name (an image is pooled and put on the card once per
    // key and kept for later updates). The stamps are taken from the front of the list as far as the places for
    // images go (kWipeImages; one is given to another image after kWipeRetire updates unused: the first stamp
    // whose image finds no place ends the portion) and as far as the frame's upload memory goes for their
    // records (halved until they fit): wipesTaken says how many (all of them as a rule); the caller keeps the
    // rest for the next update. A stamp naming no image of the list, or one without alpha, is taken and wipes
    // nothing. A stamp whose image cannot be made in this update (its texture or its upload fails: no memory)
    // is taken and wipes nothing, counted (wipesDropped) - it holds up none behind it; the image is tried again
    // with its next stamp. A stamp drawn again in a later update gives that update's mask the same texels (the
    // mask takes the minimum), so a portion left over only wipes one update late.
    // Every stamp is taken in the end (upload memory given): an update takes at least the stamps before the
    // first whose image finds no place; when that is the first stamp, the update draws with no image, so no
    // place is used in it, and every place has rested kWipeRetire updates after at most kWipeRetire such updates
    // in a row - then the front stamp's image gets the place longest unused. So the front stamp waits at most
    // kWipeRetire updates, however many images the stamps name (more than kWipeImages: they go by in portions).
    // False: no upload memory for the update itself (its constants or the strips) - nothing was drawn, no stamp
    // taken.
    bool update(ID3D12GraphicsCommandList* cl, GlassGpuHost& host, const RainCB& r, bool stamp, const std::vector<GlassStripVertex>& strips,
                const std::vector<GlassWipeStamp>& wipes, const std::vector<GlassWipeTexture>& wipeTextures, size_t& wipesTaken);
    // Since this object was made: the stamps taken that wiped nothing because their image could not be made, and
    // the tries to make an image that failed (the caller says so in its log: wiping went missing there).
    uint64_t wipesDropped() const { return wipesDropped_; }
    uint64_t wipeImagesFailed() const { return wipeImagesFailed_; }
    // The places for part images, and how many updates a place rests unused before another image may take it
    // (the lists that drew with it are through by then: a frame is at most that many behind, and there is at
    // most one update a frame).
    static constexpr size_t kWipeImages = 16;
    static constexpr uint64_t kWipeRetire = 8;
    // The map, its twin or the last update's wipe mask copied whole: the map and the mask for the test dump
    // (the renderer, the offline test), the twin for the offline test's check of what an update's first three
    // passes left in it. Each is left in the state it was found in.
    enum class Texture { Map, Temp, Keep };
    ID3D12Resource* texture(Texture t) const { return t == Texture::Map ? map_.Get() : t == Texture::Temp ? temp_.Get() : keep_.Get(); }
    void copy(ID3D12GraphicsCommandList* cl, Texture t, const D3D12_TEXTURE_COPY_LOCATION& to);

private:
    ComPtr<ID3D12RootSignature> rootSigPass_, rootSigWater_;
    ComPtr<ID3D12PipelineState> psoGlass_, psoBlades_, psoWaterMv_, psoBladeMv_;
    ComPtr<ID3D12PipelineState> psoStamp_, psoStrip_, psoMerge_, psoWipeStamp_, psoWipeBand_, psoFinal_;
    const char* waterPipelinesFailed_ = nullptr;  // why the update's pipelines could not be made (they are not tried again)
    ComPtr<ID3D12DescriptorHeap> rtvHeap_;  // the map's, the twin's and the wipe mask's target views
    D3D12_CPU_DESCRIPTOR_HANDLE mapRtv_{}, tempRtv_{}, keepRtv_{};
    ComPtr<ID3D12Resource> map_, temp_, keep_, patternTex_, dotTex_;
    uint32_t mapState_ = 0, tempState_ = 0, keepState_ = 0, patternState_ = 0, dotState_ = 0;
    uint32_t mapSrv_ = UINT32_MAX, tempSrv_ = UINT32_MAX, keepSrv_ = UINT32_MAX, patternSrv_ = UINT32_MAX, dotSrv_ = UINT32_MAX;
    // The part images pooled on the card (R8 uint, every level), by key; used: the update that last drew with it.
    // At most kWipeImages; the one longest unused gives its place and slot to a new one once kWipeRetire updates
    // have passed without it.
    struct WipeImage {
        uint64_t key = 0;
        ComPtr<ID3D12Resource> res;
        uint32_t srv = UINT32_MAX;
        uint64_t used = 0;
    };
    std::vector<WipeImage> wipeImages_;
    uint64_t updates_ = 0;
    uint64_t wipesDropped_ = 0, wipeImagesFailed_ = 0;
    // the image for a texture: its index in wipeImages_, kNoImage (none: it wipes nothing), kNoRoom (no place
    // now: every place drew within kWipeRetire updates) or kFailed (its texture or its upload could not be made)
    static constexpr int kNoImage = -1, kNoRoom = -2, kFailed = -3;
    int wipeImage(ID3D12GraphicsCommandList* cl, GlassGpuHost& host, const GlassWipeTexture& t);
    UINT mapW_ = 0, mapH_ = 0;
    GlassPattern pattern_;
    std::vector<std::vector<uint8_t>> patternLevels_, dotLevels_;  // until they are on the card
    bool mapClear_ = false;
    const char* makeWaterPipelines(ID3D12Device* dev, ID3DBlob* vs, const GlassRainParams& P);
    void dropMap();
    void dropPattern();
    bool uploadLevels(ID3D12GraphicsCommandList* cl, GlassGpuHost& host, ID3D12Resource* tex, uint32_t& state, std::vector<std::vector<uint8_t>>& levels);
};

}  // namespace bl
