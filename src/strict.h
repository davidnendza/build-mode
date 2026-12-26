// A vehicle file from a player, looked at before anything else reads it. The mod's own reader keeps what it doesn't know
// and writes it out again, and the game reads some things differently (quotes, <?..?>, doubled names). So a made up file
// could show the mod one cheap block and the game a gun. This lets through only files both must read the same way.
// No Windows and no game in here: tools/fuzz/test_strict.cpp runs it.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include "chip_check.h"
#include "xtag.h"

namespace strict {
constexpr size_t kMaxDepth = 32, kMaxAttr = 65536, kMaxAttrs = 200, kMaxBodies = 256, kMaxLinks = 8192, kMaxCells = 1000000;

struct Attr { std::string_view name, value; bool dbl; };
inline bool blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
inline bool name_ch(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == ':'; }
// A whole number and nothing else.
inline bool whole(std::string_view v, long long lo, long long hi, long long& out) {
    if (v.empty() || v.size() > 12) return false;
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
// A number the game could choke on: not finite, or huge (its save writer crashes from about 1e55; real files hold up to 1e23).
// What a reader would make of the start of the text counts: blanks before it and anything after it change nothing.
inline bool wild(std::string_view v) {
    while (!v.empty() && blank(v[0])) v.remove_prefix(1);
    if (v.empty()) return false;
    const char c = v[0];
    if (c == '&') return v.size() > 1 && v[1] == '#'; // (a digit written as a code)
    if (!((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'n' || c == 'N' || c == 'i' || c == 'I')) return false;
    const std::string s(v.substr(0, 400));
    char* e = nullptr;
    const double d = strtod(s.c_str(), &e);
    if (e == s.c_str()) return false;
    if (e == s.c_str() + s.size() || (c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') return !(std::fabs(d) < 1e30) || (*e == '&' && e[1] == '#');
    return false; // (a word like "information")
}
// A colour as the game writes it: hex without leading zeros, so #009E69 is 9E69.
// sc, gc and gca hold one per face, with commas between ("" and x are colours too).
inline bool colour(std::string_view name, std::string_view v) {
    const bool list = name == "sc" || name == "gc" || name == "gca";
    if (!list && name != "bc" && name != "bc2" && name != "bc3" && name != "ac") return false;
    size_t run = 0;
    for (const char k : v) {
        if (list && k == ',') { run = 0; continue; }
        if (!((k >= '0' && k <= '9') || (k >= 'A' && k <= 'F') || (k >= 'a' && k <= 'f') || (list && k == 'x')) || ++run > 8) return false;
    }
    return true;
}

// cells: how many cells the part of that name (d, "" a plain block) takes. most: parts at most.
inline bool vehicle(std::string_view x, size_t most, const std::function<int(std::string_view)>& cells, std::string& err) {
    auto bad = [&](const char* why) { err = why; return false; };
    enum class At : uint8_t { top, vehicle, bodies, body, comps, part, orient, links, link, other };
    struct Open { std::string_view name; At at; int kids = 0, extra = 0; bool chip = false; size_t from = 0; };
    std::vector<Open> open;
    size_t p = 0, parts = 0, bodies = 0, links = 0, ncell = 0;
    bool root = false, seen_bodies = false, seen_links = false;
    if (x.substr(0, 3) == "\xef\xbb\xbf") p = 3;
    if (x.find('\0') != std::string_view::npos) return bad("it isn't a text file");
    std::vector<Attr> at;
    if (x.substr(p, 5) == "<?xml") {
        const size_t e = x.find("?>", p);
        if (e == std::string_view::npos || e - p > 200 || x.substr(p + 1, e - p - 1).find('<') != std::string_view::npos) return bad("its first line is broken");
        if (tag_close(x, p) != e + 2) return bad("its first line is broken"); // (the mod's reader skips it by its quotes: both must end it here)
        p = e + 2;
    }
    // A microcontroller's definition, once all of it was seen.
    auto chip_ok = [&](size_t from, size_t to) {
        chip::Info in;
        const char* why = "";
        if (!chip::check(x.substr(from, to - from), in, why)) return bad(why);
        ncell += size_t(in.w * in.l - 1);
        return ncell <= kMaxCells || bad("it is too big");
    };
    bool part_chip = false, has_def = false; // the part being read: a microcontroller, its definition is there
    while (p < x.size()) {
        const size_t tag0 = p;
        if (x[p] != '<') {
            if (!blank(x[p])) return bad("there is text where none belongs");
            ++p;
            continue;
        }
        if (++p >= x.size()) return bad("it ends in the middle");
        if (x[p] == '!' || x[p] == '?') return bad("it has comments or other special marks (<! or <?)");
        const bool closing = x[p] == '/';
        if (closing) ++p;
        const size_t n0 = p;
        while (p < x.size() && name_ch(x[p])) ++p;
        const std::string_view name = x.substr(n0, p - n0);
        if (name.empty() || name.size() > 100) return bad("a tag has no proper name");
        if (closing) {
            while (p < x.size() && blank(x[p])) ++p;
            if (p >= x.size() || x[p] != '>' || open.empty() || open.back().name != name) return bad("its tags don't match");
            if (open.back().at == At::part && open.back().kids != 1) return bad("a part without exactly one <o>");
            ++p;
            const Open done = open.back();
            open.pop_back();
            if (done.name == "microprocessor_definition" && !chip_ok(done.from, p)) return false;
            continue;
        }
        at.clear();
        uint64_t named[8] = {};
        bool empty = false;
        for (;;) {
            const size_t w = p;
            while (p < x.size() && blank(x[p])) ++p;
            if (p >= x.size()) return bad("it ends in the middle");
            if (x[p] == '>') { ++p; break; }
            if (x[p] == '/') {
                if (p + 1 >= x.size() || x[p + 1] != '>') return bad("a broken tag");
                p += 2, empty = true;
                break;
            }
            if (w == p) return bad("a broken tag");
            const size_t a0 = p;
            while (p < x.size() && name_ch(x[p])) ++p;
            const std::string_view an = x.substr(a0, p - a0);
            if (an.empty() || p + 1 >= x.size() || x[p] != '=' || (x[p + 1] != '"' && x[p + 1] != '\'')) return bad("a broken setting in a tag");
            const char q = x[p + 1];
            const size_t v0 = p + 2, v1 = x.find(q, v0);
            if (v1 == std::string_view::npos) return bad("it ends in the middle");
            const std::string_view v = x.substr(v0, v1 - v0);
            if (v.size() > kMaxAttr) return bad("a setting in it is too long");
            uint32_t hash = 0;
            for (const char c : an) hash = hash * 31 + uint8_t(c);
            uint64_t& bits = named[hash >> 6 & 7]; // (looked up only when it can be there: old files have up to 200 in a tag)
            if (bits >> (hash & 63) & 1)
                for (const Attr& o : at)
                    if (o.name == an) return bad("a setting is there twice in one tag");
            bits |= uint64_t(1) << (hash & 63);
            if (at.size() >= kMaxAttrs) return bad("a tag has too many settings");
            at.push_back({an, v, q == '"'});
            p = v1 + 1;
        }
        // Where it stands.
        const At up = open.empty() ? At::top : open.back().at;
        At here = At::other;
        auto get = [&](const char* k, std::string_view& v) { for (const Attr& a : at) if (a.name == k) { v = a.value; return true; } return false; };
        auto number = [&](const char* k, long long lo, long long hi) { std::string_view v; long long n; return !get(k, v) || whole(v, lo, hi, n); };
        bool plain = false; // what the mod reads from this tag: in double quotes only
        switch (up) {
        case At::top:
            if (root || name != "vehicle") return bad("it isn't a vehicle file");
            root = true, here = At::vehicle, plain = true;
            if (std::string_view v; !get("data_version", v)) return bad("it has no data_version");
            if (!number("data_version", 2, 99)) return bad("an old file format (data_version below 2)");
            if (!number("bodies_id", 0, 1000000000)) return bad("its bodies_id is wrong");
            break;
        case At::vehicle:
            if (name == "bodies") { if (seen_bodies) return bad("it has two lists of bodies"); seen_bodies = true, here = At::bodies; }
            else if (name == "logic_node_links") { if (seen_links) return bad("it has two lists of wires"); seen_links = true, here = At::links; }
            break;
        case At::bodies:
            if (name != "body") return bad("something other than bodies among the bodies");
            here = At::body, plain = true;
            if (++bodies > kMaxBodies) return bad("it has too many bodies");
            if (!number("unique_id", 0, 1000000000)) return bad("a body's number is wrong");
            break;
        case At::body:
            if (name == "components") { if (open.back().kids++) return bad("a body with two lists of parts"); here = At::comps; }
            break;
        case At::comps: {
            if (name != "c") return bad("something other than parts among the parts");
            here = At::part, plain = true;
            if (++parts > most) return bad("it has too many parts");
            std::string_view d;
            get("d", d);
            for (const char c : d)
                if (!name_ch(c) && c != ' ' && c != '(' && c != ')' && c != '+') return bad("a part's name has characters that don't belong there");
            if (d.size() > 100) return bad("a part's name is too long");
            if (!number("t", 0, 7)) return bad("a part is flipped in a way there isn't");
            ncell += size_t(std::max(1, cells(d)));
            if (ncell > kMaxCells) return bad("it is too big");
            if (empty) return bad("a part without exactly one <o>");
            part_chip = d == "microprocessor", has_def = false;
            break;
        }
        case At::part:
            // (the mod reads the first thing in a part, the game the one called o)
            if (name != "o" || open.back().kids++) return bad("a part without exactly one <o>");
            here = At::orient, plain = true;
            if (std::string_view r; get("r", r)) {
                int k = 0;
                for (size_t i = 0;; ++k) {
                    const size_t e = std::min(r.find(',', i), r.size());
                    long long n;
                    if (!whole(r.substr(i, e - i), -10000000, 10000000, n)) return bad("a part's rotation is wrong");
                    if (e == r.size()) { ++k; break; }
                    i = e + 1;
                }
                if (k != 9) return bad("a part's rotation is wrong");
            }
            break;
        case At::orient:
            if (name == "vp") {
                plain = true;
                if (open.back().extra++) return bad("a part has two places");
                for (const char* k : {"x", "y", "z"}) // (the mod and the game may round a broken one differently)
                    if (std::string_view w; get(k, w) && w.find('.') != std::string_view::npos) return bad("a part stands between two blocks");
                for (const char* k : {"x", "y", "z"})
                    if (!number(k, -255, 255)) return bad("parts of it lie outside the space the game has for a vehicle");
            }
            break;
        case At::links:
            if (name != "logic_node_link") return bad("something other than wires among the wires");
            here = At::link, plain = true;
            if (++links > kMaxLinks) return bad("it has too many wires");
            if (!number("type", 0, 255)) return bad("a wire's kind is wrong");
            break;
        case At::link:
            if (name == "voxel_pos_0" || name == "voxel_pos_1") {
                plain = true;
                if (open.back().extra & (name.back() == '0' ? 1 : 2)) return bad("a wire has an end twice");
                open.back().extra |= name.back() == '0' ? 1 : 2;
                for (const char* k : {"x", "y", "z"})
                    if (!number(k, -2000, 2000)) return bad("a wire ends far outside the vehicle");
            }
            break;
        default: break;
        }
        const bool chip_def = name == "microprocessor_definition";
        if (chip_def && (up != At::orient || !part_chip || has_def)) return bad("a microcontroller where none belongs");
        has_def = has_def || chip_def;
        const bool chip = (!open.empty() && open.back().chip) || chip_def;
        for (const Attr& a : at) {
            static const char* const read[] = {"d", "t", "r", "x", "y", "z", "type", "unique_id", "bodies_id", "data_version", "is_modded", "is_static"};
            if (plain && !a.dbl)
                for (const char* k : read)
                    if (a.name == k) return bad("a number or name in single quotes");
            if (!chip && !colour(a.name, a.value) && wild(a.value)) {
                static const char* const words[] = {"custom_name", "name", "text", "v", "steam_id", "label", "seat_name", "desc", "description", "username"};
                bool word = false;
                for (const char* k : words) word = word || a.name == k;
                if (!word) return bad("a number in it is far too big");
            }
        }
        if (empty) {
            if (chip_def && !chip_ok(tag0, p)) return false;
            continue;
        }
        if (open.size() >= kMaxDepth) return bad("it is nested too deep");
        open.push_back({name, here, 0, 0, chip, tag0});
    }
    if (!root || !open.empty()) return bad("it ends in the middle");
    if (!parts) return bad("no parts in the file");
    return true;
}
} // namespace strict
