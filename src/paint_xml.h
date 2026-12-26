// The colours of one part inside its raw <c>..</c> text: read them, change them, put them back (undo).
// Pure C++ (no game or Windows code), tested by tools/fuzz/test_paint.cpp. Format from static RE of the game's reader
// (0x38c8a0) and 4,193 vehicle files:
//   <o r=".." bc="59FF" bc2=".." bc3=".." ac=".." sc="6,x,,FF0000,x,x,x">
//   bc, bc2, bc3 = the mesh colours: RRGGBB without leading zeros, empty = black. No bc = white, no bc2 / bc3 = as bc.
//   sc = the number of surfaces, then one colour each (x = white, empty = black). Only the number: all show bc.
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include "paint_mix.h"

namespace paint {
constexpr uint32_t kNone = 0xffffffff; // attribute absent
struct Look {
    uint32_t bc = kNone, bc2 = kNone, bc3 = kNone;
    std::vector<uint32_t> sc; // what each surface shows, always 'count' long after read()
    bool bare = true;         // the file had only a count (or no sc at all): the surfaces show bc
    std::string odd_sc;       // read_any() only: the text of a face list of another length, so that undo can put it back
};
inline uint32_t bc_of(const Look& l) { return l.bc == kNone ? 0xffffffu : l.bc & 0xffffffu; }
inline uint32_t bc2_of(const Look& l) { return l.bc2 == kNone ? bc_of(l) : l.bc2 & 0xffffffu; }
inline uint32_t bc3_of(const Look& l) { return l.bc3 == kNone ? bc_of(l) : l.bc3 & 0xffffffu; }

namespace detail {
constexpr int kMaxCount = 65535;
constexpr const char* kNotInList = "\"'<>&";
inline bool ws(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
// One attribute of a start tag, as offsets: the blanks before it, its name, its value (without quotes), its end.
struct Attr { size_t blank, name, name_end, val, val_end, end; };
struct Tag { size_t start = 0, end = 0; std::vector<Attr> at; }; // [start, end) = "<o ... >"
inline std::string_view name_of(std::string_view x, const Attr& a) { return x.substr(a.name, a.name_end - a.name); }
inline std::string_view val_of(std::string_view x, const Attr& a) { return x.substr(a.val, a.val_end - a.val); }

// Splits the start tag "<name ..." at p. False for anything but name="value" pairs (either quote sign).
inline bool split_tag(std::string_view x, size_t p, std::string_view name, Tag& t) {
    if (p >= x.size() || x[p] != '<' || x.compare(p + 1, name.size(), name) != 0) return false;
    t.start = p, t.at.clear();
    p += 1 + name.size();
    if (p >= x.size() || !(ws(x[p]) || x[p] == '/' || x[p] == '>')) return false;
    for (;;) {
        Attr a{};
        a.blank = p;
        while (p < x.size() && ws(x[p])) ++p;
        if (p >= x.size()) return false;
        if (x[p] == '>') { t.end = p + 1; return true; }
        if (x[p] == '/') {
            if (p + 1 >= x.size() || x[p + 1] != '>') return false;
            t.end = p + 2;
            return true;
        }
        a.name = p;
        while (p < x.size() && !ws(x[p]) && x[p] != '=' && x[p] != '/' && x[p] != '>' && x[p] != '<' && x[p] != '"' && x[p] != '\'') ++p;
        a.name_end = p;
        while (p < x.size() && ws(x[p])) ++p;
        if (a.name_end == a.name || p >= x.size() || x[p] != '=') return false;
        ++p;
        while (p < x.size() && ws(x[p])) ++p;
        if (p >= x.size() || (x[p] != '"' && x[p] != '\'')) return false;
        a.val = p + 1;
        a.val_end = x.find(x[p], a.val);
        if (a.val_end == std::string_view::npos) return false;
        p = a.end = a.val_end + 1;
        t.at.push_back(a);
    }
}
// The <o> start tag of a plain <c><o>..</c>.
inline bool find_o(std::string_view x, Tag& o) {
    Tag c;
    if (!split_tag(x, 0, "c", c) || x[c.end - 2] == '/') return false;
    size_t e = x.size();
    if (x[--e] != '>') return false;
    while (e > 0 && ws(x[e - 1])) --e;
    if (e < c.end + 3 || x.compare(e - 3, 3, "</c") != 0) return false;
    size_t p = c.end;
    for (;;) {
        while (p < x.size() && ws(x[p])) ++p;
        if (x.compare(p, 4, "<!--") != 0) break;
        p = x.find("-->", p + 4);
        if (p == std::string_view::npos) return false;
        p += 3;
    }
    return split_tag(x, p, "o", o);
}
// First of that name, as the mod's xattr() takes it. Null when absent.
inline const Attr* find_attr(std::string_view x, const Tag& t, std::string_view name) {
    for (const Attr& a : t.at)
        if (name_of(x, a) == name) return &a;
    return nullptr;
}
// As the game does it: append FF (alpha), cut to 8 digits, read as hex. So 8-digit colours of old files lose their alpha.
inline uint32_t parse_hex(std::string_view s) {
    uint32_t v = 0;
    for (size_t i = 0; i < 8 && i < s.size() + 2; ++i) {
        const char c = i < s.size() ? s[i] : 'F';
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0) break;
        v = v << 4 | uint32_t(d);
    }
    return v >> 8;
}
inline std::string hex(uint32_t rgb) { // no leading zeros, black = "0"
    std::string s;
    for (int k = 20; k >= 0; k -= 4)
        if (const uint32_t d = rgb >> k & 15; d || !s.empty() || k == 0) s += "0123456789ABCDEF"[d];
    return s;
}
inline std::string face_text(uint32_t rgb) { return rgb == 0xffffff ? "x" : rgb == 0 ? "" : hex(rgb); }

// sc="N,a,b,c" -> N and the texts a, b, c. False without a comma (a bare count).
inline bool split_list(std::string_view v, long& stated, std::vector<std::string_view>& e) {
    e.clear(), stated = 0;
    size_t p = v.find(',');
    for (size_t i = 0; i < (std::min)(p, v.size()) && v[i] >= '0' && v[i] <= '9' && stated <= kMaxCount; ++i) stated = stated * 10 + (v[i] - '0');
    while (p != std::string_view::npos) {
        const size_t q = v.find(',', p + 1);
        e.push_back(v.substr(p + 1, q == std::string_view::npos ? q : q - p - 1));
        p = q;
    }
    return !e.empty();
}
// Sets, adds or (val = null) removes an attribute of the tag text "<o ...>". One written twice is changed in both
// places: which one the game takes isn't known.
inline bool set_attr(std::string& tag, std::string_view name, const std::string* val) {
    static constexpr std::string_view kOrder[] = {"r", "bc", "bc2", "bc3", "ac", "sc"}; // the game's own order
    Tag t;
    if (!split_tag(tag, 0, "o", t)) return false;
    const std::string_view x = tag;
    std::string out;
    size_t done = 0, at = 2; // 2 = right after "<o"
    bool found = false, before = true;
    for (const Attr& a : t.at) {
        if (name_of(x, a) != name) continue;
        found = true;
        out += x.substr(done, (val ? a.val : a.blank) - done);
        if (val) out += *val;
        done = val ? a.val_end : a.end;
    }
    if (!found && val) {
        for (const std::string_view k : kOrder) {
            if (k == name) before = false;
            if (!before) break;
            for (const Attr& a : t.at)
                if (name_of(x, a) == k) at = (std::max)(at, a.end);
        }
        out += x.substr(0, at);
        out += ' ', out += name, out += "=\"", out += *val, out += '"';
        done = at;
    }
    out += x.substr(done);
    tag = std::move(out);
    return true;
}
inline bool ours(std::string_view n) { return n == "bc" || n == "bc2" || n == "bc3" || n == "sc"; }
inline bool same_colours(const Look& a, const Look& b) {
    return a.bc == b.bc && a.bc2 == b.bc2 && a.bc3 == b.bc3 && a.sc == b.sc && a.odd_sc == b.odd_sc;
}
inline bool all_show(const Look& l, uint32_t rgb) {
    return std::all_of(l.sc.begin(), l.sc.end(), [&](uint32_t c) { return c == rgb; });
}
} // namespace detail

// As read(), but a face list of another length than 'count' gives an empty sc and its text in odd_sc. For painting the
// whole part only.
inline bool read_any(std::string_view c_xml, int count, Look& out) {
    using namespace detail;
    out = Look{};
    Tag o;
    if (count < 0 || count > kMaxCount || !find_o(c_xml, o)) return false;
    if (const Attr* a = find_attr(c_xml, o, "bc")) out.bc = parse_hex(val_of(c_xml, *a));
    if (const Attr* a = find_attr(c_xml, o, "bc2")) out.bc2 = parse_hex(val_of(c_xml, *a));
    if (const Attr* a = find_attr(c_xml, o, "bc3")) out.bc3 = parse_hex(val_of(c_xml, *a));
    const Attr* sc = find_attr(c_xml, o, "sc");
    long stated = 0;
    std::vector<std::string_view> e;
    if (!sc || !split_list(val_of(c_xml, *sc), stated, e)) { // a bare count may be off: the game fits it to the part
        out.sc.assign(size_t(count), bc_of(out));
        return true;
    }
    out.bare = false;
    if (stated != count || e.size() != size_t(count)) {
        out.odd_sc = val_of(c_xml, *sc);
        return out.odd_sc.find_first_of(kNotInList) == std::string::npos; // undo couldn't put that back safely
    }
    out.sc.reserve(e.size());
    for (const std::string_view s : e) out.sc.push_back(s == "x" ? 0xffffffu : parse_hex(s));
    return true;
}
// False: not a plain <c> whose first child is <o>, or a face list of another length than 'count'.
inline bool read(std::string_view c_xml, int count, Look& out) { return read_any(c_xml, count, out) && out.odd_sc.empty(); }

// Changes only bc, bc2, bc3 and sc of the first <o>, and of those only what differs from the text. Every other byte
// stays. False (c_xml untouched) when the text or the look can't be used, or the result doesn't read back as wanted.
inline bool write(std::string& c_xml, int count, const Look& look) {
    using namespace detail;
    Look old, want = look;
    Tag o;
    if (!read_any(c_xml, count, old) || !find_o(c_xml, o)) return false;
    if (want.bc != kNone) want.bc &= 0xffffff;
    if (want.bc2 != kNone) want.bc2 &= 0xffffff;
    if (want.bc3 != kNone) want.bc3 &= 0xffffff;
    for (uint32_t& c : want.sc) c &= 0xffffff;
    if (want.odd_sc.empty()) {
        if (want.sc.empty() && want.bare) want.sc.assign(size_t(count), bc_of(want)); // set_whole() after read_any()
        if (want.sc.size() != size_t(count)) return false;
        want.bare = (want.bare || count == 0) && all_show(want, bc_of(want)); // a bare count can't say anything else
    } else {
        long stated = 0;
        std::vector<std::string_view> e;
        if (!split_list(want.odd_sc, stated, e) || want.odd_sc.find_first_of(kNotInList) != std::string::npos) return false;
        want.sc.clear(), want.bare = false;
    }
    std::string tag = c_xml.substr(o.start, o.end - o.start);
    const auto colour = [&](const char* name, uint32_t was, uint32_t now) {
        const std::string v = now == kNone ? std::string() : hex(now);
        return was == now || set_attr(tag, name, now == kNone ? nullptr : &v);
    };
    if (!colour("bc", old.bc, want.bc) || !colour("bc2", old.bc2, want.bc2) || !colour("bc3", old.bc3, want.bc3)) return false;
    if (!want.odd_sc.empty()) {
        if (want.odd_sc != old.odd_sc && !set_attr(tag, "sc", &want.odd_sc)) return false;
    } else if (want.bare != old.bare || (!want.bare && want.sc != old.sc)) {
        std::string v = std::to_string(count);
        if (!want.bare) {
            // entries that keep their colour keep their text
            long stated = 0;
            std::vector<std::string_view> e;
            if (!old.bare && old.odd_sc.empty()) split_list(val_of(c_xml, *find_attr(c_xml, o, "sc")), stated, e);
            for (size_t i = 0; i < want.sc.size(); ++i) {
                v += ',';
                if (i < e.size() && old.sc[i] == want.sc[i]) v += e[i];
                else v += face_text(want.sc[i]);
            }
        }
        if (!set_attr(tag, "sc", &v)) return false;
    }
    // d, t, vp and the rest are outside the tag; r and the others inside must be the same texts in the same order
    std::string next = c_xml.substr(0, o.start) + tag + c_xml.substr(o.end);
    Tag n;
    Look got;
    if (!find_o(next, n) || n.start != o.start || n.end != o.start + tag.size() || !read_any(next, count, got) || !same_colours(got, want)) return false;
    size_t i = 0;
    for (const Attr& a : o.at) {
        if (ours(name_of(c_xml, a))) continue;
        while (i < n.at.size() && ours(name_of(next, n.at[i]))) ++i;
        if (i >= n.at.size() || name_of(next, n.at[i]) != name_of(c_xml, a) || val_of(next, n.at[i]) != val_of(c_xml, a)) return false;
        ++i;
    }
    for (; i < n.at.size(); ++i)
        if (!ours(name_of(next, n.at[i]))) return false;
    c_xml = std::move(next);
    return true;
}

// One surface. Nothing happens for one the part doesn't have, or that shows the colour already.
inline void set_face(Look& l, int i, uint32_t rgb) {
    rgb &= 0xffffff;
    if (i < 0 || size_t(i) >= l.sc.size() || l.sc[size_t(i)] == rgb) return;
    l.sc[size_t(i)] = rgb, l.bare = false;
}
// The main mesh colour. The surfaces keep the colour they show; an absent bc2 or bc3 keeps following bc.
inline void set_bc(Look& l, uint32_t rgb) {
    rgb &= 0xffffff;
    if (bc_of(l) == rgb) return;
    l.bc = rgb;
    if (!l.sc.empty()) l.bare = false;
}
// Every surface and mesh colour.
inline void set_whole(Look& l, uint32_t rgb) {
    l.bc = rgb & 0xffffff, l.bc2 = l.bc3 = kNone;
    std::fill(l.sc.begin(), l.sc.end(), l.bc);
    l.bare = true, l.odd_sc.clear();
}
// The same three with only some of the colour (1..255), mixed with what is there.
inline void mix_face(Look& l, int i, uint32_t rgb, int amount) {
    if (i >= 0 && size_t(i) < l.sc.size()) set_face(l, i, mix(l.sc[size_t(i)], rgb, amount));
}
inline void mix_bc(Look& l, uint32_t rgb, int amount) { set_bc(l, mix(bc_of(l), rgb, amount)); }
inline void mix_whole(Look& l, uint32_t rgb, int amount) {
    if (amount >= 255) return set_whole(l, rgb);
    if (l.bc2 != kNone) l.bc2 = mix(l.bc2, rgb, amount);
    if (l.bc3 != kNone) l.bc3 = mix(l.bc3, rgb, amount);
    l.bc = mix(bc_of(l), rgb, amount); // (a face list of another length waits for the full coat)
    for (uint32_t& c : l.sc) c = mix(c, rgb, amount);
}
// Takes the step before -> after back out of cur: every slot that still shows what 'after' shows gets what 'before'
// showed, slots changed since then stay. Redo = the same with before and after swapped.
inline void undo_merge(Look& cur, const Look& before, const Look& after) {
    // all slots are compared before any is written: an absent bc2 changes with bc
    const bool b1 = bc_of(cur) == bc_of(after), b2 = bc2_of(cur) == bc2_of(after), b3 = bc3_of(cur) == bc3_of(after);
    const Look &s1 = b1 ? before : cur, &s2 = b2 ? before : cur, &s3 = b3 ? before : cur;
    const uint32_t c1 = bc_of(s1), c2 = bc2_of(s2), c3 = bc3_of(s3);
    Look r;
    r.bc = s1.bc == kNone ? kNone : c1;
    r.bc2 = s2.bc2 == kNone && c2 == c1 ? kNone : c2; // absent only if that still shows the right colour
    r.bc3 = s3.bc3 == kNone && c3 == c1 ? kNone : c3;
    r.sc = cur.sc;
    bool all = true;
    for (size_t i = 0; i < r.sc.size(); ++i) {
        if (cur.sc[i] != (i < after.sc.size() ? after.sc[i] : bc_of(after))) all = false;
        else if (i < before.sc.size()) r.sc[i] = before.sc[i];
    }
    if (cur.odd_sc != after.odd_sc) all = false;
    // a list of another length only comes back as a whole
    if (all && !before.odd_sc.empty()) r.sc.clear();
    r.odd_sc = all ? before.odd_sc : cur.odd_sc;
    r.bare = (all ? before.bare : cur.bare) && detail::all_show(r, c1);
    cur = std::move(r);
}
} // namespace paint
