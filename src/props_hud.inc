// ---- the settings panel: what it shows, its layout (shared by the drawing and the clicks) and the drawing ----
// Included by build_mode.cpp before draw_hud. props_tool.inc (game thread) fills it in.
std::atomic<bool> g_hud_props{false}; // the panel that is open is this one
char g_hint_props[192] = "";
struct PropsView {
    std::string title;
    struct Row { uint16_t key; std::string text; bool locked = false; }; // text: as props::shown; locked: too long to edit here
    std::vector<Row> rows;
    bool loading = true;
    int edit = -1;       // the row being typed in
    std::string typed;
    bool fresh = false;  // nothing typed yet: the first key replaces what is there
    int drag = -1;       // the slider being dragged
    float scroll = 0;
};
std::mutex g_props_mu; // the game thread writes, the render thread reads
PropsView g_pv;

struct PropsLayout {
    float k, x, y, w, h, top, row; // the box, the first row (unscrolled), a row's height
    float view, max_scroll;        // the rows' visible height, how far they scroll
    float cx, cw;                  // the controls
    float sw, vx, vw;              // a slider's length, its value box
};
PropsLayout props_layout(const Layout& L, int win_w, size_t rows) {
    PropsLayout P{};
    const float k = P.k = L.k, pad = std::floor(12 * k);
    P.row = std::floor(34 * k);
    P.w = std::floor(std::fmin(560 * k, win_w - 24.f));
    const float title = std::floor(38 * k), most = std::fmax(P.row, L.by - std::floor(38 * k) - 88 * k - title - 2 * pad);
    const float all = P.row * float(std::max<size_t>(rows, 1));
    P.view = std::fmin(all, std::floor(most / P.row) * P.row), P.max_scroll = all - P.view;
    P.h = title + P.view + 2 * pad;
    P.x = std::floor((win_w - P.w) * 0.5f), P.y = std::fmax(88 * k, L.by - std::floor(38 * k) - P.h);
    P.top = P.y + pad + title;
    P.cw = std::floor((P.w - 2 * pad) * 0.56f), P.cx = P.x + P.w - pad - P.cw;
    P.vw = std::floor(84 * k), P.vx = P.cx + P.cw - P.vw, P.sw = P.cw - P.vw - std::floor(12 * k);
    return P;
}
bool props_slider(const props::Def& d) { return (d.kind == props::Kind::number || d.kind == props::Kind::whole) && d.hi > d.lo; }
enum class PropsHit { none, box, slider, value, prev, next, field };
// What is under (x, y): the row and which of its controls.
PropsHit props_at(const PropsLayout& P, const PropsView& v, float x, float y, int& row) {
    row = -1;
    if (x < P.x || x >= P.x + P.w || y < P.y || y >= P.y + P.h) return PropsHit::none;
    if (y < P.top || y >= P.top + P.view) return PropsHit::box;
    const int r = int((y - P.top + v.scroll) / P.row);
    if (r < 0 || size_t(r) >= v.rows.size() || x < P.cx || x >= P.cx + P.cw || v.rows[size_t(r)].locked) return PropsHit::box;
    row = r;
    const props::Def& d = props::kDefs[v.rows[size_t(r)].key];
    if (d.kind == props::Kind::flag) return PropsHit::next;
    if (d.kind == props::Kind::choice) return x < P.cx + P.row ? PropsHit::prev : PropsHit::next;
    if (!props_slider(d)) return PropsHit::field;
    return x >= P.vx ? PropsHit::value : x < P.cx + P.sw ? PropsHit::slider : PropsHit::box;
}
// A value as the panel says it, and typed text back to what the file holds: 0.5 is 50 where the game shows percent.
std::string props_say(const props::Def& d, const std::string& t) {
    if (const int c = d.n ? props::choice_of(d, t) : -1; c >= 0) return props::kChoices[d.first + c].label;
    if (d.n) return t == d.def ? "not set" : t;
    double v = 0;
    return d.percent && props::number(t, v) ? props::plain(v * 100) : t;
}
std::string props_unsay(const props::Def& d, std::string t) {
    double v = 0;
    if (!d.percent) return t;
    while (!t.empty() && (t.back() == '%' || t.back() == ' ')) t.pop_back();
    return props::number(t, v) ? props::plain(v / 100) : t;
}
void draw_props_panel(const Layout& L, int w, bool live, float mx, float my) {
    using namespace glui;
    PropsView v;
    {
        std::lock_guard<std::mutex> lk(g_props_mu);
        v = g_pv;
    }
    const PropsLayout P = props_layout(L, w, v.rows.size());
    const float k = P.k, pad = std::floor(12 * k), ts = 15 * k;
    shadow(P.x, P.y, P.w, P.h, 8, 14, rgb(0x000000, 0.45f));
    rect(P.x, P.y, P.w, P.h, 6, kUiPanel, 1, kUiSep);
    char name[96];
    snprintf(name, sizeof name, "%s", v.title.c_str());
    const float ns = fit_text(name, sizeof name, 18 * k, P.w - 2 * pad, Weight::Semibold);
    text(name, P.x + pad, P.y + pad + 16 * k, ns, Weight::Semibold, kUiOrange);
    rect(P.x + pad, P.top - std::floor(8 * k), P.w - 2 * pad, 1, 0, kUiSep);
    if (v.rows.empty()) {
        text(v.loading ? "Reading its settings..." : "This part has no settings", P.x + P.w * 0.5f, P.top + P.row * 0.65f, ts, Weight::Regular, rgb(0xb0b0b0), Align::Center);
        return;
    }
    int at = -1;
    const PropsHit hit = live ? props_at(P, v, mx, my, at) : PropsHit::none;
    set_clip(P.x, P.top, P.w, P.view);
    for (size_t i = 0; i < v.rows.size(); ++i) {
        const float y = P.top + float(i) * P.row - v.scroll, base = y + P.row * 0.5f + 0.35f * ts, in = std::floor(3 * k), bh = P.row - 2 * in;
        if (y + P.row < P.top || y > P.top + P.view) continue;
        const PropsView::Row& r = v.rows[i];
        const props::Def& d = props::kDefs[r.key];
        const bool hov = at == int(i), edit = v.edit == int(i);
        char t[300];
        snprintf(t, sizeof t, "%s", d.label);
        const float ls = fit_text(t, sizeof t, ts, P.cx - P.x - pad - 10 * k, Weight::Regular);
        text(t, P.x + pad, base, ls, Weight::Regular, rgb(0xe0d4c8));
        const auto box = [&](float x, float bw, bool on, bool typing) {
            rect(x, y + in, bw, bh, 4, on || typing ? kUiCellHover : kUiCell, typing ? 2.f : 1.f, typing ? kUiOrange : rgb(0xffffff, on ? 0.5f : 0.18f));
        };
        const auto field = [&](float x, float bw, bool on, const std::string& what, bool middle) { // (its end, if it is long)
            box(x, bw, on, edit);
            const char* s = what.c_str();
            while (*s && text_width(s, ts, Weight::Regular) > bw - 22 * k) ++s;
            snprintf(t, sizeof t, "%s%s", s, edit && (GetTickCount64() / 500) % 2 ? "|" : "");
            if (edit && v.fresh && *s) rect(x + 7 * k, y + in + 4 * k, text_width(s, ts, Weight::Regular) + 4 * k, bh - 8 * k, 2, rgb(0xc07856, 0.45f));
            if (middle && !edit) text(t, x + bw * 0.5f, base, ts, Weight::Regular, rgb(0xf0e6dc), Align::Center);
            else text(t, x + 9 * k, base, ts, Weight::Regular, rgb(0xf0e6dc));
        };
        if (r.locked) {
            text("too long to change here", P.cx + 9 * k, base, ts, Weight::Regular, rgb(0x909090));
        } else if (d.kind == props::Kind::flag || d.kind == props::Kind::choice) {
            const std::string say = props_say(d, r.text);
            const bool on = d.kind == props::Kind::flag && props::choice_of(d, r.text) == 1;
            box(P.cx, P.cw, hov, false);
            snprintf(t, sizeof t, "%s", say.c_str());
            const float cs = fit_text(t, sizeof t, ts, P.cw - 2 * P.row, Weight::Semibold);
            text(t, P.cx + P.cw * 0.5f, base, cs, Weight::Semibold, on ? kUiOrange : rgb(0xf0e6dc), Align::Center);
            if (d.kind == props::Kind::choice) {
                text("<", P.cx + P.row * 0.5f, base, ts, Weight::Semibold, hov && hit == PropsHit::prev ? kUiOrange : rgb(0xb0b0b0), Align::Center);
                text(">", P.cx + P.cw - P.row * 0.5f, base, ts, Weight::Semibold, hov && hit == PropsHit::next ? kUiOrange : rgb(0xb0b0b0), Align::Center);
            }
        } else if (props_slider(d)) {
            double n = 0;
            props::number(r.text, n);
            const float f = float(std::clamp((n - d.lo) / (d.hi - d.lo), 0.0, 1.0)), my_ = y + P.row * 0.5f, bar = std::floor(4 * k);
            const bool on = (hov && hit == PropsHit::slider) || v.drag == int(i);
            rect(P.cx, my_ - bar * 0.5f, P.sw, bar, 2, rgb(0xffffff, 0.18f));
            rect(P.cx, my_ - bar * 0.5f, P.sw * f, bar, 2, kUiOrange);
            rect(P.cx + P.sw * f - 6 * k, my_ - 8 * k, 12 * k, 16 * k, 3, on ? rgb(0xffffff) : rgb(0xe0d4c8));
            field(P.vx, P.vw, hov && hit == PropsHit::value, edit ? v.typed : props_say(d, r.text) + (d.percent ? "%" : ""), true);
        } else {
            field(P.cx, P.cw, hov, edit ? v.typed : r.text, false);
        }
    }
    clear_clip();
    if (P.max_scroll > 0) {
        const float all = P.view + P.max_scroll, bh = std::fmax(20 * k, P.view * P.view / all);
        rect(P.x + P.w - std::floor(7 * k), P.top + (P.view - bh) * v.scroll / P.max_scroll, std::floor(3 * k), bh, 1, rgb(0xffffff, 0.35f));
    }
}
