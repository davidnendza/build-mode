// Build Mode co-op wire format.
// Pure C++: no game, Windows or SWML code, so tools/fuzz/fuzz_wire.cpp can compile it alone and feed it random bytes.
// Everything little-endian. A message is at most kMaxMsg bytes: a 12-byte header, then a body per kind.
// Every decoder treats its input as hostile: bounded counts, exact lengths, no trailing bytes.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace wire {

constexpr uint8_t kProto = 13; // 2 (0.15.0): drags and the mirror plane in REQ, 32 copies per build; 3 (0.16.0): 128 copies;
                              // 4 (0.17.0): mirror bits of the part in REQ; 5 (0.18.0): paint (SPRAY, sprayed);
                              // 6 (0.19.0): wires (links, nodes); 7 (0.20.0): how much paint, per sprayed face;
                              // 8 (0.21.0): moving the build; 9 (0.22.0): part settings, rope wires;
                              // 10 (0.23.0): whole vehicle files both ways; 11 (0.25.0): with their mod parts;
                              // 12 (0.27.0): microcontrollers: their size as a part number 0xfe00 + (w-1)*16 + l-1, op chip;
                              // 13 (0.30.0): parts from mods: KINDS, KGET, KDATA
constexpr size_t kMaxMsg = 896; // the SWML transport's payload limit
constexpr size_t kHeader = 12;
constexpr uint16_t kMagic = 0x4d42; // "BM"
enum Kind : uint8_t {
    HELLO = 1, WELCOME, REFUSE, REQ, REPLY, SNAP_BEGIN, SNAP_COMPS, SNAP_END, DELTA, END, NOTE, RESYNC, PERMS, PING, SPRAY, SETPROP, XPUT, XACK, XGET, XDATA, KINDS, KGET, KDATA, KIND_MAX
};
inline const char* kind_name(uint8_t k) {
    static const char* n[] = {"?", "hello", "welcome", "refuse", "req", "reply", "snap_begin", "snap_comps", "snap_end",
                              "delta", "end", "note", "resync", "perms", "ping", "spray", "setprop", "xput", "xack", "xget", "xdata", "kinds", "kget", "kdata"};
    return k < KIND_MAX ? n[k] : "?";
}
constexpr size_t kMaxText = 240;    // any text field
constexpr size_t kMaxGids = 128;    // a session's copies listed at once
constexpr size_t kMaxBuilders = 32;
constexpr size_t kMaxClash = 40;    // clash cells sent with a refused release (a full reply stays under kMaxMsg)
constexpr size_t kMaxHelloReps = 75; // a HELLO lists at most this many replicas (a client keeps no others)
constexpr uint32_t kMaxComps = 200000; // per list in a snapshot
constexpr size_t kMaxSprayed = 60000;  // painted faces a build's copies don't show yet
constexpr size_t kMaxLinks = 8192;     // wires of a build
constexpr size_t kMaxNodes = 20000;    // nodes a build's parts have that their definitions don't say (chips)
constexpr size_t kMaxLabel = 40;       // a node's label
constexpr size_t kMaxBlob = 600;       // a page of a part's settings in a reply
constexpr size_t kChunk = 800;         // a piece of a vehicle file on its way
constexpr uint32_t kMaxPacked = 16u << 20, kMaxVehicle = 32u << 20; // a vehicle file: made small (pack.h), and as it is
constexpr size_t kMaxFaces = 120;      // faces in one SPRAY message

// ---- byte writer / reader ----
struct Writer {
    std::vector<uint8_t> b;
    bool ok = true;
    void raw(const void* p, size_t n) {
        const uint8_t* c = static_cast<const uint8_t*>(p);
        b.insert(b.end(), c, c + n);
        if (b.size() > kMaxMsg) ok = false;
    }
    void u8(uint8_t v) { raw(&v, 1); }
    void u16(uint16_t v) { uint8_t t[2] = {uint8_t(v), uint8_t(v >> 8)}; raw(t, 2); }
    void u32(uint32_t v) { uint8_t t[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}; raw(t, 4); }
    void u64(uint64_t v) { u32(uint32_t(v)); u32(uint32_t(v >> 32)); }
    void i16(int16_t v) { u16(uint16_t(v)); }
    void i32(int32_t v) { u32(uint32_t(v)); }
    void f64(double v) { uint64_t u; memcpy(&u, &v, 8); u64(u); }
    void str(const std::string& s) {
        const size_t n = s.size() < kMaxText ? s.size() : kMaxText;
        u8(uint8_t(n));
        raw(s.data(), n);
    }
};
struct Reader {
    const uint8_t* p;
    size_t n, i = 0;
    bool ok = true;
    Reader(const uint8_t* d, size_t len) : p(d), n(len) {}
    bool need(size_t k) {
        if (!ok || i > n || n - i < k) { ok = false; return false; }
        return true;
    }
    uint8_t u8() { if (!need(1)) return 0; return p[i++]; }
    uint16_t u16() { if (!need(2)) return 0; const uint16_t v = uint16_t(p[i] | p[i + 1] << 8); i += 2; return v; }
    uint32_t u32() {
        if (!need(4)) return 0;
        const uint32_t v = uint32_t(p[i]) | uint32_t(p[i + 1]) << 8 | uint32_t(p[i + 2]) << 16 | uint32_t(p[i + 3]) << 24;
        i += 4;
        return v;
    }
    uint64_t u64() { const uint64_t lo = u32(); const uint64_t hi = u32(); return lo | hi << 32; }
    int16_t i16() { return int16_t(u16()); }
    int32_t i32() { return int32_t(u32()); }
    double f64() { const uint64_t u = u64(); double d; memcpy(&d, &u, 8); return d; }
    std::string str() {
        const size_t k = u8();
        if (k > kMaxText || !need(k)) { ok = false; return {}; }
        std::string s(reinterpret_cast<const char*>(p + i), k);
        i += k;
        return s;
    }
    bool done() const { return ok && i == n; } // everything read, nothing left over
};

// ---- header ----
struct Header { uint8_t kind = 0; uint32_t epoch = 0, seq = 0; };
inline void put_header(Writer& w, uint8_t kind, uint32_t epoch, uint32_t seq) {
    w.u16(kMagic), w.u8(kProto), w.u8(kind), w.u32(epoch), w.u32(seq);
}
// false: not ours, another protocol version, or an unknown kind (the caller may still read proto from a HELLO).
inline bool get_header(Reader& r, Header& h, uint8_t* proto_out = nullptr) {
    const uint16_t m = r.u16();
    const uint8_t proto = r.u8();
    h.kind = r.u8(), h.epoch = r.u32(), h.seq = r.u32();
    if (proto_out) *proto_out = proto;
    return r.ok && m == kMagic && proto == kProto && h.kind > 0 && h.kind < KIND_MAX;
}

