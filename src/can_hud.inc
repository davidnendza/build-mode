// ---- the spray can on screen (render thread), and what it shares with the game thread ----
// Included by build_mode.cpp before draw_hud. The camera comes from the ghost's hook (g_cam), the rest from spray.inc.

std::atomic<bool> g_hud_can{false};      // the can is in hand: the hotbar shows colours
std::atomic<bool> g_hud_spraying{false}; // a stroke is going on
std::atomic<bool> g_hud_soft{true};       // soft edges, colours mix
std::atomic<int> g_hud_width{0};         // index into kWidthName
const char* const kWidthName[] = {"one face", "3 wide", "5 wide", "whole block"};
std::atomic<int> g_hud_cslot{1};         // the lit colour, 1..9
std::atomic<uint32_t> g_hud_color[9];    // 0xRRGGBB
std::atomic<float> g_hud_yaw{0}, g_hud_pitch{0}; // the look direction, for the can's sway
char g_hint_can[256] = "";
// The colour panel: 48 fixed colours, then the ones saved in the game's own workbench.
constexpr int kPalCols = 12, kPalFixed = 48, kPalMax = 96;
std::atomic<uint32_t> g_pal[kPalMax];
std::atomic<int> g_pal_n{0};
char g_hex[8] = {}; // the hex box's text (under g_search_mu)

// The camera of the last frame's world pass (render thread): column-major, takes world coordinates minus `shift`.
struct { float m[16]; double shift[3], eye[3]; ULONGLONG at = 0; float blend = 1; uint64_t tick = 0; } g_cam;

// Paint the copies don't show yet, in world coordinates. Rebuilt only when something changed.
struct Overlay {
    struct Poly { double p[8][3]; double mid[3], n[3]; int c; uint32_t rgb; float cover = 1; bool pending = false; }; // pending: the part isn't in the world yet
    struct Line { double a[3], b[3]; uint32_t rgb; float cover = 1; };
    std::vector<Poly> poly;
    std::vector<Line> line;
};
std::mutex g_overlay_mu;
std::shared_ptr<const Overlay> g_overlay;             // under g_overlay_mu, like the next three
double g_overlay_hit[3] = {0, 0, 0};                  // where the can points
bool g_overlay_on_build = false;
ULONGLONG g_overlay_until = 0;

// The can as a real object in the hand (can_hand.inc).
std::atomic<bool> g_hand_on{false}, g_hand_ready{false}; // the game draws it; it could, if the can were taken out
std::atomic<ULONGLONG> g_hand_wait{0};                   // it is about to come: no flat can yet
// Where the hand was in the last ticks (row vectors: axes, place), and the game's clock then. Under g_overlay_mu.
struct HandAt { double m[12]; uint64_t t; };
HandAt g_hand_at[4];
int g_hand_n = 0;
void publish_hand(const double* m, uint64_t t) { // null: it isn't drawn
    std::lock_guard<std::mutex> lk(g_overlay_mu);
    if (!m) { g_hand_n = 0; return; }
    HandAt& h = g_hand_at[g_hand_n++ & 3];
    memcpy(h.m, m, sizeof h.m), h.t = t;
}
// The hand in the frame on screen: the game draws everything between two ticks. (g_overlay_mu held)
bool hand_now(double m[12]) {
    const int n = std::min(g_hand_n, 4);
    if (!n) return false;
    const auto at = [&](int back) -> const HandAt& { return g_hand_at[(g_hand_n - 1 - back) & 3]; };
    int cur = 0; // the frame's tick: the first one that ended after the frame's own time
    while (cur + 1 < n && at(cur + 1).t >= g_cam.tick) ++cur;
    const HandAt &a = at(cur + 1 < n ? cur + 1 : cur), &b = at(cur);
    const double k = std::clamp(double(g_cam.blend), 0.0, 1.0);
    for (int i = 0; i < 12; ++i) m[i] = a.m[i] + (b.m[i] - a.m[i]) * k;
    return true;
}

