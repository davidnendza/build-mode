// Random convex faces minus random outlines: every sample point must be covered exactly when it is in the face and in no outline.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
#include "../../src/can_mask.h"
using namespace mask;
std::mt19937 R(5);
float U(float a, float b) { return std::uniform_real_distribution<float>(a, b)(R); }
double edge(const Poly& p, Pt q) { double d = 1e9; for (size_t i = 0; i < p.size(); ++i) { Pt a = p[i], b = p[(i + 1) % p.size()]; d = std::fmin(d, side(a, b, q) / (std::hypot(b.x - a.x, b.y - a.y) + 1e-9)); } return d; } // > 0 inside
Poly blob(int n, float cx, float cy, float r) { std::vector<Pt> v; for (int i = 0; i < n; ++i) v.push_back({cx + U(-r, r), cy + U(-r, r)}); return hull(v); }
int main() {
    long bad = 0, n = 0, lines = 0;
    for (int t = 0; t < 40000; ++t) {
        Poly f = blob(3 + R() % 6, U(0, 500), U(0, 500), U(5, 300));
        if (f.empty()) continue;
        if (R() % 2) std::reverse(f.begin(), f.end()); // faces come in either order
        std::vector<Poly> cut;
        for (int i = 0; i < 3; ++i) cut.push_back(R() % 8 ? blob(3 + R() % 30, U(0, 500), U(0, 500), U(5, 250)) : Poly{});
        std::vector<const Poly*> cp; for (auto& c : cut) cp.push_back(&c);
        const auto s = without(f, cp);
        Poly g = f; if (edge(g, {0, 0}) == 1e9) continue;
        Poly fw = hull(f);
        for (int k = 0; k < 30; ++k) {
            const Pt q{U(-50, 550), U(-50, 550)};
            double e = edge(fw, q); bool want = e > 0, close = std::fabs(e) < 0.3;
            for (auto& c : cut) if (!c.empty()) { e = edge(c, q); if (e > 0) want = false; close |= std::fabs(e) < 0.3; }
            if (close) continue;
            int have = 0;
            for (auto p : s) { Poly h = p; double ar = 0; for (size_t i = 1; i + 1 < h.size(); ++i) ar += side(h[0], h[i], h[i + 1]); if (ar < 0) std::reverse(h.begin(), h.end()); if (edge(h, q) > 0) ++have; }
            ++n; if ((have > 0) != want) { if (!bad++) printf("point: have %d want %d\n", have, want); }
        }
        const Pt a{U(-50, 550), U(-50, 550)}, b{U(-50, 550), U(-50, 550)};
        const auto l = without(a, b, cp);
        for (int k = 0; k < 20; ++k) {
            const float u = U(0, 1); const Pt q{a.x + (b.x - a.x) * u, a.y + (b.y - a.y) * u};
            bool want = true, close = false;
            for (auto& c : cut) if (!c.empty()) { const double e = edge(c, q); if (e > 0) want = false; close |= std::fabs(e) < 0.3; }
            if (close) continue;
            int have = 0; for (auto& [x, y] : l) have += u > x && u < y;
            ++lines; if (have != int(want)) { if (!bad++) printf("line: have %d want %d\n", have, want); }
        }
    }
    printf("%ld points, %ld line points, %ld wrong\n", n, lines, bad);
    return bad != 0;
}
