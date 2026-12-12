// Rain on the cab's front glass, the half on the graphics card: see glassgpu.h and docs/GLASS_RAIN_DESIGN.md.
#include "glassgpu.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>

namespace bl {

namespace {

// the water map and its twin (16-bit floats: the drying multiplies the height by a little at a
// time, which 8 bits would round away); the map without water is kGlassDryTexel (glasswater.h)
const DXGI_FORMAT kWaterFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
// the drop pattern is not kept in display gamma; the dot's format
// follows what makeGlassDot made of its levels (GlassDot::displayGamma)
const DXGI_FORMAT kPatternFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
DXGI_FORMAT dotFormat(const GlassDot& d) { return d.displayGamma ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM; }
// an update's wipe mask: what of the water stays, a 32-bit float (shaders.h, PSWipeBand: our own wiper's soft
// band edge reaches the map's pass exactly as that pass worked it out itself before the mask)
const DXGI_FORMAT kKeepFormat = DXGI_FORMAT_R32_FLOAT;
// the planes of the test dump other than the map, as its layout gives them (writeGlassDump)
const DXGI_FORMAT kDumpPictureFormat = DXGI_FORMAT_B8G8R8A8_UNORM, kDumpDepthFormat = DXGI_FORMAT_R32_FLOAT;
size_t cbBytes(size_t n) { return (n + 255) & ~(size_t)255; }

// A value of the test dump with its name.
template <class T>
struct Named {
    const char* name;
    T value;
};

// Writes the dump's blocks of named values (glassgpu.h: writeGlassDump) and its planes; `ok` turns false at the
// first write that fails, after which nothing more is written.
class DumpWriter {
public:
    explicit DumpWriter(FILE* f) : f_(f) {}
    bool ok() const { return ok_; }
    void raw(const void* p, size_t bytes) { ok_ = ok_ && (bytes == 0 || fwrite(p, bytes, 1, f_) == 1); }
    // One row of values, each named where it is given.
    template <class T>
    void block(std::initializer_list<Named<T>> values) {
        std::string names;
        std::vector<T> v;
        for (const Named<T>& n : values) names += (names.empty() ? "" : " "), names += n.name, v.push_back(n.value);
        table(names, 1, v.data());
    }
    // `rows` rows of values, as many a row as `names` has names (a space after each name, or between two).
    template <class T>
    void table(std::string names, uint32_t rows, const T* values) {
        while (!names.empty() && names.back() == ' ') names.pop_back();
        const size_t perRow = names.empty() ? 0 : (size_t)std::count(names.begin(), names.end(), ' ') + 1;
        const uint32_t n = (uint32_t)names.size();
        raw(&n, sizeof n);
        raw(names.data(), n);
        raw(&rows, sizeof rows);
        raw(values, sizeof(T) * perRow * rows);
    }
    // A plane of w x h texels of the format the layout gives (writeGlassDump has checked that it is of it).
    void plane(const GlassDumpPlane& p, DXGI_FORMAT layout, uint32_t w, uint32_t h) {
        const size_t texel = texelInfo(layout).bytes;
        for (uint32_t y = 0; y < h && ok_; ++y) raw(p.data + (size_t)y * p.pitch, texel * w);
    }

private:
    FILE* f_;
    bool ok_ = true;
};

}  // namespace

RainCB glassUpdateConstants(const GlassRainParams& P, const GlassWiperGeo& g, const GlassTickOut& o) {
    RainCB r{};
    r.drop.start = o.dropStart, r.drop.end = o.dropEnd, r.drop.random = o.dropRandom, r.drop.exp = P.dropExp;
    r.drop2.scaleMin = P.dropScaleMin, r.drop2.scaleMax = P.dropScaleMax, r.drop2.offsetU = P.dropOffsetU, r.drop2.offsetV = P.dropOffsetV;
    r.drop3.rotateSpeed = P.dropRotateSpeed, r.drop3.tileStep = P.dropTileStep, r.drop3.keepSharp = P.dropKeepSharp, r.drop3.mipBias = P.dropMipBias;
    r.merge.keep = 1 - o.dry, r.merge.normalIntensity = P.normalIntensity, r.merge.normalOffset = P.normalOffset, r.merge.wipeSharp = P.wipeSharp;
    r.finish.eraseStill = P.eraseStill, r.finish.eraseMoving = P.eraseMoving, r.finish.coreExpStill = P.coreExpStill, r.finish.coreExpMoving = P.coreExpMoving;
    r.picture.width = g.map.width, r.picture.blades = o.wipe ? (float)g.blades : 0.0f, r.picture.rubberStart = P.bladeRubberStart;
    r.picture.glassWidth = g.map.wide;
    r.map.atU = g.map.at[0], r.map.atV = g.map.at[1], r.map.aspect = g.map.aspect;
    // the map's extent in glass units (its texture over unitTexels; 1 x 1 makes every pass what it was before units)
    r.extent.x = glassExtent(g.map, P, 0), r.extent.y = glassExtent(g.map, P, 1), r.extent.invX = 1 / r.extent.x, r.extent.invY = 1 / r.extent.y;
    r.pivots.x0 = g.pivot[0][0], r.pivots.y0 = g.pivot[0][1], r.pivots.x1 = g.pivot[1][0], r.pivots.y1 = g.pivot[1][1];
    r.sweep.length = g.length, r.sweep.angle0 = g.angle0, r.sweep.angle1 = g.angle1;
    r.wipe.from = std::min(o.wipeFrom, o.wipeTo), r.wipe.to = std::max(o.wipeFrom, o.wipeTo);
    return r;
}

GlassCB glassPassConstants(const GlassRainParams& P, const GlassPassIn& in) {
    const float W = in.width, H = in.height, L = in.wiper.length;
    GlassCB c{};
    c.screen.width = W, c.screen.height = H, c.screen.invWidth = 1.0f / W, c.screen.invHeight = 1.0f / H;
    c.wiper.blades = (float)in.wiper.blades, c.wiper.length = L, c.wiper.rubberStart = P.bladeRubberStart, c.wiper.smearMax = P.bladeSmearMax;
    c.pivot0.x = in.wiper.pivot[0][0], c.pivot0.y = in.wiper.pivot[0][1];
    c.pivot1.x = in.wiper.pivot[1][0], c.pivot1.y = in.wiper.pivot[1][1];
    c.blade.angle = in.angle, c.blade.moved = in.moved, c.blade.angleBefore = in.before.angle, c.blade.lengthBefore = in.before.length;
    c.prevPivot.x0 = in.before.pivot[0][0], c.prevPivot.y0 = in.before.pivot[0][1], c.prevPivot.x1 = in.before.pivot[1][0], c.prevPivot.y1 = in.before.pivot[1][1];
    c.bladeSize.rubberWidth = P.bladeRubberWidth * L, c.bladeSize.armWidth = P.bladeArmWidth * L, c.bladeSize.hubRadius = P.bladeHubRadius * L;
    c.bladeSize.softEdge = P.bladeSoftEdge * L;
    c.visible.left = in.window[0], c.visible.top = in.window[1], c.visible.right = in.window[2], c.visible.bottom = in.window[3];
    // The scheme's numbers for this picture: the share of the map's height that shows and the strength of its
    // normal (both with the fade by the glass's distance), and the picture's shift per unit of the normal:
    // the share of the picture the engine's refraction gives in a fixed view, whatever this picture's
    // size and field of view (docs/GLASS_RAIN_DESIGN.md).
    const float fade = glassLookFade(P);
    c.look.water = in.water ? 1.0f : 0.0f, c.look.fade = fade, c.look.normal = P.lookMul * fade, c.look.opacity = P.rainOpacity;
    c.refract.shift = glassRefractionShift(P), c.refract.glassWidth = in.wiper.map.wide, c.refract.index = P.refraction - 1;
    c.refract.bufferScale = P.refractionBufferScale;
    c.depth.given = in.depth ? 1.0f : 0.0f, c.depth.glassCm = P.eyeToGlassCm, c.depth.perCm = 1.0f / P.maxRefractionDistanceCm, c.depth.lookMin = P.lookMinMul;
    c.depth2.nearCm = in.nearCm, c.depth2.bufferLevels = P.refractionBufferLevels, c.depth2.pixelU = 1.0f / P.refractionViewWidthPx;
    c.depth2.pixelV = 1.0f / P.refractionViewHeightPx;
    // the water's own colour: the sun's colour, which the engine cuts at 1 (UeLink::waterSun), x atmosphereShare
    const float tint = P.atmosphereShare / 255.0f;
    c.tint.red = tint * (float)(in.sun >> 16 & 255), c.tint.green = tint * (float)(in.sun >> 8 & 255), c.tint.blue = tint * (float)(in.sun & 255);
    // half a texel of the map's texture, as the place gives its size (the map the pass reads must be of it: GlassGpu::mapTexels)
    c.edge.halfTexelU = 0.5f / (float)in.wiper.map.texels[0], c.edge.halfTexelV = 0.5f / (float)in.wiper.map.texels[1];
    c.map.atU = in.wiper.map.at[0], c.map.atV = in.wiper.map.at[1], c.map.aspect = in.wiper.map.aspect;
    // The glass pixels are the screen's: the shader takes screen.width as the map place's width (GlassOfScreen,
    // ScreenOfGlass). A place made for another width would put the water and our blades off them: nothing is
    // drawn then (glassPassFits).
    if (!glassPassFits(in)) c.look.water = 0, c.wiper.blades = 0;
    // this frame's view: the screen to the map, the map to the screen (its inverse, worked out in double), a
    // pixel to the frame before
    float toScreen[3][3];
    // (a view without an inverse - glassViewOf hands none, this takes any: toScreen all 0, so every map point is
    // nowhere: no water bends, and our blades, still drawn through toMap, leave their motion to the scene's -
    // PSBladeMotion discards a point that is nowhere)
    if (!glassInverse(in.view.toMap, toScreen)) memset(toScreen, 0, sizeof toScreen);
    auto rows = [](const float m[3][3], auto& r0, auto& r1, auto& r2) {  // (each row its own type: the table's)
        r0.m0 = m[0][0], r0.m1 = m[0][1], r0.m2 = m[0][2];
        r1.m0 = m[1][0], r1.m1 = m[1][1], r1.m2 = m[1][2];
        r2.m0 = m[2][0], r2.m1 = m[2][1], r2.m2 = m[2][2];
    };
    rows(in.view.toMap, c.toMap0, c.toMap1, c.toMap2);
    rows(toScreen, c.toScreen0, c.toScreen1, c.toScreen2);
    rows(in.view.toPrevious, c.toPrev0, c.toPrev1, c.toPrev2);
    return c;
}

bool glassInverse(const float m[3][3], float out[3][3]) {
    double a[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) a[i][j] = m[i][j];
    // the adjugate over the determinant
    const double c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1], c01 = a[1][2] * a[2][0] - a[1][0] * a[2][2], c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];
    const double det = a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02;
    if (!(std::fabs(det) > 0) || !std::isfinite(det)) return false;
    const double r[3][3] = {{c00, a[0][2] * a[2][1] - a[0][1] * a[2][2], a[0][1] * a[1][2] - a[0][2] * a[1][1]},
                            {c01, a[0][0] * a[2][2] - a[0][2] * a[2][0], a[0][2] * a[1][0] - a[0][0] * a[1][2]},
                            {c02, a[0][1] * a[2][0] - a[0][0] * a[2][1], a[0][0] * a[1][1] - a[0][1] * a[1][0]}};
    // Scaled by a POSITIVE number from the true inverse r / det: a homography is the same at any positive scale,
    // but GlassViewPoint takes a point whose w is not above 0 as beyond the horizon, and the true inverse's w is
    // 1 / (the forward w) - above 0 wherever the forward view's is. So the scale's sign is the determinant's, and
    // its size makes the last element +-1 when it can (the map's shares then come out of the same arithmetic as
    // an affine view's, whose last element is +1): -1 where the map's corner (0, 0) lies beyond the horizon.
    const double sign = det > 0 ? 1 : -1;
    double s = 1 / det;
    if (std::fabs(r[2][2]) > 0) s = sign / std::fabs(r[2][2]);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            out[i][j] = (float)(r[i][j] * s);
            if (!std::isfinite(out[i][j])) return false;
        }
    return true;
}