// ---- rotations: the 24 proper rotations a part can have, column-major ints (R[3*j+i] = row i, column j) ----
struct Rotations {
    int m[24][9];
    Rotations() {
        int n = 0;
        static const int perm[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
        for (const auto& pm : perm)
            for (int s = 0; s < 8; ++s) {
                int R[9] = {};
                for (int j = 0; j < 3; ++j) R[3 * j + pm[j]] = (s >> j & 1) ? -1 : 1;
                const int det = R[0] * (R[4] * R[8] - R[7] * R[5]) - R[3] * (R[1] * R[8] - R[7] * R[2]) +
                                R[6] * (R[1] * R[5] - R[4] * R[2]);
                if (det == 1 && n < 24) memcpy(m[n++], R, sizeof R);
            }
    }
};
inline const Rotations& rotations() { static const Rotations r; return r; }
inline int rot_index(const int R[9]) {
    for (int k = 0; k < 24; ++k)
        if (!memcmp(rotations().m[k], R, sizeof(int) * 9)) return k;
    return -1;
}

// ---- a part on the wire ----
constexpr uint16_t kUnknownPart = 0xffff; // a pulled vehicle's part the table doesn't know (only its anchor cell counts)
enum CompFlags : uint8_t { kPending = 1, kWriteChild = 2 };
struct WComp {
    uint16_t part = kUnknownPart;
    uint8_t rot = 0, t = 0;
    int16_t x = 0, y = 0, z = 0;
    uint32_t id = 0;
    uint16_t body = 0, child_body = 0, by = 0xffff;
    uint8_t flags = 0;
};
constexpr size_t kWCompSize = 21;
inline bool operator==(const WComp& a, const WComp& b) {
    return a.part == b.part && a.rot == b.rot && a.t == b.t && a.x == b.x && a.y == b.y && a.z == b.z && a.id == b.id &&
           a.body == b.body && a.child_body == b.child_body && a.by == b.by && a.flags == b.flags;
}
inline void put_comp(Writer& w, const WComp& c) {
    w.u16(c.part), w.u8(c.rot), w.u8(c.t), w.i16(c.x), w.i16(c.y), w.i16(c.z), w.u32(c.id), w.u16(c.body),
        w.u16(c.child_body), w.u16(c.by), w.u8(c.flags);
}
inline WComp get_comp(Reader& r) {
    WComp c;
    c.part = r.u16(), c.rot = r.u8(), c.t = r.u8(), c.x = r.i16(), c.y = r.i16(), c.z = r.i16(), c.id = r.u32();
    c.body = r.u16(), c.child_body = r.u16(), c.by = r.u16(), c.flags = r.u8();
    if (c.rot >= 24) r.ok = false;
    return c;
}

// ---- paint the copies in the world don't show yet ----
// what: bit 15 the part's moving half; the rest a face (its index in the definition's surface list), or one of these.
enum What : uint16_t { kFaceMax = 0x3fff, kBc = 0x7ff0, kBc2 = 0x7ff1, kBc3 = 0x7ff2, kWhole = 0x7fff, kHalf = 0x8000 };
inline bool what_ok(uint16_t w) {
    const uint16_t k = uint16_t(w & ~kHalf);
    return k <= kFaceMax || (k >= kBc && k <= kBc3) || k == kWhole;
}
struct WSpray { uint32_t part = 0; uint16_t what = 0; uint32_t rgb = 0; };
inline bool operator==(const WSpray& a, const WSpray& b) { return a.part == b.part && a.what == b.what && a.rgb == b.rgb; }
inline bool before(const WSpray& a, const WSpray& b) { return a.part != b.part ? a.part < b.part : a.what < b.what; }
inline void put_rgb(Writer& w, uint32_t c) { w.u8(uint8_t(c >> 16)), w.u8(uint8_t(c >> 8)), w.u8(uint8_t(c)); }
inline uint32_t get_rgb(Reader& r) { const uint32_t a = r.u8(), b = r.u8(), c = r.u8(); return a << 16 | b << 8 | c; }

// ---- wires, and the nodes of parts whose definitions don't list them ----
struct WLink { uint32_t id = 0; uint8_t type = 0; int16_t a[3] = {}, b[3] = {}; };
constexpr size_t kWLinkSize = 17;
inline bool operator==(const WLink& x, const WLink& y) { return x.id == y.id && x.type == y.type && !memcmp(x.a, y.a, sizeof x.a) && !memcmp(x.b, y.b, sizeof x.b); }
inline void put_link(Writer& w, const WLink& l) {
    w.u32(l.id), w.u8(l.type);
    for (int16_t v : l.a) w.i16(v);
    for (int16_t v : l.b) w.i16(v);
}
inline WLink get_link(Reader& r) {
    WLink l;
    l.id = r.u32(), l.type = r.u8();
    for (int16_t& v : l.a) v = r.i16();
    for (int16_t& v : l.b) v = r.i16();
    if (l.type > 8) r.ok = false;
    return l;
}
// at: from the part's anchor cell, turned like the part. kind: type | 0x40 a chip's | 0x80 an output.
struct WNode { uint32_t part = 0; uint8_t idx = 0; int8_t at[3] = {}; uint8_t kind = 0; std::string label; };
inline bool operator==(const WNode& a, const WNode& b) { return a.part == b.part && a.idx == b.idx && !memcmp(a.at, b.at, sizeof a.at) && a.kind == b.kind && a.label == b.label; }
inline bool node_before(const WNode& a, const WNode& b) { return a.part != b.part ? a.part < b.part : a.idx < b.idx; }
inline void put_node(Writer& w, const WNode& n) {
    w.u32(n.part), w.u8(n.idx);
    for (int8_t v : n.at) w.u8(uint8_t(v));
    w.u8(n.kind), w.str(n.label.size() <= kMaxLabel ? n.label : n.label.substr(0, kMaxLabel));
}
inline WNode get_node(Reader& r) {
    WNode n;
    n.part = r.u32(), n.idx = r.u8();
    for (int8_t& v : n.at) v = int8_t(r.u8());
    n.kind = r.u8(), n.label = r.str();
    if ((n.kind & 0x3f) > 8 || n.label.size() > kMaxLabel) r.ok = false;
    for (char c : n.label)
        if (c < 0x20 || c > 0x7e) r.ok = false; // shown on screen
    return n;
}

// ---- what a player knows of one session (the host keeps the last one it sent; a client rebuilds it) ----
struct Image {
    uint32_t session = 0, rev = 0;
    double anchor[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    int8_t moved[3] = {};       // blocks it is from where it was opened (gizmo::axes)
    std::vector<WComp> comps;   // the build
    std::vector<WComp> removed; // taken out, still in the spawned copy
    std::vector<uint32_t> gids; // the session's copies in the world
    std::vector<uint16_t> builders;
    std::vector<WSpray> sprayed; // in order (before), each part and place once
    std::vector<WLink> links;    // in order of id
    std::vector<WNode> nodes;    // in order (before)
};
// FNV-1a over everything a snapshot or a delta carries, in id order (list order may differ between host and client).
inline uint64_t checksum(const Image& im) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](const void* p, size_t n) {
        const uint8_t* c = static_cast<const uint8_t*>(p);
        for (size_t k = 0; k < n; ++k) h = (h ^ c[k]) * 1099511628211ull;
    };
    auto list = [&](std::vector<WComp> v) {
        std::sort(v.begin(), v.end(), [](const WComp& a, const WComp& b) { return a.id < b.id; });
        const uint32_t n = uint32_t(v.size());
        mix(&n, 4);
        for (const WComp& c : v) {
            Writer w;
            put_comp(w, c);
            mix(w.b.data(), w.b.size());
        }
    };
    list(im.comps);
    list(im.removed);
    std::vector<uint32_t> g = im.gids;
    std::sort(g.begin(), g.end());
    for (uint32_t x : g) mix(&x, 4);
    std::vector<uint16_t> b = im.builders;
    std::sort(b.begin(), b.end());
    for (uint16_t x : b) mix(&x, 2);
    mix(im.anchor, sizeof im.anchor), mix(im.moved, sizeof im.moved);
    for (const WSpray& s : im.sprayed) mix(&s.part, 4), mix(&s.what, 2), mix(&s.rgb, 4);
    for (const WLink& l : im.links) {
        Writer w;
        put_link(w, l);
        mix(w.b.data(), w.b.size());
    }
    for (const WNode& n : im.nodes) {
        Writer w;
        put_node(w, n);
        mix(w.b.data(), w.b.size());
    }
    return h;
}

