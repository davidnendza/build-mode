// Renders src/can.h to pictures without a window: the triangles are filled exactly as vendor/swml/sdk/gl_ui.cpp does it
// (same edge fade, same blending), over a made-up scene with the crosshair, the hotbar and the money box in their places.
// Then checks sizes, triangle counts, allocations and odd inputs. Usage: can_preview.exe <folder for the .bmp files>
#include "../../src/can.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <string>

static size_t g_allocs;
void* operator new(size_t n) { ++g_allocs; if (void* p = std::malloc(n)) return p; throw std::bad_alloc(); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

struct Image {
    int w, h;
    std::vector<float> px; // rgb 0..1
    Image(int W, int H) : w(W), h(H), px(size_t(W) * H * 3) {}
    void blend(int x, int y, const can::detail::V3& c, float a) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        float* p = &px[(size_t(y) * w + x) * 3];
        p[0] += (c.x - p[0]) * a, p[1] += (c.y - p[1]) * a, p[2] += (c.z - p[2]) * a;
    }
    void box(float x0, float y0, float bw, float bh, uint32_t rgb, float a) {
        for (int y = int(y0); y < int(y0 + bh); ++y)
            for (int x = int(x0); x < int(x0 + bw); ++x) blend(x, y, can::detail::rgb_of(rgb), a);
    }
    void tri(const can::Tri& t) { // glui::triangle: alpha = clamp(distance to the nearest edge + 0.5)
        const float cx = (t.x[0] + t.x[1] + t.x[2]) / 3, cy = (t.y[0] + t.y[1] + t.y[2]) / 3;
        float nx[3], ny[3], d0[3], gx[3], gy[3]; // g: the corners glui really draws to, 2 px farther out
        for (int i = 0; i < 3; ++i) {
            const float dx = t.x[i] - cx, dy = t.y[i] - cy, l = std::hypot(dx, dy);
            gx[i] = t.x[i] + (l > 0 ? dx / l * 2 : 0), gy[i] = t.y[i] + (l > 0 ? dy / l * 2 : 0);
        }
        const float wind = (gx[1] - gx[0]) * (gy[2] - gy[0]) - (gx[2] - gx[0]) * (gy[1] - gy[0]) < 0 ? -1.f : 1.f;
        for (int i = 0; i < 3; ++i) {
            const int j = (i + 1) % 3;
            nx[i] = t.y[i] - t.y[j], ny[i] = t.x[j] - t.x[i];
            const float l = std::hypot(nx[i], ny[i]), s = (cx - t.x[i]) * nx[i] + (cy - t.y[i]) * ny[i] < 0 ? -1.f : 1.f;
            nx[i] = l > 0 ? nx[i] / l * s : 0, ny[i] = l > 0 ? ny[i] / l * s : 0;
            d0[i] = -(t.x[i] * nx[i] + t.y[i] * ny[i]);
        }
        const auto lim = [](float v, int hi) { return int(std::clamp(v, 0.f, float(hi))); };
        const int x0 = lim(*std::min_element(t.x, t.x + 3) - 2, w), x1 = lim(*std::max_element(t.x, t.x + 3) + 2, w - 1);
        const int y0 = lim(*std::min_element(t.y, t.y + 3) - 2, h), y1 = lim(*std::max_element(t.y, t.y + 3) + 2, h - 1);
        const can::detail::V3 c = can::detail::rgb_of(t.rgba >> 8);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                float e = 1e9f;
                bool in = true;
                for (int i = 0; i < 3; ++i) {
                    const int j = (i + 1) % 3;
                    in &= ((gx[j] - gx[i]) * (y + 0.5f - gy[i]) - (gy[j] - gy[i]) * (x + 0.5f - gx[i])) * wind >= 0;
                }
                if (!in) continue;
                for (int i = 0; i < 3; ++i) e = std::fmin(e, (x + 0.5f) * nx[i] + (y + 0.5f) * ny[i] + d0[i]);
                const float a = std::clamp(e + 0.5f, 0.f, 1.f) * float(t.rgba & 255) / 255.f;
                if (a > 0) blend(x, y, c, a);
            }
    }
    bool save(const std::string& path) const {
        const int row = (w * 3 + 3) & ~3;
        std::vector<unsigned char> b(size_t(row) * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w * 3; x += 3)
                for (int k = 0; k < 3; ++k) b[size_t(h - 1 - y) * row + x + k] = (unsigned char)(std::clamp(px[(size_t(y) * w * 3) + x + 2 - k], 0.f, 1.f) * 255 + 0.5f);
        unsigned char hd[54] = {'B', 'M'};
        const auto put = [&](int at, uint32_t v) { for (int i = 0; i < 4; ++i) hd[at + i] = (unsigned char)(v >> (8 * i)); };
        put(2, uint32_t(54 + b.size())), put(10, 54), put(14, 40), put(18, uint32_t(w)), put(22, uint32_t(h)), put(26, 1 | 24 << 16);
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "wb") || !f) return false;
        fwrite(hd, 1, 54, f), fwrite(b.data(), 1, b.size(), f), fclose(f);
        return true;
    }
};