GlassView glassDefaultView(const GlassMapPlace& m) {
    double a[2][3];
    glassMapOfPictureMatrix(m, a);
    GlassView v{};
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 3; ++j) v.toMap[i][j] = (float)a[i][j];
    v.toMap[2][2] = 1;
    v.toPrevious[0][0] = v.toPrevious[1][1] = v.toPrevious[2][2] = 1;
    return v;
}

bool glassBoxOnScreen(const GlassView& view, const GlassMapPlace& map, const float glassBox[4], float screenBox[4]) {
    using namespace glasswiperule;
    float s[3][3];
    if (!glassInverse(view.toMap, s)) return false;
    screenBox[0] = screenBox[1] = INFINITY, screenBox[2] = screenBox[3] = -INFINITY;
    for (int k = 0; k < 4; ++k) {
        const float2 m = GlassMapOfPicture(float2(glassBox[k & 1 ? 2 : 0], glassBox[k & 2 ? 3 : 1]), map.width, map.wide, map.aspect, float2(map.at[0], map.at[1]));
        const float2 p = GlassViewPoint(m, s[0][0], s[0][1], s[0][2], s[1][0], s[1][1], s[1][2], s[2][0], s[2][1], s[2][2]);
        if (p.x == kGlassNowhere) return false;
        screenBox[0] = std::min(screenBox[0], p.x), screenBox[1] = std::min(screenBox[1], p.y);
        screenBox[2] = std::max(screenBox[2], p.x), screenBox[3] = std::max(screenBox[3], p.y);
    }
    return true;
}

