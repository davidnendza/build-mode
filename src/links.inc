// ---- logic wires (host): which there are, which are live, what a player may connect ----
// Included by build_mode.cpp before make_xml. A wire names two cells and a type (that is all the file format has). It is
// kept while a part at one of its ends is gone, so undoing the removal brings it back (unless somebody wired its input
// meanwhile: then it is in that step); only live wires are written and
// shown. All of them are in the big copy, so a part with a wire has to be in it too (core_bound).
// The game's loader checks almost nothing and quietly moves a wrong end to another node, so
// Op::link does.

bool wire_type(int t) { return t == 0 || t == 1 || (t >= 4 && t <= 8); } // power and fluid connect by touching
bool no_direction(int t) { return t == 4 || t == 8; } // electric and ropes: no output and input
const char* wire_type_name(int t) {
    static const char* const n[] = {"on/off", "number", "power", "fluid", "electric", "composite", "video", "audio", "rope"};
    return t >= 0 && t < 9 ? n[t] : "?";
}
constexpr size_t kMaxWires = 4096;

// The part a wire's end is on: one with a node of that type there, else whatever is there, 0 nothing.
struct NodeAt { std::unordered_map<uint64_t, uint32_t> of[9]; };
NodeAt nodes_at(const Model& m) {
    NodeAt a;
    for (const Comp& c : m.comps)
        for_nodes(c, [&](const Vox& v, int type, bool, const char*) { a.of[type].emplace(cell_key(v), c.id); });
    return a;
}
void bind_links(Session& s) {
    if (s.links.empty()) return;
    const NodeAt at = nodes_at(s.m);
    auto end = [&](const Vox& v, uint8_t type) {
        if (type < 9)
            if (const auto k = at.of[type].find(cell_key(v)); k != at.of[type].end()) return k->second;
        const int o = owner_of(s.m, v);
        return o >= 0 ? s.m.comps[size_t(o)].id : 0u;
    };
    for (Link& l : s.links) {
        if (!l.pa) l.pa = end(l.a, l.type);
        if (!l.pb) l.pb = end(l.b, l.type);
        if (l.type == 8) {
            int k[2] = {-1, -1};
            for (const Comp& c : s.m.comps) {
                if (c.id == l.pa) k[0] = rope_kind(c, l.a);
                if (c.id == l.pb) k[1] = rope_kind(c, l.b);
            }
            l.one = (k[0] >= 0 && !ropes::many(k[0], k[0])) || (k[1] >= 0 && !ropes::many(k[1], k[1])); // (-1: a workshop part)
        }
    }
    ++s.link_ver;
}
// The wires with both ends there (indices into s.links). An end on no known part (the file had nothing there, or a part
// whose size isn't known) holds until something is built in its cell.
const std::vector<uint32_t>& live_links(const Session& s) {
    if (s.live_ver == s.link_ver && s.live_rev == s.m.rev) return s.live_list;
    s.live_ver = s.link_ver, s.live_rev = s.m.rev;
    s.live_list.clear();
    if (s.links.empty()) return s.live_list;
    std::unordered_set<uint32_t> ids;
    ids.reserve(s.m.comps.size() * 2);
    for (const Comp& c : s.m.comps) ids.insert(c.id);
    auto end = [&](uint32_t part, const Vox& v) { return part ? ids.count(part) != 0 : owner_of(s.m, v) < 0; };
    for (size_t i = 0; i < s.links.size(); ++i)
        if (end(s.links[i].pa, s.links[i].a) && end(s.links[i].pb, s.links[i].b)) s.live_list.push_back(uint32_t(i));
    return s.live_list;
}
// The live wires as numbers, to tell whether the big copy has the same ones. (Ids are never used twice for another wire.)
std::vector<uint32_t> live_ids(const Session& s) {
    std::vector<uint32_t> v;
    for (uint32_t i : live_links(s)) v.push_back(s.links[i].id);
    std::sort(v.begin(), v.end());
    return v;
}
bool wires_stale(const Session& s) { return s.big.gid && live_ids(s) != s.big_links; }
bool has_wire(const Session& s, uint32_t part) { // live or not: an undo may bring its other end back
    if (s.wired_ver != s.link_ver) {
        s.wired_ver = s.link_ver;
        s.wired.clear();
        for (const Link& l : s.links) s.wired.insert(l.pa), s.wired.insert(l.pb);
        s.wired.erase(0);
    }
    return !s.wired.empty() && s.wired.count(part) != 0;
}
void link_xml(std::string& x, const Link& l) {
    if (!l.raw.empty()) { x += l.raw; return; }
    char b[96];
    x += "<logic_node_link";
    if (l.type) { snprintf(b, sizeof b, " type=\"%d\"", int(l.type)); x += b; }
    x += '>';
    for (int e = 0; e < 2; ++e) {
        const Vox& v = e ? l.b : l.a;
        snprintf(b, sizeof b, "<voxel_pos_%d", e), x += b;
        if (v.x) { snprintf(b, sizeof b, " x=\"%d\"", v.x); x += b; }
        if (v.y) { snprintf(b, sizeof b, " y=\"%d\"", v.y); x += b; }
        if (v.z) { snprintf(b, sizeof b, " z=\"%d\"", v.z); x += b; }
        x += "/>";
    }
    x += "</logic_node_link>";
}
bool same_ends(const Link& l, uint8_t type, const Vox& a, const Vox& b) {
    return l.type == type && ((l.a == a && l.b == b) || (no_direction(type) && l.a == b && l.b == a));
}
bool same_input(const Link& l, uint8_t type, const Vox& in) { return !no_direction(type) && l.type == type && l.b == in; }
// A rope on one of these two nodes.
bool same_rope_node(const Link& l, const Vox& a, const Vox& b) { return l.type == 8 && (l.a == a || l.b == a || l.a == b || l.b == b); }
// Forgets wires whose part is in no undo list any more.
void prune_links(Session& s) {
    if (s.links.size() < live_links(s).size() + 64) return;
    std::unordered_set<uint32_t> ids{0};
    for (const std::vector<Comp>* v : {&s.m.comps, &s.removed})
        for (const Comp& c : *v) ids.insert(c.id);
    for (const auto* lists : {&s.steps, &s.undone})
        for (const auto& [who, steps] : *lists)
            for (const Step& st : steps)
                for (const Comp& c : st.removed) ids.insert(c.id);
    if (std::erase_if(s.links, [&](const Link& l) { return !ids.count(l.pa) || !ids.count(l.pb); })) ++s.link_ver;
}
// The wires of a step taken back: the ones it made go, the ones it took out return where the input is still free (one
// whose part is gone now too: it shows again when the part is back). A hidden wire on that input makes way for one that
// shows, as in Op::link.
void undo_wires(Session& s, const Step& st, Step& back) {
    if (st.wired.empty() && st.unwired.empty()) return;
    for (const Link& l : st.wired) {
        const auto k = std::find_if(s.links.begin(), s.links.end(), [&](const Link& o) { return o.id == l.id; });
        if (k == s.links.end()) continue;
        back.unwired.push_back(std::move(*k));
        s.links.erase(k), ++s.link_ver;
    }
    if (st.unwired.empty()) return;
    std::unordered_set<uint32_t> ids;
    for (const Comp& c : s.m.comps) ids.insert(c.id);
    auto shows = [&](const Link& l) { return (l.pa ? ids.count(l.pa) != 0 : owner_of(s.m, l.a) < 0) && (l.pb ? ids.count(l.pb) != 0 : owner_of(s.m, l.b) < 0); };
    for (const Link& l : st.unwired) {
        const bool seen = shows(l);
        auto rival = [&](const Link& o) { // (several that share an input came out together: they go back together)
            return (same_ends(o, l.type, l.a, l.b) || same_input(o, l.type, l.b) || (l.type == 8 && l.one && same_rope_node(o, l.a, l.b))) &&
                   std::none_of(st.unwired.begin(), st.unwired.end(), [&](const Link& u) { return u.id == o.id; });
        };
        if (std::any_of(s.links.begin(), s.links.end(), [&](const Link& o) { return o.id == l.id || (rival(o) && (!seen || shows(o))); })) continue;
        for (size_t i = 0; i < s.links.size();) {
            if (!rival(s.links[i])) { ++i; continue; }
            back.unwired.push_back(std::move(s.links[i])), s.links.erase(s.links.begin() + ptrdiff_t(i));
        }
        s.links.push_back(l), ++s.link_ver;
        back.wired.push_back(l);
    }
}
std::string wire_part_name(const Comp& c) {
    if (known(c.def)) return c.def->name;
    if (chips::is_chip(c.def)) return c.def->name;
    if (!c.nodes || c.nodes->empty()) return "an unknown part"; // (a workshop part)
    return c.nodes->front().chip ? "Microcontroller" : "an old part";
}