// ---- deltas: one message carries every change of one session since the last one ----
enum Op : uint8_t { OP_ADD = 1, OP_SET, OP_DEL, OP_RADD, OP_RDEL, OP_GIDS, OP_BUILDERS, OP_ANCHOR, OP_CLEARPEND, OP_SPRAYED, OP_SPRAYED_DEL, OP_LADD, OP_LDEL, OP_NODE, OP_NODEDEL, OP_MAX };
inline int find_id(const std::vector<WComp>& v, uint32_t id) {
    for (size_t k = 0; k < v.size(); ++k)
        if (v[k].id == id) return int(k);
    return -1;
}
using IdMap = std::unordered_map<uint32_t, size_t>;
inline IdMap index_ids(const std::vector<WComp>& v) {
    IdMap m;
    m.reserve(v.size() * 2);
    for (size_t k = 0; k < v.size(); ++k) m.emplace(v[k].id, k);
    return m;
}
// The ops that turn `from` into `to`, one after the other: emit(bytes of one op). Any number of them from the start is a
// valid step on the way, so they can be spread over several messages.
template <class Emit>
void diff_ops(const Image& from, const Image& to, Emit emit) {
    Writer w;
    auto end = [&] { emit(w.b); w = Writer{}; };
    const IdMap fc = index_ids(from.comps), tc = index_ids(to.comps), fr = index_ids(from.removed), tr = index_ids(to.removed);
    // Many parts lost their pending flag at once (a respawn): one op, then only what differs besides.
    size_t cleared = 0;
    bool to_has_pending = false;
    for (const WComp& c : to.comps) to_has_pending = to_has_pending || (c.flags & kPending);
    for (const WComp& c : from.comps) {
        const auto k = tc.find(c.id);
        if (k != tc.end() && (c.flags & kPending) && !(to.comps[k->second].flags & kPending)) ++cleared;
    }
    const bool clear = cleared > 4 && !to_has_pending;
    if (clear) w.u8(OP_CLEARPEND), end();
    for (const WComp& c : from.comps)
        if (!tc.count(c.id)) w.u8(OP_DEL), w.u32(c.id), end();
    for (const WComp& c : to.comps) {
        const auto k = fc.find(c.id);
        if (k == fc.end()) { w.u8(OP_ADD), put_comp(w, c), end(); continue; }
        WComp old = from.comps[k->second];
        if (clear) old.flags &= uint8_t(~kPending);
        if (!(old == c)) w.u8(OP_SET), put_comp(w, c), end();
    }
    for (const WComp& c : from.removed)
        if (!tr.count(c.id)) w.u8(OP_RDEL), w.u32(c.id), end();
    for (const WComp& c : to.removed) {
        const auto k = fr.find(c.id);
        if (k == fr.end() || !(from.removed[k->second] == c)) {
            if (k != fr.end()) w.u8(OP_RDEL), w.u32(c.id), end();
            w.u8(OP_RADD), put_comp(w, c), end();
        }
    }
    if (from.gids != to.gids) {
        w.u8(OP_GIDS), w.u8(uint8_t(std::min(to.gids.size(), kMaxGids)));
        for (size_t k = 0; k < to.gids.size() && k < kMaxGids; ++k) w.u32(to.gids[k]);
        end();
    }
    if (from.builders != to.builders) {
        w.u8(OP_BUILDERS), w.u8(uint8_t(std::min(to.builders.size(), kMaxBuilders)));
        for (size_t k = 0; k < to.builders.size() && k < kMaxBuilders; ++k) w.u16(to.builders[k]);
        end();
    }
    if (memcmp(from.anchor, to.anchor, sizeof from.anchor) || memcmp(from.moved, to.moved, sizeof from.moved)) {
        w.u8(OP_ANCHOR);
        for (double d : to.anchor) w.f64(d);
        for (int8_t d : to.moved) w.u8(uint8_t(d));
        end();
    }
    if (!(from.sprayed == to.sprayed)) {
        constexpr size_t kPer = 140;
        std::vector<WSpray> set, del;
        size_t i = 0, k = 0;
        while (i < from.sprayed.size() || k < to.sprayed.size()) {
            if (k == to.sprayed.size() || (i < from.sprayed.size() && before(from.sprayed[i], to.sprayed[k]))) { del.push_back(from.sprayed[i++]); continue; }
            if (i == from.sprayed.size() || before(to.sprayed[k], from.sprayed[i])) { set.push_back(to.sprayed[k++]); continue; }
            if (from.sprayed[i].rgb != to.sprayed[k].rgb) set.push_back(to.sprayed[k]);
            ++i, ++k;
        }
        for (size_t a = 0; a < del.size(); a += kPer) {
            const size_t n = std::min(kPer, del.size() - a);
            w.u8(OP_SPRAYED_DEL), w.u8(uint8_t(n));
            for (size_t j = 0; j < n; ++j) w.u32(del[a + j].part), w.u16(del[a + j].what);
            end();
        }
        std::stable_sort(set.begin(), set.end(), [](const WSpray& a, const WSpray& b) { return a.rgb < b.rgb; });
        for (size_t a = 0; a < set.size();) { // one op per colour
            size_t n = 1;
            while (n < kPer && a + n < set.size() && set[a + n].rgb == set[a].rgb) ++n;
            w.u8(OP_SPRAYED), put_rgb(w, set[a].rgb), w.u8(uint8_t(n));
            for (size_t j = 0; j < n; ++j) w.u32(set[a + j].part), w.u16(set[a + j].what);
            end();
            a += n;
        }
    }
    if (!(from.links == to.links)) {
        size_t i = 0, k = 0;
        std::vector<const WLink*> add;
        while (i < from.links.size() || k < to.links.size()) {
            if (k == to.links.size() || (i < from.links.size() && from.links[i].id < to.links[k].id)) { w.u8(OP_LDEL), w.u32(from.links[i++].id), end(); continue; }
            if (i == from.links.size() || to.links[k].id < from.links[i].id) { add.push_back(&to.links[k++]); continue; }
            if (!(from.links[i] == to.links[k])) w.u8(OP_LDEL), w.u32(from.links[i].id), end(), add.push_back(&to.links[k]);
            ++i, ++k;
        }
        for (const WLink* l : add) w.u8(OP_LADD), put_link(w, *l), end();
    }
    if (!(from.nodes == to.nodes)) { // a part's nodes come and go together
        size_t i = 0, k = 0;
        auto part_end = [](const std::vector<WNode>& v, size_t at) {
            size_t e = at;
            while (e < v.size() && v[e].part == v[at].part) ++e;
            return e;
        };
        while (i < from.nodes.size() || k < to.nodes.size()) {
            const bool old = i < from.nodes.size() && (k == to.nodes.size() || from.nodes[i].part <= to.nodes[k].part);
            const bool now = k < to.nodes.size() && (i == from.nodes.size() || to.nodes[k].part <= from.nodes[i].part);
            const size_t ie = old ? part_end(from.nodes, i) : i, ke = now ? part_end(to.nodes, k) : k;
            const bool same = old && now && ie - i == ke - k && std::equal(from.nodes.begin() + ptrdiff_t(i), from.nodes.begin() + ptrdiff_t(ie), to.nodes.begin() + ptrdiff_t(k));
            if (old && !same) w.u8(OP_NODEDEL), w.u32(from.nodes[i].part), end();
            if (now && !same)
                for (size_t j = k; j < ke; ++j) w.u8(OP_NODE), put_node(w, to.nodes[j]), end();
            i = ie, k = ke;
        }
    }
}
// The same as DELTA messages (header with seq 0, session, rev counted up from from.rev), as many as it takes. Empty: no
// change. One message holds about 38 parts.
inline void put_deltas(std::vector<std::vector<uint8_t>>& out, uint32_t epoch, const Image& from, const Image& to) {
    out.clear();
    uint32_t rev = from.rev;
    diff_ops(from, to, [&](const std::vector<uint8_t>& op) {
        if (out.empty() || out.back().size() + op.size() > kMaxMsg) {
            Writer w;
            put_header(w, DELTA, epoch, 0);
            w.u32(to.session), w.u32(++rev);
            out.push_back(std::move(w.b));
        }
        out.back().insert(out.back().end(), op.begin(), op.end());
    });
}
// Applies a delta body to `im`. false: malformed, or it names a part that isn't there (the replica is out of step).
inline bool apply_diff(Reader& r, Image& im) {
    while (r.ok && r.i < r.n) {
        const uint8_t op = r.u8();
        switch (op) {
        case OP_CLEARPEND:
            for (WComp& c : im.comps) c.flags &= uint8_t(~kPending);
            break;
        case OP_ADD: {
            const WComp c = get_comp(r);
            if (!r.ok || find_id(im.comps, c.id) >= 0 || im.comps.size() >= kMaxComps) return false;
            im.comps.push_back(c);
            break;
        }
        case OP_SET: {
            const WComp c = get_comp(r);
            const int k = find_id(im.comps, c.id);
            if (!r.ok || k < 0) return false;
            im.comps[size_t(k)] = c;
            break;
        }
        case OP_DEL: {
            const int k = find_id(im.comps, r.u32());
            if (!r.ok || k < 0) return false;
            im.comps.erase(im.comps.begin() + k);
            break;
        }
        case OP_RADD: {
            const WComp c = get_comp(r);
            if (!r.ok || find_id(im.removed, c.id) >= 0 || im.removed.size() >= kMaxComps) return false;
            im.removed.push_back(c);
            break;
        }
        case OP_RDEL: {
            const int k = find_id(im.removed, r.u32());
            if (!r.ok || k < 0) return false;
            im.removed.erase(im.removed.begin() + k);
            break;
        }
        case OP_GIDS: {
            const size_t n = r.u8();
            if (n > kMaxGids) return false;
            im.gids.clear();
            for (size_t k = 0; k < n; ++k) im.gids.push_back(r.u32());
            break;
        }
        case OP_BUILDERS: {
            const size_t n = r.u8();
            if (n > kMaxBuilders) return false;
            im.builders.clear();
            for (size_t k = 0; k < n; ++k) im.builders.push_back(r.u16());
            break;
        }
        case OP_ANCHOR:
            for (double& d : im.anchor) d = r.f64();
            for (int8_t& d : im.moved) d = int8_t(r.u8());
            break;
        case OP_SPRAYED: case OP_SPRAYED_DEL: {
            const uint32_t rgb = op == OP_SPRAYED ? get_rgb(r) : 0;
            const size_t n = r.u8();
            for (size_t k = 0; k < n; ++k) {
                WSpray s;
                s.part = r.u32(), s.what = r.u16(), s.rgb = rgb;
                if (!r.ok || !what_ok(s.what)) return false;
                const auto at = std::lower_bound(im.sprayed.begin(), im.sprayed.end(), s, before);
                const bool has = at != im.sprayed.end() && !before(s, *at);
                if (op == OP_SPRAYED_DEL) {
                    if (!has) return false;
                    im.sprayed.erase(at);
                } else if (has) {
                    at->rgb = rgb;
                } else {
                    if (im.sprayed.size() >= kMaxSprayed) return false;
                    im.sprayed.insert(at, s);
                }
            }
            break;
        }
        case OP_LADD: {
            const WLink l = get_link(r);
            const auto at = std::lower_bound(im.links.begin(), im.links.end(), l, [](const WLink& a, const WLink& b) { return a.id < b.id; });
            if (!r.ok || (at != im.links.end() && at->id == l.id) || im.links.size() >= kMaxLinks) return false;
            im.links.insert(at, l);
            break;
        }
        case OP_LDEL: {
            WLink l;
            l.id = r.u32();
            const auto at = std::lower_bound(im.links.begin(), im.links.end(), l, [](const WLink& a, const WLink& b) { return a.id < b.id; });
            if (!r.ok || at == im.links.end() || at->id != l.id) return false;
            im.links.erase(at);
            break;
        }
        case OP_NODE: {
            WNode n = get_node(r);
            const auto at = std::lower_bound(im.nodes.begin(), im.nodes.end(), n, [](const WNode& a, const WNode& b) { return node_before(a, b); });
            if (!r.ok || (at != im.nodes.end() && !node_before(n, *at)) || im.nodes.size() >= kMaxNodes) return false;
            im.nodes.insert(at, std::move(n));
            break;
        }
        case OP_NODEDEL: {
            const uint32_t part = r.u32();
            if (!r.ok || !std::erase_if(im.nodes, [&](const WNode& n) { return n.part == part; })) return false;
            break;
        }
        default: return false;
        }
    }
    return r.done();
}

