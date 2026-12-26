// Which paintable face of a part a ray hits, and where that face is. For the spray can. Pure C++ (no game or Windows
// code), tested by tools/fuzz/test_faces.cpp. Part frame: voxel units, cell centres at whole numbers.
#pragma once
#include "faces_table.h"
#include "parts_table.h"
#include <cmath>
#include <cstdint>
#include <string_view>

namespace faces {
constexpr int kMiss = -1, kMesh = -2;

// From the build's axes to the part's own: Mir(t) * R^T * v. For directions and for points relative to the anchor cell.
inline void to_part(const int R[9], uint8_t t, const double v[3], double out[3]) {
    double p[3];
    for (int j = 0; j < 3; ++j) p[j] = R[3 * j] * v[0] + R[3 * j + 1] * v[1] + R[3 * j + 2] * v[2];
    for (int j = 0; j < 3; ++j) out[j] = (t >> j & 1) ? -p[j] : p[j];
}
// The cube side (0..5: +x -x +y -y +z -z) a direction along an axis points to.
inline int side_of(const double n[3]) {
    int k = 0;
    for (int i = 1; i < 3; ++i)
        if (std::fabs(n[i]) > std::fabs(n[k])) k = i;
    return 2 * k + (n[k] < 0);
}

// The game's turn for a surface (0x35d080), columns first: column 1 is the way it faces.
inline void surface_turn(int face, int rot, int m[9]) {
    static constexpr int kCos[4] = {1, 0, -1, 0}, kSin[4] = {0, 1, 0, -1}, kQuarter[6] = {3, 1, 0, 2, 1, 3};
    const int c = kCos[kQuarter[face]], s = kSin[kQuarter[face]], cr = kCos[rot & 3], sr = kSin[rot & 3];
    const int about_z[9] = {cr * c, cr * s, -sr, -s, c, 0, sr * c, sr * s, cr};
    const int about_x[9] = {cr, s * sr, -c * sr, 0, c, s, sr, -s * cr, c * cr};
    for (int k = 0; k < 9; ++k) m[k] = face < 4 ? about_z[k] : about_x[k];
}

// The face's corners in the part's frame, counter-clockwise from outside (a mirrored part turns that round). Returns how
// many; 0 for a surface nobody sees (an open side, a pipe connector) or a bad index.
inline int polygon(const parts::PartDef* def, int surf, float out[8][3]) {
    if (surf < 0 || surf >= def->nsurf) return 0;
    const parts::Surface& s = def->surf[surf];
    if (s.shape >= kShapes || s.face > 5) return 0;
    const Shape& h = kShape[s.shape];
    int m[9];
    surface_turn(s.face, s.rot, m);
    for (int i = 0; i < h.n; ++i)
        for (int k = 0; k < 3; ++k)
            out[i][k] = def->vox[s.voxel][k] + 0.25f * (m[k] * h.p[i][0] + m[3 + k] * h.p[i][1] + m[6 + k] * h.p[i][2]);
    return h.n;
}
inline void normal_of(const float p[8][3], double n[3]) { // not unit length
    double a[3], b[3];
    for (int k = 0; k < 3; ++k) a[k] = double(p[1][k]) - p[0][k], b[k] = double(p[2][k]) - p[0][k];
    for (int k = 0; k < 3; ++k) n[k] = a[(k + 1) % 3] * b[(k + 2) % 3] - a[(k + 2) % 3] * b[(k + 1) % 3];
}
// The way the face looks, unit length. 0 for a surface without a visible face.
inline int normal(const parts::PartDef* def, int surf, float out[3]) {
    float p[8][3];
    double n[3];
    if (!polygon(def, surf, p)) return 0;
    normal_of(p, n);
    const double len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    for (int k = 0; k < 3; ++k) out[k] = float(n[k] / len);
    return 1;
}

// Whether the part is only its faces (blocks, wedges, pyramids, floats, signs).
inline bool is_plain(const parts::PartDef* def) {
    for (const char* s : kPlain)
        if (std::string_view(s) == def->stem) return true;
    return false;
}

// The face a ray hits in cell `vox` (index into def->vox) of a part. o, d: the ray in the part's frame, d of any length.
// entry_face: the side (0..5) the ray came into the cell through, -1 if it started inside.
// Returns the index into def->surf; kMesh when the part's shape there takes the main colour (bc); kMiss when there is
// nothing and the ray should go on. t (may be null): where on the ray, in lengths of d; for kMesh the cell's side.
inline int surface_at(const parts::PartDef* def, int vox, const double o[3], const double d[3], int entry_face, double* t) {
    int best = -1;
    double tbest = 1e300;
    for (int i = 0; i < def->nsurf; ++i) {
        if (def->surf[i].voxel != vox) continue;
        float p[8][3];
        const int c = polygon(def, i, p);
        if (!c) continue;
        double n[3];
        normal_of(p, n);
        const double dn = d[0] * n[0] + d[1] * n[1] + d[2] * n[2];
        if (dn > -1e-9) continue; // seen from behind, or edge on
        double at = 0;
        for (int k = 0; k < 3; ++k) at += (p[0][k] - o[k]) * n[k];
        at /= dn;
        if (at < -1e-9 || at >= tbest) continue;
        bool in = true;
        for (int a = 0; a < c && in; ++a) { // inside of every edge; a hair of room, or a ray could slip through a seam
            const float *u = p[a], *w = p[(a + 1) % c];
            double e = 0;
            for (int k = 0; k < 3; ++k) {
                const int k1 = (k + 1) % 3, k2 = (k + 2) % 3;
                e += n[k] * ((double(w[k1]) - u[k1]) * (o[k2] + at * d[k2] - u[k2]) - (double(w[k2]) - u[k2]) * (o[k1] + at * d[k1] - u[k1]));
            }
            in = e > -1e-7;
        }
        if (in) best = i, tbest = at;
    }
    if (best < 0 && entry_face >= 0) {
        const int k = entry_face / 2;
        tbest = d[k] ? (def->vox[vox][k] + (entry_face & 1 ? -0.5 : 0.5) - o[k]) / d[k] : 0;
    } else if (best < 0) {
        tbest = 0;
    }
    if (t) *t = tbest;
    return best >= 0 ? best : is_plain(def) ? kMiss : kMesh;
}
} // namespace faces