static void scene(Image& im, uint32_t rgb, bool spray, float hx, float hy) {
    const int w = im.w, h = im.h;
    im.box(0, 0, float(w), h * 0.45f, 0x9cc4dc, 1), im.box(0, h * 0.45f, float(w), h * 0.55f, 0x3c6478, 1);
    im.box(w * 0.2f, h * 0.2f, w * 0.52f, h * 0.55f, 0xa8aaa8, 1); // a hull side, and a deck under the can
    im.box(w * 0.55f, h * 0.75f, w * 0.45f, h * 0.25f, 0x74706a, 1);
    if (spray) im.box(hx - h * 0.03f, hy - h * 0.03f, h * 0.06f, h * 0.06f, rgb, 0.9f);
    const float k = std::fmax(1.f, h / 1080.f), S = std::floor(std::fmin(std::fmax(h * 0.065f, 44.f), 76 * k));
    const float bw = 9 * S + 8 * std::floor(S * 0.1f) + 2 * std::floor(S * 0.12f), bh = S + 2 * std::floor(S * 0.12f);
    const float bx = (w - bw) * 0.5f, by = h * 0.76f - bh;
    im.box(bx, by, bw, bh, 0x161614, 0.92f);
    im.box(bx + bw + 14 * k, by + bh * 0.5f - 20 * k, 175 * k, 40 * k, 0x2a2725, 0.95f);
    im.box(w * 0.5f - 8, h * 0.5f - 1, 16, 2, 0xffffff, 1), im.box(w * 0.5f - 1, h * 0.5f - 8, 2, 16, 0xffffff, 1);
}

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : ".";
    std::vector<can::Tri> v;
    int bad = 0;
    const auto check = [&](bool ok, const char* what) { if (!ok) ++bad, printf("FAILED: %s\n", what); };
    const int size[][2] = {{1920, 1080}, {3440, 1421}};
    const struct { const char* name; uint32_t rgb; } color[] = {{"blue", 0x0059ff}, {"white", 0xffffff}, {"black", 0}, {"darkred", 0x4a0c10}};
    for (const auto& z : size) {
        const float w = float(z[0]), h = float(z[1]);
        for (const auto& c : color)
            for (int sp = 0; sp < 2; ++sp) {
                const float hx = w * 0.5f, hy = h * 0.5f;
                can::build({w, h, c.rgb, 3.37f, 1, float(sp), 0, 0, hx, hy, sp == 1}, v);
                Image im(z[0], z[1]);
                scene(im, c.rgb, sp == 1, hx, hy);
                for (const can::Tri& t : v) im.tri(t);
                check(im.save(dir + "/" + std::to_string(z[1]) + "_" + c.name + (sp ? "_spray" : "_idle") + ".bmp"), "save");
            }
        can::build({w, h, 0x0059ff, 3.37f, 1, 0, 0, 0, 0, 0, false}, v);
        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        for (const can::Tri& t : v)
            for (int i = 0; i < 3; ++i) x0 = std::fmin(x0, t.x[i]), x1 = std::fmax(x1, t.x[i]), y0 = std::fmin(y0, t.y[i]), y1 = std::fmax(y1, t.y[i]);
        printf("%dx%d: can x %.0f..%.0f (%.0f%% of the width), y %.0f..%.0f, height %.1f%%\n", z[0], z[1], x0, x1, 100 * x0 / w, y0, y1, 100 * (y1 - y0) / h);
        check(x1 < w && y1 < h, "the whole can is on screen");
    }
    Image strip(1920, 1080); // sliding in, swaying, no hit
    scene(strip, 0xffb000, false, 0, 0);
    for (int i = 0; i < 4; ++i) {
        can::build({1920, 1080, 0xffb000, 1.f, 0.25f * float(i + 1), 0, 0, 0, 0, 0, false}, v);
        for (can::Tri t : v) { for (float& x : t.x) x -= 380.f * float(3 - i); strip.tri(t); }
    }
    strip.save(dir + "/slide.bmp");

    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    const float odd[] = {0, 1, -1, 0.5f, 1e9f, -1e9f, nan, inf, -inf, 3.37f, 700};
    const float sizes[][2] = {{1920, 1080}, {3440, 1421}, {3840, 2160}, {800, 600}, {64, 64}, {600, 1000}, {0, 0}, {nan, 900}};
    size_t most = 0, runs = 0;
    srand(1);
    v.clear(), v.shrink_to_fit(), can::build({1920, 1080, 0, 0, 1, 1, 0, 0, 0, 0, true}, v);
    const size_t before = g_allocs;
    bool finite = true;
    for (; runs < 400000; ++runs) {
        const auto o = [&] { return rand() % 4 ? float(rand()) / RAND_MAX : odd[rand() % 11]; };
        const auto& z = sizes[rand() % 8];
        const can::State s{z[0], z[1], uint32_t(rand()) * 977u & 0xffffff, o() * 100, o(), o(), o() * 2 - 1, o() * 2 - 1, o() * 2000, o() * 2000, rand() % 4 != 0};
        can::build(s, v);
        most = std::max(most, v.size());
        for (const can::Tri& t : v)
            for (int i = 0; i < 3; ++i) finite &= std::isfinite(t.x[i]) && std::isfinite(t.y[i]);
    }
    check(g_allocs == before, "no allocation after the first call"), check(finite, "finite corners"), check(most <= can::kMaxTris, "triangle limit");
    can::build({3440, 1421, 0xffffff, 1, 1, 0, 0, 0, 0, 0, false}, v);
    const size_t idle = v.size();
    can::build({3440, 1421, 0xffffff, 1, 0, 1, 0, 0, 9, 9, true}, v);
    check(v.empty(), "nothing while away");
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 20000; ++i) can::build({3440, 1421, 0xffffff, float(i) * 0.016f, 1, 1, 0, 0, 1720, 710, true}, v);
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 20000;
    printf("%zu random states, triangles: idle %zu, spraying %zu, most %zu; %.1f us a call; %zu allocations\n%s\n", runs, idle, v.size(), most, us, g_allocs - before, bad ? "FAILED" : "all ok");
    return bad != 0;
}
