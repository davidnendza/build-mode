// The parts from component mods, made into the same PartDef as the built-in ones while the game runs (parts_all.h). What a
// part is made of (Shape) comes from the game's own definition (def_read.h) or from the host, which sends it to a player
// whose game doesn't have the part or has another version of it. Only the game thread adds parts; one with the same
// content as before keeps its number, in the next world too. Pure C++.
#pragma once
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>
#include "def_read.h"
#include "outline.h"
#include "parts_ex.h"
#include "props_rules.h"

namespace modpool {
constexpr size_t kMostCells = 8192, kMostSurf = 32768, kMostNodes = 250, kMostEdges = 384;
constexpr int kFar = 120; // cells from the anchor, each way (a coordinate is 8 bits)
constexpr uint64_t kDisplayName = 0x2000, kLinks = 0x100000;
constexpr size_t kMostRaw = 1u << 20; // a packed-up shape, before it is made small

struct Cell { int8_t x, y, z; uint8_t solid; };
struct Surf { uint16_t cell; uint8_t face, shape, rot; };
struct Node { int8_t x, y, z; uint8_t type, out; std::string label; };
struct Shape {
    std::string id, title;            // the name in vehicle files, and for people
    std::string mod, tags, desc;      // (these three aren't part of the fingerprint)
    uint8_t cat = 0, drag = 0;
    bool links = false, named = false; // named: it has the setting Display Name
    float mass = 1;
    uint16_t sc = 0;                  // surfaces, those off its cells too
    int16_t twin = -1;                // the built-in part with the same settings and start values, -1 none
    bool same = false;                // ... and the same cells and surfaces: its outline fits too
    std::vector<Cell> cells;
    std::vector<Surf> surf;
    std::vector<Node> nodes;
};

// ---- a shape as bytes ----
inline void put(std::string& o, uint64_t v, int n) { for (int k = 0; k < n; ++k) o += char(v >> 8 * k); }
inline void put(std::string& o, const std::string& s) { put(o, s.size(), 2), o += s; }
inline std::string body_bytes(const Shape& s) { // what makes it this part
    std::string o;
    put(o, s.id), put(o, s.title);
    uint32_t m;
    memcpy(&m, &s.mass, 4);
    put(o, s.cat, 1), put(o, s.drag, 1), put(o, (s.links ? 1 : 0) | (s.named ? 2 : 0) | (s.same ? 4 : 0), 1), put(o, m, 4), put(o, s.sc, 2), put(o, uint16_t(s.twin), 2);
    put(o, s.cells.size(), 2);
    for (const Cell& c : s.cells) o += char(c.x), o += char(c.y), o += char(c.z), o += char(c.solid);
    put(o, s.surf.size(), 2);
    for (const Surf& f : s.surf) put(o, f.cell, 2), o += char(f.face), o += char(f.shape), o += char(f.rot);
    put(o, s.nodes.size(), 2);
    for (const Node& n : s.nodes) o += char(n.x), o += char(n.y), o += char(n.z), o += char(n.type), o += char(n.out), put(o, n.label);
    return o;
}
inline std::string bytes(const Shape& s) {
    std::string o = body_bytes(s);
    put(o, s.mod), put(o, s.tags), put(o, s.desc);
    return o;
}
inline uint64_t print_of(const Shape& s) { // fingerprint: the same number, the same part
    uint64_t h = 1469598103934665603ull;
    for (const char c : body_bytes(s)) h = (h ^ uint8_t(c)) * 1099511628211ull;
    return h;
}
inline bool clean(const std::string& s) { // fit to be shown
    for (const char c : s)
        if (uint8_t(c) < 0x20 || c == 0x7f) return false;
    return true;
}
// Whether it can be a part at all, wherever it came from. "" or what is wrong.
inline const char* wrong(const Shape& s) {
    if (s.id.empty() || s.id.size() > 80) return "name";
    for (const char c : s.id) // it goes into the vehicle file as it is
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c && strchr("_-.: ()+", c)))) return "name"; // (as strict.h)
    if (s.id.front() == ' ' || s.id.back() == ' ') return "name";
    if (s.id == "microprocessor" || parts::find(s.id)) return "name of one of the game's own";
    if (s.title.empty() || s.title.size() > 200 || s.mod.size() > 400 || s.tags.size() > 2000 || s.desc.size() > 8000 || !clean(s.title) || !clean(s.mod) || !clean(s.tags) || !clean(s.desc)) return "texts";
    if (s.cat >= parts::kCategoryCount || s.drag > 7 || !std::isfinite(s.mass) || s.mass < 0 || s.mass > 1e7f) return "values";
    if (s.twin < -1 || s.twin >= parts::kPartCount || (s.same && s.twin < 0)) return "twin";
    if (s.cells.empty() || s.cells.size() > kMostCells || s.surf.size() > kMostSurf || s.surf.size() > s.sc || s.nodes.size() > kMostNodes) return "size";
    std::vector<std::array<int8_t, 3>> at;
    bool any = false;
    for (const Cell& c : s.cells) {
        if (std::max({std::abs(int(c.x)), std::abs(int(c.y)), std::abs(int(c.z))}) > kFar || c.solid > 1) return "a cell";
        any = any || c.solid, at.push_back({c.x, c.y, c.z});
    }
    if (!any) return "no solid cell";
    std::sort(at.begin(), at.end());
    if (std::adjacent_find(at.begin(), at.end()) != at.end()) return "two cells in one place";
    for (const Surf& f : s.surf)
        if (f.cell >= s.cells.size() || f.face > 5 || f.shape > 66 || f.rot > 3) return "a surface";
    for (const Node& n : s.nodes)
        if (n.type > 8 || n.out > 1 || n.label.size() > 40 || !clean(n.label) || std::max({std::abs(int(n.x)), std::abs(int(n.y)), std::abs(int(n.z))}) > kFar) return "a node";
    if (s.same && (parts::kParts[s.twin].nvox != s.cells.size() || parts::kParts[s.twin].sc != s.sc)) return "twin";
    return "";
}
// The bytes back, whoever sent them. False: broken, or no part.
inline bool from_bytes(std::string_view b, Shape& s) {
    size_t i = 0;
    bool ok = true;
    const auto get = [&](int n) {
        uint64_t v = 0;
        if (!ok || b.size() - i < size_t(n)) { ok = false; return v; }
        for (int k = 0; k < n; ++k) v |= uint64_t(uint8_t(b[i++])) << 8 * k;
        return v;
    };
    const auto text = [&](std::string& o) {
        const size_t n = size_t(get(2));
        if (!ok || b.size() - i < n) { ok = false; return; }
        o.assign(b.substr(i, n)), i += n;
    };
    s = {};
    text(s.id), text(s.title);
    s.cat = uint8_t(get(1)), s.drag = uint8_t(get(1));
    const int f = int(get(1));
    s.links = f & 1, s.named = f & 2, s.same = f & 4;
    const uint32_t m = uint32_t(get(4));
    memcpy(&s.mass, &m, 4);
    s.sc = uint16_t(get(2)), s.twin = int16_t(uint16_t(get(2)));
    size_t n = size_t(get(2));
    if (!ok || f > 7 || n > kMostCells || b.size() - i < n * 4) return false;
    s.cells.resize(n);
    for (Cell& c : s.cells) c = {int8_t(b[i]), int8_t(b[i + 1]), int8_t(b[i + 2]), uint8_t(b[i + 3])}, i += 4;
    n = size_t(get(2));
    if (!ok || n > kMostSurf || b.size() - i < n * 5) return false;
    s.surf.resize(n);
    for (Surf& c : s.surf) {
        c.cell = uint16_t(get(2));
        c.face = uint8_t(get(1)), c.shape = uint8_t(get(1)), c.rot = uint8_t(get(1));
    }
    n = size_t(get(2));
    if (!ok || n > kMostNodes) return false;
    s.nodes.resize(n);
    for (Node& c : s.nodes) {
        c.x = int8_t(get(1)), c.y = int8_t(get(1)), c.z = int8_t(get(1)), c.type = uint8_t(get(1)), c.out = uint8_t(get(1));
        text(c.label);
    }
    text(s.mod), text(s.tags), text(s.desc);
    return ok && i == b.size() && !*wrong(s);
}

