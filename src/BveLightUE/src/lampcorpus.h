// The lamp corpus (docs/LAMP_REDESIGN.md 4.7): everything the lamp detection (lamps.h) looks at, written
// by the DLL while BVE runs ([Test] LampDump = <folder>) and read by the replay program
// (test/lampreplay.cpp), which runs the detection over it without BVE. Writer and reader are this one
// file pair, compiled into both.
//
// ---- Where ------------------------------------------------------------------------------------
// <LampDump>\<scenario file name>_<yyyymmdd-hhmmss>\   one folder per scenario load
//     parts.bllc      the parts, what was decided about them, where they stand, the camera's path
//     textures.bllc   the textures (their looks and their reduced pictures)
//
// ---- Format (version 1) -----------------------------------------------------------------------
// Little endian, no alignment. Each file: a header of 16 bytes
//     char magic[4] = "BLLC"; u32 version = 1; u32 file (1 parts, 2 textures); u32 0
// then records until the end of the file:
//     u32 type; u32 bytes; <bytes> of payload
// A file BVE did not close may end inside a record: the reader stops there. A reader skips types it does
// not know, and bytes of a payload beyond what it knows (fields are only ever added at the end).
// In the payloads: str = u32 bytes + UTF-8 text; T[] = u32 count + count x T; f = float32; d = float64.
//
// RUN (1), parts file, first record:
//     str scenario file; str map file; u64 time (seconds since 1970, UTC); u32 flags (1: BVELIGHTUE_LAMPAUDIT);
//     u32 scenario load number (UeLink::scnSerial_)
// MESH (2), parts file, once per part (mesh id) before the first record that names it:
//     u32 mesh; u64 vertex buffer (mirror id; 0: geometry from user memory); str model file (empty: none);
//     u32 stride; i32 posOff; u8 hasMaterial; u8 vertexColors; i8 lit (1 on, 0 off, -1 not known); u8 0;
//     f diffuse[4]; f emissive[3]; u32 normals (how many floats the part has; the detection does not read
//     them, they are not written); f pos[] (x y z per vertex, the structure's own coordinates, as sent to
//     the application: after liftCoplanar); f uv[] (u v per vertex; empty: none); u32 idx[] (triangle list)
// TEX (3), textures file, once per texture (id, version) before the first LOOK that names it - unless
// this side does not know the texture then, or a worker thread is still preparing it:
//     u32 texture (mirror id); u32 version (content counter + 1); str file (empty: not known); u32 w; u32 h;
//     u32 alphaClass (blf::AlphaClass); u8 ok; u8 looksDropped; u16 gw; u16 gh; u16 fullGw; u16 fullGh;
//     TexCell grid[] (gw x gh, row by row; empty when looksDropped: what lampTexture reads);
//     TexCell gridFull[] (fullGw x fullGh: the cells before they were dropped; empty unless looksDropped);
//     TexSpot spots[]; u32 rw; u32 rh; u8 rgba[] (rw x rh x 4, R G B A: lamps::reducePicture, at most 256
//     on the long side)
//   TexCell (44 bytes): u32 n; u32 bright; u32 maxLum; f sat; f rgb[3]; u32 vivid; f vrgb[3]
//   TexSpot (32 bytes): f u0; f v0; f u1; f v1; f rgb[3]; f glow
// LOOK (4), parts file, once per (part, texture) the detection was asked about, and once per part that a
// rule, the signal list or a train file took out of it:
//     u32 mesh; u32 texture (0: drawn without one, or one this side does not read); u32 texture version
//     (0: not known); u8 class (Class below); u8 ruleBits (RuleBits below); u8 hint (a general rule names
//     the structure: looked at without the condition on the height); u8 textured;
//     u8 texState (0 not known, 1 not ready, 2 ready); u8 factsKnown; u8 blendEnable; u8 srcBlend;
//     u8 dstBlend; u8 alphaTest; u8 zWrite; u8 cull (the draw's Direct3D 9 states, raw);
//     u32 texture alphaClass (when texState is 2);
//     f vbLamps[] (x y z each: the real lamps of the part's structure found before this look - what
//     paintedLamps reads);
//     -- the decision:
//     u8 path (0 not looked at, 1 textured, 2 untextured); u8 looksLamp; u16 0; u32 lamps (fixtures);
//     u32 painted; u32 spots (of the texture);
//     Light lights[]; f fixtures[] (x y z each); str looks (lampTexture's account); str reason
//     (lamps::reasonText)
//   Light (76 bytes): u32 kind (1 lamp, 2 painted); f at[3]; f dir[3]; f axis[3]; f color[3]; f length;
//     f width; f intensity; f radius; u32 flags (blf::LightFlags); u32 spot (painted: index into the
//     texture's spots; 0xFFFFFFFF: none)
// PLACE (5), parts file: a world matrix a part was drawn with - the first 8 different ones of each part,
// when first seen:
//     u32 mesh (the part); u32 drawn mesh (another id: a sheared copy of the part, see shear); u32 texture;
//     u32 object (serial number within the world); u32 world (UeLink::trackResets: places of different
//     worlds do not belong together - a new one starts after a jump); u32 flags (1 moving, 2 sheared copy);
//     f m[16] (object to world, row vectors, as sent to the application); f shear[6] (a b c d e f of
//     UeLink::shearVariant: x' = x a + y b + z d, y' = y c + z e, z' = z f; applied before m)
// CAM (6), parts file, once a second:
//     d t (seconds, the log's clock); u32 world; u32 flags (1: location valid); d pos[3] (the camera in
//     the world); d forward[3]; d location (BVE's position along the track, metres)
#pragma once

