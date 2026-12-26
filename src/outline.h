// The outline of a whole vehicle as few lines: the edges of its shape in blocks, seen from outside (rooms inside are
// filled up), coarser for a big one until it fits. Pure C++ (tools/fuzz/test_outline.cpp runs it alone).
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace outline {

struct Seg { float a[3], b[3]; }; // in blocks; whole numbers are block centres, so an edge lies at .5

// cells: x, y, z each. At most `most` lines come back (none only for no cells).
inline std::vector<Seg> edges(const std::vector<std::array<int, 3>>& cells, size_t most) {
    std::vector<Seg> out;
    if (cells.empty()) return out;
    int lo[3], hi[3];
    for (int k = 0; k < 3; ++k) lo[k] = hi[k] = cells[0][k];
    for (const auto& c : cells)
        for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], c[k]), hi[k] = std::max(hi[k], c[k]);
    for (int64_t step = 1;; step *= 2) {
        // The grid has an empty layer all round: that is where "outside" starts.
        int64_t n[3];
        for (int k = 0; k < 3; ++k) n[k] = (int64_t(hi[k]) - lo[k]) / step + 3;
        if (n[0] > 4000 || n[1] > 4000 || n[2] > 4000 || n[0] * n[1] * n[2] > 4000000) continue;
        const auto at = [&](int64_t x, int64_t y, int64_t z) { return size_t((z * n[1] + y) * n[0] + x); };
        std::vector<uint8_t> g(size_t(n[0] * n[1] * n[2]), 0); // 0 not reached, 1 the vehicle, 2 outside
        for (const auto& c : cells) g[at((int64_t(c[0]) - lo[0]) / step + 1, (int64_t(c[1]) - lo[1]) / step + 1, (int64_t(c[2]) - lo[2]) / step + 1)] = 1;
        std::vector<uint32_t> todo{0};
        g[0] = 2;
        const int64_t jump[3] = {1, n[0], n[0] * n[1]};
        while (!todo.empty()) {
            const int64_t i = todo.back();
            todo.pop_back();
            const int64_t p[3] = {i % n[0], i / n[0] % n[1], i / jump[2]};
            for (int k = 0; k < 3; ++k)
                for (int d = -1; d <= 1; d += 2)
                    if (p[k] + d >= 0 && p[k] + d < n[k] && !g[size_t(i + d * jump[k])]) g[size_t(i + d * jump[k])] = 2, todo.push_back(uint32_t(i + d * jump[k]));
        }
        out.clear();
        const auto solid = [&](int64_t x, int64_t y, int64_t z) { return g[at(x, y, z)] != 2; };
        bool fits = true;
        for (int k = 0; k < 3 && fits; ++k) { // edges along k, between the four blocks round each line
            const int u = (k + 1) % 3, v = (k + 2) % 3;
            for (int64_t a = 1; a < n[u] && fits; ++a)
                for (int64_t b = 1; b < n[v] && fits; ++b) {
                    int64_t from = -1;
                    for (int64_t c = 0; c <= n[k]; ++c) {
                        bool edge = false;
                        if (c < n[k]) {
                            int64_t p[3];
                            bool s[4];
                            for (int q = 0; q < 4; ++q) p[k] = c, p[u] = a - (q & 1), p[v] = b - (q >> 1), s[q] = solid(p[0], p[1], p[2]);
                            const int m = s[0] + s[1] + s[2] + s[3];
                            edge = m == 1 || m == 3 || (m == 2 && s[0] == s[3]); // (two side by side are a flat face)
                        }
                        if (edge && from < 0) from = c;
                        if (edge || from < 0) continue;
                        if (out.size() >= most) { fits = false; break; }
                        Seg e;
                        const auto put = [&](float* o, int64_t along) {
                            const int64_t w[3] = {k == 0 ? along : u == 0 ? a : b, k == 1 ? along : u == 1 ? a : b, k == 2 ? along : u == 2 ? a : b};
                            for (int q = 0; q < 3; ++q) o[q] = float(std::min(int64_t(lo[q]) + (w[q] - 1) * step, int64_t(hi[q]) + 1)) - 0.5f;
                        };
                        put(e.a, from), put(e.b, c);
                        out.push_back(e), from = -1;
                    }
                }
        }
        if (fits) return out;
        if (n[0] <= 4 && n[1] <= 4 && n[2] <= 4) return out; // (`most` is under a dozen or two: what there is)
    }
}

} // namespace outline
