// ---- saved vehicles, the host's end: a build as a vehicle file, and a vehicle file as a build ----
// Included by build_mode.cpp before host_request. The file text of a load comes from a player's computer: loadable and
// tame look at everything in it that make_xml writes out again as it came.
constexpr double kLoadFar = 34; // how far away the near side of a loaded vehicle may be (files.inc aims at most 30 m away)

// The game takes a part only when every cell of it is within 255 of the vehicle's origin, and leaves it out without a word
// otherwise (0x50efb0, server 0x40ee30).
bool in_space(const Vox& v) { return v.x >= -255 && v.x <= 255 && v.y >= -255 && v.y <= 255 && v.z >= -255 && v.z <= 255; }
bool cells_in_space(const parts::PartDef* def, const int R[9], uint8_t t, const Vox& at) {
    std::vector<Vox> rel;
    part_cells(def, R, t, rel);
    bool ok = in_space(at);
    for (const Vox& r : rel) ok = ok && in_space({at.x + r.x, at.y + r.y, at.z + r.z});
    return ok;
}
bool cells_in_space(const Comp& c) { return cells_in_space(c.def, c.R, c.t, c.vp); }
// The name in the file of a part the table doesn't know as it stands there; "" a plain block.
std::string_view raw_name(const Comp& c) {
    std::string_view d;
    if (known(c.def)) return c.def->stem;
    if (!c.raw) return d;
    xattr(first_tag(*c.raw), "d", d);
    return d;
}
// Reads a vehicle file from a player: only one the game must read the same way (strict.h).
bool read_player_file(const std::string& xml, Session& s, std::string& err) {
    std::unordered_map<std::string_view, int> n;
    for (const parts::PartDef& d : parts::kParts) n.emplace(d.xml_d ? std::string_view(d.xml_d) : std::string_view(), int(d.nvox));
    return strict::vehicle(xml, kMaxBuildParts, [&](std::string_view d) { const auto it = n.find(d); if (it != n.end()) return it->second; const parts::PartDef* m = mod_part(d); return m ? int(m->nvox) : 1; }, err) &&
           parse_design(xml, s, err);
}

// Whether a vehicle file can be a build at all. The player's own game asks first, the host again.
bool loadable(const Session& s, std::string& err) {
    if (s.m.comps.size() > kMaxBuildParts) { err = "it has too many parts"; return false; }
    for (const Comp& c : s.m.comps)
        if (!cells_in_space(c)) { err = "parts of it lie outside the space the game has for a vehicle"; return false; }
    return true;
}
// The first element of that name in x, its text; "" none.
std::string_view elem_text(std::string_view x, std::string_view name) {
    XTag t;
    for (size_t p = 0; next_elem(x, p, x.size(), t); p = t.end)
        if (t.name == name) return x.substr(t.start, t.end - t.start);
    return {};
}
bool offset_ok(std::string_view tag) { // <editor_placement_offset x= y= z=/>: three plain numbers
    if (tag.empty() || tag.size() > 200) return false;
    for (const char* k : {"x", "y", "z"}) {
        std::string_view v;
        double n = 0;
        if (xattr(tag, k, v) && (!props::number(std::string(v), n) || std::fabs(n) > 1000)) return false;
    }
    return true;
}

// What a loaded or saved file may bring besides its parts and wires: where it stood in the workbench and who made it. Everything
// else make_xml would copy out again (other attributes of the root, elements this mod doesn't know, the tags of bodies)
// is left behind.
void tame(Session& s) {
    s.mark = Mark{};
    const bool adv = s.root_attrs.find(" is_advanced=\"true\"") != std::string::npos;
    s.root_attrs = adv ? " is_advanced=\"true\"" : "";
    const std::string at(elem_text(s.root_extra, "editor_placement_offset"));
    s.root_extra = offset_ok(at) ? at : "";
    if (s.authors.size() > 4096) s.authors = "<authors/>";
    char b[64];
    const int uid = xint(s.main_tag, "unique_id", 0);
    snprintf(b, sizeof b, uid > 0 && !s.body_tag.count(uint32_t(uid)) ? "<body unique_id=\"%d\">" : "<body>", uid);
    s.main_tag = b;
    for (auto& [id, tag] : s.body_tag) {
        snprintf(b, sizeof b, "<body unique_id=\"%u\">", id);
        tag = b;
    }
    s.body_extra.clear();
}

