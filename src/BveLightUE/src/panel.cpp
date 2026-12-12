#include "common.h"
#include "panel.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <map>

namespace bl {
namespace {

std::wstring trimmed(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring lowered(std::wstring s) {
    for (wchar_t& c : s) c = (wchar_t)towlower(c);
    return s;
}

bool isWord(wchar_t c) { return iswalnum(c) || c == L'_'; }
bool isHex(wchar_t c) { return iswxdigit(c) && c < 128; }

// the comment markers at the start of a line: their length (0: none)
size_t commentMarks(const std::wstring& s) {
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] == L';' || s[i] == L'#') ++i;
        else if (s.compare(i, 2, L"//") == 0) i += 2;
        else break;
    }
    return i;
}

// "[Name]" at s[i]: the name; empty when there is none
std::wstring sectionAt(const std::wstring& s, size_t i) {
    if (i >= s.size() || s[i] != L'[') return std::wstring();
    size_t j = i + 1;
    while (j < s.size() && isWord(s[j])) ++j;
    if (j == i + 1 || j >= s.size() || s[j] != L']') return std::wstring();
    return s.substr(i + 1, j - i - 1);
}

// "Key = value" at s[i]: key (lower case) and value; false when it is not one
bool keyValueAt(const std::wstring& s, size_t i, std::wstring* key, std::wstring* value) {
    while (i < s.size() && iswspace(s[i])) ++i;
    size_t j = i;
    while (j < s.size() && isWord(s[j])) ++j;
    if (j == i) return false;
    size_t k = j;
    while (k < s.size() && iswspace(s[k])) ++k;
    if (k >= s.size() || s[k] != L'=') return false;
    *key = lowered(s.substr(i, j - i));
    *value = trimmed(s.substr(k + 1));
    return true;
}

// A finite number at the start of v. (A needle's numbers go nowhere in the DLL now that BVE moves the needle
// itself; test/panelscan.cpp writes them out as JSON numbers, which "inf" and "nan" are not.)
// Only a prefix need be a number: "12abc" gives 12. parsePanelPair's `whole` wants the whole text to be the
// number; the two differ on purpose and are not to be merged.
bool number(const std::wstring& v, double* out) {
    const wchar_t* p = v.c_str();
    wchar_t* end = nullptr;
    const double d = wcstod(p, &end);
    if (end == p || !std::isfinite(d)) return false;  // ("inf", "nan", 1e999: no number a needle can have)
    *out = d;
    return true;
}

std::wstring fileName(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

const wchar_t* const kImageWords[] = {L"wip", L"\u30ef\u30a4\u30d1", L"\uff9c\uff72\uff8a\uff9f", L"\u7a93\u62ed"};     // wip ワイパ ﾜｲﾊﾟ 窓拭
const wchar_t* const kCommentWords[] = {L"wiper", L"\u30ef\u30a4\u30d1", L"\uff9c\uff72\uff8a\uff9f", L"\u7a93\u62ed"};  // wiper ワイパ ﾜｲﾊﾟ 窓拭

template <size_t N> bool hasWord(const std::wstring& text, const wchar_t* const (&words)[N]) {
    const std::wstring low = lowered(text);
    for (const wchar_t* w : words)
        if (low.find(w) != std::wstring::npos) return true;
    return false;
}

std::string wiperNameOf(const PanelNeedle& n) {
    for (const std::wstring* image : {&n.daytimeImage, &n.nighttimeImage}) {
        const std::wstring name = fileName(*image);
        if (hasWord(name, kImageWords)) return "image " + narrow(name);
    }
    if (hasWord(n.comment, kCommentWords)) {
        std::wstring c = n.comment;
        if (c.size() > 40) c = c.substr(0, 40) + L"...";
        return "comment \"" + narrow(c) + "\"";
    }
    return std::string();
}

}  // namespace

void splitComment(const std::wstring& line, std::wstring* code, std::wstring* comment) {
    size_t at = std::wstring::npos, len = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        const wchar_t c = line[i];
        if (c == L';') len = 1;
        else if (c == L'/' && i + 1 < line.size() && line[i + 1] == L'/') len = 2;
        else if (c == L'#') {
            // a colour: '#' and six hex digits, not followed by a letter, digit or '_'
            bool colour = i + 7 <= line.size();
            for (size_t k = 1; colour && k <= 6; ++k) colour = isHex(line[i + k]);
            if (colour && i + 7 < line.size() && isWord(line[i + 7])) colour = false;
            if (colour) continue;
            len = 1;
        } else {
            continue;
        }
        at = i;
        break;
    }
    if (at == std::wstring::npos) {
        *code = trimmed(line);
        comment->clear();
    } else {
        *code = trimmed(line.substr(0, at));
        *comment = trimmed(line.substr(at + len));
    }
}

