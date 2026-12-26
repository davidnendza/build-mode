// paint_mix.h: ends, idle mixes, evenness, that long spraying gets there, and that the hues come out like paint.
#include <cstdio>
#include <cstdlib>
#include <random>
#include "../../src/paint_mix.h"
using paint::mix;
static int bad = 0;
#define CHECK(x) do { if (!(x)) { if (bad++ < 10) printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)
static int R(uint32_t c) { return c >> 16 & 255; }
static int G(uint32_t c) { return c >> 8 & 255; }
static int B(uint32_t c) { return c & 255; }
static double lum(uint32_t c) { return .2126 * pow(R(c) / 255., 2.2) + .7152 * pow(G(c) / 255., 2.2) + .0722 * pow(B(c) / 255., 2.2); }
int main() {
    std::mt19937 r(5);
    long slow = 0, over = 0;
    for (int i = 0; i < 300000; ++i) {
        const uint32_t pick[] = {0, 0xffffff, 0xff0000, 0x00ff00, 0x0000ff, 0xffff00};
        const uint32_t a = r() % 5 ? r() & 0xffffff : pick[r() % 6], b = r() % 5 ? r() & 0xffffff : pick[r() % 6];
        const int t = 1 + r() % 254;
        const uint32_t m = mix(a, b, t);
        CHECK(m <= 0xffffff && mix(a, b, 0) == a && mix(a, b, 255) == b && mix(a, a, t) == a && (a == b || m != a));
        const double lo = std::min(lum(a), lum(b)), hi = std::max(lum(a), lum(b));
        if (lum(m) > hi * 1.08 + .012) ++over; // never brighter than both
        (void)lo;
    }
    for (int i = 0; i < 4000; ++i) { // small puffs all the time
        uint32_t c = r() & 0xffffff; const uint32_t b = r() & 0xffffff; const int t = 1 + r() % 60; int n = 0;
        while (c != b && n < 20000) c = mix(c, b, t), ++n;
        if (c != b) ++slow;
    }
    const uint32_t by = mix(0x0059ff, 0xf5c814, 128), ry = mix(0xc81e1e, 0xf5c814, 160), rw = mix(0xc81e1e, 0xffffff, 100), rb = mix(0xc81e1e, 0x0059ff, 110), g = mix(0xffffff, 0x000000, 128);
    printf("blue+yellow %06X red+yellow %06X red+white %06X red+blue %06X white+black %06X; brighter than both %ld, never there %ld\n", by, ry, rw, rb, g, over, slow);
    CHECK(G(by) > R(by) + 20 && G(by) > B(by) + 20);
    CHECK(R(ry) > G(ry) && G(ry) > B(ry) + 40);
    CHECK(R(rw) > G(rw) + 15 && G(rw) > 60);
    CHECK(R(rb) > G(rb) && B(rb) > G(rb));
    CHECK(abs(R(g) - G(g)) < 4 && abs(G(g) - B(g)) < 4);
    CHECK(!over && !slow);
    puts(bad ? "FAILED" : "ALL PASSED");
    return bad != 0;
}
