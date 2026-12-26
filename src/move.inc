// ---- the move tool (game thread): three arrows, drag one to move the whole build ----
// Included by build_mode.cpp after wiring.inc. The arrows show the build's directions (gizmo::axes); while one is held
// an outline shows where the build would go, and letting go sends it (Op::move). The host checks what is in the way.

bool g_move = false; // the tool is out
struct {
    uint32_t session = 0;
    double p[3] = {};     // where the arrows meet, for the build where it is now
    double anchor[16] = {}; // the build's anchor when p was right
    int hover = -1;       // the arrow under the crosshair
    int axis = -1;        // the one held, -1 none
    double from = 0;      // where along it the drag began (metres)
    int steps = 0;        // blocks dragged
    bool over = false;    // dragged further than it may go
    int sent[3] = {};     // asked for, until the answer comes
    bool waits = false;
} g_mv;
// The build moved (whoever did it) and its copies aren't all at the new place yet: outlined there until they are.
struct {
    uint32_t session = 0;
    double anchor[16] = {};
    std::vector<uint32_t> gids, old;
    ULONGLONG until = 0;
} g_moving;
void watch_move() { // every tick
    const Replica* s = my_session();
    if (!s) { g_moving.session = 0, g_moving.old.clear(); return; }
    if (g_moving.session == s->id && memcmp(g_moving.anchor, s->m.anchor, sizeof g_moving.anchor)) {
        for (uint32_t g : g_moving.gids) // (moved again before the last ones were replaced: those too)
            if (std::find(g_moving.old.begin(), g_moving.old.end(), g) == g_moving.old.end()) g_moving.old.push_back(g);
        g_moving.until = GetTickCount64() + 60000;
    } else if (g_moving.session != s->id) {
        g_moving.session = s->id, g_moving.old.clear();
    }
    memcpy(g_moving.anchor, s->m.anchor, sizeof g_moving.anchor);
    g_moving.gids = s->img.gids;
    const bool there = std::none_of(g_moving.old.begin(), g_moving.old.end(), [&](uint32_t g) { return std::find(g_moving.gids.begin(), g_moving.gids.end(), g) != g_moving.gids.end(); });
    if (there || GetTickCount64() > g_moving.until) g_moving.old.clear();
}
// The arrows go where you look on the build, else a little way ahead of you.
void place_arrows(const Replica& s, const View& view) {
    Pick p;
    g_mv.session = s.id, g_mv.axis = -1, g_mv.steps = 0;
    memcpy(g_mv.anchor, s.m.anchor, sizeof g_mv.anchor);
    if (pick(s.m, view.eye, view.dir, p)) world_of_m(s.m.anchor, p.cell, g_mv.p);
    else
        for (int k = 0; k < 3; ++k) g_mv.p[k] = view.eye[k] + view.dir[k] * 2.5;
}
void set_move(bool on) {
    if (on == g_move) return;
    if (on && !my_session()) { say("moving needs a build: place the first part"); return; }
    if (on && g_can) set_can(false);
    if (on && g_wire) set_wire(false);
    if (on && g_panel) set_panel(false);
    g_move = on, g_eraser = false;
    g_mv = {};
    g_hud_move.store(on);
    if (on) drop_hold();
}
// One tick of the tool's buttons. lmb, rmb: pressed. cancel: stop a drag without moving.
void move_input(const Replica& s, const View& view, bool lmb, bool rmb, bool cancel) {
    if (g_mv.session != s.id || rmb) place_arrows(s, view);
    for (int k = 0; k < 3; ++k) g_mv.p[k] += s.m.anchor[12 + k] - g_mv.anchor[12 + k]; // they go along with the build
    if (memcmp(g_mv.anchor, s.m.anchor, sizeof g_mv.anchor)) memcpy(g_mv.anchor, s.m.anchor, sizeof g_mv.anchor), g_mv.axis = -1, g_mv.steps = 0;
    if (g_mv.waits && !coop::busy()) g_mv.waits = false;
    double ax[3][3], t;
    gizmo::axes(s.m.anchor, ax);
    const double len = gizmo::size_at(g_mv.p, view.eye);
    if (cancel) g_mv.axis = -1, g_mv.steps = 0;
    g_mv.hover = g_mv.axis >= 0 ? g_mv.axis : gizmo::pick(g_mv.p, ax, len, view.eye, view.dir);
    if (lmb && g_mv.axis < 0 && !g_mv.waits) {
        if (g_mv.hover < 0) say("hold the left button on an arrow and drag (right click brings the arrows to where you look)");
        else if (gizmo::along(g_mv.p, ax[g_mv.hover], view.eye, view.dir, t)) g_mv.axis = g_mv.hover, g_mv.from = t, g_mv.steps = 0, g_mv.over = false;
        else say("look at the arrow from the side to drag it");
    }
    if (g_mv.axis < 0) return;
    const int at = s.img.moved[g_mv.axis];
    if (gizmo::along(g_mv.p, ax[g_mv.axis], view.eye, view.dir, t)) { // (else it stays where it was)
        const int n = int(std::lround(std::clamp((t - g_mv.from) / kVoxel, -100.0, 100.0)));
        g_mv.steps = std::clamp(n, std::min(0, -gizmo::kMoveMax - at), std::max(0, gizmo::kMoveMax - at));
        g_mv.over = g_mv.steps != n;
    }
    if (g_down[0].load()) return;
    if (g_mv.steps) {
        Req q{Op::move};
        q.session = s.id;
        int d[3] = {};
        d[g_mv.axis] = g_mv.steps;
        q.cell = {d[0], d[1], d[2]};
        if (send(q)) g_mv.waits = true, memcpy(g_mv.sent, d, sizeof d);
    }
    g_mv.axis = -1, g_mv.steps = 0;
}
// The build's outline at another anchor: a box around it, and its parts as far as the lines allow (spread evenly).
void outline_build(const Replica& s, const double m[16], Ghost& g, uint32_t abgr) {
    int lo[3] = {INT_MAX, INT_MAX, INT_MAX}, hi[3] = {INT_MIN, INT_MIN, INT_MIN};
    size_t lines = 0;
    for (const Comp& c : s.m.comps) {
        lines += size_t(c.def->nedge);
        for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], vax(c.vp, k)), hi[k] = std::max(hi[k], vax(c.vp, k));
    }
    if (s.m.comps.empty()) return;
    for (int e = 0; e < 12; ++e) {
        const int k = e / 4, u = (k + 1) % 3, v = (k + 2) % 3;
        double a[3], b[3];
        a[k] = lo[k] - 0.5, b[k] = hi[k] + 0.5;
        a[u] = b[u] = e & 1 ? hi[u] + 0.5 : lo[u] - 0.5, a[v] = b[v] = e & 2 ? hi[v] + 0.5 : lo[v] - 0.5;
        add_grid_line(g, m, a, b, kWhite);
    }
    const size_t every = lines / size_t(kMaxLines / 2) + 1;
    for (size_t i = 0; i < s.m.comps.size() && g.n < kMaxLines / 2 + 500; i += every) {
        const Comp& c = s.m.comps[i];
        add_part_outline(g, m, c.def, c.R, c.t, c.vp, abgr);
    }
}
void moving_ghost(const Replica& s, Ghost& g) { // whatever is in hand
    if (!g_moving.old.empty() && g_moving.session == s.id) outline_build(s, s.m.anchor, g, kPending);
}
void move_ghost(const Replica& s, const View& view, Ghost& g) {
    if (g_mv.session != s.id) return;
    double ax[3][3], by[3] = {};
    gizmo::axes(s.m.anchor, ax);
    int d[3] = {};
    if (g_mv.axis >= 0) d[g_mv.axis] = g_mv.steps;
    else if (g_mv.waits) memcpy(d, g_mv.sent, sizeof d);
    for (int k = 0; k < 3; ++k)
        for (int i = 0; i < 3; ++i) by[i] += ax[k][i] * d[k] * kVoxel;
    if (d[0] || d[1] || d[2]) {
        double m[16];
        memcpy(m, s.m.anchor, sizeof m);
        for (int i = 0; i < 3; ++i) m[12 + i] += by[i];
        outline_build(s, m, g, kGreen);
    }
    auto o = std::make_shared<WireScene>();
    static constexpr uint32_t kRgb[3] = {0xe84040, 0x40d050, 0x4a86ff};
    const double len = gizmo::size_at(g_mv.p, view.eye);
    double at[3];
    for (int i = 0; i < 3; ++i) at[i] = g_mv.p[i] + by[i];
    int order[3] = {0, 1, 2};
    const auto toward = [&](int k) { return gizmo::dot(ax[k], view.dir); };
    std::sort(order, order + 3, [&](int a, int b) { return toward(a) > toward(b); }); // the nearest one last, on top
    for (int k : order) {
        if (g_mv.axis >= 0 && k != g_mv.axis) continue; // held: only that one
        const bool lit = k == g_mv.hover;
        WireScene::Seg l{};
        for (int i = 0; i < 3; ++i) l.a[i] = at[i], l.b[i] = at[i] + ax[k][i] * len * 0.8;
        l.rgb = lit ? 0xffe060 : kRgb[k], l.alpha = lit ? 1.f : 0.9f, l.width = lit ? 8.f : 6.f;
        o->seg.push_back(l);
        for (int i = 0; i < 3; ++i) l.a[i] = l.b[i], l.b[i] = at[i] + ax[k][i] * len;
        l.width = lit ? 30.f : 25.f, l.tip = 0;
        o->seg.push_back(l);
    }
    WireScene::Dot c{};
    memcpy(c.p, at, sizeof at);
    c.rgb = 0xf0e6dc, c.r = 0.035f, c.alpha = 1;
    o->dot.push_back(c);
    if (g_mv.axis >= 0) {
        const int k = g_mv.axis, n = g_mv.steps, total = s.img.moved[k] + n;
        o->card_rgb = kRgb[k];
        if (n) snprintf(o->card[0], sizeof o->card[0], "%s%d block%s (%.2f m)", k == 1 ? (n > 0 ? "up " : "down ") : n > 0 ? "" : "-", std::abs(n), std::abs(n) == 1 ? "" : "s", std::abs(n) * kVoxel);
        else snprintf(o->card[0], sizeof o->card[0], g_mv.over ? "it can't go further that way" : "drag along the arrow");
        if (g_mv.over || (std::abs(total) >= gizmo::kMoveMax && n)) snprintf(o->card[1], sizeof o->card[1], "at most %d blocks from where it was opened", gizmo::kMoveMax);
        else if (n) snprintf(o->card[1], sizeof o->card[1], "let go: move the build   right click / Esc: don't");
    } else if (g_mv.hover >= 0) {
        o->card_rgb = kRgb[g_mv.hover];
        snprintf(o->card[0], sizeof o->card[0], g_mv.hover == 1 ? "up / down" : "sideways");
        snprintf(o->card[1], sizeof o->card[1], "hold the left button and drag");
    }
    std::lock_guard<std::mutex> lk(g_overlay_mu);
    g_wire_scene = std::move(o), g_wire_until = GetTickCount64() + 500;
}