struct ClipPt { double x, y, w; };
ClipPt to_clip(const double p[3]) {
    const double q[3] = {p[0] - g_cam.shift[0], p[1] - g_cam.shift[1], p[2] - g_cam.shift[2]};
    auto row = [&](int r) { return g_cam.m[r] * q[0] + g_cam.m[4 + r] * q[1] + g_cam.m[8 + r] * q[2] + g_cam.m[12 + r]; };
    return {row(0), row(1), row(3)};
}
constexpr double kNearW = 0.05;
void to_screen(const ClipPt& c, int w, int h, float& x, float& y) {
    x = float(std::clamp((c.x / c.w * 0.5 + 0.5) * w, -20000.0, 20000.0)), y = float(std::clamp((0.5 - c.y / c.w * 0.5) * h, -20000.0, 20000.0));
}
ClipPt cut_near(const ClipPt& a, const ClipPt& b) {
    const double t = (kNearW - a.w) / (b.w - a.w);
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, kNearW};
}
// The paint preview is drawn over the finished picture, so it would cover the can and the arm that holds it. These are
// their outlines on screen: convex, and what is inside them is cut out of the preview.
#include "can_mask.h"
void hand_point(const double m[12], const float q[3], double out[3]) {
    for (int c = 0; c < 3; ++c) out[c] = q[0] * m[c] + q[1] * m[3 + c] + q[2] * m[6 + c] + m[9 + c];
}
struct Cut { mask::Poly p; float l, r, t, b; double mid[3], w; }; // its box on screen, and its middle in the world
void add_cut(std::vector<Cut>& cuts, const double m[12], const float (*q)[3], int n, int w, int h) {
    static std::vector<ClipPt> c;
    static std::vector<mask::Pt> pts;
    c.clear(), pts.clear();
    Cut u{};
    const auto add = [&](const ClipPt& p) {
        float x, y;
        to_screen(p, w, h, x, y), pts.push_back({x, y});
    };
    for (int i = 0; i < n; ++i) {
        double p[3];
        hand_point(m, q[i], p), c.push_back(to_clip(p));
        for (int k = 0; k < 3; ++k) u.mid[k] += p[k] / n;
    }
    for (const ClipPt& a : c) {
        if (a.w < kNearW) continue;
        add(a);
        for (const ClipPt& b : c)
            if (b.w < kNearW) add(cut_near(a, b));
    }
    u.p = mask::hull(pts), u.w = to_clip(u.mid).w;
    if (u.p.empty()) return;
    u.l = u.r = u.p[0].x, u.t = u.b = u.p[0].y;
    for (const mask::Pt& p : u.p) u.l = std::fmin(u.l, p.x), u.r = std::fmax(u.r, p.x), u.t = std::fmin(u.t, p.y), u.b = std::fmax(u.b, p.y);
    cuts.push_back(std::move(u));
}
// A convex face as a fan. glui fades every triangle's edge over a pixel, so each one starts a little under the last
// (less so for see-through paint, where the overlap would show as a line).
void draw_fan(const mask::Pt* p, int n, uint32_t color, float cover = 1) {
    for (int i = 1; i + 1 < n; ++i) {
        mask::Pt a = p[i];
        if (i > 1) {
            const float dx = p[i - 1].x - a.x, dy = p[i - 1].y - a.y, l = std::hypot(dx, dy), k = l > 0.01f ? std::fmin(1.2f * cover * cover * cover, l) / l : 0.f;
            a = {a.x + dx * k, a.y + dy * k};
        }
        glui::triangle(p[0].x, p[0].y, a.x, a.y, p[i + 1].x, p[i + 1].y, glui::rgb(color, cover));
    }
}
// lit: the game's own picture has the paint already (lit_paint.h), except on parts that aren't in the world yet.
void draw_paint(const Overlay& o, const std::vector<Cut>& cuts, int w, int h, bool lit) {
    using namespace glui;
    static std::vector<const mask::Poly*> use;
    static std::vector<std::pair<double, const Overlay::Poly*>> order;
    order.clear();
    for (const Overlay::Poly& p : o.poly) {
        if (lit && !p.pending) continue;
        const double d[3] = {p.mid[0] - g_cam.eye[0], p.mid[1] - g_cam.eye[1], p.mid[2] - g_cam.eye[2]};
        if (d[0] * p.n[0] + d[1] * p.n[1] + d[2] * p.n[2] < 0) order.push_back({d[0] * d[0] + d[1] * d[1] + d[2] * d[2], &p});
    }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [far2, p] : order) {
        ClipPt in[8], out[16];
        for (int i = 0; i < p->c; ++i) in[i] = to_clip(p->p[i]);
        int n = 0;
        for (int i = 0; i < p->c; ++i) {
            const ClipPt &a = in[i], &b = in[(i + 1) % p->c];
            if (a.w >= kNearW) out[n++] = a;
            if ((a.w >= kNearW) != (b.w >= kNearW)) out[n++] = cut_near(a, b);
        }
        if (n < 3) continue;
        mask::Pt f[16];
        float l = 1e9f, r = -1e9f, t = 1e9f, b = -1e9f;
        for (int i = 0; i < n; ++i) {
            to_screen(out[i], w, h, f[i].x, f[i].y);
            l = std::fmin(l, f[i].x), r = std::fmax(r, f[i].x), t = std::fmin(t, f[i].y), b = std::fmax(b, f[i].y);
        }
        use.clear();
        for (const Cut& c : cuts) {
            if (l >= c.r || c.l >= r || t >= c.b || c.t >= b) continue;
            double s = 0; // > 0: the hand is on the side of the face the player sees, so in front of it
            for (int k = 0; k < 3; ++k) s += (c.mid[k] - p->mid[k]) * p->n[k];
            if (s > 0) use.push_back(&c.p);
        }
        if (use.empty()) draw_fan(f, n, p->rgb, p->cover);
        else
            for (const mask::Poly& s : mask::without(mask::Poly(f, f + n), use)) draw_fan(s.data(), int(s.size()), p->rgb, p->cover);
    }
    const float half = std::fmax(1.f, h / 1080.f);
    for (const Overlay::Line& l : o.line) {
        ClipPt a = to_clip(l.a), b = to_clip(l.b);
        if (a.w < kNearW && b.w < kNearW) continue;
        if (a.w < kNearW) a = cut_near(a, b);
        else if (b.w < kNearW) b = cut_near(b, a);
        float x0, y0, x1, y1;
        to_screen(a, w, h, x0, y0), to_screen(b, w, h, x1, y1);
        const float len = std::hypot(x1 - x0, y1 - y0);
        if (!(len > 0.5f)) continue;
        const float nx = -(y1 - y0) / len * half, ny = (x1 - x0) / len * half;
        use.clear();
        for (const Cut& c : cuts)
            if (c.w < (a.w + b.w) * 0.5) use.push_back(&c.p);
        for (const auto& [f, t] : mask::without({x0, y0}, {x1, y1}, use)) {
            const float ax = x0 + (x1 - x0) * f, ay = y0 + (y1 - y0) * f, bx = x0 + (x1 - x0) * t, by = y0 + (y1 - y0) * t;
            triangle(ax + nx, ay + ny, ax - nx, ay - ny, bx + nx, by + ny, rgb(l.rgb, 0.95f * l.cover));
            triangle(bx + nx, by + ny, ax - nx, ay - ny, bx - nx, by - ny, rgb(l.rgb, 0.95f * l.cover));
        }
    }
}
// Fresh paint, then the can in front of it. show: build mode is on and taking input.
void draw_can(int w, int h, bool show) {
    static ULONGLONG last = 0, epoch = GetTickCount64();
    static float out = 0, spray = 0, sx = 0, sy = 0, yaw = 0, pitch = 0;
    static std::vector<can::Tri> tris;
    const ULONGLONG now = GetTickCount64();
    const float dt = std::fmin(float(now - last) / 1000.f, 0.1f);
    last = now;
    std::shared_ptr<const Overlay> o;
    double hit[3], hand[12];
    bool on_build = false, placed = false;
    {
        std::lock_guard<std::mutex> lk(g_overlay_mu);
        if (now < g_overlay_until) o = g_overlay, on_build = g_overlay_on_build;
        memcpy(hit, g_overlay_hit, sizeof hit);
        placed = hand_now(hand);
    }
    const bool cam = g_cam.at && now - g_cam.at < 100, in_hand = show && g_hud_can.load();
    const bool held = g_hand_on.load();
    static bool flat = true; // the picture is used (kept while the can is being put away)
    if (in_hand) {
        const bool was = flat;
        flat = !held && now - std::min(now, g_hand_wait.load()) >= 150;
        if (flat && !was) out = 0; // slides in
    }
    if (show && cam && o) {
        static std::vector<Cut> cuts;
        cuts.clear();
        if (held && placed) {
            add_cut(cuts, hand, can_shape::kCan, int(std::size(can_shape::kCan)), w, h);
            add_cut(cuts, hand, can_shape::kButton, int(std::size(can_shape::kButton)), w, h);
            add_cut(cuts, hand, can_shape::kHand, int(std::size(can_shape::kHand)), w, h);
            add_cut(cuts, hand, can_shape::kArm, int(std::size(can_shape::kArm)), w, h);
        }
        draw_paint(*o, cuts, w, h, lit::g.shown);
    }
    out = std::clamp(out + (in_hand ? dt : -dt) * 4.f, 0.f, 1.f);
    spray = std::clamp(spray + (in_hand && g_hud_spraying.load() ? dt : -dt) * 10.f, 0.f, 1.f);
    // The can lags a little behind the view.
    const float y1 = g_hud_yaw.load(), p1 = g_hud_pitch.load(), ease = 1 - std::exp(-dt * 9.f);
    const float dy = std::remainder(y1 - yaw, 6.2831853f), dp = p1 - pitch;
    yaw += dy * ease, pitch += dp * ease;
    sx = std::clamp(-dy * 2.5f, -1.f, 1.f), sy = std::clamp(-dp * 2.5f, -1.f, 1.f);
    if (!show || out <= 0) return;
    can::State s{};
    s.w = float(w), s.h = float(h), s.rgb = g_hud_color[std::clamp(g_hud_cslot.load(), 1, 9) - 1].load();
    s.t = float((now - epoch) % 1000000) / 1000.f, s.out = out, s.spray = spray, s.sway_x = sx, s.sway_y = sy;
    if (on_build && cam) {
        const ClipPt c = to_clip(hit);
        if (c.w >= kNearW) s.hit = true, to_screen(c, w, h, s.hit_x, s.hit_y);
    }
    if (!flat) {
        static constexpr float kNozzle[3] = {-0.0920f, -0.0402f, -0.0811f};
        double p[3];
        hand_point(hand, kNozzle, p);
        const ClipPt c = to_clip(p);
        if (!held || !placed || !cam || c.w < kNearW) return;
        s.mist_only = true, to_screen(c, w, h, s.from_x, s.from_y);
    }
    can::build(s, tris);
    for (const can::Tri& t : tris) glui::triangle(t.x[0], t.y[0], t.x[1], t.y[1], t.x[2], t.y[2], glui::rgb(t.rgba >> 8, float(t.rgba & 255) / 255.f));
}

