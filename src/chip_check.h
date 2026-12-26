// A microcontroller's definition (<microprocessor_definition> of a vehicle, <microprocessor> of the library), looked at
// before the game reads it: the game's loader has no limit on a chip's size and trusts what its pins point at. Refuses
// only what no real chip has (1,454 chips in saves, 9,100 in the workshop, read 2026-12-24), and never changes the text.
// No Windows and no game in here: tools/fuzz/test_strict.cpp and test_chips.cpp run it.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "xtag.h"

namespace chip {
constexpr int kMaxSide = 16; // (the workshop takes 6 at most)
constexpr size_t kMaxPins = 128, kMaxGates = 5000, kMaxGroups = 1000, kMaxText = 8192;

struct Pin { int x = 0, z = 0, type = 0; bool out = false; std::string_view label; };
struct Info { int w = 0, l = 0; std::string_view name, desc; std::vector<Pin> pins; }; // pins: only those the game keeps

inline bool attr_any(std::string_view tag, std::string_view name, std::string_view& out, bool& dbl) { // in either kind of quotes
    const auto ws = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    size_t p = 0;
    while (p < tag.size() && !ws(tag[p])) ++p;
    while (p < tag.size()) {
        while (p < tag.size() && ws(tag[p])) ++p;
        const size_t a = p;
        while (p < tag.size() && tag[p] != '=' && tag[p] != '>' && tag[p] != '/' && !ws(tag[p])) ++p;
        if (p + 1 >= tag.size() || tag[p] != '=' || (tag[p + 1] != '"' && tag[p + 1] != '\'')) return false;
        const char q = tag[p + 1];
        const size_t e = tag.find(q, p + 2);
        if (e == std::string_view::npos) return false;
        if (tag.substr(a, p - a) == name) { out = tag.substr(p + 2, e - p - 2), dbl = q == '"'; return true; }
        p = e + 1;
    }
    return false;
}
// A whole number in double quotes; `def` when it isn't there. false: there, but not that.
inline bool num(std::string_view tag, std::string_view name, long long lo, long long hi, long long def, long long& out) {
    std::string_view v;
    bool dbl = true;
    out = def;
    if (!attr_any(tag, name, v, dbl)) return true;
    if (!dbl || v.empty() || v.size() > 12) return false;
    const bool neg = v[0] == '-';
    if (neg) v.remove_prefix(1);
    if (v.empty()) return false;
    long long n = 0;
    for (const char c : v) {
        if (c < '0' || c > '9') return false;
        n = n * 10 + (c - '0');
    }
    out = neg ? -n : n;
    return out >= lo && out <= hi;
}
// The game's rule (0x3f5dd0): a pin outside the chip is dropped, and so are both of two in one cell when they are of one
// type, or on/off and number.
inline void valid_pins(int w, int l, const std::vector<int>& ys, std::vector<Pin>& v) {
    std::vector<char> keep(v.size(), 1);
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i].x < 0 || v[i].x >= w || v[i].z < 0 || v[i].z >= l || ys[i]) keep[i] = 0;
        for (size_t k = 0; k < v.size(); ++k)
            if (k != i && v[k].x == v[i].x && v[k].z == v[i].z && ys[k] == ys[i] && (v[k].type == v[i].type || (v[k].type < 2 && v[i].type < 2))) keep[i] = 0;
    }
    size_t n = 0;
    for (size_t i = 0; i < v.size(); ++i)
        if (keep[i]) v[n++] = v[i];
    v.resize(n);
}
// def: one well-formed element, from its '<' to the end of its closing tag (strict.h has seen to that).
inline bool check(std::string_view def, Info& out, const char*& why) {
    auto bad = [&](const char* t) { why = t; return false; };
    out = Info{};
    struct PinRef { long long bridge; int want; };
    std::vector<std::string_view> up; // the elements we are in
    std::vector<int> ys;
    std::vector<PinRef> refs;
    std::unordered_map<long long, int> bridges; // id -> type
    size_t gates = 0, npins = 0, groups = 0;
    // The game reads the first element of a name, at fixed places: each of these stands there once, and nowhere else.
    bool saw_nodes = false, saw_group = false, saw_components = false, saw_bridge = false, saw_pos = false;
    bool node_due = false, object_due = false; // the pin (gate) just begun has no <node> (<object>) yet
    long long gate_type = 0, pin_ref = 0;
    for (size_t p = def.find('<'); p < def.size(); p = def.find('<', p)) {
        const size_t e = tag_close(def, p);
        if (e == std::string_view::npos) return bad("a microcontroller in it is broken");
        const std::string_view tag = def.substr(p, e - p);
        p = e;
        if (tag.size() > 1 && tag[1] == '/') {
            if (!up.empty()) up.pop_back();
            if (up.empty()) break;
            continue;
        }
        size_t n = 1;
        while (n < tag.size() && tag[n] != ' ' && tag[n] != '\t' && tag[n] != '\r' && tag[n] != '\n' && tag[n] != '/' && tag[n] != '>') ++n;
        const std::string_view name = tag.substr(1, n - 1);
        const bool empty = tag.size() > 2 && tag[tag.size() - 2] == '/';
        // Text the game may not have room for (a script holds 8192 letters).
        if (tag.size() > kMaxText)
            for (size_t i = 0; i < tag.size(); ++i) {
                if (tag[i] != '"' && tag[i] != '\'') continue;
                const size_t q = tag.find(tag[i], i + 1);
                if (q == std::string_view::npos) break;
                size_t len = 0;
                for (size_t k = i + 1; k < q; ++k) {
                    if ((static_cast<unsigned char>(tag[k]) & 0xc0) == 0x80) continue; // (the rest of a letter)
                    if (tag[k] == '&') // (looks no further than an entity can reach: a text of nothing but '&' would take seconds)
                        if (const size_t s = tag.substr(k, 9).find(';'); s != std::string_view::npos && k + s < q) k += s;
                    if (++len > kMaxText) break;
                }
                if (len > kMaxText) return bad("a script or text in a microcontroller is too long");
                i = q;
            }
        const std::string_view in = up.empty() ? std::string_view() : up.back(), over = up.size() < 2 ? std::string_view() : up[up.size() - 2];
        long long v = 0;
        bool dbl;
        if (up.empty()) {
            long long w = 0, l = 0;
            if (!num(tag, "width", 1, kMaxSide, 0, w) || !num(tag, "length", 1, kMaxSide, 0, l) || !w || !l) return bad("a microcontroller in it has a size the game doesn't make");
            out.w = int(w), out.l = int(l);
            attr_any(tag, "name", out.name, dbl), attr_any(tag, "description", out.desc, dbl);
        } else if (name == "microprocessor_definition" || name == "microprocessor") {
            return bad("a microcontroller inside a microcontroller");
        } else if (name == "nodes") {
            if (up.size() != 1 || saw_nodes) return bad("a microcontroller's pins stand in the wrong place");
            saw_nodes = true;
        } else if (name == "group") {
            if (up.size() != 1 || saw_group) return bad("a microcontroller's gates stand in the wrong place");
            saw_group = true;
        } else if (name == "components" || name == "components_bridge") {
            bool& saw = name == "components" ? saw_components : saw_bridge;
            if (up.size() != 2 || in != "group" || saw) return bad("a microcontroller's gates stand in the wrong place");
            saw = true;
        } else if (in == "groups") {
            if (++groups > kMaxGroups) return bad("a microcontroller in it has too many groups");
        } else if (name == "n" && in == "nodes") {
            // (Every <n> is a pin to the game, whatever is in it: 260,000 empty ones would keep it busy for most of a minute.)
            if (node_due) return bad("a microcontroller's pin is broken");
            if (++npins > kMaxPins) return bad("a microcontroller in it has too many pins");
            node_due = true;
            if (!num(tag, "component_id", 0, 2000000000, 0, pin_ref)) return bad("a microcontroller's pin is broken");
        } else if (name == "node") {
            if (in != "n" || over != "nodes" || !node_due) return bad("a microcontroller's pin is broken");
            node_due = false, saw_pos = false;
            long long type = 0, mode = 0;
            if (!num(tag, "type", 0, 7, 0, type) || !num(tag, "mode", 0, 1, 0, mode)) return bad("a microcontroller's pin is broken");
            static const int kBridge[8] = {0, 1, -1, -1, -1, 2, 3, 4};
            if (kBridge[type] < 0) return bad("a microcontroller's pin has a type there isn't");
            Pin pin;
            pin.type = int(type), pin.out = mode != 1;
            attr_any(tag, "label", pin.label, dbl);
            out.pins.push_back(pin), ys.push_back(0);
            refs.push_back({pin_ref, 2 * kBridge[type] + (mode == 1 ? 0 : 1)});
            pin_ref = 0;
        } else if (name == "position" && in == "node") {
            if (saw_pos || out.pins.empty()) return bad("a microcontroller's pin is broken");
            saw_pos = true;
            long long x = 0, y = 0, z = 0;
            if (!num(tag, "x", -100000, 100000, 0, x) || !num(tag, "y", -100000, 100000, 0, y) || !num(tag, "z", -100000, 100000, 0, z)) return bad("a microcontroller's pin is broken");
            out.pins.back().x = int(x), out.pins.back().z = int(z), ys.back() = int(y);
        } else if (name == "c" && (in == "components" || in == "components_bridge")) {
            if (!num(tag, "type", 0, in == "components" ? 59 : 9, 0, gate_type)) return bad("a microcontroller in it has a gate there isn't");
            if (object_due) return bad("a microcontroller in it has a broken gate");
            if (++gates > kMaxGates) return bad("a microcontroller in it has too many gates");
            object_due = true;
        } else if (name == "object" && in == "c" && (over == "components" || over == "components_bridge")) {
            if (!object_due) return bad("a microcontroller in it has a broken gate");
            object_due = false;
            if (!num(tag, "id", 0, 2000000000, 0, v)) return bad("a microcontroller in it has a broken gate");
            // (Two gates with one number are in a real vehicle; a pin looks only among the gates behind pins.)
            if (over == "components_bridge" && !bridges.emplace(v, int(gate_type)).second) return bad("a microcontroller has two pins with one number");
        }
        if (!empty) up.push_back(name);
        else if (up.empty()) break;
        if (up.size() > 32) return bad("it is nested too deep");
    }
    if (!out.w || node_due || object_due) return bad("a microcontroller in it is broken");
    std::unordered_set<long long> used;
    for (const PinRef& r : refs) {
        if (!r.bridge) continue; // (the game makes the gate behind it)
        const auto b = bridges.find(r.bridge);
        if (b == bridges.end() || b->second != r.want || !used.insert(r.bridge).second) return bad("a microcontroller's pin leads to the wrong gate");
    }
    valid_pins(out.w, out.l, ys, out.pins);
    return true;
}
} // namespace chip