bool writeGlassDump(const wchar_t* path, const GlassDumpIn& d) {
    if (!d.rain || !d.map.data || !d.mapWidth || !d.mapHeight) return false;
    const GlassRainParams& P = d.rain->params();
    const uint32_t mw = d.mapWidth, mh = d.mapHeight;
    const bool pictures = d.picture.data && d.target.data, depth = d.depth.data != nullptr, keep = d.keep.data != nullptr;
    // every plane as the layout has it, or no file
    if (d.map.format != kWaterFormat || (pictures && (d.picture.format != kDumpPictureFormat || d.target.format != kDumpPictureFormat)) ||
        (depth && d.depth.format != kDumpDepthFormat) || (keep && d.keep.format != kKeepFormat))
        return false;
    const std::vector<GlassWipeStamp> noStamps;
    const std::vector<GlassWipePartShown> noParts;
    const std::vector<GlassWipeStamp>& wipes = d.wipes ? *d.wipes : noStamps;
    const std::vector<GlassWipeStamp>& pending = d.pending ? *d.pending : noStamps;
    const std::vector<GlassWipePartShown>& parts = d.parts ? *d.parts : noParts;
    // a part image is written when it is there (else its size is written as 0 x 0)
    auto imageOk = [](const GlassDumpImage& i) { return i.alpha && i.width && i.height; };
    // (under another name until it is whole: a reader never finds half a dump)
    const std::wstring part = std::wstring(path) + L".part";
    FILE* file = nullptr;
    if (_wfopen_s(&file, part.c_str(), L"wb") != 0 || !file) return false;
    DumpWriter w(file);
    const uint32_t magic = 0x57474C42u /* "BLGW" */, version = kGlassDumpVersion;
    w.raw(&magic, sizeof magic);
    w.raw(&version, sizeof version);
    const std::vector<GlassDrop>& drops = d.rain->drops();
    w.block<uint32_t>({{"mapWidth", mw}, {"mapHeight", mh}, {"unitTexels", (uint32_t)P.unitTexels}, {"drops", (uint32_t)drops.size()}, {"bladesDrawn", d.bladesDrawn},
                       {"screenWidth", d.width}, {"screenHeight", d.height}, {"pictures", pictures ? 1u : 0u}, {"depth", depth ? 1u : 0u},
                       {"keep", keep ? 1u : 0u}});
    w.block<float>({{"intensity", d.intensity}, {"sleepIn", d.rain->sleepTimer()}, {"clock", d.clock}, {"fovDeg", d.fovDeg},
                    {"left", d.window[0]}, {"top", d.window[1]}, {"right", d.window[2]}, {"bottom", d.window[3]}, {"bladePos", d.bladePos},
                    {"drySpeed", P.drySpeed}});
    w.table(kGlassCBNames, 1, reinterpret_cast<const float*>(&d.glass));
    w.table(kRainCBNames, 1, reinterpret_cast<const float*>(&d.update));
    {
        const GlassPanelPlace& p = d.panel;
        std::vector<double> v = {d.panelPlaced ? 1.0 : 0.0, p.resolution, p.center[0], p.center[1], p.ranged[0] ? 1.0 : 0.0, p.ranged[1] ? 1.0 : 0.0,
                                 p.lo[0], p.lo[1], p.hi[0], p.hi[1]};
        for (int i = 0; i < 2; ++i) v.insert(v.end(), d.panelToMap[i], d.panelToMap[i] + 3);
        w.table("placed resolution centerX centerY rangedX rangedY loX loY hiX hiY panelToMap.m00 panelToMap.m01 panelToMap.m02 panelToMap.m10 panelToMap.m11 "
                "panelToMap.m12",
                1, v.data());
    }
    w.block<uint64_t>({{"updates", d.updates}, {"stamps", d.totals[0]}, {"started", d.totals[1]}, {"ended", d.totals[2]},
                       {"offGlass", d.totals[3]}, {"pushed", d.totals[4]}, {"pushedOff", d.totals[5]}});
    std::vector<float> rows;
    for (const GlassDrop& drop : drops)
        rows.insert(rows.end(), {(float)drop.x, (float)drop.y, (float)drop.px, (float)drop.py, drop.speed, drop.life});
    w.table("x y xBefore yBefore speed life", (uint32_t)drops.size(), rows.data());
    // the last update's stamps, then the pending ones (a texture's index as a float: exact up to 2^24)
    for (const std::vector<GlassWipeStamp>* list : {&wipes, &pending}) {
        rows.clear();
        for (const GlassWipeStamp& s : *list) {
            rows.insert(rows.end(), s.x, s.x + 4), rows.insert(rows.end(), s.y, s.y + 4);
            rows.insert(rows.end(), s.u, s.u + 4), rows.insert(rows.end(), s.v, s.v + 4);
            rows.push_back((float)s.texture);
        }
        w.table("x0 x1 x2 x3 y0 y1 y2 y3 u0 u1 u2 u3 v0 v1 v2 v3 texture", (uint32_t)list->size(), rows.data());
    }
    rows.clear();
    for (const GlassWipePartShown& p : parts) {
        rows.push_back((float)p.texture);
        rows.insert(rows.end(), p.x, p.x + 4), rows.insert(rows.end(), p.y, p.y + 4);
        rows.insert(rows.end(), p.u, p.u + 4), rows.insert(rows.end(), p.v, p.v + 4);
        rows.push_back((float)p.path);
    }
    w.table("texture x0 x1 x2 x3 y0 y1 y2 y3 u0 u1 u2 u3 v0 v1 v2 v3 path", (uint32_t)parts.size(), rows.data());
    std::vector<uint32_t> sizes;
    for (const GlassDumpImage& i : d.partImages) sizes.push_back(imageOk(i) ? i.width : 0), sizes.push_back(imageOk(i) ? i.height : 0);
    w.table("width height", (uint32_t)d.partImages.size(), sizes.data());
    w.plane(d.map, kWaterFormat, mw, mh);
    if (pictures) w.plane(d.picture, kDumpPictureFormat, d.width, d.height), w.plane(d.target, kDumpPictureFormat, d.width, d.height);
    if (depth) w.plane(d.depth, kDumpDepthFormat, d.width, d.height);
    if (keep) w.plane(d.keep, kKeepFormat, mw, mh);
    for (const GlassDumpImage& i : d.partImages)
        if (imageOk(i)) w.raw(i.alpha, (size_t)i.width * i.height);
    const bool ok = (fclose(file) == 0) & w.ok();
    if (ok && MoveFileExW(part.c_str(), path, MOVEFILE_REPLACE_EXISTING)) return true;
    _wremove(part.c_str());
    return false;
}

