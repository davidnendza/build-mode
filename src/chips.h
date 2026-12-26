// Microcontrollers as parts: width x length cells, one high. Each size has a PartDef of its own, made once when the DLL
// loads and never changed, so any thread may read them. They aren't in kParts (in_table is false: no paint, no settings).
// Pure C++, tools/fuzz/test_chips.cpp runs it.
#pragma once
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include "chip_check.h"
#include "parts_table.h"

namespace chips {
constexpr int kSide = chip::kMaxSide;
constexpr uint16_t kCode = 0xfe00; // over the network: kCode | (w-1) << 4 | (l-1)
struct Shape {
    std::vector<int8_t> vox;
    std::vector<uint8_t> faces, full, aim;
    std::vector<parts::Surface> surf;
    int16_t edge[12][6];
};
struct Table {
    parts::PartDef def[kSide * kSide];
    std::unique_ptr<Shape[]> shape{new Shape[kSide * kSide]};
    Table() {
        for (int w = 1; w <= kSide; ++w)
            for (int l = 1; l <= kSide; ++l) make(w, l);
    }
    void make(int w, int l) {
        Shape& s = shape[size_t((w - 1) * kSide + l - 1)];
        parts::PartDef& d = def[(w - 1) * kSide + l - 1];
        auto at = [&](int x, int z) { return uint16_t(x * l + z); };
        for (int x = 0; x < w; ++x)
            for (int z = 0; z < l; ++z) {
                s.vox.insert(s.vox.end(), {int8_t(x), int8_t(0), int8_t(z)});
                s.faces.push_back(uint8_t((x == w - 1 ? 1 : 0) | (x == 0 ? 2 : 0) | 4 | 8 | (z == l - 1 ? 16 : 0) | (z == 0 ? 32 : 0)));
                s.full.push_back(8), s.aim.push_back(1);
                s.surf.push_back({at(x, z), 3, 1, 0}), s.surf.push_back({at(x, z), 2, 0, 0});
            }
        for (int x = 0; x < w; ++x) s.surf.push_back({at(x, 0), 5, 0, 0}), s.surf.push_back({at(x, l - 1), 4, 0, 0});
        for (int z = 0; z < l; ++z) s.surf.push_back({at(0, z), 1, 0, 0}), s.surf.push_back({at(w - 1, z), 0, 0, 0});
        const int lo[3] = {-16, -16, -16}, hi[3] = {32 * w - 16, 12, 32 * l - 16};
        int n = 0;
        for (int k = 0; k < 3; ++k) // the edges along axis k
            for (int c = 0; c < 4; ++c) {
                const int a = (k + 1) % 3, b = (k + 2) % 3;
                int16_t* e = s.edge[n++];
                e[k] = int16_t(lo[k]), e[3 + k] = int16_t(hi[k]);
                e[a] = e[3 + a] = int16_t(c & 1 ? hi[a] : lo[a]), e[b] = e[3 + b] = int16_t(c & 2 ? hi[b] : lo[b]);
            }
        d.stem = d.xml_d = "microprocessor", d.name = "Microcontroller";
        d.cat = 5, d.dlc = 0, d.mass = float(w * l);
        d.sc = d.nsurf = uint16_t(s.surf.size());
        d.nvox = d.nvox_parent = uint16_t(w * l);
        for (int k = 0; k < 3; ++k) d.min[k] = 0, d.max[k] = int8_t(k == 0 ? w - 1 : k == 2 ? l - 1 : 0);
        d.vox = reinterpret_cast<const int8_t(*)[3]>(s.vox.data());
        d.face_mask = d.mate_mask = s.faces.data(), d.full_mask = s.full.data(), d.aim = s.aim.data();
        d.surf = s.surf.data();
        d.attrs = d.children = d.child_attrs = d.child_children = "";
        d.nedge = 12, d.edge = s.edge;
        d.child = nullptr, d.child_sc = 0;
        for (int8_t& v : d.child_at) v = 0;
    }
};
inline const Table kTable;
inline const parts::PartDef* def(int w, int l) { return w >= 1 && w <= kSide && l >= 1 && l <= kSide ? &kTable.def[(w - 1) * kSide + l - 1] : nullptr; }
inline bool is_chip(const parts::PartDef* d) { return d >= kTable.def && d < kTable.def + kSide * kSide; }
inline uint16_t code(const parts::PartDef* d) { return uint16_t(kCode | (d - kTable.def)); }
inline const parts::PartDef* from_code(uint16_t c) { return (c & 0xff00) == kCode ? &kTable.def[c & 0xff] : nullptr; }

// A library file (data/microprocessors) as the definition a vehicle holds: another name for the root, without the saved
// states, everything else as it was. false: not a chip the game could use.
inline bool from_library(std::string_view file, std::string& out, chip::Info& info, const char*& why) {
    out.clear();
    if (file.substr(0, 3) == "\xef\xbb\xbf") file.remove_prefix(3);
    size_t p = file.substr(0, 5) == "<?xml" ? file.find("?>") : 0;
    if (p == std::string_view::npos) { why = "its first line is broken"; return false; }
    p = file.find('<', p);
    constexpr std::string_view kRoot = "<microprocessor";
    if (p == std::string_view::npos || file.substr(p, kRoot.size()) != kRoot || p + kRoot.size() >= file.size() || !strchr(" \t\r\n/>", file[p + kRoot.size()])) { why = "it isn't a microcontroller"; return false; }
    out = "<microprocessor_definition";
    // The start tag without transform_index (a mirrored one of a vehicle; the part's own mirror counts).
    const size_t open = tag_close(file, p);
    if (open == std::string_view::npos) { why = "it is broken"; return false; }
    std::string_view tag = file.substr(p + kRoot.size(), open - p - kRoot.size());
    if (const size_t t = tag.find(" transform_index=\""); t != std::string_view::npos) {
        const size_t e = tag.find('"', t + 18);
        std::string_view v;
        bool dbl;
        if (e != std::string_view::npos && chip::attr_any(file.substr(p, open - p), "transform_index", v, dbl) && v.data() == tag.data() + t + 18) out += tag.substr(0, t), tag.remove_prefix(e + 1);
    }
    out += tag;
    if (tag.size() > 1 && tag[tag.size() - 2] == '/') return chip::check(out, info, why);
    // Its elements, copied but for the states. depth 1: inside the root.
    int depth = 1;
    for (size_t at = open; depth > 0;) {
        const size_t lt = file.find('<', at);
        const size_t e = lt == std::string_view::npos ? lt : tag_close(file, lt);
        if (e == std::string_view::npos) { why = "it is broken"; return false; }
        const std::string_view t = file.substr(lt, e - lt);
        if (t.size() > 1 && t[1] == '/') {
            --depth;
            if (!depth) { out += file.substr(at, lt - at), out += "</microprocessor_definition>"; break; }
            out += file.substr(at, e - at), at = e;
            continue;
        }
        const std::string_view name = t.substr(1, t.find_first_of(" \t\r\n/>", 1) - 1);
        const bool empty = t[t.size() - 2] == '/';
        if (name == "component_states" || name == "component_bridge_states" || name == "group_states") {
            out += file.substr(at, lt - at);
            size_t end = e;
            for (int d = empty ? 0 : 1; d > 0;) {
                const size_t l2 = file.find('<', end), e2 = l2 == std::string_view::npos ? l2 : tag_close(file, l2);
                if (e2 == std::string_view::npos) { why = "it is broken"; return false; }
                if (file[l2 + 1] == '/') --d;
                else if (file[e2 - 2] != '/') ++d;
                end = e2;
            }
            at = end;
            continue;
        }
        if (!empty) ++depth;
        out += file.substr(at, e - at), at = e;
    }
    return chip::check(out, info, why);
}
// The part as a vehicle file holds it.
inline std::string comp_text(std::string_view definition, const chip::Info& in, const int R[9], uint8_t t, int x, int y, int z) {
    char b[200];
    std::string s = "<c d=\"microprocessor\"";
    if (t) snprintf(b, sizeof b, " t=\"%d\"", t), s += b;
    snprintf(b, sizeof b, "><o r=\"%d,%d,%d,%d,%d,%d,%d,%d,%d\" sc=\"%u\">", R[0], R[1], R[2], R[3], R[4], R[5], R[6], R[7], R[8], unsigned(def(in.w, in.l)->sc));
    s += b;
    constexpr std::string_view kDef = "<microprocessor_definition";
    if (t && definition.substr(0, kDef.size()) == kDef) { // it names the part's mirror too (from_library took an old one out)
        snprintf(b, sizeof b, " transform_index=\"%d\"", t), s += kDef, s += b;
        definition.remove_prefix(kDef.size());
    }
    s += definition;
    s += "<vp";
    if (x) snprintf(b, sizeof b, " x=\"%d\"", x), s += b;
    if (y) snprintf(b, sizeof b, " y=\"%d\"", y), s += b;
    if (z) snprintf(b, sizeof b, " z=\"%d\"", z), s += b;
    s += "/><logic_slots>";
    for (size_t i = 0; i < in.pins.size(); ++i) s += "<slot/>";
    return s + "</logic_slots></o></c>";
}
} // namespace chips
