// Test of src/face_pick.h: every face of every part in all 24 rotations and 8 mirrors, random rays against a search of
// all faces, closed bodies, and the faces' edges against the ghost outline. Build and run: build_faces.bat.
#include "../../src/face_pick.h"
#include "../../src/pieces.h"
#include <array>
#include <cstdio>
#include <map>
#include <random>
#include <string>

using parts::PartDef;
static int g_bad = 0;
#define CHECK(c, ...) do { if (!(c)) { if (++g_bad <= 40) { printf("FAIL %s: ", #c); printf(__VA_ARGS__); printf("\n"); } } } while (0)

struct Hit { int surf = faces::kMiss; int vox = -1; double t = 0; };
// The mod's voxel walk (pick() in build_mode.cpp) in the build's frame, for one part with its anchor at 0; it also looks
// into the cell the ray starts in, which pick() does not.
struct Walk {
    std::unordered_map<uint64_t, int> occ; // cell -> voxel, build frame
    const PartDef* def; const int* R; uint8_t t;
    Walk(const PartDef* d, const int* r, uint8_t m) : def(d), R(r), t(m) {
        for (int i = 0; i < d->nvox; ++i)
            if (d->aim[i]) occ.emplace(geo::cell_key(geo::part_cell(d, r, m, {0, 0, 0}, i)), i);
    }
    Hit cast(const double o[3], const double d[3], double reach) const {
        double po[3], pd[3], tmax[3], td[3];
        faces::to_part(R, t, o, po), faces::to_part(R, t, d, pd);
        int c[3], step[3];
        for (int k = 0; k < 3; ++k) {
            c[k] = int(std::floor(o[k] + 0.5));
            step[k] = d[k] > 0 ? 1 : -1;
            td[k] = std::fabs(d[k]) > 1e-12 ? 1 / std::fabs(d[k]) : 1e300;
            tmax[k] = std::fabs(d[k]) > 1e-12 ? (c[k] + 0.5 * step[k] - o[k]) / d[k] : 1e300;
        }
        int entry = -1;
        for (;;) {
            const auto it = occ.find(geo::cell_key({c[0], c[1], c[2]}));
            if (it != occ.end()) {
                Hit h;
                h.surf = faces::surface_at(def, it->second, po, pd, entry, &h.t), h.vox = it->second;
                if (h.surf != faces::kMiss) return h;
            }
            const int k = tmax[0] < tmax[1] ? (tmax[0] < tmax[2] ? 0 : 2) : (tmax[1] < tmax[2] ? 1 : 2);
            if (tmax[k] > reach) return {};
            c[k] += step[k], tmax[k] += td[k];
            double n[3] = {0, 0, 0}, pn[3];
            n[k] = -step[k];
            faces::to_part(R, t, n, pn);
            entry = faces::side_of(pn);
        }
    }
};
static void to_build(const int R[9], uint8_t t, const double p[3], double out[3]) {
    double m[3];
    for (int k = 0; k < 3; ++k) m[k] = (t >> k & 1) ? -p[k] : p[k];
    for (int i = 0; i < 3; ++i) out[i] = R[i] * m[0] + R[3 + i] * m[1] + R[6 + i] * m[2];
}
static bool on_segment(const double p[3], const double a[3], const double b[3], double tol) {
    double ab = 0, ap = 0, d2 = 0;
    for (int k = 0; k < 3; ++k) ab += (b[k] - a[k]) * (b[k] - a[k]), ap += (p[k] - a[k]) * (b[k] - a[k]);
    const double s = ab > 0 ? std::min(1.0, std::max(0.0, ap / ab)) : 0;
    for (int k = 0; k < 3; ++k) d2 += std::pow(a[k] + s * (b[k] - a[k]) - p[k], 2);
    return d2 < tol * tol;
}