// ------------------------------------------------------------------ the glass pass

bool GlassGpu::makePass(ID3D12Device* dev, const GlassGpuHost& host) {
    // all of the pass's pipelines or none: whether the glass is drawn follows passMade()
    auto fail = [this]() {
        psoGlass_.Reset();
        psoBlades_.Reset();
        return false;
    };
    ID3DBlob* const vs = host.fullscreenVs();
    ComPtr<ID3DBlob> ps, pb;
    if (!vs || !compileShader(kGlassShader, "glass", "PSGlass", "ps_5_0", ps) || !compileShader(kGlassShader, "glass", "PSBlades", "ps_5_0", pb))
        return fail();
    if (!rootSigPass_ &&
        !fullscreenRootSig(dev, {fsCbv(0), fsSrv(0), fsSrv(1), fsSrv(3)}, {fsSamplerClamp(0), fsSamplerRepeat(1)}, "glass", rootSigPass_))
        return fail();
    const DXGI_FORMAT fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    // our blades, blended over the glass (they give their colour premultiplied); the target's alpha is not
    // written - it stays as the glass pass left it (PSGlass: 1, as the plain copy), whatever the blades cover
    D3D12_RENDER_TARGET_BLEND_DESC bb{};
    bb.BlendEnable = TRUE;
    bb.SrcBlend = D3D12_BLEND_ONE;
    bb.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    bb.SrcBlendAlpha = D3D12_BLEND_ONE, bb.DestBlendAlpha = D3D12_BLEND_ZERO;  // (valid factors; alpha is masked off)
    bb.BlendOp = bb.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    bb.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
    if (!fullscreenPso(dev, rootSigPass_.Get(), bytecode(vs), bytecode(ps.Get()), 1, &fmt, nullptr, psoGlass_) ||
        !fullscreenPso(dev, rootSigPass_.Get(), bytecode(vs), bytecode(pb.Get()), 1, &fmt, &bb, psoBlades_))
        return fail();
    return true;
}

bool GlassGpu::makeMotion(ID3D12Device* dev, const GlassGpuHost& host) {
    const DXGI_FORMAT fmt = DXGI_FORMAT_R16G16_FLOAT;
    ID3DBlob* const vs = host.fullscreenVs();
    ComPtr<ID3DBlob> pw, pb;
    if (!rootSigPass_ || !vs || !compileShader(kGlassShader, "glass", "PSGlassMotion", "ps_5_0", pw) ||
        !compileShader(kGlassShader, "glass", "PSBladeMotion", "ps_5_0", pb) ||
        !fullscreenPso(dev, rootSigPass_.Get(), bytecode(vs), bytecode(pw.Get()), 1, &fmt, nullptr, psoWaterMv_) ||
        !fullscreenPso(dev, rootSigPass_.Get(), bytecode(vs), bytecode(pb.Get()), 1, &fmt, nullptr, psoBladeMv_)) {
        psoWaterMv_.Reset();
        psoBladeMv_.Reset();
    }
    return motionMade();
}

void GlassGpu::draw(ID3D12GraphicsCommandList* cl, const GlassGpuHost& host, Draw what, D3D12_CPU_DESCRIPTOR_HANDLE target, UINT w, UINT h,
                    D3D12_GPU_VIRTUAL_ADDRESS cb, D3D12_GPU_DESCRIPTOR_HANDLE picture, D3D12_GPU_DESCRIPTOR_HANDLE depth, bool water,
                    const D3D12_RECT* box) const {
    ID3D12PipelineState* const pso = what == Draw::Glass ? psoGlass_.Get() : what == Draw::Blades ? psoBlades_.Get() :
                                     what == Draw::WaterMotion ? psoWaterMv_.Get() : psoBladeMv_.Get();
    beginFullscreen(cl, rootSigPass_.Get(), pso, target, 1, w, h);
    if (box) cl->RSSetScissorRects(1, box);
    cl->SetGraphicsRootConstantBufferView(0, cb);
    cl->SetGraphicsRootDescriptorTable(1, picture);
    // (every parameter is bound; the map only once it is cleared and readable - not read without water)
    cl->SetGraphicsRootDescriptorTable(2, water && waterReady() ? host.srvGpu(mapSrv_) : picture);
    cl->SetGraphicsRootDescriptorTable(3, depth);
    cl->DrawInstanced(3, 1, 0, 0);
}

// ------------------------------------------------------------------ the water

DXGI_FORMAT GlassGpu::waterFormat() const { return kWaterFormat; }

uint64_t GlassGpu::waterBytes() const {
    return (uint64_t)mapW_ * mapH_ * (2 * texelInfo(kWaterFormat).bytes + texelInfo(kKeepFormat).bytes);
}

