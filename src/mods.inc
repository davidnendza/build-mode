// The parts of component mods (game thread, client and dedicated server): reads every part definition out of the game's
// memory whenever its list changes, checks the game's own parts against our tables, and puts those from mods in the pool
// (mod_pool.h). Included by build_mode.cpp after refresh_catalog. It changes nothing in the game.
namespace mods {
constexpr uintptr_t kModDirs = 0xdd2cd0; // enabled mods' folders (client exe)
constexpr int kMostHidden = 256;
int g_hidden = 0;                        // parts that came with vehicles, since the game started
bool g_on = true;                        // [build] mod_parts (setup)
struct Live { // known pointers
    bool copy(uint64_t a, void* to, size_t n) const {
        if (a < 0x10000 || a > 0x7fffffffffff) return false;
        __try {
            memcpy(to, reinterpret_cast<const void*>(a), n);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }
};
std::unordered_map<std::string, int> g_read; // those this game has now: name -> number
std::unordered_set<std::string> g_told;      // the ones this world's log has already
// The list is the host's: on the host and in single player what was read here, on a remote player what the host said.
std::unordered_map<std::string, int> g_from_host;
bool g_use_host = false;
void publish() {
    const auto& now = g_use_host ? g_from_host : g_read;
    static int last = 0;
    if (now == g_mods_here && last == parts::count()) return;
    g_mods_here = now, last = parts::count();
    mods_changed();
}
void reset() {
    g_read.clear(), g_told.clear(), g_from_host.clear();
    g_use_host = false;
    clear_mod_cache();
    for (int i = parts::kPartCount; i < parts::kAll; ++i) g_part_vis[i].store(0);
    publish();
}
void log_mod_dirs() {
    if (g_dedicated) return;
    const Live m;
    uint8_t r[24];
    if (!m.copy(game_base() + kModDirs, r, sizeof r)) return;
    std::vector<uint8_t> b;
    uint32_t n = 0;
    if (!defs::items(m, r, 0, 16, 1000, b, n)) { swlog("mod parts: the list of enabled mods can't be read"); return; }
    std::string all;
    for (uint32_t i = 0; i < n; ++i) {
        std::string s;
        if (!defs::text(m, b.data(), i * size_t(16), 1000, s)) { all += " ?"; continue; }
        all += " " + s.substr(s.find_last_of("/\\", s.size() > 1 ? s.size() - 2 : 0) + 1); // (the folder's own name)
    }
    swlog("mod parts: %u mods enabled:%s", n, all.c_str());
}
// The game's list is another one now (refresh_catalog). at: its records.
void read(const std::vector<uint64_t>& at) {
    if (!g_on) return;
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f), QueryPerformanceCounter(&t0);
    const Live live;
    std::vector<defs::Def> all(at.size());
    std::vector<char> ok(at.size(), 0);
    std::unordered_map<std::string_view, size_t> by_id; // (the first one of a name counts, as in refresh_catalog)
    int bad = 0;
    for (size_t i = 0; i < at.size(); ++i) {
        const char* why = "";
        ok[i] = defs::read(live, at[i], all[i], why);
        if (ok[i]) by_id.emplace(all[i].id, i);
        else if (++bad <= 10) swlog("mod parts: definition %zu (%s) can't be read: %s", i, all[i].id.c_str(), why);
    }
    // The game's own parts have to be what the tables say. If not, it isn't the memory layout this was made for.
    int same = 0, diff = 0, missing = 0, replaced = 0;
    std::vector<const defs::Def*> stock(parts::kPartCount);
    for (int i = 0; i < parts::kPartCount; ++i) {
        const parts::PartDef& p = parts::kParts[i];
        const auto it = by_id.find(p.stem);
        if (it == by_id.end()) { ++missing; continue; }
        const defs::Def& d = all[it->second];
        if (!d.mod.empty()) { ++replaced, swlog("mod parts: %s is replaced by %s", p.stem, d.mod.c_str()); continue; }
        const auto c = p.child ? by_id.find(p.child) : by_id.end();
        if (p.child && c == by_id.end()) { ++missing; continue; }
        if (p.child && !all[c->second].mod.empty()) { ++replaced, swlog("mod parts: the second half of %s is replaced by %s", p.stem, all[c->second].mod.c_str()); continue; }
        const std::string w = defs::differs(p, d, c == by_id.end() ? nullptr : &all[c->second], nodes::kNodes + nodes::kFirst[i], size_t(nodes::kFirst[i + 1] - nodes::kFirst[i]));
        if (w.empty()) ++same, stock[size_t(i)] = &d;
        else if (++diff <= 40) swlog("mod parts: SELF-CHECK %s: %s", p.stem, w.c_str());
    }
    std::unordered_map<std::string, int> now;
    int no_shape = 0;
    std::map<std::string, std::array<int, 4>> per; // mod: all, offered, locked, without a shape
    const bool right = same > 0 && !diff;
    for (size_t i = 0; i < all.size() && right; ++i) {
        const defs::Def& d = all[i];
        if (!ok[i] || (d.mod.empty() && !d.hidden) || d.id == "microprocessor" || parts::find(d.id) || by_id[d.id] != i) continue;
        modpool::Shape s;
        const char* why = "";
        int k = -1;
        if (modpool::from_def(d, stock, s, why)) {
            // (entries stay for good: vehicles with parts of their own can't use up the room for those of mods)
            const bool from_vehicle = d.mod.empty() && modpool::find(s.id, modpool::print_of(s)) < 0;
            if (from_vehicle && g_hidden >= kMostHidden) why = "too many came with vehicles";
            else if (k = modpool::add(s); k < 0) why = "no more room";
            else g_hidden += from_vehicle;
        }
        const bool listed = !(d.flags & defs::kNotListed) && !d.hidden;
        auto& n = per[d.mod.empty() ? "(came with a vehicle)" : d.mod];
        ++n[0], n[1] += listed && k >= 0, n[2] += !d.unlocked, n[3] += k < 0;
        if (g_told.insert(d.id).second)
            swlog("mod part %s \"%s\" %s: type %d drawer %d flags %llx price %d, %zu cells, %zu surfaces, %zu nodes, settings of %s%s%s", d.id.c_str(), d.title.c_str(), d.mod.empty() ? "(came with a vehicle)" : d.mod.c_str(),
                  d.type, d.cat, static_cast<unsigned long long>(d.flags), d.value, d.vox.size(), d.surf.size(), d.nodes.size(), k < 0 || s.twin < 0 ? "-" : parts::kParts[s.twin].stem, k < 0 ? ", NOT usable: " : "", why);
        if (k < 0) { ++no_shape; continue; }
        now.emplace(d.id, k);
        g_part_def[k] = reinterpret_cast<const uint8_t*>(at[i]);
    }
    QueryPerformanceCounter(&t1);
    if (!right) {
        swlog("mod parts: OFF in this world: %d of the game's own parts aren't as expected", diff);
        if (!g_dedicated) say("parts from mods are off: the game's part list isn't as Build Mode expects");
    }
    swlog("mod parts: %zu definitions, %d unreadable; the game's own: %d as expected, %d differ, %d missing, %d replaced; %zu from mods can be used, %d can't (%.1f ms, %d parts known)", at.size(), bad, same, diff, missing, replaced,
          now.size(), no_shape, double(t1.QuadPart - t0.QuadPart) * 1e3 / double(f.QuadPart), parts::count());
    for (const auto& [name, n] : per) swlog("mod parts: %s: %d parts, %d offered, %d locked, %d not usable", name.c_str(), n[0], n[1], n[2], n[3]);
    log_mod_dirs();
    g_read = std::move(now);
    publish();
}
// What the host of a remote player has (coop.inc): name -> the number here. Empty and off again with reset().
void from_host(std::unordered_map<std::string, int> list) {
    g_from_host = std::move(list), g_use_host = true;
    publish();
}
void own_list() { // this player isn't at another host any more
    if (!g_use_host) return;
    g_use_host = false, g_from_host.clear();
    publish();
}
} // namespace mods