// ---- snapshots: a session in several messages, all at one rev ----
// Appends the encoded messages (headers with seq 0: the sender fills seq when it sends) to `out`.
inline void put_snapshot(std::vector<std::vector<uint8_t>>& out, uint32_t epoch, const Image& im) {
    {
        Writer w;
        put_header(w, SNAP_BEGIN, epoch, 0);
        w.u32(im.session), w.u32(im.rev);
        for (double d : im.anchor) w.f64(d);
        for (int8_t d : im.moved) w.u8(uint8_t(d));
        w.u32(uint32_t(im.comps.size())), w.u32(uint32_t(im.removed.size())), w.u32(uint32_t(im.sprayed.size()));
        w.u32(uint32_t(im.links.size())), w.u32(uint32_t(im.nodes.size()));
        w.u8(uint8_t(std::min(im.gids.size(), kMaxGids)));
        for (size_t k = 0; k < im.gids.size() && k < kMaxGids; ++k) w.u32(im.gids[k]);
        w.u8(uint8_t(std::min(im.builders.size(), kMaxBuilders)));
        for (size_t k = 0; k < im.builders.size() && k < kMaxBuilders; ++k) w.u16(im.builders[k]);
        out.push_back(std::move(w.b));
    }
    constexpr size_t kPer = (kMaxMsg - kHeader - 11) / kWCompSize;
    for (int list = 0; list < 2; ++list) {
        const std::vector<WComp>& v = list ? im.removed : im.comps;
        for (size_t first = 0; first < v.size(); first += kPer) {
            const size_t n = std::min(kPer, v.size() - first);
            Writer w;
            put_header(w, SNAP_COMPS, epoch, 0);
            w.u32(im.session), w.u32(im.rev), w.u8(uint8_t(list)), w.u16(uint16_t(n));
            for (size_t k = 0; k < n; ++k) put_comp(w, v[first + k]);
            out.push_back(std::move(w.b));
        }
    }
    constexpr size_t kPerSpray = (kMaxMsg - kHeader - 11) / 9;
    for (size_t first = 0; first < im.sprayed.size(); first += kPerSpray) {
        const size_t n = std::min(kPerSpray, im.sprayed.size() - first);
        Writer w;
        put_header(w, SNAP_COMPS, epoch, 0);
        w.u32(im.session), w.u32(im.rev), w.u8(2), w.u16(uint16_t(n));
        for (size_t k = 0; k < n; ++k) w.u32(im.sprayed[first + k].part), w.u16(im.sprayed[first + k].what), put_rgb(w, im.sprayed[first + k].rgb);
        out.push_back(std::move(w.b));
    }
    constexpr size_t kPerLink = (kMaxMsg - kHeader - 11) / kWLinkSize;
    for (size_t first = 0; first < im.links.size(); first += kPerLink) {
        const size_t n = std::min(kPerLink, im.links.size() - first);
        Writer w;
        put_header(w, SNAP_COMPS, epoch, 0);
        w.u32(im.session), w.u32(im.rev), w.u8(3), w.u16(uint16_t(n));
        for (size_t k = 0; k < n; ++k) put_link(w, im.links[first + k]);
        out.push_back(std::move(w.b));
    }
    constexpr size_t kPerNode = (kMaxMsg - kHeader - 11) / (10 + kMaxLabel);
    for (size_t first = 0; first < im.nodes.size(); first += kPerNode) {
        const size_t n = std::min(kPerNode, im.nodes.size() - first);
        Writer w;
        put_header(w, SNAP_COMPS, epoch, 0);
        w.u32(im.session), w.u32(im.rev), w.u8(4), w.u16(uint16_t(n));
        for (size_t k = 0; k < n; ++k) put_node(w, im.nodes[first + k]);
        out.push_back(std::move(w.b));
    }
    Writer w;
    put_header(w, SNAP_END, epoch, 0);
    w.u32(im.session), w.u32(im.rev), w.u64(checksum(im));
    out.push_back(std::move(w.b));
}
// A client's snapshot being assembled (applied only at SNAP_END with a matching checksum).
struct SnapBuild {
    bool active = false;
    Image im;
    uint32_t want_comps = 0, want_removed = 0, want_sprayed = 0, want_links = 0, want_nodes = 0;
};
// Feed one snapshot message body (after the header). Returns 1 when complete and valid (result in sb.im), 0 when more
// is needed, -1 on any error (the snapshot is dropped).
inline int feed_snapshot(SnapBuild& sb, uint8_t kind, Reader& r) {
    if (kind == SNAP_BEGIN) {
        sb = SnapBuild{};
        sb.active = true;
        sb.im.session = r.u32(), sb.im.rev = r.u32();
        for (double& d : sb.im.anchor) d = r.f64();
        for (int8_t& d : sb.im.moved) d = int8_t(r.u8());
        sb.want_comps = r.u32(), sb.want_removed = r.u32(), sb.want_sprayed = r.u32();
        sb.want_links = r.u32(), sb.want_nodes = r.u32();
        const size_t ng = r.u8();
        if (ng > kMaxGids) return sb.active = false, -1;
        for (size_t k = 0; k < ng; ++k) sb.im.gids.push_back(r.u32());
        const size_t nb = r.u8();
        if (nb > kMaxBuilders) return sb.active = false, -1;
        for (size_t k = 0; k < nb; ++k) sb.im.builders.push_back(r.u16());
        if (!r.done() || sb.want_comps > kMaxComps || sb.want_removed > kMaxComps || sb.want_sprayed > kMaxSprayed || sb.want_links > kMaxLinks || sb.want_nodes > kMaxNodes) return sb.active = false, -1;
        return 0;
    }
    if (!sb.active) return -1;
    const uint32_t session = r.u32(), rev = r.u32();
    if (session != sb.im.session || rev != sb.im.rev) return sb.active = false, -1;
    if (kind == SNAP_COMPS) {
        const uint8_t list = r.u8();
        const size_t n = r.u16();
        if (list > 4) return sb.active = false, -1;
        if (list == 3) {
            std::vector<WLink>& v = sb.im.links;
            if (v.size() + n > sb.want_links) return sb.active = false, -1;
            for (size_t k = 0; k < n; ++k) {
                const WLink l = get_link(r);
                if (!r.ok || (!v.empty() && v.back().id >= l.id)) return sb.active = false, -1;
                v.push_back(l);
            }
            if (!r.done()) return sb.active = false, -1;
            return 0;
        }
        if (list == 4) {
            std::vector<WNode>& v = sb.im.nodes;
            if (v.size() + n > sb.want_nodes) return sb.active = false, -1;
            for (size_t k = 0; k < n; ++k) {
                WNode q = get_node(r);
                if (!r.ok || (!v.empty() && !node_before(v.back(), q))) return sb.active = false, -1;
                v.push_back(std::move(q));
            }
            if (!r.done()) return sb.active = false, -1;
            return 0;
        }
        if (list == 2) {
            std::vector<WSpray>& v = sb.im.sprayed;
            if (v.size() + n > sb.want_sprayed) return sb.active = false, -1;
            for (size_t k = 0; k < n; ++k) {
                WSpray s;
                s.part = r.u32(), s.what = r.u16(), s.rgb = get_rgb(r);
                if (!r.ok || !what_ok(s.what) || (!v.empty() && !before(v.back(), s))) return sb.active = false, -1;
                v.push_back(s);
            }
            if (!r.done()) return sb.active = false, -1;
            return 0;
        }
        std::vector<WComp>& v = list ? sb.im.removed : sb.im.comps;
        const uint32_t want = list ? sb.want_removed : sb.want_comps;
        if (n > want || v.size() + n > want) return sb.active = false, -1;
        for (size_t k = 0; k < n; ++k) v.push_back(get_comp(r));
        if (!r.done()) return sb.active = false, -1;
        return 0;
    }
    if (kind == SNAP_END) {
        const uint64_t sum = r.u64();
        sb.active = false;
        if (!r.done() || sb.im.comps.size() != sb.want_comps || sb.im.removed.size() != sb.want_removed || sb.im.sprayed.size() != sb.want_sprayed ||
            sb.im.links.size() != sb.want_links || sb.im.nodes.size() != sb.want_nodes) return -1;
        return checksum(sb.im) == sum ? 1 : -1;
    }
    return sb.active = false, -1;
}