// The update's root signature and its six pipelines: all or none. Returns what failed (nullptr: made).
const char* GlassGpu::makeWaterPipelines(ID3D12Device* dev, ID3DBlob* vs, const GlassRainParams& P) {
    ComPtr<ID3DBlob> stamp, sv, sp, merge, wv, ws, wb, fin;
    if (!vs || !compileShader(kGlassShader, "glass", "PSRainStamp", "ps_5_0", stamp) ||
        !compileShader(kGlassShader, "glass", "VSRainStrip", "vs_5_0", sv) || !compileShader(kGlassShader, "glass", "PSRainStrip", "ps_5_0", sp) ||
        !compileShader(kGlassShader, "glass", "PSRainMerge", "ps_5_0", merge) || !compileShader(kGlassShader, "glass", "VSWipeStamp", "vs_5_0", wv) ||
        !compileShader(kGlassShader, "glass", "PSWipeStamp", "ps_5_0", ws) || !compileShader(kGlassShader, "glass", "PSWipeBand", "ps_5_0", wb) ||
        !compileShader(kGlassShader, "glass", "PSRainFinal", "ps_5_0", fin))
        return "its shaders";
    // the wipe mask is a target blended by the minimum: an adapter must say it blends that format (not assumed)
    D3D12_FEATURE_DATA_FORMAT_SUPPORT keepSupport{kKeepFormat};
    if (FAILED(dev->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &keepSupport, sizeof keepSupport)) ||
        !(keepSupport.Support1 & D3D12_FORMAT_SUPPORT1_BLENDABLE) || !(keepSupport.Support1 & D3D12_FORMAT_SUPPORT1_RENDER_TARGET))
        return "its wipe mask (the adapter cannot blend a 32-bit float target)";
    if (!fullscreenRootSig(dev, {fsCbv(1), fsSrv(1), fsRootSrv(2, D3D12_SHADER_VISIBILITY_VERTEX), fsSrv(4), fsSrv(5), fsSrv(6),
                                 fsRootSrv(7, D3D12_SHADER_VISIBILITY_ALL)},
                           {fsSamplerClamp(0), fsSamplerRepeat(1), fsSamplerAnisotropic(2, (UINT)std::max(P.textureAnisotropy, 1))}, "rain",
                           rootSigWater_))
        return "its root signature";
    // the strips are added to the colour alone; the old map is added whole
    D3D12_RENDER_TARGET_BLEND_DESC bs{}, bm{};
    bs.BlendEnable = TRUE;
    bs.SrcBlend = bs.DestBlend = bs.SrcBlendAlpha = bs.DestBlendAlpha = D3D12_BLEND_ONE;
    bs.BlendOp = bs.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    bm = bs;
    bs.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
    bm.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    // the wipe mask's two writers: the smaller of what is there and what they give (the mask only goes down
    // within an update, whichever writer and stamp comes first)
    D3D12_RENDER_TARGET_BLEND_DESC bw{};
    bw.BlendEnable = TRUE;
    bw.SrcBlend = bw.DestBlend = bw.SrcBlendAlpha = bw.DestBlendAlpha = D3D12_BLEND_ONE;
    bw.BlendOp = bw.BlendOpAlpha = D3D12_BLEND_OP_MIN;
    bw.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED;
    if (!fullscreenPso(dev, rootSigWater_.Get(), bytecode(vs), bytecode(stamp.Get()), 1, &kWaterFormat, nullptr, psoStamp_) ||
        !fullscreenPso(dev, rootSigWater_.Get(), bytecode(sv.Get()), bytecode(sp.Get()), 1, &kWaterFormat, &bs, psoStrip_) ||
        !fullscreenPso(dev, rootSigWater_.Get(), bytecode(vs), bytecode(merge.Get()), 1, &kWaterFormat, &bm, psoMerge_) ||
        !fullscreenPso(dev, rootSigWater_.Get(), bytecode(wv.Get()), bytecode(ws.Get()), 1, &kKeepFormat, &bw, psoWipeStamp_) ||
        !fullscreenPso(dev, rootSigWater_.Get(), bytecode(vs), bytecode(wb.Get()), 1, &kKeepFormat, &bw, psoWipeBand_) ||
        !fullscreenPso(dev, rootSigWater_.Get(), bytecode(vs), bytecode(fin.Get()), 1, &kWaterFormat, nullptr, psoFinal_)) {
        rootSigWater_.Reset();
        psoStamp_.Reset(), psoStrip_.Reset(), psoMerge_.Reset(), psoWipeStamp_.Reset(), psoWipeBand_.Reset(), psoFinal_.Reset();
        return "its pipelines";
    }
    return nullptr;
}

// The map with its twin and the wipe mask, released (makeWater: before they are made again at another size, the
// caller having let the card finish with them, or on a failed make).
void GlassGpu::dropMap() {
    map_.Reset();
    temp_.Reset();
    keep_.Reset();
    mapW_ = mapH_ = 0;
}

// The drop pattern and the dot as makeWater made them, released (on a failed make of one of them, before either
// was used on the card).
void GlassGpu::dropPattern() {
    patternTex_.Reset();
    dotTex_.Reset();
    patternLevels_.clear();
    dotLevels_.clear();
    pattern_ = GlassPattern{};
}