// ---- from the game's definition ----
inline std::string shown_text(const std::string& in, size_t most) { // one line, whole letters, no key names in brackets
    std::string s;
    for (size_t i = 0; i < in.size(); ++i) {
        if (in.compare(i, 2, "$[") == 0)
            if (const size_t e = in.find(']', i); e != in.npos) {
                std::string key = in.substr(i + 2, e - i - 2);
                if (key.compare(0, 7, "action_") == 0) key.erase(0, 7);
                static const struct { const char *in, *out; } keys[] = {{"left", "A"}, {"right", "D"}, {"up", "W"}, {"down", "S"}, {"pedal_left", "left arrow"},
                    {"pedal_right", "right arrow"}, {"throttle_up", "up arrow"}, {"throttle_down", "down arrow"}};
                const char* known = nullptr;
                for (const auto& k : keys)
                    if (key == k.in) known = k.out;
                std::replace(key.begin(), key.end(), '_', ' ');
                s += known ? known : key + " key", i = e;
                continue;
            }
        const char c = uint8_t(in[i]) < 0x20 || in[i] == 0x7f ? ' ' : in[i];
        if (c != ' ' || (!s.empty() && s.back() != ' ')) s += c;
    }
    if (s.size() > most) {
        s.resize(most);
        while (!s.empty() && (uint8_t(s.back()) & 0xc0) == 0x80) s.pop_back();
        if (!s.empty() && uint8_t(s.back()) >= 0xc0) s.pop_back();
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}
inline std::vector<std::array<int, 5>> node_places(const defs::Def& d) {
    std::vector<std::array<int, 5>> v;
    for (const defs::Node& n : d.nodes) v.push_back({n.x, n.y, n.z, n.type, n.mode});
    std::sort(v.begin(), v.end());
    return v;
}
// The settings of a built-in part besides Display Name.
inline std::vector<uint16_t> own_settings(int part) {
    std::vector<uint16_t> v;
    for (const uint16_t k : props::of_part(part))
        if (strcmp(props::kDefs[k].name, "custom_name")) v.push_back(k);
    return v;
}
// Which built-in part d takes its settings and start values from: one of the same type. stock[i]: the game's definition
// of kParts[i], nullptr not there. -1: none, or not clear which.
inline int twin_of(const defs::Def& d, const std::vector<const defs::Def*>& stock, bool& same) {
    same = false;
    const auto cells = [](const defs::Def& a, const defs::Def& b) {
        return a.vox.size() == b.vox.size() && std::equal(a.vox.begin(), a.vox.end(), b.vox.begin(), [](const defs::Voxel& x, const defs::Voxel& y) { return x.x == y.x && x.y == y.y && x.z == y.z && !x.flags == !y.flags; });
    };
    const auto faces = [](const defs::Def& a, const defs::Def& b) {
        return a.surf.size() == b.surf.size() && std::equal(a.surf.begin(), a.surf.end(), b.surf.begin(), [](const defs::Surface& x, const defs::Surface& y) {
            return x.x == y.x && x.y == y.y && x.z == y.z && x.face == y.face && x.rot == y.rot && x.shape == y.shape; });
    };
    const auto nodes = node_places(d);
    std::vector<int> best;
    int top = -1;
    for (size_t i = 0; i < stock.size(); ++i) {
        const defs::Def* s = stock[i];
        if (!s || s->type != d.type || !s->child.empty()) continue;
        const bool c = cells(d, *s), f = c && faces(d, *s);
        const int score = 4 * f + 2 * (nodes == node_places(*s)) + c;
        if (score > top) top = score, best.clear();
        if (score == top) best.push_back(int(i));
    }
    if (best.empty()) return -1;
    for (const int i : best)
        if (own_settings(i) != own_settings(best[0])) return -1; // (never a guess)
    same = top >= 4;
    return best[0];
}
// False: no shape for this one (why): it stays a part of one cell, as all mod parts were before 0.30.0.
inline bool from_def(const defs::Def& d, const std::vector<const defs::Def*>& stock, Shape& s, const char*& why) {
    s = {};
    if (!d.child.empty()) return why = "it has a moving half", false;
    if (d.cat < 0 || d.cat >= parts::kCategoryCount) return why = "drawer", false;
    s.id = d.id, s.title = shown_text(d.title, 80), s.mod = shown_text(d.mod, 100), s.tags = shown_text(d.tags, 400);
    if (s.title.empty()) s.title = d.id.substr(0, 40);
    s.desc = shown_text(d.brief, 1500);
    if (const std::string more = shown_text(d.desc, 1500); !more.empty() && more != s.desc) s.desc += (s.desc.empty() ? "" : " ") + more;
    s.cat = uint8_t(d.cat), s.drag = uint8_t(d.flags >> 3 & 7), s.mass = d.mass;
    s.links = (d.flags & kLinks) || d.id.compare(0, 10, "connector_") == 0, s.named = (d.flags & kDisplayName) != 0;
    if (d.surf.size() > 65535) return why = "size", false;
    s.sc = uint16_t(d.surf.size());
    std::vector<defs::Voxel> vox = d.vox;
    if (vox.empty()) vox.push_back({0, 0, 0, 1});
    const bool any = std::any_of(vox.begin(), vox.end(), [](const defs::Voxel& v) { return v.flags != 0; });
    std::map<std::array<int, 3>, size_t> at;
    for (const defs::Voxel& v : vox) {
        if (std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)}) > kFar) return why = "it reaches too far", false;
        if (!at.emplace(std::array<int, 3>{v.x, v.y, v.z}, s.cells.size()).second) continue;
        s.cells.push_back({int8_t(v.x), int8_t(v.y), int8_t(v.z), uint8_t(v.flags || !any)});
    }
    for (const defs::Surface& f : d.surf) {
        const auto it = at.find({f.x, f.y, f.z});
        if (it == at.end() || f.face < 0 || f.face > 5 || f.shape < 0 || f.shape > 66) continue;
        s.cells[it->second].solid = 1;
        s.surf.push_back({uint16_t(it->second), uint8_t(f.face), uint8_t(f.shape), uint8_t(f.rot & 3)});
    }
    std::vector<std::array<int, 5>> seen;
    for (const defs::Node& n : d.nodes) { // those a wire can go to, one of a kind in a cell
        if (n.type != 0 && n.type != 1 && !(n.type >= 4 && n.type <= 8)) continue;
        if (std::max({std::abs(n.x), std::abs(n.y), std::abs(n.z)}) > kFar) continue;
        const std::array<int, 5> key{n.x, n.y, n.z, n.type, n.mode};
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        seen.push_back(key);
        s.nodes.push_back({int8_t(n.x), int8_t(n.y), int8_t(n.z), uint8_t(n.type), uint8_t(n.mode == 0), shown_text(n.label, 40)});
    }
    s.twin = int16_t(twin_of(d, stock, s.same));
    if (s.same && (s.cells.size() != parts::kParts[s.twin].nvox || s.sc != parts::kParts[s.twin].sc)) s.same = false;
    why = wrong(s);
    return !*why;
}

