// The keys on screen (render thread): the short line under the hotbar and the card with all of them. Included by
// build_mode.cpp in front of draw_hints; setup fills both with the keys this player has set.
struct KeyHint { std::vector<std::string> caps; std::string text; };
struct HelpGroup { std::string title; std::vector<KeyHint> rows; };
std::vector<KeyHint> g_line_build, g_line_new, g_line_erase; // with a build open, without one, with the eraser
std::vector<HelpGroup> g_help_card[2];                       // its two columns

// A key as a cap; y: its middle. Returns its width; draw = false: only that.
float key_cap(const char* s, float x, float y, float size, bool draw = true) {
    using namespace glui;
    const float w = std::floor(std::fmax(text_width(s, size, Weight::Semibold) + size * 0.8f, size * 1.5f)), h = std::floor(size * 1.45f);
    if (draw) {
        rect(std::floor(x), std::floor(y - h * 0.5f), w, h, size * 0.28f, rgb(0x3a3733, 0.95f), 1.f, rgb(0xffffff, 0.3f));
        text(s, std::floor(x) + w * 0.5f, y + 0.35f * size, size, Weight::Semibold, rgb(0xffffff), Align::Center);
    }
    return w;
}
float key_hint(const KeyHint& k, float x, float y, float size, bool draw) { // caps, then what they do
    using namespace glui;
    const float from = x;
    for (const std::string& c : k.caps) x += key_cap(c.c_str(), x, y, size * 0.92f, draw) + size * 0.2f;
    x += size * 0.2f;
    if (draw) text(k.text.c_str(), x, y + 0.35f * size, size, Weight::Regular, rgb(0xe0d4c8));
    return x + text_width(k.text.c_str(), size, Weight::Regular) - from;
}
void draw_key_line(const Layout& L, int w, int h, const std::vector<KeyHint>& line) { // where draw_hints has its rows
    using namespace glui;
    const float k = std::fmax(h / 1080.f, 0.7f);
    const auto width = [&](float s) {
        float sum = 0;
        for (const KeyHint& i : line) sum += key_hint(i, 0, 0, s, false) + (&i == &line.back() ? 0.f : s * 1.3f);
        return sum;
    };
    float s = 15 * k;
    const float room = std::fmin(L.bw + 24 * L.k, float(w - 12)) - 20 * k;
    for (int i = 0; i < 12 && s > 8 && width(s) > room; ++i) s -= 0.5f * k;
    const float all = width(s), bw = all + 20 * k, bh = std::floor(s * 1.45f + 8 * k), y = std::floor(L.by + L.bh + 5 * k);
    rect(std::floor((w - bw) * 0.5f), y, bw, bh, 6 * k, rgb(0x161614, 0.7f));
    float x = (w - all) * 0.5f;
    for (const KeyHint& i : line) x += key_hint(i, x, y + bh * 0.5f, s, true) + s * 1.3f;
}
void draw_help_card(const Layout& L, int w, const char* close) {
    using namespace glui;
    size_t most = 0; // lines of the longer column, a title as one and a half, a gap between groups
    for (const auto& col : g_help_card) {
        size_t n = 0;
        for (const HelpGroup& g : col) n += 2 * g.rows.size() + 4;
        most = std::max(most, n);
    }
    const float pad = std::floor(16 * L.k), top = L.py, room = L.by - std::floor(38 * L.k) - top - 2 * pad - 56 * L.k;
    float line = std::fmin(27 * L.k, 2 * room / std::fmax(float(most), 1.f)), s = std::fmin(line * 0.68f, 15.7f * L.k);
    const auto caps_w = [&](const HelpGroup& g, float size) {
        float m = 0;
        for (const KeyHint& r : g.rows) {
            float x = 0;
            for (const std::string& c : r.caps) x += key_cap(c.c_str(), 0, 0, size * 0.92f, false) + size * 0.2f;
            m = std::fmax(m, x);
        }
        return m;
    };
    float left[2], wide[2];
    const auto measure = [&] {
        for (int c = 0; c < 2; ++c) {
            left[c] = wide[c] = 0;
            for (const HelpGroup& g : g_help_card[c]) left[c] = std::fmax(left[c], caps_w(g, s));
            for (const HelpGroup& g : g_help_card[c])
                for (const KeyHint& r : g.rows) wide[c] = std::fmax(wide[c], left[c] + s * 0.6f + text_width(r.text.c_str(), s, Weight::Regular));
        }
        return wide[0] + wide[1] + 2 * s + 2 * pad;
    };
    float bw = measure();
    for (int i = 0; i < 20 && s > 7 && bw > w - 16; ++i) s *= 0.95f, bw = measure();
    const float bh = std::floor(most * 0.5f * line + 2 * pad + 56 * L.k - line * 0.5f), bx = std::floor((w - bw) * 0.5f);
    shadow(bx, top, bw, bh, 8, 14, rgb(0x000000, 0.45f));
    rect(bx, top, bw, bh, 6, kUiPanel, 1, kUiSep);
    const float ts = 18 * L.k;
    text("ALL KEYS", bx + pad, top + pad + 0.7f * ts, ts, Weight::Semibold, kUiOrange);
    rect(bx + pad, top + pad + std::floor(24 * L.k), bw - 2 * pad, 1, 0, kUiSep);
    float x = bx + pad;
    for (int c = 0; c < 2; ++c) {
        float y = top + pad + 30 * L.k;
        for (const HelpGroup& g : g_help_card[c]) {
            text(g.title.c_str(), x, y + line * 0.75f, s, Weight::Semibold, kUiOrange);
            y += line * 1.25f;
            for (const KeyHint& r : g.rows) {
                float kx = x;
                for (const std::string& cap : r.caps) kx += key_cap(cap.c_str(), kx, y + line * 0.5f, s * 0.92f) + s * 0.2f;
                text(r.text.c_str(), x + left[c] + s * 0.6f, y + line * 0.5f + 0.35f * s, s, Weight::Regular, rgb(0xe8e0d8));
                y += line;
            }
            y += line * 0.75f;
        }
        x += wide[c] + 2 * s;
    }
    char b[160];
    snprintf(b, sizeof b, "%s", close);
    const float cs = fit_text(b, sizeof b, 13 * L.k, bw - 2 * pad, Weight::Regular);
    text(b, bx + pad, top + bh - pad + 0.1f * cs, cs, Weight::Regular, rgb(0x909090));
}
