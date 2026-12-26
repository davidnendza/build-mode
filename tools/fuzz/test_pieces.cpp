// Offline test of src/pieces.h. Build and run: tools/fuzz/build_pieces.bat. Exit code 0 = all passed.
#include "../../src/pieces.h"
#include <array>
#include <cstdio>
#include <random>
#include <set>
using namespace geo;
int fails = 0;
#define CHECK(x, ...) do { if (!(x)) { if (++fails < 40) { printf("FAIL line %d: %s ", __LINE__, #x); printf(__VA_ARGS__); printf("\n"); } } } while (0)
static std::vector<std::array<int, 9>> rots() {
    std::vector<std::array<int, 9>> v;
    int p[3] = {0, 1, 2};
    do
        for (int s = 0; s < 8; ++s) {
            std::array<int, 9> R{};
            for (int j = 0; j < 3; ++j) R[3 * j + p[j]] = (s >> j & 1) ? -1 : 1;
            const int det = R[0] * (R[4] * R[8] - R[7] * R[5]) - R[3] * (R[1] * R[8] - R[7] * R[2]) + R[6] * (R[1] * R[5] - R[4] * R[2]);
            if (det == 1) v.push_back(R);
        }
    while (std::next_permutation(p, p + 3));
    return v;
}
static auto nothing = [](const Vox&, At&) { return false; };
int main() {
    const auto rs = rots();
    CHECK(rs.size() == 24, "%zu", rs.size());
    const std::unordered_set<uint64_t> none;
    // every draggable part, every rotation, many ends: no overlap, inside the box, one connected mass (except where a
    // part's sides carry no surface), S first
    std::mt19937 g(7);
    for (int i = 0; i < parts::kPartCount; ++i) {
        const parts::PartDef* d = &parts::kParts[i];
        if (!parts::ex(d).drag) continue;
        size_t most = 0, lonely = 0, lists = 0;
        for (const auto& R : rs)
            for (int it = 0; it < 40; ++it) {
                Vox S{int(g() % 9) - 4, int(g() % 9) - 4, int(g() % 9) - 4};
                int e[3] = {int(g() % 41) - 20, int(g() % 41) - 20, int(g() % 41) - 20};
                e[g() % 3] = 0;
                if (it % 4 == 0) e[g() % 3] = 0;
                const uint8_t t0 = it % 3 ? uint8_t(g() % 8) : uint8_t(0);
                const Vox E = clamp_end(d, R.data(), S, {S.x + e[0], S.y + e[1], S.z + e[2]});
                std::vector<Piece> L;
                drag_list(d, R.data(), t0, S, E, L);
                CHECK(L[0].vp == S, "%s", d->stem);
                { // a mirrored part's drag is the mirror of the plain part's drag
                    const int a = int(g() % 3);
                    const Sym sy{a + 1, 2 * vax(S, a)};
                    uint8_t t1 = t0;
                    for (int k = 0; k < 3; ++k)
                        if (R[size_t(3 * k + a)]) t1 ^= uint8_t(1 << k);
                    std::vector<Piece> M;
                    drag_list(d, R.data(), t1, S, mirror_cell(sy, E), M);
                    std::multiset<std::pair<uint64_t, std::pair<int, const void*>>> A, B;
                    for (const Piece& p : L) A.insert({cell_key(mirror_cell(sy, p.vp)), {p.t ^ t0 ^ t1, p.def}});
                    for (const Piece& p : M) B.insert({cell_key(p.vp), {p.t, p.def}});
                    CHECK(A == B, "%s: mirrored drag differs", d->stem);
                }
                std::set<uint64_t> cells;
                size_t want = 0;
                for (const Piece& p : L) {
                    for (int k = 0; k < p.def->nvox; ++k) cells.insert(cell_key(part_cell(p.def, R.data(), p.t, p.vp, k))), ++want;
                    for (int k = 0; k < 3; ++k) CHECK(vax(p.vp, k) >= std::min(vax(S, k), vax(E, k)) && vax(p.vp, k) <= std::max(vax(S, k), vax(E, k)), "%s outside", d->stem);
                }
                CHECK(cells.size() == want, "%s overlaps itself: %zu of %zu, e %d %d %d", d->stem, cells.size(), want, e[0], e[1], e[2]);
                Plan pl;
                plan(L, R.data(), Sym{}, 0, true, nothing, none, pl);
                most = std::max(most, L.size()), ++lists, lonely += pl.put.size() != L.size();
            }
        printf("%-42s most pieces %4zu, lists with a loose piece %zu of %zu\n", d->stem, most, lonely, lists);
    }
    // the exact shapes of a slope: 1x1 wedge, 1x4 wedge, pyramid
    const int I[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    for (const char* s : {"02_wedge", "08_wedge_4", "03_pyramid", "04_invpyramid", "09_pyramid_4", "13_pyramid_4x4"}) {
        const parts::PartDef* d = parts::find(s);
        std::vector<Piece> L;
        size_t best = 0; int bx = 0, by = 0, bz = 0;
        for (int x = -12; x <= 12; x += 12) for (int y = -12; y <= 12; y += 12) for (int z = -12; z <= 12; z += 12) {
            if ((x != 0) + (y != 0) + (z != 0) != 2) continue;
            drag_list(d, I, 0, {0, 0, 0}, {x, y, z}, L);
            if (L.size() > best) best = L.size(), bx = x, by = y, bz = z;
        }
        drag_list(d, I, 0, {0, 0, 0}, {bx, by, bz}, L);
        printf("%s to %d,%d,%d: %zu pieces:", s, bx, by, bz, L.size());
        for (size_t k = 0; k < L.size() && k < 5; ++k) printf(" %s t%d (%d,%d,%d)", L[k].def->stem, L[k].t, L[k].vp.x, L[k].vp.y, L[k].vp.z);
        printf("\n");
        CHECK(best > 2, "%s has no slope", s);
    }
    // twins: mirrored cells are exactly the mirror of the original's cells; twice gives the original back
    for (int i = 0; i < parts::kPartCount; ++i)
        for (const auto& R : rs)
            for (int a = 1; a <= 3; ++a) {
                const Sym sy{a, int(g() % 21) - 10};
                const Piece p{&parts::kParts[i], uint8_t(g() % 8), {int(g() % 9), int(g() % 9), int(g() % 9)}};
                Piece t, u;
                if (!twin_of(sy, R.data(), p, t)) { CHECK(2 * vax(p.vp, a - 1) == sy.c2, "%s", p.def->stem); continue; }
                CHECK(twin_of(sy, R.data(), t, u) && u.t == p.t && u.vp == p.vp, "%s", p.def->stem);
                for (int k = 0; k < p.def->nvox; ++k)
                    CHECK(mirror_cell(sy, part_cell(p.def, R.data(), p.t, p.vp, k)) == part_cell(t.def, R.data(), t.t, t.vp, k), "%s", p.def->stem);
            }
    // a mirrored drag against a one-block build: twins hang on to the originals or the block; blocked cells stay free
    const parts::PartDef* b = parts::find("01_block");
    auto one = [&](const Vox& v, At& o) { if (!(v == Vox{0, 0, 0})) return false; o = {b, I, 0, 0, 0}; return true; };
    std::vector<Piece> L;
    drag_list(b, I, 0, {1, 0, 0}, {5, 0, 3}, L);
    Plan pl;
    plan(L, I, Sym{1, 0}, 0, false, one, none, pl);
    CHECK(L.size() == 20 && pl.put.size() == 40 && pl.left.empty() && pl.left_twins.empty(), "%zu %zu", L.size(), pl.put.size());
    for (const Placed& q : pl.put) CHECK(q.mates && q.body == 0, "loose");
    std::unordered_set<uint64_t> bl{cell_key({2, 0, 0}), cell_key({2, 0, 1}), cell_key({2, 0, 2}), cell_key({2, 0, 3})};
    plan(L, I, Sym{}, 0, false, one, bl, pl);
    CHECK(pl.put.size() == 4 && pl.left.size() == 16, "%zu", pl.put.size());
    drag_list(b, I, 0, {0, 0, 0}, clamp_end(b, I, {0, 0, 0}, {500, 0, -500}), L);
    CHECK(L.size() <= kMaxPieces && L.size() > 900, "%zu", L.size());
    const double down[3] = {0.1, -0.9, 0.3}, fwd[3] = {0.1, -0.2, 0.9};
    CHECK(free_plane(down, false) == 1 && free_plane(fwd, false) == 2 && free_plane(fwd, true) == 1 && free_plane(down, true) == 2, "plane");
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
