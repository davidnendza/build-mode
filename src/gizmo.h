// Moving a whole build (no game code here, so it can be tested on its own): the three directions it can go, and which of
// the arrows a ray means.
#pragma once
#include <algorithm>
#include <cmath>

namespace gizmo {

constexpr int kMoveMax = 4;       // blocks a build can be from where it was opened, each way along each direction
constexpr double kLength = 1.1;   // an arrow, metres (kScaleAt metres away or nearer)
constexpr double kScaleAt = 4.0;

// The directions, from the build's own axes: [1] straight up, [0] and [2] level, along the build. For a build that stands
// upright these are its x, y and z; one that leans or lies on its side still goes straight up. Turning the anchor doesn't
// happen, so they stay the same while it moves, and host and player get the same ones.
inline void axes(const double m[16], double out[3][3]) {
    int up = 0;
    for (int k = 1; k < 3; ++k)
        if (std::fabs(m[4 * k + 1]) > std::fabs(m[4 * up + 1])) up = k;
    double best = -1;
    for (int k = 0; k < 3; ++k) {
        if (k == up) continue;
        const double l = std::hypot(m[4 * k], m[4 * k + 2]);
        if (l > best + 0.2) best = l, out[0][0] = m[4 * k] / l, out[0][1] = 0, out[0][2] = m[4 * k + 2] / l;
    }
    out[1][0] = 0, out[1][1] = 1, out[1][2] = 0;
    out[2][0] = -out[0][2], out[2][1] = 0, out[2][2] = out[0][0]; // x cross y
}
inline double dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
// Where the line p + t * a comes nearest to the ray eye + s * dir (a, dir: unit). False: they run (nearly) the same way,
// or that point is behind you.
inline bool along(const double p[3], const double a[3], const double eye[3], const double dir[3], double& t, double* s_out = nullptr) {
    const double w[3] = {p[0] - eye[0], p[1] - eye[1], p[2] - eye[2]};
    const double b = dot(a, dir), d = dot(a, w), e = dot(dir, w), n = 1 - b * b;
    if (n < 0.03) return false;
    t = (b * e - d) / n;
    const double s = (e - b * d) / n;
    if (s_out) *s_out = s;
    return s > 0.05;
}
inline double size_at(const double p[3], const double eye[3]) { // arrows further away are longer, to stay easy to hit
    const double d = std::sqrt((p[0] - eye[0]) * (p[0] - eye[0]) + (p[1] - eye[1]) * (p[1] - eye[1]) + (p[2] - eye[2]) * (p[2] - eye[2]));
    return kLength * std::clamp(d / kScaleAt, 0.6, 3.0);
}
// The arrow under the crosshair, -1 none. p: where they meet; len: their length.
inline int pick(const double p[3], const double ax[3][3], double len, const double eye[3], const double dir[3]) {
    int hit = -1;
    double best = 1;
    for (int k = 0; k < 3; ++k) {
        // the nearest point of the arrow to the ray: that of the line, kept on the arrow (looking along it: its tip)
        double t = len;
        along(p, ax[k], eye, dir, t);
        t = std::clamp(t, 0.12 * len, len);
        double q[3], s = 0, d2 = 0;
        for (int i = 0; i < 3; ++i) q[i] = p[i] + ax[k][i] * t - eye[i], s += q[i] * dir[i];
        if (s < 0.1) continue;
        for (int i = 0; i < 3; ++i) d2 += (q[i] - dir[i] * s) * (q[i] - dir[i] * s);
        const double r = std::sqrt(d2) / (0.075 * len);
        if (r < best) best = r, hit = k;
    }
    return hit;
}

} // namespace gizmo
