// ---- the wiring tool (game thread): aiming at nodes, connecting them ----
// Included by build_mode.cpp after spray.inc. The player picks a node, then the other one (two clicks, or hold and let
// go); the host does the rest (Op::link). A wire shows at once from the host's answer; the copies in the world take it
// later, like paint (flush_respawn).

bool g_wire = false; // the tool is out
bool g_wired_here = false; // a wire changed since the copies were last asked to follow
int g_wire_kind = -1; // index into kWireKind, -1 all
constexpr double kNodeReach = 9.0; // metres

struct NodeRef {
    uint32_t part = 0;
    Vox cell{0, 0, 0};
    uint8_t type = 0;
    bool out = false;
    int rope = -1; // a rope node's kind (ropes.h)
    bool operator==(const NodeRef& o) const { return part == o.part && cell == o.cell && type == o.type && out == o.out; }
};
struct NodeSpot { NodeRef r; const char* label; int comp; double at[3]; int slot, of; }; // at: its cell's middle in the world; slot: its place among the nodes there
struct WireLine { const wire::WLink* l; int a, b; Vox ca, cb; }; // a, b: nodes (index), -1 none known
struct {
    uint32_t made_of = 0, session = 0;
    std::vector<NodeSpot> node;
    std::vector<WireLine> line;
} g_nodes; // of this player's build
struct {
    bool on = false;
    NodeRef r;
    std::string name;
    bool drag = false;   // the button is still down since it was picked
    ULONGLONG at = 0;
} g_wsel; // the first node
NodeRef g_whover; // the node aimed at in the last tick, and whether the wheel chose it
bool g_whas = false, g_wlocked = false;

