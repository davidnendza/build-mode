// ---- part settings (host): what the workbench's Properties panel changes ----
// Included by build_mode.cpp after links.inc. A setting is in the part's XML text (Comp::raw), like its paint, so copies,
// undo, saves and releases carry it. The game reads it when the part spawns: the part's copy is replaced after a change
// (Comp::reset, which can wait like paint). props_rules.h says what a part has and what may be typed.

int props_part(const Comp& c) { return parts::index_of(c.def); }
bool prop_get(const Comp& c, const props::Def& d, props::Raw& out) {
    std::string x;
    part_xml(x, c);
    return props::get(x, d.child, d.name, out);
}
bool prop_put(Comp& c, const props::Def& d, const props::Raw& to) {
    std::string x;
    part_xml(x, c);
    if (!props::set(x, d.child, d.name, to)) return false;
    c.raw = std::make_shared<const std::string>(std::move(x));
    c.reset = c.in != 0;
    return true;
}
// Everything the panel shows of a part: [setting u16, length u8 (255: too long to edit here), text] each.
bool props_blob(const Comp& c, std::string& out) {
    const int part = props_part(c);
    if (part < 0) return false;
    std::string x;
    part_xml(x, c);
    for (const uint16_t k : modpool::settings_of(part)) {
        props::Raw v;
        if (!props::get(x, props::kDefs[k].child, props::kDefs[k].name, v)) return false;
        const std::string t = props::shown(props::kDefs[k], v);
        out += char(k & 255), out += char(k >> 8);
        if (t.size() > wire::kMaxText) { out += "\xff"; continue; }
        out += char(t.size()), out += t;
    }
    return true;
}
Reply props_read(const Session& s, const Req& q) {
    for (const Comp& c : s.m.comps) {
        if (c.id != q.aim_id) continue;
        std::string b;
        if (!props_blob(c, b)) return fail("Build Mode can't read that part's settings");
        const size_t from = size_t(std::max(0, q.part)) * wire::kMaxBlob;
        if (from > b.size()) return fail("that part changed: open it again");
        Reply r{true, s.id};
        r.value = uint32_t(b.size()), r.ver = uint32_t(std::hash<std::string>{}(b));
        r.blob = b.substr(from, wire::kMaxBlob);
        return r;
    }
    return fail("that part is gone");
}
bool prop_change(Session& s, uint32_t id, uint16_t key, const std::string& text, Step& st, std::string& why, std::string& name) {
    for (Comp& c : s.m.comps) {
        if (c.id != id) continue;
        const int part = props_part(c);
        const std::span<const uint16_t> has = part >= 0 ? modpool::settings_of(part) : std::span<const uint16_t>{};
        if (std::find(has.begin(), has.end(), key) == has.end()) { why = "that part doesn't have that setting"; return false; }
        const props::Def& d = props::kDefs[key];
        props::Raw was, now;
        if (!prop_get(c, d, was)) { why = "Build Mode can't read that part's settings"; return false; }
        if (!props::make(d, text, was, now, why)) return false;
        name = d.label;
        if (was == now || props::shown(d, was) == props::shown(d, now)) return true; // (st stays empty)
        if (!prop_put(c, d, now)) { why = "Build Mode can't change that part"; return false; }
        st.set.push_back({id, key, std::move(was), std::move(now)});
        return true;
    }
    why = "that part is gone";
    return false;
}
// A step taken back: a setting somebody changed again since stays as it is.
void undo_props(Session& s, const Step& st, Step& back) {
    for (auto q = st.set.rbegin(); q != st.set.rend(); ++q)
        for (Comp& c : s.m.comps) {
            if (c.id != q->id) continue;
            props::Raw now;
            if (!prop_get(c, props::kDefs[q->key], now)) break;
            // Only this setting counts: another one in the same element or number may have changed since, and stays.
            const props::Def& d = props::kDefs[q->key];
            props::Raw to = q->before;
            std::string why;
            const bool ours = now == q->after || (props::shown(d, now) == props::shown(d, q->after) && props::make(d, props::shown(d, q->before), now, to, why));
            if (ours && prop_put(c, d, to)) back.set.push_back({q->id, q->key, now, to});
            else back.reset_since = true;
            break;
        }
}
