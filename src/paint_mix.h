// Mixing two colours like paint: blue and yellow give green, red and yellow orange, any colour and white its pastel.
// Pure C++, tested by tools/fuzz/test_mix.cpp. The game keeps one RRGGBB per face, so every puff mixes what the face
// shows with the can's colour and stores the result.
//
// Each colour becomes a rough reflectance in 10 bands (Smits 1999), the bands mix by Kubelka-Munk (absorption against
// scattering, which is what makes blue + yellow green), and the brightness goes evenly from one to the other: spray
// covers, so white over black has to get lighter at once. 30 % plain mixing takes the edge off odd hues.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace paint {
namespace mixing {
constexpr int kBands = 10;
constexpr double kBase[7][kBands] = { // white, cyan, magenta, yellow, red, green, blue
    {1, 1, .9999, .9993, .9992, .9998, 1, 1, 1, 1},
    {.9710, .9426, 1.0007, 1.0007, 1.0007, 1.0007, .1564, 0, 0, 0},
    {1, 1, .9685, .2229, 0, .0458, .8369, 1, 1, .9959},
    {.0001, 0, .1088, .6651, 1, 1, .9996, .9586, .9685, .9840},
    {.1012, .0515, 0, 0, 0, 0, .8325, 1.0149, 1.0149, 1.0149},
    {0, 0, .0273, .7937, 1, .9418, .1719, 0, 0, .0025},
    {1, 1, .8916, .3323, 0, 0, .0003, .0369, .0483, .0496}};
constexpr double kToRgb[3][kBands] = { // gives the seven above their own colour back
    {-0.0265, 0.028, 0.0328, -0.1577, -0.1014, 0.1426, 0.5317, 0.441, 0.1131, -0.0037},
    {-0.0077, -0.065, 0.0018, 0.2185, 0.4624, 0.3771, 0.0527, -0.0272, -0.0152, 0.0032},
    {0.0411, 0.4831, 0.5034, 0.0851, -0.0374, -0.0474, 0.0048, -0.0232, -0.0093, -0.0001}};
struct Pigment {
    double rgb[3], ks[kBands], rest[3], weight, bright; // linear; ks: absorption / scattering; rest: what the bands miss
};
inline double bright_of(const double c[3]) { return std::max(0.0, .2126 * c[0] + .7152 * c[1] + .0722 * c[2]); }
inline void to_rgb(const double r[kBands], double out[3]) {
    for (int k = 0; k < 3; ++k) {
        out[k] = 0;
        for (int b = 0; b < kBands; ++b) out[k] += kToRgb[k][b] * r[b];
    }
}
inline Pigment pigment(uint32_t rgb) {
    Pigment p;
    for (int k = 0; k < 3; ++k) p.rgb[k] = std::pow((rgb >> (16 - 8 * k) & 255) / 255.0, 2.2);
    int lo = 0, hi = 0;
    for (int k = 1; k < 3; ++k) {
        if (p.rgb[k] < p.rgb[lo]) lo = k;
        if (p.rgb[k] >= p.rgb[hi]) hi = k;
    }
    const int mid = 3 - lo - hi;
    const bool grey = lo == hi;
    const double w = p.rgb[lo], two = grey ? 0 : p.rgb[mid] - w, one = grey ? 0 : p.rgb[hi] - p.rgb[mid];
    double r[kBands], back[3], sum = 0;
    for (int b = 0; b < kBands; ++b) {
        r[b] = std::clamp(w * kBase[0][b] + two * kBase[1 + lo][b] + one * kBase[4 + hi][b], .004, .996);
        p.ks[b] = (1 - r[b]) * (1 - r[b]) / (2 * r[b]), sum += p.ks[b];
    }
    to_rgb(r, back);
    for (int k = 0; k < 3; ++k) p.rest[k] = p.rgb[k] - back[k];
    p.weight = std::pow(sum / kBands + .02, -.8); // (a dark colour would swallow everything otherwise)
    p.bright = std::pow(bright_of(p.rgb), 1 / 2.2);
    return p;
}
} // namespace mixing

// `amount` 0..255 of `add` over `cur`; 255 covers it. A small amount always changes something, so a face that is
// sprayed for long enough gets there.
inline uint32_t mix(uint32_t cur, uint32_t add, int amount) {
    using namespace mixing;
    cur &= 0xffffff, add &= 0xffffff;
    if (amount <= 0 || cur == add) return cur;
    if (amount >= 255) return add;
    const Pigment a = pigment(cur), b = pigment(add);
    const double t = amount / 255.0, wa = (1 - t) * a.weight, wb = t * b.weight;
    double r[kBands], m[3];
    for (int i = 0; i < kBands; ++i) {
        const double k = (wa * a.ks[i] + wb * b.ks[i]) / (wa + wb);
        r[i] = 1 + k - std::sqrt(k * k + 2 * k);
    }
    to_rgb(r, m);
    for (int k = 0; k < 3; ++k) m[k] = std::max(0.0, m[k] + (1 - t) * a.rest[k] + t * b.rest[k]);
    const double want = std::pow((1 - t) * a.bright + t * b.bright, 2.2), is = bright_of(m);
    for (double& v : m) v = is > 1e-6 ? v * want / is : want;
    const double top = std::max({m[0], m[1], m[2], 1.0}); // (too bright for the screen: darker, but the same hue)
    uint32_t out = 0;
    int far_k = 0, far_d = 0;
    for (int k = 0; k < 3; ++k) {
        const int ca = int(cur >> (16 - 8 * k) & 255), cb = int(add >> (16 - 8 * k) & 255);
        const double v = .7 * 255 * std::pow(m[k] / top, 1 / 2.2) + .3 * (ca + (cb - ca) * t);
        out = out << 8 | uint32_t(std::clamp(int(std::lround(v)), 0, 255));
        if (std::abs(cb - ca) > std::abs(far_d)) far_d = cb - ca, far_k = k;
    }
    if (std::abs(far_d) <= 12) { // nearly there: straight on, at least one step (rounding could go round in circles)
        out = 0;
        for (int k = 0; k < 3; ++k) {
            const int ca = int(cur >> (16 - 8 * k) & 255), d = int(add >> (16 - 8 * k) & 255) - ca;
            out = out << 8 | uint32_t(ca + (d > 0 ? int(std::ceil(d * t)) : int(std::floor(d * t))));
        }
    } else if (out == cur) out = uint32_t(int(cur) + (far_d > 0 ? 1 : -1) * (1 << (16 - 8 * far_k))); // rounded away: one step
    return out;
}
} // namespace paint
