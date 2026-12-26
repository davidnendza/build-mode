#include "../../src/outline.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
static int fails = 0;
#define CHECK(x) do { if (!(x)) ++fails, printf("FAIL line %d: %s\n", __LINE__, #x); } while (0)
using V = std::vector<std::array<int, 3>>;
static double total(const std::vector<outline::Seg>& s) { double t = 0; for (const auto& e : s) for (int k = 0; k < 3; ++k) t += std::fabs(e.b[k] - e.a[k]); return t; }
int main() {
    auto one = outline::edges({{5, -3, 2}}, 3000);
    CHECK(one.size() == 12 && total(one) == 12);
    for (const auto& e : one) for (int k = 0; k < 3; ++k) { const float c = k == 0 ? 5.f : k == 1 ? -3.f : 2.f; CHECK(std::fabs(e.a[k] - c) == 0.5f && std::fabs(e.b[k] - c) == 0.5f); }
    V box, shell, ell;
    for (int x = 0; x < 9; ++x) for (int y = 0; y < 7; ++y) for (int z = 0; z < 5; ++z) {
        box.push_back({x, y, z});
        if (!x || !y || !z || x == 8 || y == 6 || z == 4) shell.push_back({x, y, z});
        if (x < 3 || y < 2) ell.push_back({x, y, z});
    }
    CHECK(outline::edges(box, 3000).size() == 12 && total(outline::edges(box, 3000)) == 4 * (9 + 7 + 5));
    CHECK(outline::edges(shell, 3000).size() == 12); // the room inside doesn't show
    CHECK(outline::edges(ell, 3000).size() == 18);
    CHECK(outline::edges({}, 3000).empty());
    std::mt19937 r(3);
    double worst = 0;
    for (int it = 0; it < 60; ++it) {
        V c;
        const int far = it % 6 == 0 ? 30000 : it % 6 == 1 ? 400 : 60;
        for (int k = 0; k < 20000; ++k) c.push_back({int(r() % (2 * far)) - far, int(r() % far) - far / 2, int(r() % (2 * far)) - far});
        const auto t = std::chrono::steady_clock::now();
        const auto e = outline::edges(c, 3000);
        worst = std::max(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
        CHECK(!e.empty() && e.size() <= 3000);
        for (const auto& s : e) for (int k = 0; k < 3; ++k) CHECK(s.a[k] >= -far - 1 && s.b[k] <= far + 1);
    }
    printf("slowest %.0f ms\n", worst);
    printf(fails ? "%d FAILED\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