// The colour panel, above the hotbar. Shared by the drawing and the clicks, like Layout.
struct ColorLayout {
    float k, x, y, w, h;   // the box
    float s, g, gx, gy;    // swatch size, gap, the first one
    float own_y;           // the first row of the workbench's colours (0: none)
    float hx, hy, hw, hh;  // the hex box
    int n;
};
ColorLayout color_layout(const Layout& L, int win_w) {
    ColorLayout C{};
    const float k = C.k = L.k, pad = std::floor(12 * k);
    C.n = g_pal_n.load();
    C.g = std::floor(4 * k);
    const float title = std::floor(32 * k), own = std::floor(26 * k);
    const int rows = std::max(0, (C.n - kPalFixed + kPalCols - 1) / kPalCols);
    const float room = L.by - std::floor(38 * k) - 80 * k - 2 * pad - title - (rows > 0 ? own : 0); // above the hotbar
    C.s = std::floor(std::fmin(44 * k, (win_w - 24 - 2 * pad - (kPalCols - 1) * C.g) / kPalCols));
    C.s = std::fmax(12.f, std::fmin(C.s, std::floor(room / float(kPalFixed / kPalCols + rows) - C.g)));
    const float row = C.s + C.g;
    C.w = 2 * pad + kPalCols * C.s + (kPalCols - 1) * C.g;
    C.h = 2 * pad + title + (kPalFixed / kPalCols) * row + (rows > 0 ? own + rows * row : 0);
    C.x = std::floor((win_w - C.w) * 0.5f), C.y = std::fmax(80 * k, L.by - std::floor(38 * k) - C.h);
    C.gx = C.x + pad, C.gy = C.y + pad + title;
    C.own_y = rows > 0 ? C.gy + (kPalFixed / kPalCols) * row + own : 0;
    C.hw = std::floor(130 * k), C.hh = std::floor(26 * k), C.hx = C.x + C.w - pad - C.hw, C.hy = C.y + pad - std::floor(2 * k);
    return C;
}
void swatch_xy(const ColorLayout& C, int i, float& x, float& y) {
    const int r = i < kPalFixed ? i / kPalCols : (i - kPalFixed) / kPalCols;
    x = C.gx + float(i % kPalCols) * (C.s + C.g), y = (i < kPalFixed ? C.gy : C.own_y) + float(r) * (C.s + C.g);
}
int swatch_at(const ColorLayout& C, float mx, float my) {
    for (int i = 0; i < C.n; ++i) {
        float x, y;
        swatch_xy(C, i, x, y);
        if (mx >= x && mx < x + C.s && my >= y && my < y + C.s) return i;
    }
    return -1;
}
bool in_hex(const ColorLayout& C, float x, float y) { return x >= C.hx && x < C.hx + C.hw && y >= C.hy && y < C.hy + C.hh; }
void draw_color_panel(const Layout& L, int w, bool live, float mx, float my) {
    using namespace glui;
    const ColorLayout C = color_layout(L, w);
    const float k = C.k;
    const uint32_t cur = g_hud_color[std::clamp(g_hud_cslot.load(), 1, 9) - 1].load();
    shadow(C.x, C.y, C.w, C.h, 8, 14, rgb(0x000000, 0.45f));
    rect(C.x, C.y, C.w, C.h, 6, kUiPanel, 1, kUiSep);
    text("COLOURS", C.gx, C.hy + C.hh * 0.5f + 6 * k, 18 * k, Weight::Semibold, kUiOrange);
    const bool typing = g_search_focus.load(), hov_hex = live && in_hex(C, mx, my);
    rect(C.hx, C.hy, C.hw, C.hh, 4, hov_hex || typing ? kUiCellHover : kUiCell, typing ? 2.f : 1.f, typing ? kUiOrange : rgb(0xffffff, hov_hex ? 0.5f : 0.18f));
    char q[sizeof g_hex], line[24];
    {
        std::lock_guard<std::mutex> lk(g_search_mu);
        memcpy(q, g_hex, sizeof q);
    }
    if (typing) snprintf(line, sizeof line, "#%s%s", q, (GetTickCount64() / 500) % 2 ? "|" : "");
    else snprintf(line, sizeof line, "#%06X", cur);
    text(line, C.hx + 9 * k, C.hy + C.hh * 0.5f + 5 * k, 15 * k, Weight::Regular, rgb(0xf0e6dc));
    if (C.own_y > 0) text("Your workbench colours", C.gx, C.own_y - 8 * k, 14 * k, Weight::Semibold, kUiOrange);
    const int hov = live ? swatch_at(C, mx, my) : -1;
    for (int i = 0; i < C.n; ++i) {
        float x, y;
        swatch_xy(C, i, x, y);
        const uint32_t c = g_pal[i].load();
        const bool lit = c == cur;
        rect(x, y, C.s, C.s, 4, rgb(c), lit || i == hov ? 2.5f : 1.f, lit ? kUiOrange : i == hov ? rgb(0xffffff) : rgb(0xffffff, 0.2f));
    }
}
