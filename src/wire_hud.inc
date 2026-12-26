// ---- the wiring tool on screen (render thread), and what it shares with the game thread (wiring.inc) ----
// Included by build_mode.cpp after can_hud.inc (camera, clipping).

std::atomic<bool> g_hud_wire{false}; // the wiring tool is out
char g_hint_wire[256] = "";
std::atomic<bool> g_hud_move{false}; // the move tool is out (move.inc): its arrows are drawn as wires, too
char g_hint_move[256] = "";
constexpr int kWireKinds = 7;
constexpr uint8_t kWireKind[kWireKinds] = {0, 1, 4, 5, 6, 7, 8}; // the order X goes through them
std::atomic<int> g_hud_wire_kind{-1}; // only this type is shown (index into kWireKind), -1 all
// The game's own colours for the types ("Classic"); its rope is nearly black, which doesn't show on a dark hull.
uint32_t wire_rgb(int type) {
    static const uint32_t c[] = {0xff004d, 0x00e232, 0xffa300, 0x00c8c8, 0xebff16, 0x8000ff, 0x00ffbb, 0x7d9b00, 0xd2a679};
    return type >= 0 && type < 9 ? c[type] : 0xffffff;
}
const char* wire_kind_text(int type) {
    static const char* const n[] = {"on/off", "number", "power", "fluid", "electric", "composite", "video", "audio", "rope"};
    return type >= 0 && type < 9 ? n[type] : "?";
}
struct WireScene {
    struct Seg { double a[3], b[3]; uint32_t rgb; float alpha, width; float tip = -1; }; // width: pixels at 1080 lines; tip: that at b (-1: the same)
    struct Dot { double p[3]; uint32_t rgb; float r, alpha; bool ring, lit; }; // r: metres
    std::vector<Seg> seg;
    std::vector<Dot> dot;
    char card[3][160] = {{0}, {0}, {0}}; // under the crosshair
    uint32_t card_rgb = 0xffffff;
};
std::shared_ptr<const WireScene> g_wire_scene; // under g_overlay_mu
ULONGLONG g_wire_until = 0;

// A line's two ends on the screen, cut to a little more than the window (an end near the eye's plane is a long way out,
// and rounding it there would turn the line). False: none of it shows.
bool screen_line(const ClipPt& a, const ClipPt& b, int w, int h, float out[4]) {
    const double x0 = (a.x / a.w * 0.5 + 0.5) * w, y0 = (0.5 - a.y / a.w * 0.5) * h, dx = (b.x / b.w * 0.5 + 0.5) * w - x0, dy = (0.5 - b.y / b.w * 0.5) * h - y0;
    double t0 = 0, t1 = 1;
    const double p[4] = {-dx, dx, -dy, dy}, q[4] = {x0 + 100, w + 100 - x0, y0 + 100, h + 100 - y0};
    for (int i = 0; i < 4; ++i) {
        if (p[i] == 0) {
            if (q[i] < 0) return false;
        } else if (p[i] < 0) t0 = std::max(t0, q[i] / p[i]);
        else t1 = std::min(t1, q[i] / p[i]);
    }
    if (!(t0 < t1)) return false;
    out[0] = float(x0 + dx * t0), out[1] = float(y0 + dy * t0), out[2] = float(x0 + dx * t1), out[3] = float(y0 + dy * t1);
    return true;
}
void draw_wires(int w, int h, bool show) {
    using namespace glui;
    if (!show || !(g_hud_wire.load() || g_hud_move.load())) return;
    const ULONGLONG now = GetTickCount64();
    std::shared_ptr<const WireScene> s;
    {
        std::lock_guard<std::mutex> lk(g_overlay_mu);
        if (now < g_wire_until) s = g_wire_scene;
    }
    if (!s) return;
    const float k = std::fmax(1.f, h / 1080.f);
    if (g_cam.at && now - g_cam.at < 100) {
        for (const WireScene::Seg& l : s->seg) {
            ClipPt a = to_clip(l.a), b = to_clip(l.b);
            if (a.w < kNearW && b.w < kNearW) continue;
            if (a.w < kNearW) a = cut_near(a, b);
            else if (b.w < kNearW) b = cut_near(b, a);
            float e[4];
            if (!screen_line(a, b, w, h, e)) continue;
            const float x0 = e[0], y0 = e[1], x1 = e[2], y1 = e[3];
            const float len = std::hypot(x1 - x0, y1 - y0), half = 0.5f * l.width * k;
            if (!(len > 0.5f)) continue;
            const float nx = -(y1 - y0) / len * half, ny = (x1 - x0) / len * half;
            if (l.tip == 0) { // an arrow's head
                triangle(x0 + nx, y0 + ny, x0 - nx, y0 - ny, x1, y1, rgb(l.rgb, l.alpha));
                continue;
            }
            triangle(x0 + nx, y0 + ny, x0 - nx, y0 - ny, x1 + nx, y1 + ny, rgb(l.rgb, l.alpha));
            triangle(x1 + nx, y1 + ny, x0 - nx, y0 - ny, x1 - nx, y1 - ny, rgb(l.rgb, l.alpha));
        }
        const float zoom = std::sqrt(g_cam.m[0] * g_cam.m[0] + g_cam.m[4] * g_cam.m[4] + g_cam.m[8] * g_cam.m[8]) * w * 0.5f; // pixels a metre, 1 m away
        for (const WireScene::Dot& d : s->dot) {
            const ClipPt c = to_clip(d.p);
            if (c.w < kNearW) continue;
            float x, y;
            to_screen(c, w, h, x, y);
            const float r = std::clamp(d.r * zoom / float(c.w), 2.5f * k, 26.f * k) * (d.lit ? 1.25f : 1.f);
            if (x < -r || y < -r || x > w + r || y > h + r) continue;
            const float edge = d.lit ? 2.5f * k : 1.f;
            if (d.ring) rect(x - r, y - r, 2 * r, 2 * r, r, rgb(d.lit ? 0xffffff : 0x000000, 0.35f * d.alpha), std::fmax(edge, r * 0.32f), rgb(d.rgb, d.alpha));
            else rect(x - r, y - r, 2 * r, 2 * r, r, rgb(d.rgb, d.alpha), edge, rgb(d.lit ? 0xffffff : 0x000000, d.alpha));
        }
    }
    float wide = 0, tall = 0;
    const float size[3] = {17 * k, 14 * k, 15 * k};
    for (int i = 0; i < 3; ++i)
        if (s->card[i][0]) wide = std::fmax(wide, text_width(s->card[i], size[i], i == 1 ? Weight::Regular : Weight::Semibold)), tall += size[i] + 7 * k;
    if (tall <= 0) return;
    const float bw = wide + 28 * k, bh = tall + 12 * k, x = std::floor((w - bw) * 0.5f);
    float y = std::floor(h * 0.5f + 44 * k);
    rect(x, y, bw, bh, 6 * k, rgb(0x161614, 0.82f), 1, rgb(s->card_rgb, 0.8f));
    y += 5 * k;
    for (int i = 0; i < 3; ++i) {
        if (!s->card[i][0]) continue;
        y += size[i] + 3 * k;
        text(s->card[i], w * 0.5f, y, size[i], i == 1 ? Weight::Regular : Weight::Semibold, i == 0 ? rgb(0xf0e6dc) : i == 1 ? rgb(0xc8beb4) : rgb(0xffc070), Align::Center);
        y += 4 * k;
    }
}