#include "lamps.h"

#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace bl {
namespace lamps {

constexpr uint32_t kCorpusVersion = 1;
constexpr uint32_t kPictureMost = 256;  // the long side of a reduced picture
enum : uint32_t { FILE_PARTS = 1, FILE_TEXTURES = 2 };
enum : uint32_t { REC_RUN = 1, REC_MESH = 2, REC_TEX = 3, REC_LOOK = 4, REC_PLACE = 5, REC_CAM = 6 };
enum Class : uint8_t {
    CLASS_LOOKED = 1,     // looked at for lamps (path 1 or 2)
    CLASS_UNTAGGED = 2,   // not looked at: no texture, and no structure file or no material (path 0)
    CLASS_RULE = 3,       // a light rule the author wrote names the file (or switches it off)
    CLASS_SIGNAL = 4,     // a model of the map's signal list
    CLASS_TRAIN_CAR = 5,  // a car of one of the map's other trains
};
enum RuleBits : uint8_t { RULE_NAMED = 1, RULE_OFF = 2, RULE_GENERAL = 4, RULE_SIGNAL_HEAD = 8, RULE_SIGNAL = 16, RULE_TRAIN_CAR = 32 };
const char* className(uint8_t c);

// the draw's blend / alpha states, as the DLL has them when it asks for a part's lights
struct DrawFacts {
    uint8_t known = 0, blendEnable = 0, srcBlend = 0, dstBlend = 0, alphaTest = 0, zWrite = 0, cull = 0;
};

struct CorpusRun {
    std::string scenario, map;
    uint64_t time = 0;
    uint32_t flags = 0, load = 0;
};
struct CorpusMesh {
    uint32_t id = 0;
    LightInput in;  // vb, file, name, stride, posOff and the material (not the draw's: textured, tex)
    uint32_t normals = 0;
    MeshData md;
};
struct CorpusTex {
    uint32_t id = 0, version = 0, alphaClass = 0;
    bool ok = false;
    TexLooks looks;
    TexPicture pic;
};
struct CorpusLight {
    uint32_t kind = 0, spot = 0xFFFFFFFFu;
    MeshLight l;
};
struct CorpusLook {
    uint32_t mesh = 0, tex = 0, texVersion = 0, texAlphaClass = 0;
    uint8_t cls = 0, ruleBits = 0, hint = 0, textured = 0, texState = 0;
    DrawFacts facts;
    std::vector<std::array<float, 3>> vbLamps;
    uint8_t path = 0, looksLamp = 0;
    uint32_t lamps = 0, painted = 0, spots = 0;
    std::vector<CorpusLight> lights;
    std::vector<std::array<float, 3>> fixtures;
    std::string looks, reason;
};
struct CorpusPlace {
    uint32_t mesh = 0, drawn = 0, tex = 0, object = 0, world = 0, flags = 0;
    float m[16] = {}, shear[6] = {};
};
struct CorpusCam {
    double t = 0, pos[3] = {}, forward[3] = {}, location = 0;
    uint32_t world = 0, flags = 0;
};

// ---- the payloads (the one place that knows their layout, for writing and for reading)
void encode(std::vector<uint8_t>& b, const CorpusRun& r);
void encode(std::vector<uint8_t>& b, const CorpusMesh& m);
void encode(std::vector<uint8_t>& b, const CorpusTex& t);
// (the same two from the DLL's own data, without copying it into a record first)
void encodeMesh(std::vector<uint8_t>& b, uint32_t id, const LightInput& in, const MeshData& md, uint32_t normals);
void encodeTex(std::vector<uint8_t>& b, uint32_t id, uint32_t version, uint32_t alphaClass, bool ok, const TexLooks& looks, const TexPicture& pic);
void encode(std::vector<uint8_t>& b, const CorpusLook& l);
void encode(std::vector<uint8_t>& b, const CorpusPlace& p);
void encode(std::vector<uint8_t>& b, const CorpusCam& c);
// The decision of lamps::look in the form of the record (lights, kinds, spots, accounts).
void setDecision(CorpusLook& l, const Looked& lk);

// Writes the two files of a folder. put() only copies the record into memory under a short lock, from
// any thread; a thread of the writer's own writes to the disk (when 256 KB have gathered, and twice a
// second), so the caller - BVE's thread - never waits for the disk.
class CorpusWriter {
public:
    CorpusWriter() = default;
    ~CorpusWriter() { close(); }
    CorpusWriter(const CorpusWriter&) = delete;
    CorpusWriter& operator=(const CorpusWriter&) = delete;
    // Makes the folder (and those above it) and the two files. False: could not; `err` says why.
    bool open(const std::wstring& folder, std::string* err = nullptr);
    void close();  // writes what is left and ends the thread
    bool on() const { return on_; }
    void put(uint32_t file, uint32_t type, const std::vector<uint8_t>& payload);
    template <typename T>
    void put(uint32_t file, uint32_t type, const T& rec) {
        std::vector<uint8_t> b;
        encode(b, rec);
        put(file, type, b);
    }
    uint64_t bytes() const { return bytes_; }  // handed in so far (both files)

private:
    void run();
    bool on_ = false, quit_ = false, failed_ = false;
    FILE* f_[2] = {nullptr, nullptr};
    std::vector<uint8_t> buf_[2];
    std::mutex mx_;
    std::condition_variable cv_;
    std::thread th_;
    uint64_t bytes_ = 0;
};

// A folder read back.
struct Corpus {
    CorpusRun run;
    bool hasRun = false;
    std::unordered_map<uint32_t, CorpusMesh> meshes;
    std::unordered_map<uint64_t, CorpusTex> textures;  // (id << 32) | version
    std::vector<uint64_t> textureOrder;                // their keys, in the order written
    std::vector<CorpusLook> looks;
    std::vector<CorpusPlace> places;
    std::vector<CorpusCam> cams;
    uint32_t cutShort = 0;  // files that ended inside a record
    uint32_t unknown = 0;   // records of a type this reader does not know
    // False: a file is missing or is not a corpus file of this version; `err` says which.
    bool read(const std::wstring& folder, std::string& err);
    const CorpusTex* texture(uint32_t id, uint32_t version) const {
        const auto it = textures.find(((uint64_t)id << 32) | version);
        return it == textures.end() ? nullptr : &it->second;
    }
};

// What the detection decides today about one record of the corpus: lamps::look over the dumped arrays
// and looks (the DLL's own call, UeLink::lookLights, with the same arguments). False: the part's mesh
// record is missing. Only for records of the classes LOOKED and UNTAGGED.
bool replay(const Corpus& c, const CorpusLook& l, Log& lg, Looked& out);

}  // namespace lamps
}  // namespace bl