const char* GlassGpu::makeWater(ID3D12Device* dev, GlassGpuHost& host, const GlassRainParams& P, uint32_t texelsX, uint32_t texelsY) {
    if (waterMade() && texelsX == mapW_ && texelsY == mapH_) return nullptr;
    if (texelsX == 0 || texelsY == 0) return "its map (no size given)";
    if (waterPipelinesFailed_) return waterPipelinesFailed_;
    if (!psoFinal_ && (waterPipelinesFailed_ = makeWaterPipelines(dev, host.fullscreenVs(), P)) != nullptr) return waterPipelinesFailed_;
    for (uint32_t* v : {&mapSrv_, &tempSrv_, &keepSrv_, &patternSrv_, &dotSrv_})
        if (*v == UINT32_MAX) *v = host.allocSrv();
    if (dotSrv_ == UINT32_MAX) return "no shader resource views left";
    if (!rtvHeap_) {
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 3;
        if (FAILED(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvHeap_)))) return "its target views";
        const SIZE_T step = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        mapRtv_ = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
        tempRtv_ = {mapRtv_.ptr + step};
        keepRtv_ = {mapRtv_.ptr + 2 * step};
    }
    const char* failed = nullptr;
    const auto hp = heapProps(D3D12_HEAP_TYPE_DEFAULT);
    // The two textures, with every level, put on the card with the first update: the drop pattern (each level
    // the mean of 2 x 2 of the one before, as the engine makes them) and the running drops' dot (makeGlassDot).
    // A level is half the one before down to 1 x 1, so the size must be a power of two with one level per halving.
    // Made once: a map made again at another size keeps them (they do not depend on it).
    auto texture = [&](DXGI_FORMAT format, int size, size_t levels, ComPtr<ID3D12Resource>& tex, uint32_t& state, uint32_t srv,
                       const char* notPowerOfTwo, const char* notMade) {
        if (failed) return;
        if (size <= 0 || (size & (size - 1)) != 0 || levels == 0 || (size_t{1} << (levels - 1)) != (size_t)size) {
            failed = notPowerOfTwo;
            return;
        }
        const auto rd = tex2DDesc(format, (UINT)size, (UINT)size, (UINT)levels, D3D12_RESOURCE_FLAG_NONE);
        if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex)))) {
            failed = notMade;
            return;
        }
        state = D3D12_RESOURCE_STATE_COPY_DEST;
        dev->CreateShaderResourceView(tex.Get(), nullptr, host.srvCpu(srv));
    };
    if (!patternTex_ || !dotTex_) {
        pattern_ = makeGlassPattern(P);
        patternLevels_ = glassBoxLevels(pattern_.rgba, pattern_.size);
        patternLevels_.insert(patternLevels_.begin(), std::move(pattern_.rgba));
        pattern_.rgba.clear();
        GlassDot dot = makeGlassDot(P);
        dotLevels_ = std::move(dot.levels);
        texture(kPatternFormat, pattern_.size, patternLevels_.size(), patternTex_, patternState_, patternSrv_,
                "its drop pattern (its size is no power of two)", "its drop pattern (the texture could not be made)");
        texture(dotFormat(dot), dot.size, dotLevels_.size(), dotTex_, dotState_, dotSrv_, "the running drops' dot (its size is no power of two)",
                "the running drops' dot (the texture could not be made)");
        if (failed) {
            dropPattern();
            dropMap();  // (no water without them: waterMade() follows the map)
            return failed;
        }
    }
    // The map and its twin, and the wipe mask: the size given (the place's texels: unitTexels x the map's extent in
    // glass units), whatever the screen's (the map lies on the glass, not on the screen's pixels). The ones of another
    // size go first - the caller has let the card finish with them.
    dropMap();
    const auto md = tex2DDesc(kWaterFormat, texelsX, texelsY, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    const auto kd = tex2DDesc(kKeepFormat, texelsX, texelsY, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    D3D12_CLEAR_VALUE dry{}, zero{}, all{};
    dry.Format = zero.Format = kWaterFormat;
    memcpy(dry.Color, kGlassDryTexel, sizeof dry.Color);
    all.Format = kKeepFormat;
    all.Color[0] = 1;  // (the mask is set to "all of the water stays" before each update's writers)
    if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &md, D3D12_RESOURCE_STATE_RENDER_TARGET, &dry, IID_PPV_ARGS(&map_))) ||
        FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &md, D3D12_RESOURCE_STATE_RENDER_TARGET, &zero, IID_PPV_ARGS(&temp_)))) {
        failed = "its map (the texture could not be made)";
    } else if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &kd, D3D12_RESOURCE_STATE_RENDER_TARGET, &all, IID_PPV_ARGS(&keep_)))) {
        failed = "its wipe mask (the texture could not be made)";
    }
    if (failed) {
        dropMap();
        return failed;
    }
    mapW_ = texelsX, mapH_ = texelsY;
    mapState_ = tempState_ = keepState_ = D3D12_RESOURCE_STATE_RENDER_TARGET;
    dev->CreateRenderTargetView(map_.Get(), nullptr, mapRtv_);
    dev->CreateRenderTargetView(temp_.Get(), nullptr, tempRtv_);
    dev->CreateRenderTargetView(keep_.Get(), nullptr, keepRtv_);
    dev->CreateShaderResourceView(map_.Get(), nullptr, host.srvCpu(mapSrv_));
    dev->CreateShaderResourceView(temp_.Get(), nullptr, host.srvCpu(tempSrv_));
    dev->CreateShaderResourceView(keep_.Get(), nullptr, host.srvCpu(keepSrv_));
    mapClear_ = true;  // (its content is undefined: dry before its first use)
    return nullptr;
}