namespace {

// one section as read: its type, header line, keys (the last of a key counts, as in BVE) and comments
struct Section {
    std::wstring type;
    int line = 0;
    std::map<std::wstring, std::wstring> keys;
    std::vector<std::wstring> comments;
};

// every section of a panel file's text, in the file's order (the rules: panel.h)
std::vector<Section> readSections(const std::wstring& text) {
    std::vector<Section> sections;
    int active = -1;               // the section that keys belong to (-1: none yet)
    bool commented = false;        // the last header was a commented-out one: its commented keys are its own
    std::vector<std::wstring> pending;  // comment lines since the last line with text: of the next section, or of this one when a key follows
    int lineNo = 0;
    size_t a = 0;
    while (a <= text.size()) {
        size_t b = text.find_first_of(L"\r\n", a);
        if (b == std::wstring::npos) b = text.size();
        const std::wstring st = trimmed(text.substr(a, b - a));
        // (a CR LF pair is one line)
        a = b + (b + 1 < text.size() && text[b] == L'\r' && text[b + 1] == L'\n' ? 2 : 1);
        ++lineNo;
        if (st.empty()) continue;
        const size_t marks = commentMarks(st);
        if (marks > 0) {
            size_t i = marks;
            while (i < st.size() && iswspace(st[i])) ++i;
            if (!sectionAt(st, i).empty()) {
                // a section written as a comment: not a section; what was pending goes with it
                commented = true;
                pending.clear();
                continue;
            }
            std::wstring key, value;
            if (commented && keyValueAt(st, marks, &key, &value)) continue;  // a key of the commented-out section
        }
        std::wstring code, comment;
        splitComment(st, &code, &comment);
        const std::wstring name = sectionAt(code, 0);
        if (!name.empty()) {
            Section s;
            s.type = lowered(name);
            s.line = lineNo;
            s.comments = pending;
            if (!comment.empty()) s.comments.push_back(comment);
            pending.clear();
            sections.push_back(std::move(s));
            active = (int)sections.size() - 1;
            commented = false;
            continue;
        }
        if (code.empty()) {
            if (!comment.empty()) pending.push_back(comment);
            continue;
        }
        // a line of the active section (in BVE also after a commented-out header: that is a comment)
        if (active < 0) {
            pending.clear();
            continue;
        }
        Section& s = sections[active];
        std::wstring key, value;
        if (keyValueAt(code, 0, &key, &value)) s.keys[key] = value;
        if (!comment.empty()) s.comments.push_back(comment);
        s.comments.insert(s.comments.end(), pending.begin(), pending.end());
        pending.clear();
    }
    return sections;
}

}  // namespace

PanelThis parsePanelThis(const std::wstring& text) {
    PanelThis t;
    for (const Section& s : readSections(text)) {
        if (s.type != L"this") continue;
        // (of several, the last counts, as of a key)
        t = PanelThis{};
        t.found = true;
        auto num = [&](const wchar_t* key, double* v) { return s.keys.count(key) && number(s.keys.at(key), v); };
        t.placed = num(L"resolution", &t.resolution) && t.resolution > 0 && s.keys.count(L"center") &&
                   parsePanelPair(s.keys.at(L"center"), &t.center[0], &t.center[1]);
        t.ranged[0] = num(L"left", &t.left) && num(L"right", &t.right) && t.right > t.left;
        t.ranged[1] = num(L"top", &t.top) && num(L"bottom", &t.bottom) && t.bottom > t.top;
    }
    return t;
}

bool parsePanelPair(const std::wstring& text, double* x, double* y) {
    const size_t comma = text.find(L',');
    if (comma == std::wstring::npos) return false;
    const std::wstring a = trimmed(text.substr(0, comma)), b = trimmed(text.substr(comma + 1));
    // (each half wholly a number: "12, 34abc" is not a place. Unlike number() above, which takes a number at the
    // start of the text and ignores the rest; the two differ on purpose and are not to be merged.)
    auto whole = [](const std::wstring& s, double* v) {
        if (s.empty()) return false;
        wchar_t* end = nullptr;
        const double d = wcstod(s.c_str(), &end);
        if (end != s.c_str() + s.size() || !std::isfinite(d)) return false;
        *v = d;
        return true;
    };
    return whole(a, x) && whole(b, y);
}