int main() {
    std::vector<std::array<int, 9>> rots;
    for (int a = 0; a < 3; ++a)
        for (int b = 0; b < 3; ++b)
            for (int s = 0; s < 4 && a != b; ++s) {
                int m[9] = {};
                m[a] = s & 1 ? -1 : 1, m[3 + b] = s & 2 ? -1 : 1;
                for (int k = 0; k < 3; ++k) m[6 + k] = m[(k + 1) % 3] * m[3 + (k + 2) % 3] - m[(k + 2) % 3] * m[3 + (k + 1) % 3];
                std::array<int, 9> r;
                std::copy(m, m + 9, r.begin());
                rots.push_back(r);
            }
    CHECK(rots.size() == 24, "%zu rotations", rots.size());
    int plain = 0;
    for (const char* s : faces::kPlain) CHECK(parts::find(s), "%s", s);

    // 1. Every face, every pose: a ray at the face's centre from outside.
    long rays = 0, seen = 0, faces_total = 0, unseen_dark = 0, buried = 0, behind = 0, twin = 0, sloped = 0, kept = 0;
    int parts_with = 0, parts_all = 0;
    std::map<std::string, std::string> why;
    for (const PartDef& def : parts::kParts) {
        plain += faces::is_plain(&def);
        std::unordered_map<uint64_t, int> own;
        for (int i = 0; i < def.nvox; ++i)
            if (def.aim[i]) own.emplace(geo::cell_key({def.vox[i][0], def.vox[i][1], def.vox[i][2]}), i);
        std::vector<uint8_t> skip(def.nsurf, 0); // 1 no visible face, 2 can't be hit
        int nf = 0, nskip = 0;
        const int id[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        const Walk plainwalk(&def, id, 0);
        auto ray = [&](int i, double o[3], double d[3]) {
            float p[8][3], n[3];
            const int c = faces::polygon(&def, i, p);
            if (!c) return false;
            CHECK(faces::normal(&def, i, n), "%s %d", def.stem, i);
            for (int k = 0; k < 3; ++k) {
                double mid = 0;
                for (int a = 0; a < c; ++a) mid += p[a][k] / c;
                o[k] = mid + 0.6 * n[k], d[k] = -n[k];
            }
            return true;
        };
        for (int i = 0; i < def.nsurf; ++i) {
            double o[3], d[3];
            if (!ray(i, o, d)) { skip[i] = 1, ++unseen_dark; CHECK(def.surf[i].shape == 0 || def.surf[i].shape == 3, "%s %d", def.stem, i); continue; }
            ++nf;
            const parts::Surface& s = def.surf[i];
            const int8_t* v = def.vox[s.voxel];
            const int sh = s.shape;
            const bool slope = (sh >= 6 && sh <= 8) || (sh >= 21 && sh <= 66);
            sloped += slope;
            const Hit h = plainwalk.cast(o, d, 1.2);
            if (h.surf == i) { CHECK(std::fabs(h.t - 0.6) < 1e-6, "%s %d t %f", def.stem, i, h.t); continue; }
            skip[i] = 2, ++nskip;
            const bool cover = !slope && own.count(geo::cell_key({v[0] + geo::kDir[s.face][0], v[1] + geo::kDir[s.face][1], v[2] + geo::kDir[s.face][2]}));
            const bool two = h.surf >= 0 && std::fabs(h.t - 0.6) < 1e-6;
            const bool clear = !own.count(geo::cell_key({v[0], v[1], v[2]}));
            ++(cover ? buried : two ? twin : clear ? kept : behind);
            char b[120];
            snprintf(b, sizeof b, " #%d(shape %d, %s, got %d)", i, sh, cover ? "own cell in front" : two ? "same place" : clear ? "clear cell" : "other", h.surf);
            if (why[def.stem].size() < 300) why[def.stem] += b;
        }
        parts_all += nf > 0, parts_with += nskip > 0, faces_total += nf;
        for (const auto& r : rots)
            for (int t = 0; t < 8; ++t) {
                const Walk w(&def, r.data(), uint8_t(t));
                for (int i = 0; i < def.nsurf; ++i) {
                    if (skip[i]) continue;
                    double o[3], d[3], bo[3], bd[3];
                    ray(i, o, d);
                    to_build(r.data(), uint8_t(t), o, bo), to_build(r.data(), uint8_t(t), d, bd);
                    const Hit h = w.cast(bo, bd, 1.2);
                    ++rays, seen += h.surf == i;
                    CHECK(h.surf == i, "%s t %d surface %d got %d", def.stem, t, i, h.surf);
                }
            }
    }
    printf("1. %d parts (%d without a mesh); %ld faces, %ld of them slopes; %ld surfaces without a face (shape 0, 3)\n", parts::kPartCount, plain, faces_total, sloped, unseen_dark);
    printf("   %ld rays in 192 poses, %ld right. Can't be hit straight on: %ld faces of %d parts: %ld own cell in front, %ld same place as another, %ld in a clear cell, %ld other\n",
           rays, seen, buried + twin + kept + behind, parts_with, buried, twin, kept, behind);
    for (const auto& [s, b] : why) printf("   %s:%s\n", s.c_str(), b.c_str());

    // 2. Parts without a mesh: closed, the right volume, and random rays against the nearest of all faces.
    std::mt19937 rng(1);
    std::uniform_real_distribution<double> U(-1, 1);
    long rnd = 0, hits = 0, gone = 0;
    for (const char* stem : faces::kPlain) {
        const PartDef& def = *parts::find(stem);
        double area[3] = {}, vol = 0;
        for (int i = 0; i < def.nsurf; ++i) {
            float p[8][3];
            const int c = faces::polygon(&def, i, p);
            for (int a = 1; a + 1 < c; ++a)
                for (int k = 0; k < 3; ++k) {
                    const int k1 = (k + 1) % 3, k2 = (k + 2) % 3;
                    const double x = 0.5 * (double(p[a][k1] - p[0][k1]) * (p[a + 1][k2] - p[0][k2]) - double(p[a][k2] - p[0][k2]) * (p[a + 1][k1] - p[0][k1]));
                    area[k] += x, vol += x * p[0][k] / 3;
                }
        }
        double box = 1;
        for (int k = 0; k < 3; ++k) box *= def.max[k] - def.min[k] + 1;
        const std::string s = stem;
        const double want = s.find("invpyramid") != s.npos ? box * 5 / 6 : s.find("pyramid") != s.npos && s[0] != 'b' ? box / 6 : s.find("wedge") != s.npos && s[0] != 'b' ? box / 2 : s[0] == 'b' ? -1 : box;
        const bool closed = std::fabs(area[0]) + std::fabs(area[1]) + std::fabs(area[2]) < 1e-6;
        CHECK(closed && (want < 0 || std::fabs(vol - want) < 1e-6), "%s: area sum %g %g %g, volume %g, expected %g", stem, area[0], area[1], area[2], vol, want);
        if (want < 0) printf("   %s: volume %g of a box of %g\n", stem, vol, box);
        for (int q = 0; q < 200000; ++q) {
            const auto& r = rots[rng() % 24];
            const uint8_t t = uint8_t(rng() % 8);
            static thread_local const PartDef* last = nullptr;
            static thread_local std::unordered_map<int, Walk> cache;
            if (last != &def) cache.clear(), last = &def;
            const int key = int(&r - rots.data()) * 8 + t;
            const Walk& w = cache.try_emplace(key, &def, r.data(), t).first->second;
            // From a sphere around the part to a point in its box.
            double o[3], d[3], a[3], po[3], pd[3], len = 0;
            for (int k = 0; k < 3; ++k) o[k] = U(rng), len += o[k] * o[k];
            for (int k = 0; k < 3; ++k) {
                a[k] = def.min[k] - 0.5 + (def.max[k] - def.min[k] + 1) * (U(rng) + 1) / 2;
                po[k] = a[k] + 12 * o[k] / std::sqrt(len), pd[k] = a[k] - po[k];
            }
            to_build(r.data(), t, po, o), to_build(r.data(), t, pd, d);
            const Hit h = w.cast(o, d, 2.0);
            int best = -1;
            double tb = 1e300, second = 1e300; // Moeller-Trumbore over all faces, no cells
            for (int i = 0; i < def.nsurf; ++i) {
                float p[8][3];
                const int c = faces::polygon(&def, i, p);
                for (int e = 1; e + 1 < c; ++e) {
                    double u[3], v[3], pv[3], tv[3], qv[3];
                    for (int k = 0; k < 3; ++k) u[k] = p[e][k] - p[0][k], v[k] = p[e + 1][k] - p[0][k], tv[k] = po[k] - p[0][k];
                    for (int k = 0; k < 3; ++k) pv[k] = pd[(k + 1) % 3] * v[(k + 2) % 3] - pd[(k + 2) % 3] * v[(k + 1) % 3];
                    const double det = u[0] * pv[0] + u[1] * pv[1] + u[2] * pv[2];
                    if (det < 1e-12) continue; // from behind
                    const double x = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) / det;
                    for (int k = 0; k < 3; ++k) qv[k] = tv[(k + 1) % 3] * u[(k + 2) % 3] - tv[(k + 2) % 3] * u[(k + 1) % 3];
                    const double y = (pd[0] * qv[0] + pd[1] * qv[1] + pd[2] * qv[2]) / det;
                    if (x < 0 || y < 0 || x + y > 1) continue;
                    const double at = (v[0] * qv[0] + v[1] * qv[1] + v[2] * qv[2]) / det;
                    if (at < tb) second = tb, tb = at, best = i;
                    else second = std::min(second, at);
                }
            }
            ++rnd;
            if (best < 0) { ++gone; CHECK(h.surf == faces::kMiss, "%s random ray hit %d, nothing there", stem, h.surf); continue; }
            ++hits;
            CHECK(h.surf == best || (second - tb < 1e-9), "%s random ray: %d, search says %d", stem, h.surf, best);
            CHECK(std::fabs(h.t - tb) < 1e-6, "%s random ray: t %f, search says %f", stem, h.t, tb);
        }
    }
    printf("2. %zu parts closed; %ld random rays (%ld on a face, %ld past it) agree with a search of all faces\n", std::size(faces::kPlain), rnd, hits, gone);

    // 3. Ghost outline (parts_table.h, made another way): on parts without a mesh every outline must run along face
    //    edges, and every face edge that is a crease must have an outline. Other parts: how much of the outline touches.
    long out_n = 0, crease_n = 0, mesh_sq = 0, mesh_sq_on = 0, mesh_sl = 0, mesh_sl_on = 0;
    for (const PartDef& def : parts::kParts) {
        const bool pl = faces::is_plain(&def);
        struct E { double a[3], b[3]; float n[3]; bool slope; };
        std::vector<E> es;
        for (int i = 0; i < def.nsurf; ++i) {
            float p[8][3], n[3];
            const int c = faces::polygon(&def, i, p);
            if (!c) continue;
            faces::normal(&def, i, n);
            const int sh = def.surf[i].shape;
            for (int a = 0; a < c; ++a) {
                E e;
                for (int k = 0; k < 3; ++k) e.a[k] = p[a][k], e.b[k] = p[(a + 1) % c][k], e.n[k] = n[k];
                e.slope = sh != 1 && sh != 5;
                es.push_back(e);
            }
        }
        auto ghost_at = [&](const double q[3]) {
            for (int g = 0; g < def.nedge; ++g) {
                double a[3], b[3];
                for (int k = 0; k < 3; ++k) a[k] = def.edge[g][k] / 32.0, b[k] = def.edge[g][3 + k] / 32.0;
                if (on_segment(q, a, b, 0.03)) return true;
            }
            return false;
        };
        for (const E& e : es) {
            double q[3];
            for (int k = 0; k < 3; ++k) q[k] = e.a[k] + 0.45 * (e.b[k] - e.a[k]);
            bool crease = false; // the face across this edge looks another way (as tools/export_part_edges.mjs decides it:
                                 // not under 20 degrees, and not for a knife edge under 20 degrees either)
            for (const E& f : es)
                if (on_segment(q, f.a, f.b, 1e-4) && std::fabs(e.n[0] * f.n[0] + e.n[1] * f.n[1] + e.n[2] * f.n[2]) < 0.9396) crease = true;
            if (!crease) continue;
            const bool on = ghost_at(q);
            if (pl) { if (def.stem[0] != 'b') ++crease_n; }
            else if (e.slope) ++mesh_sl, mesh_sl_on += on;
            else ++mesh_sq, mesh_sq_on += on;
            if (pl && def.stem[0] != 'b') CHECK(on, "%s: crease at %.2f %.2f %.2f has no outline", def.stem, q[0], q[1], q[2]);
        }
        if (!pl || def.stem[0] == 'b') continue; // (SWBuild squares the floats' slopes)
        for (int g = 0; g < def.nedge; ++g)
            for (double s : {0.03, 0.31, 0.68, 0.97}) {
                double q[3];
                for (int k = 0; k < 3; ++k) q[k] = (def.edge[g][k] + s * (def.edge[g][3 + k] - def.edge[g][k])) / 32.0;
                bool on = false;
                for (const E& e : es) on = on || on_segment(q, e.a, e.b, 0.03);
                ++out_n;
                CHECK(on, "%s: outline %d at %.2f %.2f %.2f is on no face edge", def.stem, g, q[0], q[1], q[2]);
            }
    }
    printf("3. blocks, wedges, pyramids, signs: %ld outline points on face edges, %ld creases outlined. Other parts: %ld of %ld square creases, %ld of %ld slope creases have an outline\n",
           out_n, crease_n, mesh_sq_on, mesh_sq, mesh_sl_on, mesh_sl);
    std::string odd; // table surfaces that don't line up with the file's colour list
    int most = 0;
    for (const PartDef& def : parts::kParts) {
        most = std::max<int>(most, def.nsurf);
        if (def.nsurf != def.sc + def.child_sc) odd += std::string(" ") + def.stem;
    }
    CHECK(odd == " rx_directional_large train_wheels_piston_large" || odd == " train_wheels_piston_large rx_directional_large", "%s", odd.c_str());
    printf("   colour list doesn't match:%s; most surfaces on a part: %d\n", odd.c_str(), most);
    CHECK(faces::polygon(&parts::kParts[0], -1, nullptr) == 0 && faces::polygon(&parts::kParts[0], 999, nullptr) == 0, "bad index");
    printf(g_bad ? "%d FAILED\n" : "all right\n", g_bad);
    return g_bad != 0;
}
