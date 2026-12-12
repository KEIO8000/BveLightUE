// Lamps found by their looks (docs/LIGHTS.md, docs/LAMP_REDESIGN.md 4.7): the detection itself, as
// plain functions over plain data. Nothing here knows the link, Direct3D or BVE: UeLink (uelink.cpp)
// hands in a part's arrays, its material values and the looks of its texture, takes the decision and
// does the bookkeeping (which mesh carries which light, which textures glow). The same code is
// compiled into the replay program (test/lampreplay.cpp), which runs it over what the DLL wrote while
// BVE ran ([Test] LampDump, lampcorpus.h).
// The only state is the log's (Log): the counters that limit how many lines of a kind are written.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace bl {

struct LightRule;  // scenario.h (a light of a rule points to it; the detection never looks into it)

namespace lamps {

// The texture's looks (TexCell): the brightest texel a part's cells must reach to look like a lamp
// (lampTexture). dropLooks drops the looks of a texture none of whose cells reaches it and none
// of whose cells has a vivid texel (signalLamp): such a texture can never pass either.
constexpr uint32_t kLampMaxLum = 250;

// counted over the texels of the full-size texture that fall into one cell (transparent ones left out)
struct TexCell {
    uint32_t n = 0, bright = 0;  // texels, of them nearly white (luminance > 220)
    uint32_t maxLum = 0;
    float sat = 0;               // sum of (largest - smallest colour channel)
    float rgb[3] = {0, 0, 0};    // sum of the colours of the nearly white ones
    uint32_t vivid = 0;          // texels with a strong, bright colour (a lit signal lamp, an LED)
    float vrgb[3] = {0, 0, 0};   // sum of their colours
};
// A lamp painted into a texture (a photograph of a tunnel wall with its fluorescent tube): a small,
// compact, nearly white patch in an otherwise dark texture. In texture coordinates (0..1).
struct TexSpot {
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    float rgb[3] = {1, 1, 1};
    float glow = 0;  // mean of a ring around the patch against the texture's median (a lamp lights its surroundings)
};
static_assert(sizeof(TexCell) == 44 && sizeof(TexSpot) == 32, "written to the corpus as they are (lampcorpus.cpp)");
// What the detection knows of a texture (textureLooks, on the texture's worker thread).
struct TexLooks {
    std::vector<TexCell> grid;  // what the texture looks like, in gw x gh cells: for telling lamps by their looks
    uint16_t gw = 0, gh = 0;
    bool looksDropped = false;  // grid left empty: no cell could ever make a lamp or a signal's lamp (dropLooks)
    std::vector<TexSpot> spots;
};
// For the corpus only ([Test] LampDump): the reduced picture of a texture and what else is written of it.
struct TexPicture {
    std::string file;               // the texture's file (UTF-8; empty: not known)
    uint32_t w = 0, h = 0;          // of the full-size texture
    uint16_t fullGw = 0, fullGh = 0;
    std::vector<TexCell> gridFull;  // the cells before dropLooks (only kept when it dropped them)
    uint32_t rw = 0, rh = 0;        // the reduced picture (reducePicture), RGBA 8 bit
    std::vector<uint8_t> rgba;
};

struct MeshData {
    std::vector<float> pos, nrm, uv;
    std::vector<uint32_t> idx;
};
struct MeshLight {
    const LightRule* rule = nullptr;  // points into scn_.rules: cleared with them. Null: a lamp found by its looks
    float at[3] = {0, 0, 0};          // in the structure's coordinates
    // lamps found by their looks (docs/LIGHTS.md): where it shines, its long side, its size
    float dir[3] = {0, -1, 0}, axis[3] = {0, 0, 1}, color[3] = {1, 1, 1};
    float length = 0, width = 0, intensity = 0, radius = 0;
    uint32_t flags = 0;
    uint32_t tex = 0;  // a lamp found by its looks: the texture it was found with (0: none, a plain white material)
};
struct LightInput {
    uint64_t vb = 0;               // mirror id of the vertex buffer (0: geometry from user memory)
    std::wstring file;             // the structure file the vertex buffer was loaded from (empty: none known)
    std::string name;              // the same for the log ("(no file)")
    uint32_t stride = 0;           // of the vertex buffer (the size of the whole structure, for a general rule)
    int posOff = 0;
    // of the draw now looked at (lightsFor sets them before lookLights):
    bool textured = false;         // drawn with a texture
    uint64_t tex = 0;              // ... its mirror id
    std::string texName;           // ... its file (only filled for BVELIGHTUE_LAMPAUDIT)
    // of the part's material (taken from the draw the mesh was made for):
    bool hasMaterial = false;      // the material below is known
    float diffuse[4] = {0, 0, 0, 0}, emissive[3] = {0, 0, 0};
    bool vertexColors = false;     // the vertices carry colours
    int lit = -1;                  // D3DRS_LIGHTING of the draw: 1 on, 0 off (the material plays no part), -1 not known
    std::string materialNote() const;  // "emissive r g b, lighting on/off" (log; docs/EMISSIVE_RESEARCH.md 5.3 step 1)
};
struct Box {  // of a part's vertices
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
};
// what look found out about a part, for its "lampaudit:" lines (UeLink::auditPart)
struct PartAudit {
    int path = 0;                  // 0: not looked at for lamps (a rule, a signal, AutoLamps off), 1: textured, 2: untextured
    int texState = 0;              // textured: 0 the texture is not known, 1 not ready, 2 ready
    bool looksLamp = false;        // lampTexture's answer ...
    std::string looks;             // ... and its account
    size_t spots = 0;              // painted spots of the texture
    uint32_t lamps = 0, painted = 0;  // lamps found by the part's shape; painted lamps found
    std::vector<MeshLight> paintedLights;  // the painted lamps ...
    std::vector<uint32_t> spotOf;          // ... and the spot of the texture each came from
    const TexLooks* ts = nullptr;
};
// Railway signals (the models the map's signal list names): the lit lamp, per model part and
// texture - BVE shows another model or another texture when the aspect changes.
struct FaceGroup {
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    std::vector<uint32_t> tris;
    bool dead = false;
};

// Where the detection's log lines go, and how many of each kind have been written. The DLL has one
// (UeLink::lampLog_, for as long as BVE runs); the replay program its own.
struct Log {
    void (*sink)(void* user, const char* line) = nullptr;  // a finished line, without the line end (null: nowhere)
    void* user = nullptr;
    bool audit = false;  // BVELIGHTUE_LAMPAUDIT=1: every line, not only the first of each kind
    int said = 0;        // "lamp? ...: no" lines so far (lampGeometry)
    int lamps = 0;       // "lamp: ..." lines (lampGeometry)
    int painted = 0;     // "painted lamp: ..." lines (paintedLamps)
    // Set: why lampGeometry turned pieces down is also gathered here, whatever the log shows of it
    // ("why (a b c)", separated by "; "; at most kNoesMost of them, then only counted in noesLeftOut).
    std::string* noes = nullptr;
    uint32_t noesKept = 0, noesLeftOut = 0;
    void line(const char* fmt, ...) const;
};
constexpr uint32_t kNoesMost = 12;

Box partBox(const MeshData& md);
// Faces that belong together: those that touch (vertices at the same place, within 1 cm, count as
// one) and pieces no further apart than `gap` (the sides of a tube need not touch). False when
// there are more than `most` pieces before joining.
bool faceGroups(const MeshData& md, float gap, size_t most, std::vector<FaceGroup>& groups);

// The looks of a texture from the texels of its top level (0xAARRGGBB, w x h): the cells and the painted
// spots. Runs on the texture's worker thread (UeLink::prepareTexture); reads and writes only its arguments.
void textureLooks(const std::vector<uint32_t>& top, uint32_t w, uint32_t h, TexLooks& done);
// ... and at the end of prepareTexture: the cells go where no lamp can be found with them.
void dropLooks(TexLooks& done);
// The reduced picture of a texture, for the corpus: at most `most` texels on the long side, made by
// averaging whole blocks of k x k texels (k = the long side / most, rounded up; the last block of a row
// or column may be cut by the edge). Colour: the average over the block's texels with alpha > 16 (the
// ones the looks count; none: black). Alpha: the share of such texels in the block, 0..255.
// rgba: rw x rh x 4 bytes, R G B A.
void reducePicture(const std::vector<uint32_t>& top, uint32_t w, uint32_t h, uint32_t most, uint32_t& rw, uint32_t& rh, std::vector<uint8_t>& rgba);

// Does the part of the texture this surface shows look like a lit lamp? color: of its bright texels.
bool lampTexture(const TexLooks& ts, const MeshData& md, float color[3], std::string* audit = nullptr);
// The fixtures of a part found to look like a lamp: their lights go to `out`, their centres to
// `fixtures`; returns how many fixtures (0: none). box: of the part.
uint32_t lampGeometry(const MeshData& md, const Box& box, const float color[3], const LightInput& in, bool anyHeight, bool plain,
                      std::vector<MeshLight>& out, std::vector<std::array<float, 3>>& fixtures, Log& lg);
// The painted lamps of a part (found: empty at the call) and how many; spotOf: the spot of each (may be null).
// vbLamps: where the real lamps of the part's structure (vertex buffer) are, as found so far (may be null).
uint32_t paintedLamps(const MeshData& md, const Box& box, const TexLooks& ts, const LightInput& in, const std::vector<std::array<float, 3>>* vbLamps,
                      std::vector<MeshLight>& found, std::vector<uint32_t>* spotOf, Log& lg);

// What look decided about a part drawn with one texture.
struct Looked {
    PartAudit audit;                            // path, the texture's answer, how many lamps / painted lamps
    std::vector<MeshLight> found;               // the lights: of the lamps (audit.lamps) or the painted ones (audit.painted)
    std::vector<std::array<float, 3>> fixtures;  // the centres of the lamps' fixtures (not of painted ones)
    std::string noes;                           // with `text`: why lampGeometry turned pieces down (Log::noes)
    uint32_t noesLeftOut = 0;
};
// A lamp by its looks, for one part drawn with one texture (in.textured, in.tex). In this order: a lamp
// surface (texture), a lamp painted into the texture, a plain white bar without a texture.
// hint: a general light rule names the structure - no condition on the height.
// ts: the looks of the texture (null: not known); ready: they are there (the texture is prepared).
// vbLamps: as for paintedLamps. text: the accounts are wanted (audit.looks, audit.spotOf, noes).
void look(const MeshData& md, const Box& box, const LightInput& in, bool hint, const TexLooks* ts, bool ready,
          const std::vector<std::array<float, 3>>* vbLamps, bool text, Log& lg, Looked& out);
// Why no lamp was found, as one text (the corpus's "reason"; the replay program compares it).
std::string reasonText(const Looked& lk);

}  // namespace lamps
}  // namespace bl
