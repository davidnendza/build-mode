// Drag placing and mirroring: which pieces a click or a drag places, and which of them fit.
// Pure C++ (no game or Windows code): the host and every player compute the same list from the same request, and
// tools/fuzz/test_pieces.cpp tests it. Rules copied from the workbench editor (static RE 2026-12-22).
#pragma once
#include "parts_ex.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace geo {
struct Vox { int x, y, z; };
inline bool operator==(const Vox& a, const Vox& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
inline int vax(const Vox& v, int k) { return k == 0 ? v.x : k == 1 ? v.y : v.z; }
inline void vset(Vox& v, int k, int x) { (k == 0 ? v.x : k == 1 ? v.y : v.z) = x; }
inline uint64_t cell_key(const Vox& v) {
    return (uint64_t(uint32_t(v.x) & 0x1fffff) << 42) | (uint64_t(uint32_t(v.y) & 0x1fffff) << 21) | uint64_t(uint32_t(v.z) & 0x1fffff);
}
inline void rot_apply(const int R[9], const int in[3], int out[3]) {
    for (int i = 0; i < 3; ++i) out[i] = R[i] * in[0] + R[3 + i] * in[1] + R[6 + i] * in[2];
}
// Cell i of a part at vp: vp + R * Mir(t) * voxel i.
inline Vox part_cell(const parts::PartDef* def, const int R[9], uint8_t t, const Vox& vp, int i) {
    const int l[3] = {(t & 1) ? -def->vox[i][0] : def->vox[i][0], (t & 2) ? -def->vox[i][1] : def->vox[i][1],
                      (t & 4) ? -def->vox[i][2] : def->vox[i][2]};
    int w[3];
    rot_apply(R, l, w);
    return {vp.x + w[0], vp.y + w[1], vp.z + w[2]};
}

constexpr int kMaxDrag = 63;        // cells from the start of a drag to its end, along each axis
constexpr size_t kMaxPieces = 1024; // one drag places or removes at most this many
struct Piece { const parts::PartDef* def; uint8_t t; Vox vp; };

// Which of the build's axes a drag repeats the part along.
inline void drag_mask(const parts::PartDef* def, const int R[9], int mask[3]) {
    const uint8_t f = parts::ex(def).drag;
    for (int i = 0; i < 3; ++i) {
        mask[i] = 0;
        for (int k = 0; k < 3; ++k)
            if (f >> k & 1) mask[i] |= std::abs(R[3 * k + i]);
    }
}
inline void size_of(const parts::PartDef* def, int n[3]) {
    for (int k = 0; k < 3; ++k) n[k] = def->max[k] - def->min[k] + 1;
}
// The pieces from S to E for a part held with mirror bits t0: S first, everything inside the box of S and E.
inline void drag_list(const parts::PartDef* def, const int R0[9], uint8_t t0, const Vox& S, const Vox& E, std::vector<Piece>& out) {
    out.clear();
    out.push_back({def, t0, S});
    int R[9]; // R0 * Mir(t0): a mirrored part repeats along its mirrored axes
    for (int k = 0; k < 9; ++k) R[k] = (t0 >> (k / 3) & 1) ? -R0[k] : R0[k];
    int e[3], n[3];
    for (int k = 0; k < 3; ++k) e[k] = vax(E, k) - vax(S, k);
    size_of(def, n);
    if (!e[0] && !e[1] && !e[2]) return;
    const uint8_t b = parts::ex(def).block;
    auto inside = [&](const int o[3]) {
        for (int k = 0; k < 3; ++k)
            if (o[k] < std::min(0, e[k]) || o[k] > std::max(0, e[k])) return false;
        return true;
    };
    auto put = [&](const parts::PartDef* d, uint8_t t, const int o[3]) {
        if (inside(o) && out.size() < kMaxPieces) out.push_back({d, uint8_t(t0 ^ t), {S.x + o[0], S.y + o[1], S.z + o[2]}});
    };
    if (b == 0) { // a filled rectangle or row, stepping from S toward E by the part's own size
        const int l[3] = {n[0], n[1], n[2]};
        int st[3];
        rot_apply(R, l, st);
        int cnt[3];
        for (int k = 0; k < 3; ++k) st[k] = std::abs(st[k]), cnt[k] = std::abs(e[k]) / std::max(1, st[k]);
        for (int x = 0; x <= cnt[0]; ++x)
            for (int y = 0; y <= cnt[1]; ++y)
                for (int z = 0; z <= cnt[2]; ++z) {
                    if (!x && !y && !z) continue;
                    const int o[3] = {e[0] < 0 ? -x * st[0] : x * st[0], e[1] < 0 ? -y * st[1] : y * st[1], e[2] < 0 ? -z * st[2] : z * st[2]};
                    put(def, 0, o);
                }
        return;
    }
    if (b == 1 || b == 4 || b == 7) { // wedge: a row across the slope, or a slope (each step has a partner under it)
        const int across[3] = {n[0], 0, 0}, up[3] = {0, n[1], n[2]}, one[3] = {0, 0, 1};
        int W[3], D[3], p[3];
        rot_apply(R, across, W), rot_apply(R, up, D), rot_apply(R, one, p);
        for (int k = 0; k < 3; ++k)
            if (!e[k]) W[k] = 0;
        if (W[0] || W[1] || W[2]) {
            for (int s : {1, -1})
                for (int k = 1; k <= kMaxDrag; ++k) {
                    const int o[3] = {s * k * W[0], s * k * W[1], s * k * W[2]};
                    if (!inside(o)) break;
                    put(def, 0, o);
                }
            return;
        }
        for (int s : {1, -1})
            for (int k = 1; k <= kMaxDrag; ++k) {
                const int o[3] = {s * k * D[0], s * k * D[1], s * k * D[2]};
                if (!inside(o)) break;
                put(def, 0, o);
                const int lo = s > 0 ? k - 1 : -k; // the lower of the two wedges the partner sits between
                const int q[3] = {lo * D[0] + p[0], lo * D[1] + p[1], lo * D[2] + p[2]};
                put(def, 7, q);
            }
        return;
    }
    // pyramid or inverse pyramid: a row, or a diagonal with the opposite shape between the steps
    const int16_t opp = parts::ex(def).opposite;
    const bool inverse = b == 3 || b == 6 || b == 9 || b >= 13;
    const int l[3] = {-n[0], n[1], -n[2]};
    int s[3], ax[3], na = 0;
    rot_apply(R, l, s);
    for (int k = 0; k < 3; ++k) {
        if (!e[k]) s[k] = 0;
        if (s[k]) ax[na++] = k;
    }
    if (na == 1) {
        for (int g : {1, -1})
            for (int k = 1; k <= kMaxDrag; ++k) {
                const int o[3] = {g * k * s[0], g * k * s[1], g * k * s[2]};
                if (!inside(o)) break;
                put(def, 0, o);
            }
    } else if (na == 2) {
        const int u = ax[0], v = ax[1];
        for (int g : {1, -1})
            for (int k = 1; k <= kMaxDrag; ++k) {
                int o[3] = {0, 0, 0};
                o[u] = g * k * s[u], o[v] = -g * k * s[v];
                if (!inside(o)) break;
                put(def, 0, o);
                if (opp < 0) continue;
                const int lo = g > 0 ? k - 1 : -k;
                int q[3] = {0, 0, 0};
                q[u] = lo * s[u], q[v] = -lo * s[v];
                if (inverse) q[u] += s[u];
                else q[v] -= s[v];
                put(&parts::kParts[opp], 0, q);
            }
    }
}
// Brings the end of a drag within the limits (cells per axis, pieces), keeping its direction.
inline Vox clamp_end(const parts::PartDef* def, const int R[9], const Vox& S, Vox E) {
    int mask[3], st[3], n[3];
    drag_mask(def, R, mask);
    size_of(def, n);
    rot_apply(R, n, st);
    for (int k = 0; k < 3; ++k) {
        const int d = mask[k] ? std::clamp(vax(E, k) - vax(S, k), -kMaxDrag, kMaxDrag) : 0;
        vset(E, k, vax(S, k) + d);
    }
    if (parts::ex(def).block) return E; // one line: never over the piece limit
    for (;;) {
        size_t c = 1;
        int big = 0;
        for (int k = 0; k < 3; ++k) {
            c *= size_t(std::abs(vax(E, k) - vax(S, k)) / std::max(1, std::abs(st[k])) + 1);
            if (std::abs(vax(E, k) - vax(S, k)) > std::abs(vax(E, big) - vax(S, big))) big = k;
        }
        if (c <= kMaxPieces) return E;
        const int d = vax(E, big) - vax(S, big);
        vset(E, big, vax(S, big) + (d > 0 ? d - 1 : d + 1));
    }
}

// Mirror plane: axis 0-2 (x, y, z), at c2 / 2 cells along it (even: through a cell's centre, as the workbench's always is).
struct Sym { int mode = 0; int c2 = 0; }; // mode 0 off, else axis + 1
inline Vox mirror_cell(const Sym& s, Vox v) {
    const int a = s.mode - 1;
    vset(v, a, s.c2 - vax(v, a));
    return v;
}
// The mirrored piece: same rotation, the mirror bit of the local axis along the plane's normal turned over. False: none
// (mirroring off, or the anchor is on the plane).
inline bool twin_of(const Sym& s, const int R[9], const Piece& p, Piece& out) {
    if (s.mode < 1 || s.mode > 3) return false;
    const int a = s.mode - 1;
    out = p;
    out.vp = mirror_cell(s, p.vp);
    if (out.vp == p.vp) return false;
    for (int k = 0; k < 3; ++k)
        if (R[3 * k + a]) out.t ^= uint8_t(1 << k);
    return true;
}

// ---- fitting the pieces ----
// What is in a cell: a part, which of its cells it is, and the body that cell is in.
struct At { const parts::PartDef* def = nullptr; const int* R = nullptr; uint8_t t = 0; int vox = 0; uint32_t body = 0; };
struct Placed { Piece p; uint32_t body; bool mates; bool twin; };
struct Plan {
    std::vector<Placed> put;  // in the order they go in
    std::vector<Piece> left;  // wanted, but no room or nothing to hold on to
    std::vector<Piece> left_twins;
};
enum class Contact { none, touch, mate };
inline const int kDir[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
// Whether the face of part `o` (its cell j) toward direction -wd carries a surface that connects (PartDef::mate_mask).
inline bool faces_back(const At& o, const int wd[3]) {
    int ld[3];
    for (int k = 0; k < 3; ++k) ld[k] = -(o.R[3 * k] * wd[0] + o.R[3 * k + 1] * wd[1] + o.R[3 * k + 2] * wd[2]);
    for (int k = 0; k < 3; ++k)
        if (o.t >> k & 1) ld[k] = -ld[k];
    const int face = ld[0] ? (ld[0] > 0 ? 0 : 1) : ld[1] ? (ld[1] > 0 ? 2 : 3) : (ld[2] > 0 ? 4 : 5);
    return o.vox >= 0 && o.vox < o.def->nvox && (o.def->mate_mask[o.vox] >> face & 1);
}
// How a piece meets what is around it. body: in = the body it should join; with any_body, out = the one it does join
// (the wanted one first, else the first it connects to, else the first it touches). Only the part's own half counts: a
// moving half is a body of its own.
template <class Look>
Contact contact(const Piece& p, const int R[9], bool any_body, uint32_t& body, Look look) {
    const uint32_t want = body;
    Contact best = Contact::none;
    const int nown = std::min<int>(p.def->nvox_parent, p.def->nvox);
    for (int i = 0; i < nown; ++i) {
        if (parts::ghost_cell(p.def, i)) continue; // (nothing there to hold on to)
        const Vox c = part_cell(p.def, R, p.t, p.vp, i);
        for (int f = 0; f < 6; ++f) {
            int m[3], wd[3];
            for (int k = 0; k < 3; ++k) m[k] = (p.t >> k & 1) ? -kDir[f][k] : kDir[f][k];
            rot_apply(R, m, wd);
            At o;
            if (!look(Vox{c.x + wd[0], c.y + wd[1], c.z + wd[2]}, o)) continue;
            if (o.vox >= 0 && parts::ghost_cell(o.def, o.vox)) continue;
            if (o.body != want && !any_body) continue;
            const Contact h = (p.def->mate_mask[i] >> f & 1) && faces_back(o, wd) ? Contact::mate : Contact::touch;
            if (h == Contact::mate && o.body == want) { body = want; return h; }
            if (int(h) > int(best) || (h == best && o.body == want)) best = h, body = o.body;
        }
    }
    return best;
}
// Fits the pieces as the workbench does: all of `want` first, over and over until nothing more goes in (a piece may hold
// on to one placed before it), then the mirrored ones of those that went in, the same way. look(cell, At&): what the
// build has there; blocked: cells nothing may go in. loose: a piece may just touch (attach_rule warn / off).
template <class Look>
void plan(const std::vector<Piece>& want, const int R[9], const Sym& sym, uint32_t body, bool loose, Look look,
          const std::unordered_set<uint64_t>& blocked, Plan& out) {
    out.put.clear(), out.left.clear(), out.left_twins.clear();
    struct In { size_t i; int vox; };
    std::unordered_map<uint64_t, In> occ; // cells the planned pieces take
    auto see = [&](const Vox& v, At& o) {
        const auto k = occ.find(cell_key(v));
        if (k == occ.end()) return bool(look(v, o));
        const Placed& q = out.put[k->second.i];
        o = {q.p.def, R, q.p.t, k->second.vox, k->second.vox >= q.p.def->nvox_parent ? 0xffffffffu : q.body};
        return true;
    };
    auto sweep = [&](const std::vector<Piece>& list, bool twins, std::vector<Piece>& left) {
        std::vector<uint8_t> st(list.size(), 0); // 1 in, 2 no room
        bool more = true;
        for (int pass = 0; more && pass < 64; ++pass) {
            more = false;
            for (size_t i = 0; i < list.size(); ++i) {
                if (st[i]) continue;
                const Piece& p = list[i];
                bool room = true;
                for (int k = 0; k < p.def->nvox && room; ++k) {
                    const Vox c = part_cell(p.def, R, p.t, p.vp, k);
                    At o;
                    room = !see(c, o) && !blocked.count(cell_key(c));
                }
                if (!room) { st[i] = 2; continue; }
                uint32_t b = body;
                const Contact h = contact(p, R, twins, b, see);
                if (h == Contact::none ? !(loose && !twins && i == 0) : h == Contact::touch && !loose) continue; // (the first was aimed at a face)
                if (b == 0xffffffffu) continue; // only against the moving half of a planned piece
                st[i] = 1, more = true;
                for (int k = 0; k < p.def->nvox; ++k) occ.emplace(cell_key(part_cell(p.def, R, p.t, p.vp, k)), In{out.put.size(), k});
                out.put.push_back({p, h == Contact::none ? body : b, h == Contact::mate, twins});
            }
        }
        for (size_t i = 0; i < list.size(); ++i)
            if (st[i] != 1) left.push_back(list[i]);
    };
    sweep(want, false, out.left);
    if (!sym.mode) return;
    std::vector<Piece> tw;
    for (const Placed& q : out.put) {
        Piece t;
        if (twin_of(sym, R, q.p, t)) tw.push_back(t);
    }
    sweep(tw, true, out.left_twins);
}

// The end of a drag while the cursor is on the build: from the pressed cell H to the one aimed at now, along the two
// axes it moved most (ties drop x, then y).
inline int flat(int d[3]) { // returns the axis it dropped
    int a = 0;
    for (int k = 1; k < 3; ++k)
        if (std::abs(d[k]) < std::abs(d[a])) a = k;
    d[a] = 0;
    return a;
}
// The plane's axis while the cursor is on nothing: across the way you look, shift for another one.
inline int free_plane(const double f[3], bool shift) {
    const double x = std::fabs(f[0]), y = std::fabs(f[1]), z = std::fabs(f[2]);
    const int a = y > x && y > z ? 1 : x > y && x > z ? 0 : 2;
    return !shift ? a : a == 1 ? 2 : a == 0 ? 1 : 1;
}
} // namespace geo