void refresh_nodes(const Replica& s) {
    if (g_nodes.made_of == coop::g_rebuilds && g_nodes.session == s.id) return;
    g_nodes.made_of = coop::g_rebuilds, g_nodes.session = s.id;
    std::vector<NodeSpot>& v = g_nodes.node;
    v.clear(), g_nodes.line.clear();
    std::unordered_map<uint64_t, std::vector<int>> in_cell;
    for (size_t i = 0; i < s.m.comps.size(); ++i)
        for_nodes(s.m.comps[i], [&](const Vox& c, int type, bool out, const char* label) {
            NodeSpot n{{s.m.comps[i].id, c, uint8_t(type), out, type == 8 ? rope_kind(s.m.comps[i], c) : -1}, label, int(i), {}, 0, 1};
            world_of_m(s.m.anchor, c, n.at);
            in_cell[cell_key(c)].push_back(int(v.size()));
            v.push_back(n);
        });
    for (const auto& [key, at] : in_cell)
        for (size_t k = 0; k < at.size(); ++k) v[size_t(at[k])].slot = int(k), v[size_t(at[k])].of = int(at.size());
    for (const wire::WLink& l : s.img.links) {
        WireLine w{&l, -1, -1, {l.a[0], l.a[1], l.a[2]}, {l.b[0], l.b[1], l.b[2]}};
        const auto find = [&](const Vox& c, bool out) {
            const auto k = in_cell.find(cell_key(c));
            if (k != in_cell.end())
                for (int i : k->second)
                    if (v[size_t(i)].r.type == l.type && (no_direction(l.type) || v[size_t(i)].r.out == out)) return i;
            return -1;
        };
        w.a = find(w.ca, true), w.b = find(w.cb, false);
        g_nodes.line.push_back(w);
    }
}
bool wire_shown(uint8_t type) { return g_wsel.on ? type == g_wsel.r.type : g_wire_kind < 0 || kWireKind[g_wire_kind] == type; }
bool wire_fits(const NodeRef& a, const NodeRef& b) {
    if (a.type == 8) return b.type == 8 && a.part != b.part && ropes::fits(a.rope, b.rope);
    return a.type == b.type && !(a == b) && (a.type == 4 ? !(a.cell == b.cell) : a.out != b.out);
}
// Nodes that share a cell stand side by side, across the view.
void node_place(const NodeSpot& n, const double right[3], double out[3]) {
    const double off = n.of > 1 ? (n.slot - (n.of - 1) * 0.5) * std::min(0.08, 0.24 / n.of) : 0;
    for (int k = 0; k < 3; ++k) out[k] = n.at[k] + right[k] * off;
}
void view_right(const View& view, double right[3]) {
    const double l = std::hypot(view.dir[0], view.dir[2]);
    right[0] = l > 1e-3 ? view.dir[2] / l : 1, right[1] = 0, right[2] = l > 1e-3 ? -view.dir[0] / l : 0;
}
// The nodes under the crosshair, nearest to it first; [0] is the one it means (the last one stays unless another is
// clearly better, and one the wheel chose stays while it is there at all).
void aim_nodes(const Replica& s, const View& view, std::vector<int>& out) {
    out.clear();
    double right[3], wall = 1e9;
    view_right(view, right);
    if (Pick p; pick(s.m, view.eye, view.dir, p)) {
        double c[3];
        world_of_m(s.m.anchor, p.cell, c);
        wall = (c[0] - view.eye[0]) * view.dir[0] + (c[1] - view.eye[1]) * view.dir[1] + (c[2] - view.eye[2]) * view.dir[2];
    }
    static std::vector<std::pair<double, int>> hit;
    hit.clear();
    for (size_t i = 0; i < g_nodes.node.size(); ++i) {
        const NodeSpot& n = g_nodes.node[i];
        if (!wire_shown(n.r.type) || (g_wsel.on && !(n.r == g_wsel.r) && !wire_fits(g_wsel.r, n.r))) continue;
        double p[3], t = 0, d2 = 0;
        node_place(n, right, p);
        for (int k = 0; k < 3; ++k) t += (p[k] - view.eye[k]) * view.dir[k];
        if (t < 0.1 || t > kNodeReach) continue;
        for (int k = 0; k < 3; ++k) d2 += std::pow(view.eye[k] + view.dir[k] * t - p[k], 2);
        const double limit = std::clamp(0.02 * t, 0.06, 0.125), r = std::sqrt(d2);
        if (r <= limit) hit.push_back({r / limit + 0.05 * t + (t > wall + 0.3 ? 0.5 : 0), int(i)});
    }
    std::sort(hit.begin(), hit.end());
    size_t keep = SIZE_MAX;
    for (size_t i = 0; i < hit.size() && g_whas; ++i)
        if (g_nodes.node[size_t(hit[i].second)].r == g_whover) keep = i;
    if (keep != SIZE_MAX && (g_wlocked || hit[keep].first <= hit[0].first + 0.2)) std::rotate(hit.begin(), hit.begin() + ptrdiff_t(keep), hit.begin() + ptrdiff_t(keep) + 1);
    else g_wlocked = false;
    for (const auto& h : hit) out.push_back(h.second);
    g_whas = !out.empty();
    if (g_whas) g_whover = g_nodes.node[size_t(out[0])].r;
}
std::string node_name(const Replica& s, const NodeSpot& n) {
    std::string t = wire_part_name(s.m.comps[size_t(n.comp)]);
    if (n.label && n.label[0]) t += ": ", t += n.label;
    return t;
}
int spot_of(const NodeRef& r) {
    for (size_t i = 0; i < g_nodes.node.size(); ++i)
        if (g_nodes.node[i].r == r) return int(i);
    return -1;
}
// The wire between two nodes, or null.
const WireLine* wire_between(const NodeRef& p, const NodeRef& q) {
    for (const WireLine& w : g_nodes.line) {
        if (w.l->type != p.type) continue;
        const NodeRef &a = p.out ? p : q, &b = p.out ? q : p;
        if (no_direction(p.type) ? (w.ca == p.cell && w.cb == q.cell) || (w.ca == q.cell && w.cb == p.cell) : w.ca == a.cell && w.cb == b.cell) return &w;
    }
    return nullptr;
}
void drop_wire_pick() { g_wsel.on = g_wsel.drag = false, g_wsel.name.clear(); }
void set_wire(bool on) {
    if (on == g_wire) return;
    if (on && !my_session()) { say("wiring needs a build: place the first part"); return; }
    if (on && g_can) set_can(false);
    if (on && g_panel) set_panel(false);
    drop_wire_pick();
    g_wire = on, g_eraser = false, g_whas = g_wlocked = false;
    g_hud_wire.store(on);
    if (on) drop_hold();
    else if (const Replica* s = my_session(); s && g_wired_here) coop::defer_flush(s->id), g_wired_here = false; // the copies take the wires now
}
void next_kind() {
    g_wire_kind = g_wire_kind + 1 >= kWireKinds ? -1 : g_wire_kind + 1;
    g_hud_wire_kind.store(g_wire_kind);
    if (g_wsel.on && g_wire_kind >= 0 && kWireKind[g_wire_kind] != g_wsel.r.type) drop_wire_pick();
}
struct { uint32_t session = 0; NodeRef a, b; bool remove = false; } g_wlate; // connected while a request was on its way (coop::g_cl.late)
bool send_wire(const NodeRef& a, const NodeRef& b, bool remove) { // remove: what the player was shown at the click (the host refuses it if that is out of date)
    Req q{Op::link};
    q.session = g_my_session, q.part = a.type, q.cell = a.cell, q.end = b.cell, q.vid = b.part;
    if (!no_direction(a.type) && !a.out) q.cell = b.cell, q.end = a.cell, q.vid = a.part; // the output first
    q.force = remove;
    if (!send(q, !no_direction(a.type) && !a.out ? b.part : a.part)) return false;
    return g_wired_here = true;
}
// Every tick, whatever is in hand: End, Esc and undo wait for it (coop::unsent).
void send_late_wire() {
    if (!coop::g_cl.late || coop::busy()) return;
    const Replica* s = my_session();
    if (!s || s->id != g_wlate.session) { coop::g_cl.late = false; return; }
    if (coop::g_cl.late_coats || !coop::g_cl.synced || !coop::is_mine(*s)) return; // paint made before it goes first; joins again first
    coop::g_cl.late = false;
    refresh_nodes(*s);
    if (spot_of(g_wlate.a) < 0 || spot_of(g_wlate.b) < 0) { say("that part changed: aim again"); return; }
    if (send_wire(g_wlate.a, g_wlate.b, g_wlate.remove) && !g_wire) coop::defer_flush(s->id);
}
void connect(const NodeSpot& to, bool keep) {
    const bool remove = wire_between(g_wsel.r, to.r) != nullptr;
    if (coop::busy() || !coop::g_cl.coats.empty()) {
        g_wlate = {g_my_session, g_wsel.r, to.r, remove};
        coop::g_cl.late = true, coop::g_cl.late_coats = coop::g_cl.coats.size();
    } else if (!send_wire(g_wsel.r, to.r, remove)) {
        return; // (still picked: once more)
    }
    g_wsel.drag = false;
    if (!keep) drop_wire_pick();
}
// One tick of the tool's buttons. lmb, rmb: pressed; again: with Ctrl (setting ctrl_pick), the first node stays picked.
void wire_input(const Replica& s, const View& view, bool lmb, bool rmb, bool again, int wheel) {
    refresh_nodes(s);
    if (g_wsel.on && spot_of(g_wsel.r) < 0) drop_wire_pick(), say("the node you picked is gone");
    static std::vector<int> hit;
    aim_nodes(s, view, hit);
    if (wheel && hit.size() > 1) { // the next one of those under the crosshair, always in the same order
        std::vector<int> o = hit;
        std::sort(o.begin(), o.end());
        const int n = int(o.size()), at = int(std::find(o.begin(), o.end(), hit[0]) - o.begin());
        g_whover = g_nodes.node[size_t(o[size_t(((at - wheel) % n + n) % n)])].r, g_wlocked = true;
        aim_nodes(s, view, hit);
    }
    const bool keep = again || (GetAsyncKeyState(VK_SHIFT) & 0x8000);
    const NodeSpot* n = hit.empty() ? nullptr : &g_nodes.node[size_t(hit[0])];
    if (rmb) drop_wire_pick();
    else if (lmb || again) {
        if (!g_wsel.on) {
            if (n) {
                g_wsel.on = true, g_wsel.r = n->r, g_wsel.name = node_name(s, *n), g_wsel.drag = lmb, g_wsel.at = GetTickCount64();
            } else if (Pick p; pick(s.m, view.eye, view.dir, p)) {
                bool any = false;
                for_nodes(s.m.comps[size_t(p.comp)], [&](const Vox&, int, bool, const char*) { any = true; });
                if (!any) say("that part has nothing to wire (power and fluid connect by touching)");
            }
        } else if (n && n->r == g_wsel.r) {
            drop_wire_pick();
        } else if (n) {
            connect(*n, keep);
        }
    }
    if (g_wsel.drag && !g_down[0].load() && !coop::g_cl.late) { // let go: on another node it connects
        g_wsel.drag = false;
        if (n && !(n->r == g_wsel.r) && GetTickCount64() - g_wsel.at >= 150) connect(*n, keep);
    }
}
// What the tool shows this tick: the nodes near you, the wires, and what the next click does.
void wire_ghost(const Replica& s, const View& view, Ghost& g) {
    refresh_nodes(s);
    static std::vector<int> hit;
    aim_nodes(s, view, hit);
    auto o = std::make_shared<WireScene>();
    double right[3];
    view_right(view, right);
    const NodeSpot* const hov = hit.empty() ? nullptr : &g_nodes.node[size_t(hit[0])];
    const int si = g_wsel.on ? spot_of(g_wsel.r) : -1;
    const NodeSpot* const sel = si >= 0 ? &g_nodes.node[size_t(si)] : nullptr;
    Pick p;
    const uint32_t looked = hov ? hov->r.part : pick(s.m, view.eye, view.dir, p) ? s.m.comps[size_t(p.comp)].id : 0;
    auto far2 = [&](const double q[3]) { return std::pow(q[0] - view.eye[0], 2) + std::pow(q[1] - view.eye[1], 2) + std::pow(q[2] - view.eye[2], 2); };
    // Wires: the nearest 400; those of the part or node aimed at stand out.
    static std::vector<std::pair<double, WireScene::Seg>> seg;
    seg.clear();
    for (const WireLine& w : g_nodes.line) {
        if (!wire_shown(w.l->type)) continue;
        WireScene::Seg l{};
        if (w.a >= 0) node_place(g_nodes.node[size_t(w.a)], right, l.a);
        else world_of_m(s.m.anchor, w.ca, l.a);
        if (w.b >= 0) node_place(g_nodes.node[size_t(w.b)], right, l.b);
        else world_of_m(s.m.anchor, w.cb, l.b);
        const auto on = [&](const NodeSpot* n) { return n && ((w.a >= 0 && &g_nodes.node[size_t(w.a)] == n) || (w.b >= 0 && &g_nodes.node[size_t(w.b)] == n)); };
        const auto of = [&](int i) { return looked && i >= 0 && g_nodes.node[size_t(i)].r.part == looked; };
        const bool lit = on(hov) || on(sel) || (!hov && !sel && (of(w.a) || of(w.b)));
        l.rgb = wire_rgb(w.l->type), l.alpha = lit ? 1.f : 0.38f, l.width = lit ? 3.5f : 1.8f;
        seg.push_back({(lit ? 0 : 1e6) + std::min(far2(l.a), far2(l.b)), l});
    }
    constexpr size_t kMost = 400;
    const auto nearer = [](const auto& a, const auto& b) { return a.first < b.first; };
    if (seg.size() > kMost) std::nth_element(seg.begin(), seg.begin() + kMost, seg.end(), nearer), seg.resize(kMost);
    std::sort(seg.begin(), seg.end(), [](const auto& a, const auto& b) { return a.first > b.first; }); // near ones on top
    for (const auto& q : seg) o->seg.push_back(q.second);
    static std::vector<std::pair<double, WireScene::Dot>> dot;
    dot.clear();
    for (const NodeSpot& n : g_nodes.node) {
        if (!wire_shown(n.r.type) || (sel && &n != sel && !wire_fits(sel->r, n.r))) continue;
        WireScene::Dot d{};
        node_place(n, right, d.p);
        const double f2 = far2(d.p);
        d.lit = &n == hov || &n == sel;
        if (f2 > kNodeReach * kNodeReach && !d.lit) continue;
        d.rgb = wire_rgb(n.r.type), d.ring = !n.r.out, d.r = n.r.out ? 0.03f : 0.045f;
        d.alpha = d.lit ? 1.f : float(std::clamp(1.15 - std::sqrt(f2) / kNodeReach, 0.3, 0.95));
        dot.push_back({d.lit ? -1 : f2, d});
    }
    if (dot.size() > 1500) std::nth_element(dot.begin(), dot.begin() + 1500, dot.end(), nearer), dot.resize(1500);
    std::sort(dot.begin(), dot.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& q : dot) o->dot.push_back(q.second);
    if (sel) { // from the first node to where you look
        WireScene::Seg l{};
        node_place(*sel, right, l.a);
        if (hov && hov != sel) node_place(*hov, right, l.b);
        else {
            const double t = std::clamp(std::sqrt(far2(l.a)), 0.5, 4.0);
            for (int k = 0; k < 3; ++k) l.b[k] = view.eye[k] + view.dir[k] * t;
        }
        l.rgb = wire_rgb(sel->r.type), l.alpha = 1, l.width = 3.5f;
        if (!hov || hov != sel) o->seg.push_back(l);
    }
    for (const NodeSpot* n : {hov, sel})
        if (n) {
            const Comp& c = s.m.comps[size_t(n->comp)];
            const uint32_t q = wire_rgb(n->r.type);
            if (g.n + c.def->nedge < kMaxLines / 2) add_part_outline(g, s.m.anchor, c.def, c.R, c.t, c.vp, 0xff000000 | (q & 255) << 16 | (q & 0xff00) | q >> 16);
        }
    if (hov) {
        o->card_rgb = wire_rgb(hov->r.type);
        snprintf(o->card[0], sizeof o->card[0], "%s", node_name(s, *hov).c_str());
        const int hi = int(hov - g_nodes.node.data());
        int wires = 0;
        const WireLine* in = nullptr;
        const NodeRef* const input = no_direction(hov->r.type) ? nullptr : !hov->r.out ? &hov->r : sel && !sel->r.out ? &sel->r : nullptr;
        for (const WireLine& w : g_nodes.line) {
            wires += w.a == hi || w.b == hi;
            if (input && w.l->type == input->type && w.cb == input->cell) in = &w;
        }
        // Ropes on the two nodes that a new one would take the place of.
        const bool rope = hov->r.type == 8, one = rope && sel && sel != hov && !ropes::many(sel->r.rope, hov->r.rope);
        const auto on_it = [&](const WireLine& w) { return w.l->type == 8 && (w.ca == hov->r.cell || w.cb == hov->r.cell || (sel && (w.ca == sel->r.cell || w.cb == sel->r.cell))); };
        const auto gone = one ? std::count_if(g_nodes.line.begin(), g_nodes.line.end(), on_it) : 0;
        int n = snprintf(o->card[1], sizeof o->card[1], rope ? "%s%s   %d connection%s" : "%s%s   %d wire%s", rope ? ropes::name(hov->r.rope) : wire_kind_text(hov->r.type), no_direction(hov->r.type) ? "" : hov->r.out ? " output" : " input", wires, wires == 1 ? "" : "s");
        if (hit.size() > 1 && n > 0 && size_t(n) < sizeof o->card[1]) snprintf(o->card[1] + n, sizeof o->card[1] - size_t(n), "   %zu nodes here (wheel)", hit.size());
        const auto from = [&](const WireLine* w) { return w->a >= 0 ? node_name(s, g_nodes.node[size_t(w->a)]) : std::string("a part that isn't known"); };
        if (sel == hov) snprintf(o->card[2], sizeof o->card[2], rope ? "picked: now the node to join it to" : "picked: now the node to wire it to");
        else if (sel && wire_between(sel->r, hov->r)) snprintf(o->card[2], sizeof o->card[2], rope ? "click: take this off" : "click: remove this wire");
        else if (sel && in) snprintf(o->card[2], sizeof o->card[2], "click: connect, instead of the wire from %s", from(in).c_str());
        else if (gone) snprintf(o->card[2], sizeof o->card[2], "click: connect to %s, instead of what is on %s", g_wsel.name.c_str(), gone == 1 ? "it" : "them");
        else if (sel) snprintf(o->card[2], sizeof o->card[2], "click: connect to %s", g_wsel.name.c_str());
        else if (in) snprintf(o->card[2], sizeof o->card[2], "wired from %s", from(in).c_str());
        else if (hov->r.rope == ropes::kNet || hov->r.rope == ropes::kSail) snprintf(o->card[2], sizeof o->card[2], "four joined in a ring make a %s", ropes::name(hov->r.rope));
    } else if (sel) {
        o->card_rgb = wire_rgb(sel->r.type);
        snprintf(o->card[0], sizeof o->card[0], "from %s", g_wsel.name.c_str());
        snprintf(o->card[1], sizeof o->card[1], sel->r.type == 8 ? "look at the %s to join it to" : "look at the %s to wire it to", sel->r.type == 8 ? "node" : sel->r.type == 4 ? "electric node" : sel->r.out ? "input" : "output");
    }
    std::lock_guard<std::mutex> lk(g_overlay_mu);
    g_wire_scene = std::move(o), g_wire_until = GetTickCount64() + 500;
}
