// Offline test of src/pack.h: random and real data there and back, then broken streams. Arguments: files to pack.
#include "../../src/pack.h"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
static std::mt19937_64 rng(7);
static uint32_t ru(uint32_t n) { return n ? uint32_t(rng() % n) : 0; }
static int fails = 0;
static void both(const std::string& s) {
    std::string b;
    const std::string p = pack::squeeze(s);
    if (!pack::unsqueeze(p, s.size(), b) || b != s) ++fails, printf("FAIL there and back, %zu bytes\n", s.size());
    if (pack::unsqueeze(p, s.size() + 1, b) || (s.size() && pack::unsqueeze(p, s.size() - 1, b))) ++fails, printf("FAIL wrong size taken\n");
}
int main(int argc, char** argv) {
    for (int k = 0; k < 20000; ++k) {
        std::string s;
        const uint32_t n = ru(k % 50 ? 300 : 20000), abc = 1 + ru(k % 3 ? 4 : 256);
        while (s.size() < n) {
            if (s.size() > 8 && ru(4) == 0) { const size_t a = ru(uint32_t(s.size())), l = ru(80); for (size_t j = 0; j < l; ++j) s += s[a + j]; }
            else s += char(ru(abc));
        }
        both(s);
        std::string p = pack::squeeze(s), b;
        for (int m = 0; m < 5; ++m) { // broken: only has to stay inside its buffers
            std::string q = p;
            for (uint32_t e = 1 + ru(4); e && !q.empty(); --e) q[ru(uint32_t(q.size()))] = char(ru(256));
            if (ru(3) == 0) q.resize(ru(uint32_t(q.size()) + 1));
            if (pack::unsqueeze(q, s.size(), b) && b.size() != s.size()) ++fails, printf("FAIL size\n");
        }
        std::string j;
        for (uint32_t e = ru(60); e; --e) j += char(ru(256));
        pack::unsqueeze(j, ru(100000), b);
        if (b.size() > 100000) ++fails, printf("FAIL too big\n");
    }
    both("");
    for (int a = 1; a < argc; ++a) {
        std::ifstream f(argv[a], std::ios::binary);
        const std::string s((std::istreambuf_iterator<char>(f)), {});
        const auto t0 = std::chrono::steady_clock::now();
        const std::string p = pack::squeeze(s);
        const auto t1 = std::chrono::steady_clock::now();
        std::string b;
        const bool ok = pack::unsqueeze(p, s.size(), b) && b == s;
        const auto t2 = std::chrono::steady_clock::now();
        const auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
        if (!ok) ++fails;
        printf("%s %9zu -> %8zu (%.1f x) %.0f ms / %.0f ms  %s\n", ok ? "ok  " : "FAIL", s.size(), p.size(), double(s.size()) / double(p.size()), ms(t1 - t0), ms(t2 - t1), argv[a]);
    }
    printf(fails ? "%d FAILED\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
