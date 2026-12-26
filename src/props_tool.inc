// ---- the settings panel (game thread): opening it on a part, its clicks and typing, sending the changes ----
// Included by build_mode.cpp after the parts panel's code. It is that panel with other contents (g_panel is on too), so
// the free cursor, Esc and closing by itself work the same. The host has the settings: they are asked for when it opens,
// after each change and now and then while it is open (another builder may change them).

struct {
    uint32_t session = 0, part = 0; // part 0: closed
    int def = -1;                   // its number (parts_all.h)
    std::string got;                // pages so far
    uint32_t ver = 0;
    int page = 0;
    bool want = false;              // ask (again) when nothing else is on its way
    ULONGLONG at = 0;               // the last full answer
    bool changed = false;           // something was set: the copies follow once it closes
    uint32_t open = 0;              // counts the times it was opened
} g_props;
uint32_t g_props_opens = 0, g_props_asked = 0; // the last opening, and the one the request on its way is for
std::string g_slide_from; // what the slider in hand said before
bool props_on() { return g_props.part != 0; }
void close_props() { // (set_panel calls it)
    if (!g_props.part) return;
    if (g_props.changed) coop::defer_flush(g_props.session);
    g_props = {};
    g_hud_props.store(false);
    g_type_any.store(false);
    std::lock_guard<std::mutex> lk(g_props_mu);
    g_pv = PropsView{};
}
void open_props(const View& view) {
    const Replica* s = my_session();
    if (!s) { say("settings need a build: place the first part, or Insert on a vehicle"); return; }
    Pick p;
    if (!pick(s->m, view.eye, view.dir, p)) { say("look at the part you want to set up"); return; }
    const Comp& c = s->m.comps[size_t(p.comp)];
    if (!known(c.def)) {
        say(chips::is_chip(c.def) || (c.nodes && !c.nodes->empty() && c.nodes->front().chip) ? "a microcontroller is set up in the workbench" : "Build Mode doesn't know that part's settings");
        return;
    }
    const int def = parts::index_of(c.def);
    if (modpool::settings_of(def).empty()) { say("%s has no settings", c.def->name); return; }
    set_can(false), set_wire(false), set_move(false);
    set_panel(false);
    set_panel(true);
    if (!g_panel) return;
    g_props = {};
    g_props.session = s->id, g_props.part = c.id, g_props.def = def, g_props.want = true, g_props.open = ++g_props_opens;
    {
        std::lock_guard<std::mutex> lk(g_props_mu);
        g_pv = PropsView{};
        g_pv.title = c.def->name;
    }
    g_hud_props.store(true);
}
// The answer to Op::settings (coop::finish_pending).
void props_answer(uint32_t session, const wire::WReply* r) {
    if (!g_props.part || session != g_props.session) return;
    if (!r || g_props_asked != g_props.open) { g_props.want = true, g_props.page = 0, g_props.got.clear(); return; }
    if (!r->ok) { set_panel(false); return; }
    if (g_props.page && r->ver != g_props.ver) { g_props.page = 0, g_props.got.clear(), g_props.want = true; return; } // changed between two pages
    g_props.ver = r->ver, g_props.got += r->blob;
    if (g_props.got.size() < r->value && !r->blob.empty()) { ++g_props.page, g_props.want = true; return; }
    const std::string b = std::move(g_props.got);
    g_props.got.clear(), g_props.page = 0, g_props.at = GetTickCount64();
    std::vector<PropsView::Row> rows;
    const std::span<const uint16_t> has = modpool::settings_of(g_props.def);
    for (size_t i = 0; i + 3 <= b.size();) {
        PropsView::Row row{uint16_t(uint8_t(b[i]) | uint8_t(b[i + 1]) << 8), {}};
        const size_t n = uint8_t(b[i + 2]);
        i += 3;
        if (std::find(has.begin(), has.end(), row.key) == has.end()) continue;
        if (n == 255) row.locked = true;
        else row.text = b.substr(i, n), i += n;
        for (char& ch : row.text)
            if (ch < 0x20 || ch > 0x7e) ch = '?', row.locked = true; // (it couldn't be sent back as it is)
        rows.push_back(std::move(row));
    }
    std::lock_guard<std::mutex> lk(g_props_mu);
    g_pv.loading = false;
    // Changes still on their way, and the row in hand, stay as they are shown.
    for (PropsView::Row& row : rows)
        for (size_t i = 0; i < g_pv.rows.size(); ++i)
            if (const PropsView::Row& o = g_pv.rows[i]; o.key == row.key && (int(i) == g_pv.drag || coop::setting_waits(g_props.part, o.key))) row.text = o.text;
    // Rows that this part's other settings rule out (an instrument panel's types).
    const std::vector<PropsView::Row> all = rows;
    std::erase_if(rows, [&](const PropsView::Row& row) {
        const props::Def& d = props::kDefs[row.key];
        if (d.when < 0) return false;
        const auto k = std::find_if(all.begin(), all.end(), [&](const PropsView::Row& o) { return o.key == d.when; });
        double v = 0;
        return k != all.end() && props::number(k->text, v) && v >= 0 && v < 32 && !(d.when_is >> unsigned(v) & 1);
    });
    const auto same_row = [&](int i) { // the row being typed in or dragged, where it is now
        if (i < 0 || size_t(i) >= g_pv.rows.size()) return -1;
        const auto k = std::find_if(rows.begin(), rows.end(), [&](const PropsView::Row& o) { return o.key == g_pv.rows[size_t(i)].key; });
        return k == rows.end() ? -1 : int(k - rows.begin());
    };
    g_pv.edit = same_row(g_pv.edit), g_pv.drag = same_row(g_pv.drag);
    g_pv.rows = std::move(rows);
}
// An answer came (coop::finish_pending), or none will. read: to Op::settings; else to a change or an undo: ask again.
void props_done(bool read, uint32_t session, const wire::WReply* r) {
    if (read) props_answer(session, r);
    else if (g_props.part && session == g_props.session) g_props.want = true, g_props.page = 0, g_props.got.clear();
}
void props_send(PropsView::Row& row, const std::string& text) { // under g_props_mu
    std::string why;
    props::Raw out;
    if (!props::make(props::kDefs[row.key], text, {}, out, why)) { say("%s", why.c_str()); return; }
    if (text == row.text) return;
    row.text = text;
    coop::add_setting(g_props.session, g_props.part, row.key, text);
    g_props.changed = true;
}
std::string props_slide(const props::Def& d, const PropsLayout& P, float x) { // the value at x on the slider
    const double f = std::clamp(double((x - P.cx) / P.sw), 0.0, 1.0), step = d.step > 0 ? d.step : d.kind == props::Kind::whole ? 1 : (d.hi - d.lo) / 100;
    double v = d.lo + f * (d.hi - d.lo);
    // Steps count from 0 where 0 is in reach of them (1 % to 100 % in tens is 10, 20 ..), and the ends are always there.
    v = f <= 0 ? d.lo : f >= 1 ? d.hi : std::clamp(std::round(v / step) * step, d.lo, d.hi);
    return props::plain(v);
}
// One tick while it is open. False: the part is gone, or the panel closed.
void props_step(const std::vector<PanelEv>& evs, int wheel, const std::vector<int>& skeys, bool stepping) { // stepping: an undo or redo goes out this tick, before any question
    const Replica* s = my_session();
    const int w = g_win_w.load(), h = g_win_h.load();
    if (!s || s->id != g_props.session || std::none_of(s->m.comps.begin(), s->m.comps.end(), [](const Comp& c) { return c.id == g_props.part; })) {
        if (s || !g_my_session) set_panel(false), say("that part is gone");
        return; // (else the build is being fetched again)
    }
    if (w <= 0 || h <= 0) return;
    const Layout L = layout(w, h, 0);
    {
        std::lock_guard<std::mutex> lk(g_props_mu);
        PropsView& v = g_pv;
        const auto stop = [&](bool keep) { // the end of typing
            if (v.edit >= 0 && size_t(v.edit) < v.rows.size() && keep && !v.fresh) {
                PropsView::Row& row = v.rows[size_t(v.edit)];
                props_send(row, props_unsay(props::kDefs[row.key], v.typed));
            }
            v.edit = -1, v.typed.clear(), v.fresh = false;
        };
        for (const int c : skeys) {
            if (v.edit < 0 || size_t(v.edit) >= v.rows.size()) break;
            const props::Def& d = props::kDefs[v.rows[size_t(v.edit)].key];
            const size_t most = d.kind == props::Kind::text ? std::min<size_t>(d.max, wire::kMaxText) : 24;
            if (c == -3) stop(true);
            else if (c == -4) stop(false);
            else if (c == -2) v.typed.clear(), v.fresh = false;
            else if (c == -1) {
                if (v.fresh) v.typed.clear();
                else if (!v.typed.empty()) v.typed.pop_back();
                v.fresh = false;
            } else if (c > 0) {
                if (v.fresh) v.typed.clear(), v.fresh = false;
                if (v.typed.size() < most) v.typed += char(c);
            }
        }
        const PropsLayout P = props_layout(L, w, v.rows.size());
        v.scroll = std::clamp(v.scroll - float(wheel) * 2 * P.row, 0.f, std::fmax(P.max_scroll, 0.f));
        const auto slide = [&](float x) { return props_slide(props::kDefs[v.rows[size_t(v.drag)].key], P, x); };
        for (const PanelEv& e : evs) {
            const float x = float(e.x), y = float(e.y);
            if (!e.down) {
                if (v.drag >= 0 && size_t(v.drag) < v.rows.size()) {
                    PropsView::Row& row = v.rows[size_t(v.drag)];
                    const std::string to = slide(x);
                    row.text = g_slide_from, v.drag = -1;
                    double a = 0, b = 1;
                    if (!(props::number(to, a) && props::number(row.text, b) && a == b)) props_send(row, to);
                }
                v.drag = -1;
                continue;
            }
            stop(true);
            int r = -1;
            const PropsHit hit = props_at(P, v, x, y, r);
            if (r < 0) continue;
            PropsView::Row& row = v.rows[size_t(r)];
            const props::Def& d = props::kDefs[row.key];
            switch (hit) {
            case PropsHit::prev: case PropsHit::next: {
                const int at = props::choice_of(d, row.text), n = d.n;
                props_send(row, props::kChoices[d.first + (at < 0 ? 0 : (at + (hit == PropsHit::next ? 1 : n - 1)) % n)].value);
                break;
            }
            case PropsHit::slider: v.drag = r, g_slide_from = row.text; break;
            case PropsHit::value: case PropsHit::field: v.edit = r, v.typed = props_say(d, row.text), v.fresh = !v.typed.empty(); break;
            default: break;
            }
        }
        if (v.drag >= 0 && size_t(v.drag) < v.rows.size()) v.rows[size_t(v.drag)].text = slide(float(g_cur_x.load()));
        g_type_any.store(v.edit >= 0), g_search_focus.store(v.edit >= 0);
    }
    if (!g_props.want && !coop::busy() && GetTickCount64() - g_props.at > 2000) g_props.want = true;
    if (g_props.want && !stepping && !coop::busy() && !coop::unsent() && coop::g_cl.synced && coop::is_mine(*s)) {
        Req q{Op::settings};
        q.session = g_props.session, q.part = g_props.page;
        if (send(q, g_props.part)) g_props.want = false, g_props_asked = g_props.open;
    }
}
void props_ghost(const Replica& s, Ghost& g) { // the part it is about
    for (const Comp& c : s.m.comps)
        if (c.id == g_props.part) add_part_outline(g, s.m.anchor, c.def, c.R, c.t, c.vp, 0xff5678c0);
}