// ---- the pool ----
struct Part { // what the PartDef points into
    Shape s;
    uint64_t print = 0;
    std::vector<uint8_t> faces, full, mate, aim;
    std::vector<int16_t> edges;
    std::vector<uint16_t> settings; // as props::of_part
    bool ghosts = false;            // it has cells that are only kept free (parts::ghost_cell)
};
inline std::unique_ptr<Part> g_part[parts::kMostMods]; // [k] is there before g_mod_count passes k
inline std::unordered_map<uint64_t, int> g_by_print;   // game thread
inline const Part* part(int i) { return i >= parts::kPartCount && parts::valid(i) ? g_part[i - parts::kPartCount].get() : nullptr; }
inline const Part* part(const parts::PartDef* d) { return parts::from_mod(d) ? part(parts::index_of(d)) : nullptr; }
inline int find(const std::string& id, uint64_t print) {
    const auto k = g_by_print.find(print);
    return k != g_by_print.end() && g_part[k->second - parts::kPartCount]->s.id == id ? k->second : -1;
}
inline uint16_t display_name_key() {
    static const uint16_t k = [] {
        for (size_t i = 0; i < std::size(props::kDefs); ++i)
            if (!strcmp(props::kDefs[i].name, "custom_name")) return uint16_t(i);
        return uint16_t(0xffff);
    }();
    return k;
}
// Its number; -1: there is no more room, or it is no part.
inline int add(const Shape& shape) {
    const uint64_t print = print_of(shape);
    if (const int k = find(shape.id, print); k >= 0) return k;
    const int n = parts::g_mod_count.load();
    if (n >= parts::kMostMods || g_by_print.count(print) || *wrong(shape)) return -1;
    auto p = std::make_unique<Part>();
    p->s = shape, p->print = print;
    const Shape& s = p->s;
    parts::PartDef& d = parts::g_mod_def[n];
    d.stem = d.xml_d = s.id.c_str(), d.name = s.title.c_str();
    d.cat = s.cat, d.dlc = 0, d.mass = s.mass, d.sc = s.sc;
    d.nvox = d.nvox_parent = uint16_t(s.cells.size()), d.nsurf = uint16_t(s.surf.size());
    // (a cell and a surface as laid out in PartDef)
    static_assert(sizeof(Cell) == 4 && sizeof(parts::Surface) == 6);
    static std::vector<std::unique_ptr<std::vector<int8_t>>> vox; // kept for good
    static std::vector<std::unique_ptr<std::vector<parts::Surface>>> surf;
    vox.push_back(std::make_unique<std::vector<int8_t>>()), surf.push_back(std::make_unique<std::vector<parts::Surface>>());
    p->faces.resize(s.cells.size()), p->full.resize(s.cells.size()), p->mate.resize(s.cells.size());
    for (int k = 0; k < 3; ++k) d.min[k] = 127, d.max[k] = -127, d.child_at[k] = 0;
    std::vector<std::array<int, 3>> solid;
    for (const Cell& c : s.cells) {
        const int8_t v[3] = {c.x, c.y, c.z};
        vox.back()->insert(vox.back()->end(), v, v + 3);
        p->aim.push_back(c.solid);
        if (!c.solid) { p->ghosts = true; continue; }
        solid.push_back({c.x, c.y, c.z});
        for (int k = 0; k < 3; ++k) d.min[k] = std::min(d.min[k], v[k]), d.max[k] = std::max(d.max[k], v[k]);
    }
    for (const Surf& f : s.surf) {
        surf.back()->push_back({f.cell, f.face, f.shape, f.rot});
        const uint8_t b = uint8_t(1u << f.face);
        p->faces[f.cell] |= b;
        if (f.shape == 1) p->full[f.cell] |= b;
        if (!(f.shape >= 6 && f.shape <= 8) && !(f.shape >= 21 && f.shape <= 66)) p->mate[f.cell] |= b;
    }
    d.vox = reinterpret_cast<const int8_t(*)[3]>(vox.back()->data()), d.surf = surf.back()->data();
    d.face_mask = p->faces.data(), d.full_mask = p->full.data(), d.mate_mask = p->mate.data(), d.aim = p->aim.data();
    if (s.same) {
        d.nedge = parts::kParts[s.twin].nedge, d.edge = parts::kParts[s.twin].edge;
    } else {
        for (const outline::Seg& e : outline::edges(solid, kMostEdges)) {
            if (p->edges.size() >= kMostEdges * 6) break;
            for (const float v : e.a) p->edges.push_back(int16_t(std::lround(v * parts::kEdgeScale)));
            for (const float v : e.b) p->edges.push_back(int16_t(std::lround(v * parts::kEdgeScale)));
        }
        d.nedge = uint16_t(p->edges.size() / 6), d.edge = reinterpret_cast<const int16_t(*)[6]>(p->edges.data());
    }
    d.attrs = d.children = d.child_attrs = d.child_children = "";
    d.child = nullptr, d.child_sc = 0;
    if (s.twin >= 0) {
        const props::New* f = props::fresh(s.twin, false);
        d.attrs = f ? f->attrs : parts::kParts[s.twin].attrs, d.children = f ? f->children : parts::kParts[s.twin].children;
    }
    if (s.named && display_name_key() != 0xffff) p->settings.push_back(display_name_key());
    if (s.twin >= 0)
        for (const uint16_t k : own_settings(s.twin)) p->settings.push_back(k);
    parts::g_mod_ex[n] = {s.drag, 0, -1, s.links};
    g_part[n] = std::move(p);
    g_by_print.emplace(print, parts::kPartCount + n);
    parts::g_mod_count.store(n + 1, std::memory_order_release);
    return parts::kPartCount + n;
}
// The settings of any part.
inline std::span<const uint16_t> settings_of(int i) {
    if (const Part* p = part(i)) return p->settings;
    return props::of_part(i);
}

// ---- the panel's order: by drawer, in there by name, as kParts is ----
inline std::string lower(std::string s) {
    for (char& c : s) c = char(c >= 'A' && c <= 'Z' ? c + 32 : c);
    return s;
}
inline std::vector<uint16_t> order() {
    const int n = parts::count();
    std::vector<std::string> name;
    std::vector<uint16_t> v;
    for (int i = 0; i < n; ++i) name.push_back(lower(parts::at(i).name)), v.push_back(uint16_t(i));
    std::stable_sort(v.begin(), v.end(), [&](uint16_t a, uint16_t b) {
        const int x = parts::at(a).cat, y = parts::at(b).cat;
        return x != y ? x < y : name[a] < name[b];
    });
    return v;
}
} // namespace modpool
