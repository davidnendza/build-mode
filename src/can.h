// The spray can held in first person: a small lathe model turned and lit on the CPU, returned as flat 2D triangles in
// drawing order, plus the mist. Pure C++ (no game, Windows or GL code); tools/hud_preview/can_preview.cpp renders it.
// Draw each one with: glui::triangle(t.x[0], t.y[0], t.x[1], t.y[1], t.x[2], t.y[2], glui::rgb(t.rgba >> 8, (t.rgba & 255) / 255.f))
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace can {
struct Tri { float x[3], y[3]; uint32_t rgba; }; // window pixels, y down; 0xRRGGBBAA

struct State {
    float w, h;           // window size
    uint32_t rgb;         // paint colour, 0xRRGGBB
    float t;              // seconds, any start; wrap it (say every 1000 s) or the mist gets jerky
    float out;            // 0 = away, 1 = in hand; slides in from below right
    float spray;          // 0..1: nozzle down, shake, mist
    float sway_x, sway_y; // -1..1, right and down: how far the can lags behind the view
    float hit_x, hit_y;   // where the mist goes, in pixels
    bool hit;             // false: the mist fades out towards the crosshair instead
    bool mist_only;       // the can is a real object in the hand: only the mist, from this point
    float from_x, from_y;
};

namespace detail {
struct V3 { float x, y, z; };
struct P2 { float x, y; };
constexpr float kPi = 3.14159265f;
enum class Mat { paint, steel, plastic };

inline float dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float clamp01(float v) { return v > 0 ? (v < 1 ? v : 1.f) : 0.f; } // NaN becomes 0
inline float finite_or(float v, float d) { return std::isfinite(v) ? v : d; }
inline float smooth(float v) { v = clamp01(v); return v * v * (3 - 2 * v); }
inline float noise(int a, int b) { // 0..1, the same for the same pair
    uint32_t n = uint32_t(a) * 374761393u + uint32_t(b) * 668265263u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return float((n ^ (n >> 16)) & 0xffff) / 65535.f;
}
inline V3 rgb_of(uint32_t c) { return {float(c >> 16 & 255) / 255.f, float(c >> 8 & 255) / 255.f, float(c & 255) / 255.f}; }
inline uint32_t pack(const V3& c, float a) {
    const auto b = [](float v) { return uint32_t(clamp01(v) * 255.f + 0.5f); };
    return b(c.x) << 24 | b(c.y) << 16 | b(c.z) << 8 | b(a);
}

// Can space: y up the can (0 bottom, 1 top), z towards the player, one unit = the can's height.
struct Model {
    std::vector<Tri>& out;
    float cx, cy, size;     // the can's middle on screen, and its height in pixels
    float cr, sr, cp, sp;   // roll (top to the left) and pitch (top towards the player)
    static constexpr float kEye = 4.5f; // the eye's distance, in can heights

    V3 turn(const V3& p) const {
        const float y = p.y * cp - p.z * sp, z = p.y * sp + p.z * cp;
        return {p.x * cr - y * sr, p.x * sr + y * cr, z};
    }
    P2 project(const V3& p) const {
        const V3 v = turn({p.x, p.y - 0.5f, p.z});
        const float k = size * kEye / (kEye - v.z);
        return {cx + v.x * k, cy - v.y * k};
    }
    P2 at(float angle, float r, float y) const { return project({r * std::cos(angle), y, r * std::sin(angle)}); }

    void tri(const P2& a, const P2& b, const P2& c, uint32_t rgba) const {
        const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        if (!(std::fabs(area) > 0.05f)) return; // too thin to see
        out.push_back({{a.x, b.x, c.x}, {a.y, b.y, c.y}, rgba});
    }
    static P2 toward(const P2& a, const P2& b, float px) { // the point px pixels from a on the way to b (or past it)
        const float dx = b.x - a.x, dy = b.y - a.y, l = std::sqrt(dx * dx + dy * dy);
        return l > 0.01f ? P2{a.x + dx / l * px, a.y + dy / l * px} : a;
    }
    // Corners bottom left, top left, top right, bottom right. glui fades every triangle's edge over a pixel, so two that
    // only touch show a seam. The halves therefore overlap by 1.2 px, and `more` reaches under the next quad.
    void quad(P2 a, P2 b, P2 c, P2 d, uint32_t rgba, bool more) const {
        if (more) {
            const P2 c0 = c, d0 = d;
            c = toward(c0, b, -2.2f), d = toward(d0, a, -2.2f);
        }
        const float ad = std::hypot(d.x - a.x, d.y - a.y), bc = std::hypot(c.x - b.x, c.y - b.y);
        tri(toward(a, d, std::fmin(1.2f, ad * 0.5f)), b, c, rgba);
        tri(a, toward(c, b, std::fmin(1.2f, bc * 0.5f)), d, rgba);
    }

    static V3 shade(const V3& n, Mat m, const V3& c) { // n in view space; light from above left, behind the player
        const float d = std::fmax(0.f, dot(n, {-0.48f, 0.58f, 0.658f}));
        if (m == Mat::steel) { // brushed metal: bright and dark stripes, by where the surface points
            static constexpr float kX[] = {-1.f, -0.8f, -0.5f, -0.28f, 0.05f, 0.4f, 0.72f, 0.9f, 1.f};
            static constexpr float kV[] = {0.34f, 0.52f, 1.f, 0.8f, 0.56f, 0.36f, 0.58f, 0.44f, 0.26f};
            int i = 0;
            while (i < 7 && n.x > kX[i + 1]) ++i;
            const float f = clamp01((n.x - kX[i]) / (kX[i + 1] - kX[i]));
            const float v = (kV[i] + (kV[i + 1] - kV[i]) * f) * (0.85f + 0.3f * n.y);
            return {c.x * v, c.y * v, c.z * v};
        }
        // Black still needs a visible body, so no colour is darker than a dark grey.
        const bool paint = m == Mat::paint;
        const float dark = std::pow(1.f - clamp01(n.z), 3.f);
        const float lit = 0.4f + 0.85f * d - 0.1f * dark;
        // The long highlight of a cylinder: by the sideways direction only, or the tilt would lose it.
        const float u = (n.x + 0.42f) / 0.1f, broad = (n.x + 0.36f) / 0.34f;
        const float gloss = clamp01(n.z * 1.5f) * ((paint ? 0.42f : 0.1f) * std::exp(-u * u) + 0.1f * std::exp(-broad * broad));
        const float edge = n.x > 0 ? 0.1f * dark : 0.05f * dark; // light bounced from behind
        const auto one = [&](float v) { return std::fmax(v, 0.055f) * lit + gloss + edge; };
        return {one(c.x), one(c.y), one(c.z)};
    }

    // The part of a ring from (r0, y0) up to (r1, y1) between two angles, left to right on screen. `cols`: columns in half
    // a turn. They sit at fixed angles, so the facets of rings on top of each other line up.
    void band(float y0, float r0, float y1, float r1, float from, float to, int cols, Mat m, const V3& c) const {
        const float l = std::hypot(y1 - y0, r0 - r1), ny = (r0 - r1) / l, nr = (y1 - y0) / l;
        const float lap = 1.2f / size / l; // reaches a pixel under the ring above
        const float rt = r1 + (r1 - r0) * lap, yt = y1 + (y1 - y0) * lap;
        P2 a = at(from, r0, y0), b = at(from, rt, yt);
        const float step = kPi / float(cols);
        float f = from;
        for (int i = int(std::ceil(from / step - 0.05f)) - 1; f > to; --i) {
            const bool last = float(i) * step < to + 0.05f * step;
            const float g = last ? to : float(i) * step, mid = (f + g) * 0.5f;
            const P2 d = at(g, r0, y0), e = at(g, rt, yt);
            quad(a, b, e, d, pack(shade(turn({nr * std::cos(mid), ny, nr * std::sin(mid)}), m, c), 1), !last);
            a = d, b = e, f = g;
        }
    }
    // A whole ring, only the side the player sees.
    void ring(float y0, float r0, float y1, float r1, int cols, Mat m, const V3& c) const {
        const V3 ax = turn({0, (y0 + y1) * 0.5f - 0.5f, 0}), e{-ax.x, -ax.y, kEye - ax.z};
        // The eye in can space (the turn undone), from this ring's middle.
        const float ey = -e.x * sr + e.y * cr;
        const V3 q{e.x * cr + e.y * sr, ey * cp + e.z * sp, -ey * sp + e.z * cp};
        const float l = std::hypot(y1 - y0, r0 - r1), ny = (r0 - r1) / l, nr = (y1 - y0) / l;
        const float side = std::hypot(q.x, q.z), k = ((r0 + r1) * 0.5f * nr - ny * q.y) / (nr * side);
        if (k >= 1) return; // faces away all round
        const float half = k <= -1 ? kPi : std::acos(k), front = std::atan2(q.z, q.x);
        band(y0, r0, y1, r1, front + half, front - half, cols, m, c);
    }
    void disc(float y, float r, int cols, Mat m, const V3& c) const { // a flat top
        const uint32_t rgba = pack(shade(turn({0, 1, 0}), m, c), 1);
        for (int i = 0; i < cols; ++i) {
            const float f = kPi * (1 - float(i) / float(cols)), g = kPi * (1 - float(i + 1) / float(cols));
            quad(at(f, r, y), at(-f, r, y), at(-g, r, y), at(g, r, y), rgba, i + 1 < cols);
        }
    }
    void hexagon(const P2& p, float r, float turned, uint32_t rgba) const {
        P2 v[6];
        for (int i = 0; i < 6; ++i) v[i] = {p.x + r * std::cos(turned + float(i) * kPi / 3), p.y + r * std::sin(turned + float(i) * kPi / 3)};
        for (int i = 1; i < 5; ++i) tri(v[0], v[i], v[i + 1], rgba);
    }
};

// Three layers: a cone of faint nested wedges, streaks that run along it, and a cloud where it lands. glui has no soft
// triangle, so softness comes from many faint shapes with tapered ends.
inline void mist(const Model& m, const State& s, const P2& from, float amount) {
    const bool hit = s.hit && std::isfinite(s.hit_x) && std::isfinite(s.hit_y);
    P2 to = hit ? P2{std::clamp(s.hit_x, -s.w, 2 * s.w), std::clamp(s.hit_y, -s.h, 2 * s.h)} : P2{s.w * 0.5f, s.h * 0.5f};
    if (!hit) to = {from.x + (to.x - from.x) * 0.7f, from.y + (to.y - from.y) * 0.7f};
    const float dx = to.x - from.x, dy = to.y - from.y, len = std::hypot(dx, dy);
    if (len < 2) return;
    const float nx = -dy / len, ny = dx / len, wide = s.h * 0.028f;
    const V3 c = rgb_of(s.rgb);
    constexpr int kWedges = 12, kStreaks = 60;
    for (int i = 0; i < kWedges; ++i) {
        const float reach = 0.35f + 0.65f * noise(i, 7), r = wide * reach * (0.12f + 0.88f * float(i) / float(kWedges - 1));
        const P2 e{from.x + dx * reach, from.y + dy * reach};
        m.tri(from, {e.x + nx * r, e.y + ny * r}, {e.x - nx * r, e.y - ny * r}, pack(c, (hit ? 0.045f : 0.03f) * amount));
    }
    for (int i = 0; i < kStreaks; ++i) {
        const float life = s.t * 2.2f + float(i) * 0.618034f, turn = std::floor(life), p = life - turn;
        const int run = int(turn);
        const float along = p * (1.5f - 0.5f * p); // slows down on screen as it gets farther away
        const float ray = (noise(i + 91, run) + noise(i + 53, run) - 1.f) * wide; // each keeps to its own line out of the nozzle
        const float half = 0.05f + 0.06f * noise(i, run), r = wide * (0.05f + 0.33f * along) * (0.5f + noise(i + 17, run));
        const float a = amount * 0.115f * smooth(p * 8) * (hit ? 1 - 0.3f * p : (1 - p) * (1 - p)) * smooth((1 - p) * 6);
        const auto point = [&](float k, float side) {
            k = std::clamp(k, 0.f, 1.f);
            return P2{from.x + dx * k + nx * (ray * k + side), from.y + dy * k + ny * (ray * k + side)};
        };
        const P2 tail = point(along - half, 0), head = point(along + half, 0);
        const uint32_t rgba = pack(c, a);
        m.tri(tail, point(along, r), head, rgba), m.tri(tail, head, point(along, -r), rgba);
    }
    if (!hit) return;
    for (int i = 0; i < 6; ++i) { // the cloud breathes a little
        const float r = wide * (0.35f + 0.24f * float(i)) * (1 + 0.08f * std::sin(s.t * 9 + float(i) * 2));
        m.hexagon(to, r, float(i) * 0.5f + s.t, pack(c, 0.05f * amount));
    }
}
} // namespace detail

// Fills `out` (cleared first) with the can and its mist, in drawing order; at most kMaxTris. Nothing while it is away.
constexpr int kMaxTris = 700;
inline void build(const State& in, std::vector<Tri>& out) {
    using namespace detail;
    out.clear();
    if (!(in.w >= 64 && in.h >= 64) || !std::isfinite(in.w) || !std::isfinite(in.h)) return;
    State s = in;
    s.out = clamp01(s.out), s.spray = clamp01(s.spray), s.t = std::clamp(finite_or(s.t, 0), 0.f, 1e6f);
    s.sway_x = std::clamp(finite_or(s.sway_x, 0), -1.f, 1.f), s.sway_y = std::clamp(finite_or(s.sway_y, 0), -1.f, 1.f);
    if (s.out <= 0) return;
    if (out.capacity() < size_t(kMaxTris)) out.reserve(size_t(kMaxTris));

    if (s.mist_only) {
        const Model m{out, 0, 0, 1, 1, 0, 1, 0};
        if (s.spray > 0.01f && std::isfinite(s.from_x) && std::isfinite(s.from_y)) mist(m, s, {s.from_x, s.from_y}, s.spray);
        return;
    }
    const float away = (1 - s.out) * (1 - s.out), h = s.h; // eases out
    const float buzz = s.spray * h * 0.0011f;
    const float roll = 0.21f - 0.035f * s.sway_x - 0.5f * away + 0.004f * s.spray * std::sin(s.t * 83);
    const float pitch = 0.36f + 0.04f * s.sway_y;
    // Placed from the middle of the window by its height, so a wide screen doesn't push the can to the far edge.
    const Model m{out,
                  s.w * 0.5f + std::fmin(s.w * 0.22f, h * 0.42f) + h * (0.022f * s.sway_x + 0.2f * away) + buzz * std::sin(s.t * 97),
                  h * (0.815f + 0.018f * s.sway_y + 0.42f * away) + buzz * std::sin(s.t * 71 + 1),
                  h * 0.285f, std::cos(roll), std::sin(roll), std::cos(pitch), std::sin(pitch)};

    const V3 paint = rgb_of(s.rgb), steel{0.93f, 0.95f, 0.98f}, ink{0.13f, 0.135f, 0.15f}, cream{0.93f, 0.91f, 0.86f};
    // Bottom to top: seen from above, every ring hides the one below it. Radii are for a body of 0.155.
    m.ring(0.f, 0.15f, 0.01f, 0.161f, 14, Mat::steel, steel);
    m.ring(0.01f, 0.161f, 0.03f, 0.161f, 14, Mat::steel, steel);
    m.ring(0.03f, 0.155f, 0.1f, 0.155f, 14, Mat::steel, steel);
    m.ring(0.1f, 0.155f, 0.112f, 0.155f, 12, Mat::plastic, ink);
    m.ring(0.112f, 0.155f, 0.655f, 0.155f, 26, Mat::paint, paint);
    m.ring(0.655f, 0.155f, 0.667f, 0.155f, 12, Mat::plastic, ink);
    m.ring(0.667f, 0.155f, 0.735f, 0.155f, 14, Mat::steel, steel);
    // The label: a drop in the paint colour and two lines of print. Dark on light paint, or it would not stand out.
    const bool light = paint.x * 0.3f + paint.y * 0.59f + paint.z * 0.11f > 0.6f;
    const V3 &field = light ? ink : cream, &print = light ? cream : ink;
    const float mid = 1.75f, up = 0.0245f, lap = 1.5f / m.size;
    m.band(0.2f, 0.1555f, 0.55f, 0.1555f, mid + 0.62f, mid - 0.62f, 24, Mat::plastic, field);
    static constexpr float kDrop[] = {0.13f, 0.25f, 0.29f, 0.26f, 0.17f, 0.08f, 0.f}; // half width, bottom to top
    for (int i = 0; i < 6; ++i) {
        const float y = 0.345f + up * float(i), a = kDrop[i], b = kDrop[i + 1];
        m.quad(m.at(mid + a, 0.156f, y), m.at(mid + b, 0.156f, y + up + lap), m.at(mid - b, 0.156f, y + up + lap), m.at(mid - a, 0.156f, y),
               pack(Model::shade(m.turn({std::cos(mid), 0, std::sin(mid)}), Mat::plastic, paint), 1), false);
    }
    m.band(0.282f, 0.156f, 0.308f, 0.156f, mid + 0.42f, mid - 0.42f, 12, Mat::plastic, print);
    m.band(0.242f, 0.156f, 0.257f, 0.156f, mid + 0.42f, mid - 0.15f, 12, Mat::plastic, print);
    // Seam, dome, valve cup.
    m.ring(0.735f, 0.163f, 0.757f, 0.163f, 14, Mat::steel, steel);
    m.ring(0.757f, 0.163f, 0.767f, 0.149f, 14, Mat::steel, steel);
    m.ring(0.767f, 0.149f, 0.808f, 0.134f, 14, Mat::steel, steel);
    m.ring(0.808f, 0.134f, 0.84f, 0.106f, 14, Mat::steel, steel);
    m.ring(0.84f, 0.106f, 0.856f, 0.074f, 14, Mat::steel, steel);
    // Collar in the paint colour, then the button, which goes down while spraying.
    m.ring(0.853f, 0.078f, 0.885f, 0.074f, 12, Mat::paint, paint);
    m.disc(0.885f, 0.074f, 6, Mat::paint, paint);
    const float down = 0.02f * s.spray, top = 1.f - down;
    m.disc(0.8855f, 0.054f, 4, Mat::plastic, ink);
    m.ring(0.886f, 0.047f, top - 0.008f, 0.043f, 10, Mat::plastic, cream);
    m.ring(top - 0.008f, 0.043f, top, 0.037f, 10, Mat::plastic, cream);
    m.disc(top, 0.037f, 5, Mat::plastic, cream);
    // The nozzle hole points at the crosshair: left, and still just on the side the player sees.
    const float jet = 2.72f, jy = top - 0.045f;
    m.band(jy - 0.017f, 0.0463f, jy + 0.017f, 0.0463f, jet + 0.38f, jet - 0.38f, 8, Mat::plastic, {0.55f, 0.54f, 0.52f});
    m.band(jy - 0.009f, 0.047f, jy + 0.009f, 0.047f, jet + 0.2f, jet - 0.2f, 8, Mat::plastic, {0.02f, 0.02f, 0.02f});

    if (s.spray > 0.01f && s.out > 0.9f) mist(m, s, m.at(jet, 0.05f, jy), s.spray * (s.out - 0.9f) * 10);
}
} // namespace can