// A texture's levels onto the card (a command list is open): false when there is no upload memory.
bool GlassGpu::uploadLevels(ID3D12GraphicsCommandList* cl, GlassGpuHost& host, ID3D12Resource* tex, uint32_t& state, std::vector<std::vector<uint8_t>>& levels) {
    const UINT n = (UINT)levels.size();
    const auto d = tex->GetDesc();
    const size_t texel = texelInfo(d.Format).bytes;
    ComPtr<ID3D12Device> dev;
    tex->GetDevice(IID_PPV_ARGS(&dev));
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp(n);
    std::vector<UINT> rows(n);
    UINT64 bytes = 0;
    dev->GetCopyableFootprints(&d, 0, n, 0, fp.data(), rows.data(), nullptr, &bytes);
    const UploadSpan up = host.upload((size_t)bytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    if (!up.ptr) return false;
    for (UINT l = 0; l < n; ++l) {
        const UINT w = fp[l].Footprint.Width;
        for (UINT y = 0; y < rows[l]; ++y)
            memcpy(up.ptr + fp[l].Offset + (size_t)y * fp[l].Footprint.RowPitch, levels[l].data() + (size_t)y * w * texel, (size_t)w * texel);
        D3D12_TEXTURE_COPY_LOCATION dst{tex, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        dst.SubresourceIndex = l;
        D3D12_TEXTURE_COPY_LOCATION src{up.res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        src.PlacedFootprint = fp[l];
        src.PlacedFootprint.Offset += up.offset;
        cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }
    transition(cl, tex, state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    levels.clear();
    return true;
}

bool GlassGpu::prepare(ID3D12GraphicsCommandList* cl, GlassGpuHost& host) {
    if (!patternLevels_.empty() && !uploadLevels(cl, host, patternTex_.Get(), patternState_, patternLevels_)) return false;
    if (!dotLevels_.empty() && !uploadLevels(cl, host, dotTex_.Get(), dotState_, dotLevels_)) return false;
    if (mapClear_) {
        transition(cl, map_.Get(), mapState_, D3D12_RESOURCE_STATE_RENDER_TARGET);
        cl->ClearRenderTargetView(mapRtv_, kGlassDryTexel, 0, nullptr);
        transition(cl, map_.Get(), mapState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        // (the mask of "the last update" before there was one: nothing wiped - a dump made now reads that)
        const float all[4] = {1, 0, 0, 0};
        transition(cl, keep_.Get(), keepState_, D3D12_RESOURCE_STATE_RENDER_TARGET);
        cl->ClearRenderTargetView(keepRtv_, all, 0, nullptr);
        transition(cl, keep_.Get(), keepState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        mapClear_ = false;
    }
    return true;
}

int GlassGpu::wipeImage(ID3D12GraphicsCommandList* cl, GlassGpuHost& host, const GlassWipeTexture& t) {
    if (!t.alpha || !t.width || !t.height) return kNoImage;
    for (size_t i = 0; i < wipeImages_.size(); ++i)
        if (wipeImages_[i].key == t.key && wipeImages_[i].res) {
            wipeImages_[i].used = updates_;
            return (int)i;
        }
    // a place: a new one while there are fewer than kWipeImages and the host has a slot, else the one longest
    // unused once it has rested kWipeRetire updates
    size_t at = wipeImages_.size();
    uint32_t srv = UINT32_MAX;
    for (size_t i = 0; i < wipeImages_.size() && srv == UINT32_MAX; ++i)
        if (!wipeImages_[i].res) at = i, srv = wipeImages_[i].srv;  // (a place whose image could not be made before)
    if (srv == UINT32_MAX && wipeImages_.size() < kWipeImages) srv = host.allocSrv();
    if (srv == UINT32_MAX && wipeImages_.empty()) return kFailed;  // (no place at all: the host has no slot to lend)
    if (srv == UINT32_MAX) {
        at = SIZE_MAX;
        for (size_t i = 0; i < wipeImages_.size(); ++i)
            if (wipeImages_[i].used + kWipeRetire <= updates_ && (at == SIZE_MAX || wipeImages_[i].used < wipeImages_[at].used)) at = i;
        if (at == SIZE_MAX) return kNoRoom;
        srv = wipeImages_[at].srv;
    }
    GlassOpaqueMips mips;
    glassOpaqueMips(t.alpha, t.width, t.height, mips);
    ComPtr<ID3D12Device> dev;
    cl->GetDevice(IID_PPV_ARGS(&dev));
    const auto hp = heapProps(D3D12_HEAP_TYPE_DEFAULT);
    const auto d = tex2DDesc(DXGI_FORMAT_R8_UINT, t.width, t.height, (UINT)mips.level.size(), D3D12_RESOURCE_FLAG_NONE);
    ComPtr<ID3D12Resource> res;
    uint32_t state = D3D12_RESOURCE_STATE_COPY_DEST;
    bool ok = dev && SUCCEEDED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&res))) &&
              uploadLevels(cl, host, res.Get(), state, mips.level);
    if (!ok) {
        // (the new texture was used by nothing yet; the place keeps its slot, without an image, for the next try -
        // an image it held is let go: it had rested kWipeRetire updates)
        if (at == wipeImages_.size()) wipeImages_.push_back(WipeImage{});
        wipeImages_[at] = WipeImage{0, nullptr, srv, 0};
        ++wipeImagesFailed_;
        return kFailed;
    }
    if (at == wipeImages_.size()) wipeImages_.push_back(WipeImage{});
    WipeImage& w = wipeImages_[at];
    w.key = t.key, w.res = res, w.srv = srv, w.used = updates_;
    dev->CreateShaderResourceView(res.Get(), nullptr, host.srvCpu(srv));
    return (int)at;
}

namespace {

// A stamp as the stamp pass reads it (shaders.h: WipeRecord): corners in map texels.
struct WipeRecord {
    float x[4], y[4], u[4], v[4], map[4];
};
static_assert(sizeof(WipeRecord) == 80, "a whole number of 16-byte rows (each image's stamps start at one)");

}  // namespace

bool GlassGpu::update(ID3D12GraphicsCommandList* cl, GlassGpuHost& host, const RainCB& r, bool stamp, const std::vector<GlassStripVertex>& strips,
                      const std::vector<GlassWipeStamp>& wipes, const std::vector<GlassWipeTexture>& wipeTextures, size_t& wipesTaken) {
    wipesTaken = 0;
    ++updates_;
    const UploadSpan cb = host.upload(cbBytes(sizeof r), D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    UploadSpan sv;
    const size_t stripBytes = strips.size() * sizeof(GlassStripVertex);
    if (stripBytes) sv = host.upload(stripBytes, D3D12_RAW_UAV_SRV_BYTE_ALIGNMENT);  // (a buffer read through a root view: whole 16-byte vertices)
    if (!cb.ptr || (stripBytes && !sv.ptr)) return false;
    memcpy(cb.ptr, &r, sizeof r);
    if (stripBytes) memcpy(sv.ptr, strips.data(), stripBytes);
    // The stamps from the front of the list: each one's image on the card (the first whose image finds no place
    // now ends the portion; one whose image could not be made is taken and dropped), then their records as far as
    // the upload memory goes (halved until they fit). (glassgpu.h, update: why every stamp is taken in the end.)
    std::vector<int> imageOf(wipeTextures.size(), INT_MIN);
    size_t n = wipes.size();
    for (size_t i = 0; i < n; ++i) {
        const uint32_t t = wipes[i].texture;
        if (t >= wipeTextures.size()) continue;
        if (imageOf[t] == INT_MIN) imageOf[t] = wipeImage(cl, host, wipeTextures[t]);
        if (imageOf[t] == kNoRoom) n = i;
    }
    // [first[g], first[g + 1]) of the records: those of image g
    std::vector<uint32_t> first;
    UploadSpan wr;
    for (;;) {
        first.assign(wipeImages_.size() + 1, 0);
        for (size_t i = 0; i < n; ++i) {
            const uint32_t t = wipes[i].texture;
            if (t < wipeTextures.size() && imageOf[t] >= 0) ++first[imageOf[t] + 1];
        }
        for (size_t g = 0; g < wipeImages_.size(); ++g) first[g + 1] += first[g];
        if (!first.back()) break;
        if ((wr = host.upload(first.back() * sizeof(WipeRecord), D3D12_RAW_UAV_SRV_BYTE_ALIGNMENT)).ptr) break;
        n /= 2;
    }
    wipesTaken = n;
    for (size_t i = 0; i < n; ++i) wipesDropped_ += wipes[i].texture < wipeTextures.size() && imageOf[wipes[i].texture] == kFailed;
    const size_t records = first.back();
    if (records) {
        std::vector<uint32_t> at(first.begin(), first.end() - 1);
        WipeRecord* out = reinterpret_cast<WipeRecord*>(wr.ptr);
        for (size_t i = 0; i < n; ++i) {
            const GlassWipeStamp& s = wipes[i];
            if (s.texture >= wipeTextures.size() || imageOf[s.texture] < 0) continue;
            WipeRecord& o = out[at[imageOf[s.texture]]++];
            for (int k = 0; k < 4; ++k)
                o.x[k] = s.x[k] * (float)mapW_, o.y[k] = s.y[k] * (float)mapH_, o.u[k] = s.u[k], o.v[k] = s.v[k];
            o.map[0] = (float)mapW_, o.map[1] = (float)mapH_, o.map[2] = o.map[3] = 0;
        }
    }
    // (tables a pass does not read are bound all the same, to a texture in a readable state: the dot)
    const D3D12_GPU_DESCRIPTOR_HANDLE unread = host.srvGpu(dotSrv_);
    const float zero[4] = {0, 0, 0, 0};
    transition(cl, map_.Get(), mapState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    transition(cl, temp_.Get(), tempState_, D3D12_RESOURCE_STATE_RENDER_TARGET);
    cl->ClearRenderTargetView(tempRtv_, zero, 0, nullptr);
    beginFullscreen(cl, rootSigWater_.Get(), psoStamp_.Get(), tempRtv_, 1, mapW_, mapH_);
    cl->SetGraphicsRootConstantBufferView(0, cb.va);
    cl->SetGraphicsRootDescriptorTable(1, host.srvGpu(patternSrv_));
    cl->SetGraphicsRootShaderResourceView(2, stripBytes ? sv.va : cb.va);  // (read by the strips' vertex shader alone)
    cl->SetGraphicsRootDescriptorTable(3, host.srvGpu(dotSrv_));
    cl->SetGraphicsRootDescriptorTable(4, unread);
    cl->SetGraphicsRootDescriptorTable(5, unread);
    cl->SetGraphicsRootShaderResourceView(6, cb.va);  // (read by the stamp pass alone)
    if (stamp) cl->DrawInstanced(3, 1, 0, 0);
    if (stripBytes) {
        cl->SetPipelineState(psoStrip_.Get());
        cl->DrawInstanced((UINT)strips.size(), 1, 0, 0);
    }
    cl->SetPipelineState(psoMerge_.Get());
    cl->SetGraphicsRootDescriptorTable(1, host.srvGpu(mapSrv_));
    cl->DrawInstanced(3, 1, 0, 0);
    transition(cl, temp_.Get(), tempState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    // the wipe mask: all of the water stays, then each writer takes away what it wipes
    const float all[4] = {1, 0, 0, 0};
    transition(cl, keep_.Get(), keepState_, D3D12_RESOURCE_STATE_RENDER_TARGET);
    cl->ClearRenderTargetView(keepRtv_, all, 0, nullptr);
    if (records) {
        beginFullscreen(cl, nullptr, psoWipeStamp_.Get(), keepRtv_, 1, mapW_, mapH_);
        for (size_t g = 0; g < wipeImages_.size(); ++g) {
            if (first[g + 1] == first[g]) continue;
            // (each image's records from the start of the view: the draw starts at vertex 0, six a stamp)
            cl->SetGraphicsRootShaderResourceView(6, wr.va + (UINT64)first[g] * sizeof(WipeRecord));
            cl->SetGraphicsRootDescriptorTable(5, host.srvGpu(wipeImages_[g].srv));
            cl->DrawInstanced(6 * (first[g + 1] - first[g]), 1, 0, 0);
        }
        cl->SetGraphicsRootDescriptorTable(5, unread);
    }
    if (r.picture.blades > 0) {
        beginFullscreen(cl, nullptr, psoWipeBand_.Get(), keepRtv_, 1, mapW_, mapH_);
        cl->DrawInstanced(3, 1, 0, 0);
    }
    transition(cl, keep_.Get(), keepState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    transition(cl, map_.Get(), mapState_, D3D12_RESOURCE_STATE_RENDER_TARGET);
    beginFullscreen(cl, rootSigWater_.Get(), psoFinal_.Get(), mapRtv_, 1, mapW_, mapH_);
    cl->SetGraphicsRootConstantBufferView(0, cb.va);
    cl->SetGraphicsRootDescriptorTable(1, host.srvGpu(tempSrv_));
    cl->SetGraphicsRootShaderResourceView(2, cb.va);
    cl->SetGraphicsRootDescriptorTable(3, host.srvGpu(dotSrv_));
    cl->SetGraphicsRootDescriptorTable(4, host.srvGpu(keepSrv_));
    cl->SetGraphicsRootDescriptorTable(5, unread);
    cl->SetGraphicsRootShaderResourceView(6, cb.va);
    cl->DrawInstanced(3, 1, 0, 0);
    transition(cl, map_.Get(), mapState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return true;
}

void GlassGpu::copy(ID3D12GraphicsCommandList* cl, Texture t, const D3D12_TEXTURE_COPY_LOCATION& to) {
    ID3D12Resource* const res = texture(t);
    uint32_t& state = t == Texture::Map ? mapState_ : t == Texture::Temp ? tempState_ : keepState_;
    const uint32_t was = state;
    transition(cl, res, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION src{res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    cl->CopyTextureRegion(&to, 0, 0, 0, &src, nullptr);
    transition(cl, res, state, (D3D12_RESOURCE_STATES)was);
}

}  // namespace bl