bool has_wire_nodes(const Comp& c) {
    bool any = false;
    for_nodes(c, [&](const Vox&, int, bool, const char*) { any = true; });
    return any;
}
// The game keeps the first part on a cell and leaves the later ones of that body out without a word (0x512e60): so do we,
// or they would be paid for. Only parts without wires or a moving half; returns how many.
size_t drop_doubled(Session& s) {
    std::unordered_map<uint32_t, std::unordered_set<uint64_t>> taken; // body -> cells
    std::vector<Vox> rel;
    const size_t was = s.m.comps.size();
    std::vector<Comp> keep;
    keep.reserve(was);
    for (Comp& c : s.m.comps) {
        part_cells(c.def, c.R, c.t, rel);
        const int n = c.write_child ? c.def->nvox : c.def->nvox_parent;
        auto key = [&](int k) { return cell_key({c.vp.x + rel[size_t(k)].x, c.vp.y + rel[size_t(k)].y, c.vp.z + rel[size_t(k)].z}); };
        bool twice = false;
        for (int k = 0; k < n && !twice; ++k) twice = taken[body_of_cell(c, k)].count(key(k)) != 0;
        if (twice && known(c.def) && !c.def->child && !has_wire_nodes(c)) continue;
        for (int k = 0; k < n; ++k) taken[body_of_cell(c, k)].insert(key(k));
        keep.push_back(std::move(c));
    }
    s.m.comps = std::move(keep);
    if (s.m.comps.size() != was) rebuild_occ(s.m);
    return was - s.m.comps.size();
}
// A build as the workbench writes a vehicle. "" with the reason: it can't be saved.
std::string saved_xml(const Session& s, std::string& err) {
    int lo[3] = {INT_MAX, INT_MAX, INT_MAX}, hi[3] = {INT_MIN, INT_MIN, INT_MIN};
    std::vector<Vox> rel;
    for (const Comp& c : s.m.comps) {
        part_cells(c.def, c.R, c.t, rel);
        for (size_t i = 0; i < rel.size(); ++i)
            for (int k = 0; k < 3 && !parts::ghost_cell(c.def, int(i)); ++k) {
                const int v = vax(c.vp, k) + vax(rel[i], k);
                lo[k] = std::min(lo[k], v), hi[k] = std::max(hi[k], v);
            }
        if (!cells_in_space(c)) { err = "it reaches too far from its first part (the game holds 64 m each way)"; return {}; }
    }
    if (s.m.comps.empty()) { err = "there is nothing in it"; return {}; }
    Session clean = s;
    tame(clean);
    std::string x = make_xml(clean, Kind::release, false, 0, nullptr);
    const std::string_view off = " is_static=\"false\""; // (the workbench only writes the attribute for true)
    if (const size_t p = x.find(off); p != std::string::npos && p < x.find('>', x.find("<vehicle"))) x.erase(p, off.size());
    if (elem_text(s.root_extra, "editor_placement_offset").empty()) {
        // Where the workbench puts it: in the middle, on the floor. It moves a vehicle that would stick out back inside its
        // area (0x838530), and this height is below every bench's floor.
        char b[200];
        snprintf(b, sizeof b, "<editor_placement_offset x=\"%g\" y=\"%g\" z=\"%g\"/>", -0.125 * (lo[0] + hi[0]), -0.25 * lo[1] - 30, -0.125 * (lo[2] + hi[2]));
        const size_t a = x.find("<authors");
        if (a != std::string::npos) x.insert(a, b);
    }
    return x;
}
// A saved build's mod parts go with it (as the workbench puts them beside the file).
bool add_mod_files(const Host& h, const Session& s, std::string& xml, std::string& err) {
    modparts::Files all;
    size_t n = 0;
    for (const std::string& d : odd_names(s.m.comps)) {
        std::string id, f;
        if (!mod_file(h.app, d, id, f)) {
            const auto k = modparts::find(s.mods, d);
            if (k == s.mods.end()) {
                if (!modparts::is_id(d)) continue; // a retired part, a microcontroller, or a definition its mod brings
                err = "the game has no file for one of its parts from a mod (" + d + ")";
                return false;
            }
            id = k->first, f = k->second;
        }
        n += f.size();
        all.emplace(id, std::move(f));
    }
    if (n > modparts::kMaxAll || all.size() > modparts::kMaxKinds) { err = "it has too many kinds of parts from mods"; return false; }
    xml = modparts::bundle(std::move(xml), all);
    return true;
}