// ---- requests and replies ----
struct WReq {
    uint32_t req_id = 0;
    uint8_t op = 0;
    uint32_t session = 0;
    int32_t part = -1;
    uint8_t rot = 0, t = 0; // t: mirror bits
    int32_t vp[3] = {}, cell[3] = {};
    uint8_t axis = 0;
    int8_t out = 1;
    bool has_anchor = false;
    double anchor[16] = {};
    uint32_t vid = 0;
    bool force = false;
    uint32_t aim_id = 0; // place: the part whose face was aimed at; remove: the part aimed at (0 = not given)
    uint32_t rev = 0;    // the client's replica rev when it aimed (logged by the host)
    bool drag = false;   // place, remove: from vp / cell to end
    int32_t end[3] = {};
    uint8_t sym = 0;     // mirror plane: 0 none, 1-3 across x, y, z
    int32_t sym_c2 = 0;  // where, in half cells
};
inline void put_req(Writer& w, const WReq& q) {
    w.u32(q.req_id), w.u8(q.op), w.u32(q.session), w.i32(q.part), w.u8(q.rot), w.u8(q.t);
    for (int k = 0; k < 3; ++k) w.i32(q.vp[k]);
    for (int k = 0; k < 3; ++k) w.i32(q.cell[k]);
    w.u8(q.axis), w.u8(uint8_t(q.out)), w.u8(q.has_anchor ? 1 : 0);
    if (q.has_anchor)
        for (double d : q.anchor) w.f64(d);
    w.u32(q.vid), w.u8(q.force ? 1 : 0), w.u32(q.aim_id), w.u32(q.rev);
    w.u8(q.drag ? 1 : 0);
    for (int k = 0; k < 3; ++k) w.i32(q.end[k]);
    w.u8(q.sym), w.i32(q.sym_c2);
}
inline bool get_req(Reader& r, WReq& q) {
    q.req_id = r.u32(), q.op = r.u8(), q.session = r.u32(), q.part = r.i32(), q.rot = r.u8(), q.t = r.u8();
    for (int k = 0; k < 3; ++k) q.vp[k] = r.i32();
    for (int k = 0; k < 3; ++k) q.cell[k] = r.i32();
    q.axis = r.u8(), q.out = int8_t(r.u8());
    const uint8_t ha = r.u8();
    if (ha > 1) return false;
    q.has_anchor = ha == 1;
    if (q.has_anchor)
        for (double& d : q.anchor) d = r.f64();
    q.vid = r.u32();
    const uint8_t f = r.u8();
    if (f > 1) return false;
    q.force = f == 1;
    q.aim_id = r.u32(), q.rev = r.u32();
    const uint8_t dr = r.u8();
    if (dr > 1) return false;
    q.drag = dr == 1;
    for (int k = 0; k < 3; ++k) q.end[k] = r.i32();
    q.sym = r.u8(), q.sym_c2 = r.i32();
    return r.done() && q.rot < 24 && q.t < 8 && q.sym <= 3;
}
struct WReply {
    uint32_t req_id = 0;
    bool ok = false;
    uint32_t session = 0;
    std::string msg;
    std::vector<std::array<int32_t, 3>> clash; // a refused release: the cells inside another vehicle (capped)
    uint32_t clash_ms = 0;
    uint32_t value = 0; // eyedrop: the colour; settings: their size in all
    uint32_t ver = 0;
    std::string blob;   // settings: one page (never together with a clash)
};
inline void put_reply(Writer& w, const WReply& p) {
    w.u32(p.req_id), w.u8(p.ok ? 1 : 0), w.u32(p.session), w.str(p.msg);
    const size_t n = std::min(p.clash.size(), kMaxClash);
    w.u8(uint8_t(n));
    for (size_t k = 0; k < n; ++k) w.i32(p.clash[k][0]), w.i32(p.clash[k][1]), w.i32(p.clash[k][2]);
    w.u32(p.clash_ms), w.u32(p.value), w.u32(p.ver);
    const size_t m = n ? 0 : std::min(p.blob.size(), kMaxBlob);
    w.u16(uint16_t(m)), w.raw(p.blob.data(), m);
}
inline bool get_reply(Reader& r, WReply& p) {
    p.req_id = r.u32();
    const uint8_t ok = r.u8();
    if (ok > 1) return false;
    p.ok = ok == 1, p.session = r.u32(), p.msg = r.str();
    const size_t n = r.u8();
    if (n > kMaxClash) return false;
    for (size_t k = 0; k < n; ++k) {
        const int32_t x = r.i32(), y = r.i32(), z = r.i32();
        p.clash.push_back({x, y, z});
    }
    p.clash_ms = r.u32(), p.value = r.u32(), p.ver = r.u32();
    const size_t m = r.u16();
    if (m > kMaxBlob || (m && n) || !r.need(m)) return false;
    p.blob.assign(reinterpret_cast<const char*>(r.p + r.i), m);
    r.i += m;
    return r.done();
}
// ---- whole vehicle files ----
// To the host (load): the player sends the pieces in order, some ahead of the host's XACK, and goes back to what the host
// has when no answer comes; then a REQ load names the transfer. From the host (save): the REPLY to a REQ save names one,
// and the player asks for its pieces with XGET.
struct WPut { uint32_t id = 0, size = 0, raw = 0, sum = 0, at = 0; std::string bytes; }; // size: packed; raw, sum: the file
inline size_t piece(uint32_t size, uint32_t at) { return at < size ? std::min<size_t>(kChunk, size - at) : 0; }
inline void put_bytes(Writer& w, const std::string& s) { w.u16(uint16_t(s.size())), w.raw(s.data(), s.size()); }
inline bool get_bytes(Reader& r, std::string& s) {
    const size_t n = r.u16();
    if (!n || n > kChunk || !r.need(n)) return false;
    s.assign(reinterpret_cast<const char*>(r.p + r.i), n);
    r.i += n;
    return r.done();
}
inline void put_put(Writer& w, const WPut& p) { w.u32(p.id), w.u32(p.size), w.u32(p.raw), w.u32(p.sum), w.u32(p.at), put_bytes(w, p.bytes); }
inline bool get_put(Reader& r, WPut& p) {
    p.id = r.u32(), p.size = r.u32(), p.raw = r.u32(), p.sum = r.u32(), p.at = r.u32();
    return get_bytes(r, p.bytes) && p.id && p.size && p.size <= kMaxPacked && p.raw && p.raw <= kMaxVehicle && p.at % kChunk == 0 && p.bytes.size() == piece(p.size, p.at);
}
struct WAck { uint32_t id = 0, have = 0; };
inline void put_ack(Writer& w, const WAck& a) { w.u32(a.id), w.u32(a.have); }
inline bool get_ack(Reader& r, WAck& a) { a.id = r.u32(), a.have = r.u32(); return r.done(); }
constexpr uint32_t kMaxGet = 64;
struct WGet { uint32_t id = 0, at = 0; uint8_t n = 0; }; // n pieces from `at` on
inline void put_get(Writer& w, const WGet& g) { w.u32(g.id), w.u32(g.at), w.u8(g.n); }
inline bool get_get(Reader& r, WGet& g) { g.id = r.u32(), g.at = r.u32(), g.n = r.u8(); return r.done() && g.n && g.n <= kMaxGet && g.at % kChunk == 0 && g.at < kMaxPacked; }
struct WData { uint32_t id = 0, at = 0; std::string bytes; };
inline void put_data(Writer& w, const WData& d) { w.u32(d.id), w.u32(d.at), put_bytes(w, d.bytes); }
inline bool get_data(Reader& r, WData& d) { d.id = r.u32(), d.at = r.u32(); return get_bytes(r, d.bytes) && d.at % kChunk == 0; }
// The parts from mods. A part number from kFirstKind on in WComp and WReq is one of the host's own numbering; KINDS says what
// it stands for, before anything uses it, and again when its price or lock changes. print: the fingerprint of its shape
// (mod_pool.h). A player without that very part asks for the shape (KGET, a few at once); it comes in pieces (KDATA), made
// small (pack.h).
constexpr size_t kMaxAsk = 32;
constexpr uint32_t kMaxShape = 1u << 20;
constexpr size_t kMaxKindName = 80;
struct WKind { uint16_t n = 0; uint64_t print = 0; int32_t price = -1; uint8_t open = 0; std::string name; };
// As many as fit in one message, from `at` on (moved past them).
inline void put_kinds(Writer& w, const std::vector<WKind>& v, size_t& at) {
    const size_t count = w.b.size();
    w.u8(0);
    for (int n = 0; at < v.size() && n < 255 && w.b.size() + 17 + kMaxKindName <= kMaxMsg; ++at, w.b[count] = uint8_t(++n))
        w.u16(v[at].n), w.u64(v[at].print), w.i32(v[at].price), w.u8(v[at].open), w.str(v[at].name);
}
inline bool get_kinds(Reader& r, std::vector<WKind>& v) {
    v.resize(r.u8());
    for (WKind& k : v) {
        k.n = r.u16(), k.print = r.u64(), k.price = r.i32(), k.open = r.u8(), k.name = r.str();
        if (!r.ok || k.name.empty() || k.name.size() > kMaxKindName || k.open > 1) return false;
    }
    return r.done();
}
inline void put_ask(Writer& w, const std::vector<uint16_t>& v) {
    const size_t n = std::min(v.size(), kMaxAsk);
    w.u8(uint8_t(n));
    for (size_t k = 0; k < n; ++k) w.u16(v[k]);
}
inline bool get_ask(Reader& r, std::vector<uint16_t>& v) {
    const size_t n = r.u8();
    if (!n || n > kMaxAsk) return false;
    v.resize(n);
    for (uint16_t& k : v) k = r.u16();
    return r.done();
}
struct WShape { uint16_t n = 0; uint32_t size = 0, raw = 0, at = 0; std::string bytes; };
inline void put_shape(Writer& w, const WShape& s) { w.u16(s.n), w.u32(s.size), w.u32(s.raw), w.u32(s.at), put_bytes(w, s.bytes); }
inline bool get_shape(Reader& r, WShape& s) {
    s.n = r.u16(), s.size = r.u32(), s.raw = r.u32(), s.at = r.u32();
    return get_bytes(r, s.bytes) && s.size && s.size <= kMaxShape && s.raw && s.raw <= kMaxShape && s.at % kChunk == 0 && s.at < s.size && s.bytes.size() == piece(s.size, s.at);
}
// One setting of one part (props::kDefs) to what was typed or chosen. Answered with a REPLY like a REQ.
struct WSetReq { uint32_t req_id = 0, session = 0, part = 0; uint16_t key = 0; std::string text; };
inline void put_set(Writer& w, const WSetReq& q) { w.u32(q.req_id), w.u32(q.session), w.u32(q.part), w.u16(q.key), w.str(q.text); }
inline bool get_set(Reader& r, WSetReq& q) {
    q.req_id = r.u32(), q.session = r.u32(), q.part = r.u32(), q.key = r.u16(), q.text = r.str();
    for (const char c : q.text)
        if (c < 0x20 || c > 0x7e) return false;
    return r.done();
}
// Part of a spray stroke: these faces in one colour, each with how much of it (255 covers; less mixes with what is
// there). Answered with a REPLY like a REQ.
struct Face {
    uint32_t part = 0;
    uint16_t what = 0;
    uint8_t amount = 255;
};
inline bool operator==(const Face& a, const Face& b) { return a.part == b.part && a.what == b.what && a.amount == b.amount; }
struct WSprayReq {
    uint32_t req_id = 0, session = 0, stroke = 0; // stroke: messages with the same number are one undo step
    uint32_t rgb = 0;
    std::vector<Face> faces;
};
inline void put_spray(Writer& w, const WSprayReq& q) {
    const size_t n = std::min(q.faces.size(), kMaxFaces);
    w.u32(q.req_id), w.u32(q.session), w.u32(q.stroke), w.u8(0), put_rgb(w, q.rgb), w.u8(uint8_t(n));
    for (size_t k = 0; k < n; ++k) w.u32(q.faces[k].part), w.u16(q.faces[k].what), w.u8(q.faces[k].amount);
}
inline bool get_spray(Reader& r, WSprayReq& q) {
    q.req_id = r.u32(), q.session = r.u32(), q.stroke = r.u32();
    if (r.u8() != 0) return false;
    q.rgb = get_rgb(r);
    const size_t n = r.u8();
    if (!n || n > kMaxFaces) return false;
    for (size_t k = 0; k < n; ++k) {
        const uint32_t part = r.u32();
        const uint16_t what = r.u16();
        const uint8_t amount = r.u8();
        if (!what_ok(what) || !amount) return false;
        q.faces.push_back({part, what, amount});
    }
    return r.done();
}

