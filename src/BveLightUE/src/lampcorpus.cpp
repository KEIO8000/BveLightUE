// The lamp corpus: its records, the writer and the reader (lampcorpus.h has the format).
#include "lampcorpus.h"

#include "blformat.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <direct.h>

namespace bl {
namespace lamps {

namespace {

// ---- bytes out
template <typename T>
void put(std::vector<uint8_t>& b, const T& v) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
    b.insert(b.end(), p, p + sizeof(T));
}
template <typename T>
void putN(std::vector<uint8_t>& b, const T* p, size_t count) {
    const uint8_t* q = reinterpret_cast<const uint8_t*>(p);
    b.insert(b.end(), q, q + sizeof(T) * count);
}
template <typename T>
void putArray(std::vector<uint8_t>& b, const std::vector<T>& v) {
    put(b, (uint32_t)v.size());
    if (!v.empty()) putN(b, v.data(), v.size());
}
void putStr(std::vector<uint8_t>& b, const std::string& s) {
    put(b, (uint32_t)s.size());
    b.insert(b.end(), s.begin(), s.end());
}
void putPoints(std::vector<uint8_t>& b, const std::vector<std::array<float, 3>>& v) {
    put(b, (uint32_t)v.size());
    for (const auto& p : v) putN(b, p.data(), 3);
}

// ---- bytes in: past the end everything reads as 0 / empty and `ok` goes false
struct In {
    const uint8_t* p;
    size_t left;
    bool ok = true;
    template <typename T>
    T get() {
        T v{};
        if (left < sizeof(T)) {
            ok = false, left = 0;
            return v;
        }
        memcpy(&v, p, sizeof(T));
        p += sizeof(T), left -= sizeof(T);
        return v;
    }
    template <typename T>
    void getN(T* out, size_t count) {
        if (left < sizeof(T) * count) {
            ok = false, left = 0;
            memset(out, 0, sizeof(T) * count);
            return;
        }
        memcpy(out, p, sizeof(T) * count);
        p += sizeof(T) * count, left -= sizeof(T) * count;
    }
    template <typename T>
    void getArray(std::vector<T>& v) {
        const uint32_t n = get<uint32_t>();
        v.clear();
        if ((uint64_t)n * sizeof(T) > left) {
            ok = false, left = 0;
            return;
        }
        v.resize(n);
        if (n) getN(v.data(), n);
    }
    std::string getStr() {
        const uint32_t n = get<uint32_t>();
        if (n > left) {
            ok = false, left = 0;
            return std::string();
        }
        std::string s((const char*)p, n);
        p += n, left -= n;
        return s;
    }
    void getPoints(std::vector<std::array<float, 3>>& v) {
        const uint32_t n = get<uint32_t>();
        v.clear();
        if ((uint64_t)n * 12 > left) {
            ok = false, left = 0;
            return;
        }
        v.resize(n);
        for (auto& q : v) getN(q.data(), 3);
    }
};

// file names: UTF-16 (Windows) <-> UTF-8 (the corpus and the log)
std::string toUtf8(const std::wstring& w) {
    std::string s;
    for (size_t i = 0; i < w.size(); ++i) {
        uint32_t c = (uint16_t)w[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < w.size() && (uint16_t)w[i + 1] >= 0xDC00 && (uint16_t)w[i + 1] < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + ((uint16_t)w[++i] - 0xDC00);
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) s += (char)(0xC0 | (c >> 6)), s += (char)(0x80 | (c & 63));
        else if (c < 0x10000) s += (char)(0xE0 | (c >> 12)), s += (char)(0x80 | ((c >> 6) & 63)), s += (char)(0x80 | (c & 63));
        else s += (char)(0xF0 | (c >> 18)), s += (char)(0x80 | ((c >> 12) & 63)), s += (char)(0x80 | ((c >> 6) & 63)), s += (char)(0x80 | (c & 63));
    }
    return s;
}
std::wstring fromUtf8(const std::string& s) {
    std::wstring w;
    for (size_t i = 0; i < s.size();) {
        const uint8_t b = (uint8_t)s[i];
        const int more = b < 0x80 ? 0 : (b >> 5) == 6 ? 1 : (b >> 4) == 14 ? 2 : (b >> 3) == 30 ? 3 : -1;
        if (more < 0 || i + more >= s.size() + (more ? 0 : 1)) {
            w += L'?';
            ++i;
            continue;
        }
        uint32_t c = more == 0 ? b : more == 1 ? (b & 31) : more == 2 ? (b & 15) : (b & 7);
        for (int k = 1; k <= more; ++k) c = (c << 6) | ((uint8_t)s[i + k] & 63);
        i += (size_t)more + 1;
        if (c < 0x10000) {
            w += (wchar_t)c;
        } else {
            c -= 0x10000;
            w += (wchar_t)(0xD800 + (c >> 10)), w += (wchar_t)(0xDC00 + (c & 1023));
        }
    }
    return w;
}

void decode(In& in, CorpusRun& r) {
    r.scenario = in.getStr();
    r.map = in.getStr();
    r.time = in.get<uint64_t>();
    r.flags = in.get<uint32_t>();
    r.load = in.get<uint32_t>();
}
void decode(In& in, CorpusMesh& m) {
    m.id = in.get<uint32_t>();
    m.in.vb = in.get<uint64_t>();
    const std::string file = in.getStr();
    m.in.file = fromUtf8(file);
    m.in.name = file.empty() ? std::string("(no file)") : file;  // as UeLink::meshId names it for the log
    m.in.stride = in.get<uint32_t>();
    m.in.posOff = in.get<int32_t>();
    m.in.hasMaterial = in.get<uint8_t>() != 0;
    m.in.vertexColors = in.get<uint8_t>() != 0;
    m.in.lit = in.get<int8_t>();
    in.get<uint8_t>();
    in.getN(m.in.diffuse, 4);
    in.getN(m.in.emissive, 3);
    m.normals = in.get<uint32_t>();
    in.getArray(m.md.pos);
    in.getArray(m.md.uv);
    in.getArray(m.md.idx);
}
void decode(In& in, CorpusTex& t) {
    t.id = in.get<uint32_t>();
    t.version = in.get<uint32_t>();
    t.pic.file = in.getStr();
    t.pic.w = in.get<uint32_t>();
    t.pic.h = in.get<uint32_t>();
    t.alphaClass = in.get<uint32_t>();
    t.ok = in.get<uint8_t>() != 0;
    t.looks.looksDropped = in.get<uint8_t>() != 0;
    t.looks.gw = in.get<uint16_t>();
    t.looks.gh = in.get<uint16_t>();
    t.pic.fullGw = in.get<uint16_t>();
    t.pic.fullGh = in.get<uint16_t>();
    in.getArray(t.looks.grid);
    in.getArray(t.pic.gridFull);
    in.getArray(t.looks.spots);
    t.pic.rw = in.get<uint32_t>();
    t.pic.rh = in.get<uint32_t>();
    in.getArray(t.pic.rgba);
}
void decode(In& in, CorpusLook& l) {
    l.mesh = in.get<uint32_t>();
    l.tex = in.get<uint32_t>();
    l.texVersion = in.get<uint32_t>();
    l.cls = in.get<uint8_t>();
    l.ruleBits = in.get<uint8_t>();
    l.hint = in.get<uint8_t>();
    l.textured = in.get<uint8_t>();
    l.texState = in.get<uint8_t>();
    l.facts.known = in.get<uint8_t>();
    l.facts.blendEnable = in.get<uint8_t>();
    l.facts.srcBlend = in.get<uint8_t>();
    l.facts.dstBlend = in.get<uint8_t>();
    l.facts.alphaTest = in.get<uint8_t>();
    l.facts.zWrite = in.get<uint8_t>();
    l.facts.cull = in.get<uint8_t>();
    l.texAlphaClass = in.get<uint32_t>();
    in.getPoints(l.vbLamps);
    l.path = in.get<uint8_t>();
    l.looksLamp = in.get<uint8_t>();
    in.get<uint16_t>();
    l.lamps = in.get<uint32_t>();
    l.painted = in.get<uint32_t>();
    l.spots = in.get<uint32_t>();
    const uint32_t n = in.get<uint32_t>();
    l.lights.clear();
    for (uint32_t i = 0; i < n && in.ok; ++i) {
        CorpusLight e;
        e.kind = in.get<uint32_t>();
        in.getN(e.l.at, 3);
        in.getN(e.l.dir, 3);
        in.getN(e.l.axis, 3);
        in.getN(e.l.color, 3);
        e.l.length = in.get<float>();
        e.l.width = in.get<float>();
        e.l.intensity = in.get<float>();
        e.l.radius = in.get<float>();
        e.l.flags = in.get<uint32_t>();
        e.spot = in.get<uint32_t>();
        l.lights.push_back(e);
    }
    in.getPoints(l.fixtures);
    l.looks = in.getStr();
    l.reason = in.getStr();
}
void decode(In& in, CorpusPlace& p) {
    p.mesh = in.get<uint32_t>();
    p.drawn = in.get<uint32_t>();
    p.tex = in.get<uint32_t>();
    p.object = in.get<uint32_t>();
    p.world = in.get<uint32_t>();
    p.flags = in.get<uint32_t>();
    in.getN(p.m, 16);
    in.getN(p.shear, 6);
}
void decode(In& in, CorpusCam& c) {
    c.t = in.get<double>();
    c.world = in.get<uint32_t>();
    c.flags = in.get<uint32_t>();
    in.getN(c.pos, 3);
    in.getN(c.forward, 3);
    c.location = in.get<double>();
}

const wchar_t* const kFileNames[2] = {L"parts.bllc", L"textures.bllc"};
constexpr uint32_t kFileMagic = 0x434C4C42u;  // "BLLC", the first word of each file's head
// What waits in memory before the writer's thread is woken to write it (CorpusWriter::put, run)
constexpr uint32_t kWakeBytes = 256u << 10;

}  // namespace

const char* className(uint8_t c) {
    switch (c) {
    case CLASS_LOOKED: return "looked at";
    case CLASS_UNTAGGED: return "untagged";
    case CLASS_RULE: return "rule";
    case CLASS_SIGNAL: return "signal";
    case CLASS_TRAIN_CAR: return "train car";
    }
    return "?";
}

void encode(std::vector<uint8_t>& b, const CorpusRun& r) {
    putStr(b, r.scenario);
    putStr(b, r.map);
    put(b, r.time);
    put(b, r.flags);
    put(b, r.load);
}
void encodeMesh(std::vector<uint8_t>& b, uint32_t id, const LightInput& in, const MeshData& md, uint32_t normals) {
    b.reserve(b.size() + 96 + in.file.size() * 3 + (md.pos.size() + md.uv.size() + md.idx.size()) * 4);
    put(b, id);
    put(b, in.vb);
    putStr(b, toUtf8(in.file));
    put(b, in.stride);
    put(b, (int32_t)in.posOff);
    put(b, (uint8_t)(in.hasMaterial ? 1 : 0));
    put(b, (uint8_t)(in.vertexColors ? 1 : 0));
    put(b, (int8_t)in.lit);
    put(b, (uint8_t)0);
    putN(b, in.diffuse, 4);
    putN(b, in.emissive, 3);
    put(b, normals);
    putArray(b, md.pos);
    putArray(b, md.uv);
    putArray(b, md.idx);
}
void encode(std::vector<uint8_t>& b, const CorpusMesh& m) { encodeMesh(b, m.id, m.in, m.md, m.normals); }
void encodeTex(std::vector<uint8_t>& b, uint32_t id, uint32_t version, uint32_t alphaClass, bool ok, const TexLooks& looks, const TexPicture& pic) {
    b.reserve(b.size() + 96 + pic.file.size() + (looks.grid.size() + pic.gridFull.size()) * sizeof(TexCell) + looks.spots.size() * sizeof(TexSpot) + pic.rgba.size());
    put(b, id);
    put(b, version);
    putStr(b, pic.file);
    put(b, pic.w);
    put(b, pic.h);
    put(b, alphaClass);
    put(b, (uint8_t)(ok ? 1 : 0));
    put(b, (uint8_t)(looks.looksDropped ? 1 : 0));
    put(b, looks.gw);
    put(b, looks.gh);
    put(b, pic.fullGw);
    put(b, pic.fullGh);
    putArray(b, looks.grid);
    putArray(b, pic.gridFull);
    putArray(b, looks.spots);
    put(b, pic.rw);
    put(b, pic.rh);
    putArray(b, pic.rgba);
}
void encode(std::vector<uint8_t>& b, const CorpusTex& t) { encodeTex(b, t.id, t.version, t.alphaClass, t.ok, t.looks, t.pic); }
void encode(std::vector<uint8_t>& b, const CorpusLook& l) {
    put(b, l.mesh);
    put(b, l.tex);
    put(b, l.texVersion);
    put(b, l.cls);
    put(b, l.ruleBits);
    put(b, l.hint);
    put(b, l.textured);
    put(b, l.texState);
    put(b, l.facts.known);
    put(b, l.facts.blendEnable);
    put(b, l.facts.srcBlend);
    put(b, l.facts.dstBlend);
    put(b, l.facts.alphaTest);
    put(b, l.facts.zWrite);
    put(b, l.facts.cull);
    put(b, l.texAlphaClass);
    putPoints(b, l.vbLamps);
    put(b, l.path);
    put(b, l.looksLamp);
    put(b, (uint16_t)0);
    put(b, l.lamps);
    put(b, l.painted);
    put(b, l.spots);
    put(b, (uint32_t)l.lights.size());
    for (const CorpusLight& e : l.lights) {
        put(b, e.kind);
        putN(b, e.l.at, 3);
        putN(b, e.l.dir, 3);
        putN(b, e.l.axis, 3);
        putN(b, e.l.color, 3);
        put(b, e.l.length);
        put(b, e.l.width);
        put(b, e.l.intensity);
        put(b, e.l.radius);
        put(b, e.l.flags);
        put(b, e.spot);
    }
    putPoints(b, l.fixtures);
    putStr(b, l.looks);
    putStr(b, l.reason);
}
void encode(std::vector<uint8_t>& b, const CorpusPlace& p) {
    put(b, p.mesh);
    put(b, p.drawn);
    put(b, p.tex);
    put(b, p.object);
    put(b, p.world);
    put(b, p.flags);
    putN(b, p.m, 16);
    putN(b, p.shear, 6);
}
void encode(std::vector<uint8_t>& b, const CorpusCam& c) {
    put(b, c.t);
    put(b, c.world);
    put(b, c.flags);
    putN(b, c.pos, 3);
    putN(b, c.forward, 3);
    put(b, c.location);
}

void setDecision(CorpusLook& l, const Looked& lk) {
    const PartAudit& a = lk.audit;
    l.path = (uint8_t)a.path;
    l.texState = (uint8_t)a.texState;
    l.looksLamp = a.looksLamp ? 1 : 0;
    l.lamps = a.lamps;
    l.painted = a.painted;
    l.spots = (uint32_t)a.spots;
    l.lights.clear();
    for (size_t k = 0; k < lk.found.size(); ++k) {
        CorpusLight e;
        e.l = lk.found[k];
        e.kind = (e.l.flags & blf::LIGHT_PAINTED) ? 2 : 1;
        if (e.kind == 2 && k < a.spotOf.size()) e.spot = a.spotOf[k];
        l.lights.push_back(e);
    }
    l.fixtures = lk.fixtures;
    l.looks = a.looks;
    l.reason = reasonText(lk);
}

// ---- the writer

bool CorpusWriter::open(const std::wstring& folder, std::string* err) {
    close();
    // the folder and those above it (one that is there already is not an error)
    for (size_t i = 0; i <= folder.size(); ++i) {
        if (i < folder.size() && folder[i] != L'\\' && folder[i] != L'/') continue;
        if (i == 0 || folder[i - 1] == L':' || folder[i - 1] == L'\\' || folder[i - 1] == L'/') continue;
        _wmkdir(folder.substr(0, i).c_str());
    }
    for (int k = 0; k < 2; ++k) {
        const std::wstring path = folder + L"\\" + kFileNames[k];
        f_[k] = _wfopen(path.c_str(), L"wb");
        if (!f_[k]) {
            if (err) *err = "cannot write " + toUtf8(path);
            if (k) fclose(f_[0]), f_[0] = nullptr;
            return false;
        }
        const uint32_t head[4] = {kFileMagic, kCorpusVersion, (uint32_t)k + 1, 0};
        fwrite(head, 1, sizeof head, f_[k]);
    }
    quit_ = failed_ = false;
    bytes_ = 0;
    on_ = true;
    th_ = std::thread([this] { run(); });
    return true;
}

void CorpusWriter::close() {
    if (!on_) return;
    {
        std::lock_guard<std::mutex> lk(mx_);
        quit_ = true;
    }
    cv_.notify_all();
    if (th_.joinable()) th_.join();
    for (FILE*& f : f_) {
        if (f) fclose(f);
        f = nullptr;
    }
    on_ = false;
}

void CorpusWriter::put(uint32_t file, uint32_t type, const std::vector<uint8_t>& payload) {
    if (!on_ || file < 1 || file > 2) return;
    const uint32_t head[2] = {type, (uint32_t)payload.size()};
    bool wake;
    {
        std::lock_guard<std::mutex> lk(mx_);
        std::vector<uint8_t>& b = buf_[file - 1];
        b.insert(b.end(), (const uint8_t*)head, (const uint8_t*)head + sizeof head);
        b.insert(b.end(), payload.begin(), payload.end());
        bytes_ += sizeof head + payload.size();
        const uint64_t waiting = buf_[0].size() + buf_[1].size();
        wake = waiting >= kWakeBytes;
    }
    if (wake) cv_.notify_one();
}

void CorpusWriter::run() {
    std::vector<uint8_t> out[2];
    for (;;) {
        bool quit;
        {
            std::unique_lock<std::mutex> lk(mx_);
            cv_.wait_for(lk, std::chrono::milliseconds(500), [&] { return quit_ || buf_[0].size() + buf_[1].size() >= kWakeBytes; });
            quit = quit_;
            out[0].swap(buf_[0]);
            out[1].swap(buf_[1]);
        }
        for (int k = 0; k < 2; ++k) {
            if (out[k].empty()) continue;
            if (!failed_ && fwrite(out[k].data(), 1, out[k].size(), f_[k]) != out[k].size()) failed_ = true;  // (the disk is full: nothing more is written)
            fflush(f_[k]);
            out[k].clear();
        }
        if (quit) return;
    }
}

// ---- the reader

bool Corpus::read(const std::wstring& folder, std::string& err) {
    for (int k = 0; k < 2; ++k) {
        const std::wstring path = folder + L"\\" + kFileNames[k];
        FILE* f = _wfopen(path.c_str(), L"rb");
        if (!f) {
            err = "cannot read " + toUtf8(path);
            return false;
        }
        uint32_t head[4] = {};
        if (fread(head, 1, sizeof head, f) != sizeof head || head[0] != kFileMagic || head[1] != kCorpusVersion || head[2] != (uint32_t)k + 1) {
            fclose(f);
            err = toUtf8(path) + " is not a lamp corpus file of version " + std::to_string(kCorpusVersion);
            return false;
        }
        std::vector<uint8_t> b;
        for (;;) {
            uint32_t rh[2];
            const size_t got = fread(rh, 1, sizeof rh, f);
            if (got == 0) break;
            b.resize(rh[1]);
            if (got != sizeof rh || (rh[1] && fread(b.data(), 1, rh[1], f) != rh[1])) {
                ++cutShort;  // BVE ended while it was written
                break;
            }
            In in{b.data(), b.size()};
            switch (rh[0]) {
            case REC_RUN:
                decode(in, run);
                hasRun = in.ok;
                break;
            case REC_MESH: {
                CorpusMesh m;
                decode(in, m);
                if (in.ok) meshes[m.id] = std::move(m);
                break;
            }
            case REC_TEX: {
                CorpusTex t;
                decode(in, t);
                if (!in.ok) break;
                const uint64_t key = ((uint64_t)t.id << 32) | t.version;
                if (!textures.count(key)) textureOrder.push_back(key);
                textures[key] = std::move(t);
                break;
            }
            case REC_LOOK: {
                CorpusLook l;
                decode(in, l);
                if (in.ok) looks.push_back(std::move(l));
                break;
            }
            case REC_PLACE: {
                CorpusPlace p;
                decode(in, p);
                if (in.ok) places.push_back(p);
                break;
            }
            case REC_CAM: {
                CorpusCam c;
                decode(in, c);
                if (in.ok) cams.push_back(c);
                break;
            }
            default: ++unknown;
            }
            if (!in.ok) ++cutShort;  // (a record shorter than its fields: counted with the cut ones)
        }
        fclose(f);
    }
    return true;
}

bool replay(const Corpus& c, const CorpusLook& l, Log& lg, Looked& out) {
    const auto mi = c.meshes.find(l.mesh);
    if (mi == c.meshes.end()) return false;
    const CorpusMesh& m = mi->second;
    LightInput in = m.in;
    in.textured = l.textured != 0;
    in.tex = l.tex;
    static const TexLooks none;
    const CorpusTex* t = c.texture(l.tex, l.texVersion);
    if (l.texState == 2 && !t) return false;
    const TexLooks* ts = t ? &t->looks : l.texState ? &none : nullptr;
    const bool ready = t && t->ok;
    if (!t) in.texName.clear();
    else in.texName = t->pic.file;
    look(m.md, partBox(m.md), in, l.hint != 0, ts, ready, &l.vbLamps, true, lg, out);
    return true;
}

}  // namespace lamps
}  // namespace bl
