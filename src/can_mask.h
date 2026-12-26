// Cutting convex outlines out of polygons and lines on the screen. Pure C++; tested by tools/fuzz/test_mask.cpp.
// (Included inside build_mode.cpp's namespace, after <vector>, <algorithm> and <cmath>.)
namespace mask {
struct Pt { float x, y; };
using Poly = std::vector<Pt>; // convex
inline double side(const Pt& a, const Pt& b, const Pt& p) { return (double(b.x) - a.x) * (double(p.y) - a.y) - (double(b.y) - a.y) * (double(p.x) - a.x); }

// The convex hull, corners in the order that makes side() positive inside. Empty when it has no area.
inline Poly hull(std::vector<Pt> p) {
    std::sort(p.begin(), p.end(), [](const Pt& a, const Pt& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    Poly h;
    for (int pass = 0; pass < 2; ++pass) {
        const size_t from = h.size();
        for (const Pt& q : p) {
            while (h.size() >= from + 2 && side(h[h.size() - 2], h.back(), q) <= 0.5) h.pop_back(); // (nearly straight corners go too)
            h.push_back(q);
        }
        if (!h.empty()) h.pop_back();
        std::reverse(p.begin(), p.end());
    }
    return h.size() < 3 ? Poly{} : h;
}
// The part of p on one side of the line a-b: keep = 1 inside, -1 outside.
inline Poly half(const Poly& p, const Pt& a, const Pt& b, double keep) {
    Poly out;
    for (size_t i = 0; i < p.size(); ++i) {
        const Pt &u = p[i], &v = p[(i + 1) % p.size()];
        const double su = side(a, b, u) * keep, sv = side(a, b, v) * keep;
        if (su >= 0) out.push_back(u);
        if ((su > 0 && sv < 0) || (su < 0 && sv > 0)) {
            const double t = su / (su - sv);
            out.push_back({float(u.x + (v.x - u.x) * t), float(u.y + (v.y - u.y) * t)});
        }
    }
    return out;
}
inline double area(const Poly& p) {
    double s = 0;
    for (size_t i = 1; i + 1 < p.size(); ++i) s += side(p[0], p[i], p[i + 1]);
    return std::fabs(s) * 0.5;
}
inline bool apart(const Poly& a, const Poly& b) {
    float al = 1e9f, ar = -1e9f, at = 1e9f, ab = -1e9f, bl = 1e9f, br = -1e9f, bt = 1e9f, bb = -1e9f;
    for (const Pt& p : a) al = std::fmin(al, p.x), ar = std::fmax(ar, p.x), at = std::fmin(at, p.y), ab = std::fmax(ab, p.y);
    for (const Pt& p : b) bl = std::fmin(bl, p.x), br = std::fmax(br, p.x), bt = std::fmin(bt, p.y), bb = std::fmax(bb, p.y);
    return al >= br || bl >= ar || at >= bb || bt >= ab;
}
// The pieces overlap by 1.2 px, because glui fades every edge over a pixel; none enters an outline.
inline std::vector<Poly> without(const Poly& p, const std::vector<const Poly*>& cut) {
    std::vector<Poly> now{p};
    for (const Poly* const cp : cut) {
        const Poly& c = *cp;
        if (c.empty() || apart(p, c)) continue;
        std::vector<Poly> next;
        for (Poly& piece : now) {
            Poly in = piece;
            std::vector<Poly> outer;
            for (size_t i = 0; i < c.size() && in.size() >= 3; ++i) {
                const Pt &a = c[i], &b = c[(i + 1) % c.size()];
                Poly o = half(in, a, b, -1);
                if (o.size() >= 3 && area(o) > 0.05) outer.push_back(std::move(o));
                const double l = std::hypot(double(b.x) - a.x, double(b.y) - a.y) + 1e-9;
                const float ox = float(1.2 * (double(b.y) - a.y) / l), oy = float(-1.2 * (double(b.x) - a.x) / l);
                in = half(in, {a.x + ox, a.y + oy}, {b.x + ox, b.y + oy}, 1);
            }
            if (in.size() < 3 || area(in) < 0.05) next.push_back(std::move(piece)); // they don't meet: keep it whole
            else for (Poly& o : outer) next.push_back(std::move(o));
        }
        now = std::move(next);
    }
    return now;
}
// The parts of the line a-b outside, as fractions of it.
inline std::vector<std::pair<float, float>> without(const Pt& a, const Pt& b, const std::vector<const Poly*>& cut) {
    std::vector<std::pair<float, float>> now{{0.f, 1.f}};
    for (const Poly* const cp : cut) {
        const Poly& c = *cp;
        if (c.empty()) continue;
        double lo = 0, hi = 1;
        for (size_t i = 0; i < c.size() && lo < hi; ++i) {
            const double sa = side(c[i], c[(i + 1) % c.size()], a), sb = side(c[i], c[(i + 1) % c.size()], b);
            if (sa < 0 && sb < 0) hi = -1;
            else if (sa < 0) lo = std::fmax(lo, sa / (sa - sb));
            else if (sb < 0) hi = std::fmin(hi, sa / (sa - sb));
        }
        if (!(lo < hi)) continue;
        std::vector<std::pair<float, float>> next;
        for (const auto& [f, t] : now) {
            if (f < lo) next.push_back({f, std::fmin(t, float(lo))});
            if (t > hi) next.push_back({std::fmax(f, float(hi)), t});
        }
        now = std::move(next);
    }
    return now;
}
} // namespace mask
