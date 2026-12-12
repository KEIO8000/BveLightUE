// The lamp corpus of the link ([Test] LampDump): what the lamp detection was given and what it decided, written
// to files for test/lampreplay.cpp (lampcorpus.h, docs/LAMP_REDESIGN.md 4.7).
#include "uelink.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <cwchar>

namespace bl {

// ---- the lamp corpus ([Test] LampDump; lampcorpus.h) ------------------------------------------
// Everything below only copies what the detection was given and what it answered into records; the
// records go to the disk on the writer's own thread (lamps::CorpusWriter). Nothing the detection or
// the link reads is changed here.

// A scenario was loaded (ensureScenario): its folder, <LampDump>\<scenario file name>_<yyyymmdd-hhmmss>.
void UeLink::dumpOpen() {
    dump_.out.close();
    dump_.meshes.clear();
    dump_.textures.clear();
    dump_.placeCount.clear();
    dump_.places.clear();
    dump_.objSeen.clear();
    dump_.camAt = 0;
    dump_.looks = 0;
    // the name: the scenario's file without folder and ending (the map's when the scenario is not known)
    std::wstring name = !scn_.scenarioPath.empty() ? scn_.scenarioPath : scn_.mapPath;
    const size_t slash = name.find_last_of(L"\\/");
    if (slash != std::wstring::npos) name.erase(0, slash + 1);
    const size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) name.erase(dot);
    for (wchar_t& ch : name)
        if (ch < 32 || wcschr(L"<>:\"/\\|?*", ch)) ch = L'_';
    if (name.empty()) name = L"scenario";
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t when[32];
    swprintf(when, 32, L"_%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const std::wstring folder = dump_.root + L"\\" + name + when;
    std::string err;
    if (!dump_.out.open(folder, &err)) {
        log("lamp corpus: not written - %s", err.c_str());
        return;
    }
    log("lamp corpus: %s", narrow(folder).c_str());
    lamps::CorpusRun run;
    run.scenario = narrow(scn_.scenarioPath);
    run.map = narrow(scn_.mapPath);
    run.time = (uint64_t)time(nullptr);
    run.flags = lampAudit_ ? 1 : 0;
    run.load = scnSerial_;
    dump_.out.put(lamps::FILE_PARTS, lamps::REC_RUN, run);
}

// The part itself, once per folder: the arrays the detection reads and its material.
void UeLink::dumpMesh(uint32_t id, const MeshData& md, const LightInput& in) {
    if (!dump_.meshes.insert(id).second) return;
    std::vector<uint8_t> b;
    lamps::encodeMesh(b, id, in, md, (uint32_t)md.nrm.size());
    dump_.out.put(lamps::FILE_PARTS, lamps::REC_MESH, b);
    if (dump_.placeCount.size() <= id) dump_.placeCount.resize((size_t)id + 1 + id / 4, 0);
    dump_.placeCount[id] = 1;  // its places are written from now on (dumpPlaces)
}

// One record per (part, texture) the detection was asked about (lookLights), and one per part that a rule,
// the signal list or a train file took out of it (lightsFor). Before it: the part and the texture, if new.
void UeLink::dumpLook(uint32_t id, const MeshData& md, const LightInput& in, bool textured, uint32_t texId, uint8_t cls, uint8_t ruleBits, bool hint,
                      const std::vector<std::array<float, 3>>* vbLamps, const lamps::Looked& lk) {
    dumpMesh(id, md, in);
    lamps::CorpusLook l;
    lamps::setDecision(l, lk);
    l.mesh = id;
    l.tex = texId;
    l.cls = cls;
    l.ruleBits = ruleBits;
    l.hint = hint ? 1 : 0;
    l.textured = textured ? 1 : 0;
    l.facts = dump_.facts;
    if (vbLamps) l.vbLamps = *vbLamps;
    const auto ti = texId ? textures_.find(texId) : textures_.end();
    if (ti != textures_.end()) {
        const TexState& ts = ti->second;
        l.texVersion = ts.version;
        l.texState = ts.ok ? 2 : 1;
        if (ts.ok) l.texAlphaClass = ts.alphaClass;
        if (!ts.pending && dump_.textures.insert(((uint64_t)texId << 32) | ts.version).second) {
            std::vector<uint8_t> b;
            lamps::encodeTex(b, texId, ts.version, ts.alphaClass, ts.ok, ts, ts.pic);
            dump_.out.put(lamps::FILE_TEXTURES, lamps::REC_TEX, b);
        }
    }
    dump_.out.put(lamps::FILE_PARTS, lamps::REC_LOOK, l);
    if (++dump_.looks == 1 || dump_.looks % 2000 == 0) log("lamp corpus: %u looks, %zu parts, %zu textures, %.1f MB", dump_.looks, dump_.meshes.size(), dump_.textures.size(), dump_.out.bytes() / 1048576.0);
}

// finishFrame: where the parts of this frame stand (the first 8 different matrices of each part, each
// object once), and once a second where the camera is. now: of this frame.
void UeLink::dumpPlaces(double now, bool haveMain) {
    if (dump_.world != trackResets) {  // object numbers start over in a new world
        dump_.world = trackResets;
        dump_.objSeen.clear();
    }
    for (size_t i = 0; i < cur_.size() && i < placed_.size(); ++i) {
        const Seen& sn = cur_[i];
        const Placed& pl = placed_[i];
        if ((sn.flags & blf::INST_SKY) || pl.obj == UINT32_MAX) continue;
        const Obj& o = objs_[pl.obj];
        if (pl.obj < dump_.objSeen.size() && dump_.objSeen[pl.obj] == o.id) continue;  // this object is done
        // a deformed copy stands for the part it was made from
        uint32_t part = sn.mesh;
        const VariantOf* vo = nullptr;
        if (lightFlags(sn.mesh) & kLightsCopy) {
            const auto v = variantOf_.find(sn.mesh);
            if (v != variantOf_.end()) vo = &v->second, part = v->second.base;
        }
        if (part >= dump_.placeCount.size() || !dump_.placeCount[part]) continue;  // not a part of the corpus (yet)
        if (dump_.objSeen.size() <= pl.obj) dump_.objSeen.resize((size_t)pl.obj + 1 + pl.obj / 4, 0);
        dump_.objSeen[pl.obj] = o.id;
        uint8_t& n = dump_.placeCount[part];
        if (n > 8) continue;
        std::array<float, 22> key{};
        memcpy(key.data(), o.m, sizeof o.m);
        if (vo) memcpy(key.data() + 16, vo->l, sizeof vo->l);
        else key[16] = key[18] = key[21] = 1.0f;  // (no shear: a = c = f = 1)
        auto& seen = dump_.places[part];
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        seen.push_back(key);
        ++n;
        lamps::CorpusPlace p;
        p.mesh = part;
        p.drawn = sn.mesh;
        p.tex = sn.tex;
        p.object = o.id;
        p.world = trackResets;
        p.flags = (pl.dynamic ? 1u : 0u) | (vo ? 2u : 0u);
        memcpy(p.m, key.data(), sizeof p.m);
        memcpy(p.shear, key.data() + 16, sizeof p.shear);
        dump_.out.put(lamps::FILE_PARTS, lamps::REC_PLACE, p);
    }
    if (haveMain && now - dump_.camAt >= 1.0) {
        dump_.camAt = now;
        lamps::CorpusCam c;
        c.t = now;
        c.world = trackResets;
        c.flags = atsLastValid_ ? 1 : 0;
        for (int a = 0; a < 3; ++a) c.pos[a] = viewInv_[12 + a], c.forward[a] = viewInv_[8 + a];
        c.location = atsLastLoc_;
        dump_.out.put(lamps::FILE_PARTS, lamps::REC_CAM, c);
    }
}

}  // namespace bl