// The largest reply and perms messages must fit one message.
static_assert(kHeader + 4 + 1 + 4 + 1 + kMaxText + 1 + kMaxClash * 12 + 14 <= kMaxMsg, "reply too big");
static_assert(kHeader + 4 + 1 + 4 + 1 + kMaxText + 1 + 14 + kMaxBlob <= kMaxMsg, "settings page too big");
static_assert(kHeader + 17 + kMaxFaces * 7 <= kMaxMsg, "spray too big");
static_assert(kHeader + 8 + 128 + 20 + 1 + kMaxGids * 4 + 1 + kMaxBuilders * 2 <= kMaxMsg, "snapshot start too big");
static_assert(kHeader + 4 + 2 + 1 + 1 + kMaxText + 2 + 512 <= kMaxMsg, "welcome too big");
static_assert(kHeader + 4 + 1 + kMaxText + 1 + kMaxHelloReps * 8 <= kMaxMsg, "hello too big");

// ---- hello / welcome / perms / refuse / note / resync / end ----
struct WHello {
    uint32_t nonce = 0; // echoed by the WELCOME or REFUSE that answers it (an answer to an older HELLO is ignored)
    std::string version;
    std::vector<std::pair<uint32_t, uint32_t>> have; // (session, rev) of replicas the client still holds
};
inline void put_hello(Writer& w, const WHello& h) {
    w.u32(h.nonce), w.str(h.version);
    const size_t n = std::min(h.have.size(), kMaxHelloReps);
    w.u8(uint8_t(n));
    for (size_t k = 0; k < n; ++k) w.u32(h.have[k].first), w.u32(h.have[k].second);
}
inline bool get_hello(Reader& r, WHello& h) {
    h.nonce = r.u32(), h.version = r.str();
    const size_t n = r.u8();
    if (n > kMaxHelloReps) return false;
    for (size_t k = 0; k < n; ++k) {
        const uint32_t s = r.u32(), v = r.u32();
        h.have.push_back({s, v});
    }
    return r.done();
}
enum PermBits : uint8_t { kCanBuild = 1, kAdmin = 2, kSpawning = 4 };
struct WPerms {
    uint16_t builder = 0; // the client's builder id on this host
    uint8_t bits = 0;
    std::string host_version;
    std::vector<uint8_t> unlocked; // one bit per part of the host's table (bit k = part k), empty = all
};
inline void put_perms(Writer& w, const WPerms& p) {
    w.u16(p.builder), w.u8(p.bits), w.str(p.host_version), w.u16(uint16_t(std::min<size_t>(p.unlocked.size(), 512)));
    w.raw(p.unlocked.data(), std::min<size_t>(p.unlocked.size(), 512));
}
inline bool get_perms(Reader& r, WPerms& p) {
    p.builder = r.u16(), p.bits = r.u8(), p.host_version = r.str();
    const size_t n = r.u16();
    if (n > 512 || !r.need(n)) return false;
    p.unlocked.assign(r.p + r.i, r.p + r.i + n);
    r.i += n;
    return r.done();
}

} // namespace wire