PanelPlaceImages panelPlaceImages(const PanelThis& t, const std::vector<PanelSection>& sections, std::wstring (*path)(const void* ctx, const std::wstring& written),
                                  const void* ctx) {
    PanelPlaceImages out;
    if (!t.placed) return out;
    std::map<std::wstring, int> owners;  // the sections each image file belongs to
    for (const PanelSection& sec : sections) {
        const std::wstring day = path(ctx, sec.daytimeImage), night = path(ctx, sec.nighttimeImage);
        if (!day.empty()) ++owners[day];
        if (!night.empty() && night != day) ++owners[night];
    }
    for (const PanelSection& sec : sections) {
        const bool lamp = sec.type == L"pilotlamp" || sec.type == L"digitalnumber", base = sec.type == L"this";
        if (!lamp && !base) continue;
        double x = 0, y = 0;
        if (lamp && !parsePanelPair(sec.location, &x, &y)) {
            ++out.unplaced;
            continue;
        }
        const std::wstring day = path(ctx, sec.daytimeImage);
        for (const std::wstring* w : {&sec.daytimeImage, &sec.nighttimeImage}) {
            const std::wstring file = w == &sec.daytimeImage ? day : path(ctx, *w);
            if (file.empty() || (w == &sec.nighttimeImage && file == day)) continue;
            if (owners[file] != 1) {
                ++out.shared;
                continue;
            }
            out.images.push_back({file, *w, sec.type, sec.line, x, y});
        }
    }
    return out;
}

std::vector<PanelSection> parsePanelSections(const std::wstring& text) {
    std::vector<PanelSection> out;
    for (const Section& s : readSections(text)) {
        auto get = [&](const wchar_t* key) { return s.keys.count(key) ? s.keys.at(key) : std::wstring(); };
        out.push_back({s.type, s.line, get(L"daytimeimage"), get(L"nighttimeimage"), get(L"location")});
    }
    return out;
}

std::vector<PanelNeedle> parsePanelNeedles(const std::wstring& text) {
    const std::vector<Section> sections = readSections(text);
    std::vector<PanelNeedle> out;
    for (const Section& s : sections) {
        if (s.type != L"needle") continue;
        const auto subject = s.keys.find(L"subject");
        if (subject == s.keys.end()) continue;
        const std::wstring subj = lowered(subject->second);
        if (subj.size() < 4 || subj.size() > 6 || subj.compare(0, 3, L"ats") != 0) continue;
        if (!std::all_of(subj.begin() + 3, subj.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) continue;
        const int index = _wtoi(subj.c_str() + 3);
        if (index > 255) continue;
        PanelNeedle n;
        n.index = index;
        n.line = s.line;
        auto get = [&](const wchar_t* key, double* v, bool* has) {
            const auto it = s.keys.find(key);
            *has = it != s.keys.end() && number(it->second, v);
        };
        get(L"minimum", &n.minimum, &n.hasMinimum);
        get(L"maximum", &n.maximum, &n.hasMaximum);
        get(L"naturalfreq", &n.naturalFreq, &n.hasNaturalFreq);
        get(L"dampingratio", &n.dampingRatio, &n.hasDampingRatio);
        if (s.keys.count(L"daytimeimage")) n.daytimeImage = s.keys.at(L"daytimeimage");
        if (s.keys.count(L"nighttimeimage")) n.nighttimeImage = s.keys.at(L"nighttimeimage");
        for (const std::wstring& c : s.comments) {
            if (c.empty()) continue;
            if (!n.comment.empty()) n.comment += L" | ";
            n.comment += c;
        }
        n.named = wiperNameOf(n);
        out.push_back(std::move(n));
    }
    return out;
}

WiperChoice chooseWiperIndex(const std::vector<PanelNeedle>& needles, const std::vector<int>& hinted) {
    WiperChoice c;
    std::map<int, int> count;   // wiper index -> its needles
    std::map<int, std::string> nameOf;  // ... and the first named needle's reason
    for (const PanelNeedle& n : needles)
        if (!n.named.empty() && !nameOf.count(n.index)) nameOf[n.index] = n.named;
    for (const PanelNeedle& n : needles)
        if (nameOf.count(n.index)) ++count[n.index];
    if (count.empty()) return c;
    auto isHinted = [&](int i) { return std::find(hinted.begin(), hinted.end(), i) != hinted.end(); };
    for (const auto& e : count) c.candidates.push_back(e.first);
    // the best: hinted first, then the most needles, then the lowest (the map is in ascending order)
    int best = -1;
    for (const auto& e : count) {
        const int i = e.first;
        if (best < 0 || (isHinted(i) && !isHinted(best)) || (isHinted(i) == isHinted(best) && e.second > count[best])) best = i;
    }
    c.index = best;
    c.why = std::string("named needle (") + nameOf[best] + ")";
    if (count.size() > 1) {
        std::string all;
        for (const auto& e : count) {
            char buf[96];
            snprintf(buf, sizeof buf, "%sats%d (%d needle%s%s)", all.empty() ? "" : ", ", e.first, e.second, e.second == 1 ? "" : "s",
                     isHinted(e.first) ? ", named by a known plug-in" : "");
            all += buf;
        }
        c.why += "; wiper indices " + all + ", chosen by: named by a known plug-in, then most needles, then lowest";
    }
    return c;
}

}  // namespace bl