const char* save_refused(const Session& s, uint16_t who); // coop.inc
enum class DefState : uint8_t { open, locked, none };
bool all_parts_open();
// What the mod parts cost that the game doesn't know yet (money::comp_cost counts those as nothing).
int64_t new_mod_cost(const Session& s) {
    int64_t n = 0;
    for (const Comp& c : s.m.comps)
        if (!in_table(c.def) && !(known(c.def) && money::part_cost(c.def) >= 0))
            if (const std::string d(raw_name(c)); !money::g_def_cost.count(d))
                if (const auto k = modparts::find(s.mods, d); k != s.mods.end()) n += modparts::price(k->second, money::kFree);
    return n;
}
DefState def_state(const std::string& name); // by the refresh_catalog: any part of the game, "" a plain block
Reply load_vehicle(const Host& h, uint16_t who, const Req& q) {
    if (!anchor_ok(q.anchor)) return fail("bad build position");
    auto s = std::make_unique<Session>();
    s->id = g_next_session++;
    std::string err;
    std::string xml = q.text;
    if (!modparts::unbundle(xml, s->mods)) return fail("can't load that vehicle: the files of its parts from a mod are broken");
    if (!read_player_file(xml, *s, err) || !loadable(*s, err)) return fail("can't load that vehicle: %s", err.c_str());
    tame(*s);
    const size_t doubled = drop_doubled(*s);
    if (doubled) swlog("load: %zu parts stood on others and were left out", doubled);
    memcpy(s->m.anchor, q.anchor, sizeof s->m.anchor);
    if (q.has_from) {
        double best = 1e30;
        for (const Comp& c : s->m.comps) {
            double w[3];
            world_of_m(s->m.anchor, c.vp, w);
            best = std::min(best, std::hypot(w[0] - q.from[0], w[1] - q.from[1], w[2] - q.from[2]));
        }
        if (!(best <= kLoadFar + 10)) return fail("too far from where the vehicle would stand");
    }
    bool fresh = false; // it brings a part the game doesn't know (one from a mod that is on in this world isn't)
    bool modded = false;
    modparts::Files used;
    for (const std::string& d : odd_names(s->m.comps)) {
        const auto k = modparts::find(s->mods, d);
        modded = modded || modparts::is_id(d) || k != s->mods.end();
        fresh = fresh || (k != s->mods.end() && def_state(d) == DefState::none);
        // (a name of its own the game knows already: its part counts, whatever came along)
        if (k != s->mods.end() && (modparts::is_id(d) || def_state(d) == DefState::none)) used.insert(*k);
    }
    s->mods = std::move(used);
    if (fresh && !mod_parts_on()) return fail("can't load that vehicle: parts from mods are switched off in this world");
    int locked = 0;
    const char* first = nullptr;
    for (const Comp& c : s->m.comps)
        if (in_table(c.def) && !part_allowed(c.def)) ++locked, first = first ? first : c.def->name;
    std::string odd;
    for (const Comp& c : s->m.comps)
        if (!in_table(c.def)) {
            const std::string d(raw_name(c));
            DefState st = def_state(d);
            const auto k = modparts::find(s->mods, d);
            if (st == DefState::none && k != s->mods.end()) // the game doesn't know it before the spawn
                st = all_parts_open() || modparts::always_open(k->second) || name_unlocked(h.app, d) ? DefState::open : DefState::locked;
            if (st == DefState::none && modparts::is_id(d))
                return fail("can't load that vehicle: the file of a part from a mod is missing beside it (%s.bin)", d.c_str());
            if (st == DefState::none) return fail("can't load that vehicle: this game has no part \"%s\" (from a mod?)", d.c_str());
            if (st == DefState::locked) {
                ++locked;
                if (!first) {
                    odd = k == s->mods.end() ? d : modparts::title(k->second);
                    first = (odd.empty() ? odd = d : odd).c_str();
                }
            }
        }
    if (locked) return fail("%d part%s of it aren't unlocked yet (%s%s)", locked, locked == 1 ? "" : "s", first, locked == 1 ? "" : ", ...");
    money::Purse purse;
    money::read_purse(h.app, purse);
    int64_t cost = 0;
    if (purse.charge) {
        for (const Comp& c : s->m.comps)
            if (in_table(c.def) && money::part_cost(c.def) < 0) return fail("the game has no price for %s", c.def->name);
        cost = money::cost_of(s->m.comps) + new_mod_cost(*s);
        if (cost > purse.money) return no_money(purse, cost);
    }
    if (const uint32_t v = cells_clash(h.app + kAppScene, s->m.anchor, solid_cells(s->m), {}, nullptr))
        return fail("that spot is inside another vehicle (%u): aim somewhere else", v);
    for (Comp& c : s->m.comps) c.by = who;
    s->builders.push_back(who);
    s->owner = owner_id(who);
    const bool spawned = respawn(h, *s);
    if (modded) g_catalog_next = 0; // (the game may know new parts now)
    if (!spawned) return fail("couldn't spawn the vehicle (see build_mode.log)");
    const uint32_t id = s->id;
    const size_t n = s->m.comps.size();
    swlog("load: builder %u's file (%zu bytes, %zu parts) is session %u, copy group %u", who, q.text.size(), n, id, s->big.gid);
    g_sessions.push_back(std::move(s));
    money::charge(h.app, cost);
    return done(id, "vehicle placed: %zu parts%s (the move key shifts it, End releases it)", n, money::change_text(purse, -cost).c_str());
}
