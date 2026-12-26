// ---- the vehicle under a player's feet while it is swapped ----
// Opening a vehicle and End put a new one where the old one is, and it takes the server and every player a second or so to
// load it. The old one stays until everyone has the new one, as with edits. One of the two moves here, so they must not
// touch: the old one's bodies get a collision filter that only characters answer to, and one that was a vehicle is also held
// where it is (the static copy that replaces it was made at that place). Nothing is ever put back: a vehicle this was done
// to always goes. Static RE 2026-12-25.
// Included by build_mode.cpp before pull_vehicle.
namespace leaving {
bool g_ok = false;
using WaitFn = void(__fastcall*)(void* task);
WaitFn g_wait = nullptr; // 0x1853e0: until the physics step running on a worker is done (the game's own wait still works after)
constexpr uintptr_t kStepOn = 0x6aa0, kStepTask = 0x68d8;     // scene: a step was started and not waited for yet; its task
constexpr uintptr_t kPhysWorld = 0x20;                        // scene physics: the Bullet world
constexpr uintptr_t kWorldBodies = 0x1c4, kWorldBodyAt = 0x1d0; // world: count and array of the bodies that aren't static
constexpr uintptr_t kUserBody = 0xb8, kUserInfo = 0xc0;       // physics object: its btRigidBody; {int 1, vehicle id, body} for a vehicle's (5: its rotor blades)
constexpr uintptr_t kRbPose = 0x10, kRbProxy = 0x180, kRbFlags = 0x1a0, kRbState = 0x1b0, kRbUser = 0x1f8, kRbTarget = 0x270,
                    kRbLinVel = 0x390, kRbAngVel = 0x3b0;
constexpr uintptr_t kProxyGroup = 8, kProxyMask = 12;
constexpr int kGroup = 0x80, kMask = 0x100; // 0x80: what a joined player's vehicles have; 0x100: only the bodies of characters.
// (Not the sensors at their feet: on the host's own screen someone who jumps counts as in the air until the new one is there.)

// Doors, wheels, seats and such have bodies of their own, in the same world: found by the vehicle id they carry.
bool change(uintptr_t rb, bool hold) {
    const uintptr_t proxy = rd(rb + kRbProxy);
    if (!proxy) return false;
    if (rdv<int>(proxy + kProxyMask)) { // (0: a train part's, which touches nothing)
        *reinterpret_cast<int*>(proxy + kProxyGroup) = kGroup;
        *reinterpret_cast<int*>(proxy + kProxyMask) = kMask;
    }
    if (hold && !(rdv<int>(rb + kRbFlags) & 3)) { // (not a static one)
        memcpy(reinterpret_cast<void*>(rb + kRbTarget), reinterpret_cast<const void*>(rb + kRbPose), 128);
        memset(reinterpret_cast<void*>(rb + kRbLinVel), 0, 24);
        memset(reinterpret_cast<void*>(rb + kRbAngVel), 0, 24);
        *reinterpret_cast<int*>(rb + kRbFlags) |= 0x800; // driven to its target: takes no impulses
        *reinterpret_cast<int*>(rb + kRbState) = 5;      // DISABLE_SIMULATION
    }
    return true;
}
// Every body of these vehicles. The number changed, or -1: one isn't loaded, or something doesn't look as expected.
int walk(uintptr_t scene, const uint32_t* vids, size_t n, bool hold) {
    __try {
        if (rdv<uint8_t>(scene + kStepOn)) g_wait(reinterpret_cast<void*>(scene + kStepTask));
        const uintptr_t world = rd(scene + kScenePhys + kPhysWorld), vt = game_base() + g_addr.vt_bt_rigid;
        if (!world) return -1;
        int done = 0;
        for (int pass = 0; pass < 2; ++pass) // look at all of them first
            for (size_t i = 0; i < n; ++i) {
                const uintptr_t e = find_entry(scene, vids[i]);
                const uintptr_t v = e && rdv<uint32_t>(e + 0x10) == 5 && !rdv<uint8_t>(e) ? rd(e + 8) : 0;
                const uint32_t nb = v ? reinterpret_cast<const Ring*>(v)->count : 0;
                if (!nb) return -1;
                for (uint32_t b = 0; b < nb; ++b) {
                    const uintptr_t body = ring_at(v, b), user = body ? rd(body + 0x6c0) : 0, rb = user ? rd(user + kUserBody) : 0;
                    if (!rb || rd(rb) != vt || rd(rb + kRbUser) != user || !rd(rb + kRbProxy)) return -1;
                    if (pass && change(rb, hold)) ++done;
                }
            }
        const int count = rdv<int>(world + kWorldBodies);
        const uintptr_t at = rd(world + kWorldBodyAt);
        if (count < 0 || count > 1000000 || (count && !at)) return -1;
        for (int i = 0; i < count; ++i) {
            const uintptr_t rb = rd(at + uintptr_t(i) * 8);
            if (!rb || rd(rb) != vt) continue;
            const uintptr_t user = rd(rb + kRbUser);
            if (!user || rd(user + kUserBody) != rb) continue;
            const uintptr_t info = rd(user + kUserInfo);
            const int type = info ? rdv<int>(info) : 0;
            if (type != 1 && type != 5) continue;
            const uint32_t vid = rdv<uint32_t>(info + 4);
            for (size_t k = 0; k < n; ++k)
                if (vids[k] == vid) {
                    const uintptr_t proxy = rd(rb + kRbProxy);
                    if (proxy && rdv<int>(proxy + kProxyMask) != kMask && change(rb, hold)) ++done;
                    break;
                }
        }
        return done;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
bool let_through(const Host& h, const std::vector<uint32_t>& vids, bool hold) {
    if (!g_ok || vids.empty()) return false;
    const int n = walk(h.app + kAppScene, vids.data(), vids.size(), hold);
    if (n < 0) swlog("swap: the old vehicle's bodies can't be changed: it goes at once");
    else swlog("swap: the old vehicle stays until everyone has the new one (%zu vehicle(s), %d bodies%s)", vids.size(), n, hold ? ", held" : "");
    return n > 0;
}

struct Old {
    std::vector<uint32_t> vids; // a vehicle that was opened, its group ...
    uint32_t gid = 0;
    std::unique_ptr<Session> s; // ... or a build that was released: its copies
    uint32_t fresh = 0;         // the group that takes its place
    uint32_t session = 0;       // the build that vehicle became
    ULONGLONG since = 0, live_at = 0;
    bool loading = false;       // `fresh` was seen loading
    int margin = 0;
};
std::vector<Old> g_old;

void open(uint32_t gid, const std::vector<uint32_t>& vids, const Session& s) {
    Old o;
    o.vids = vids, o.gid = gid, o.fresh = s.big.gid, o.session = s.id, o.since = GetTickCount64();
    g_old.push_back(std::move(o));
}
// A group that is on its way out.
bool is(uint32_t gid) {
    for (const Old& o : g_old) {
        if (gid && o.gid == gid) return true;
        if (!o.s) continue;
        const std::vector<uint32_t> g = all_groups(*o.s);
        if (std::find(g.begin(), g.end(), gid) != g.end()) return true;
    }
    return false;
}
// The opened vehicle a build still waits to lose (0: none).
uint32_t of(uint32_t session) {
    for (const Old& o : g_old)
        if (o.gid && o.session == session) return o.gid;
    return 0;
}
void add_groups(std::vector<uint32_t>& to) {
    for (const Old& o : g_old) {
        if (o.gid) to.push_back(o.gid);
        if (!o.s) continue;
        const std::vector<uint32_t> g = all_groups(*o.s);
        to.insert(to.end(), g.begin(), g.end());
    }
}
// End: the build's copies wait for the released vehicle `fresh`. False: they have to go now.
bool release(const Host& h, Session& s, uint32_t fresh) {
    const uintptr_t scene = h.app + kAppScene;
    for (Old& o : g_old) // it was opened a moment ago, and what it was is still there
        if (o.gid && o.session == s.id) o.fresh = fresh, o.session = 0, o.since = GetTickCount64(), o.live_at = 0, o.margin = 0, o.loading = false;
    std::vector<uint32_t> vids, others;
    for (uint32_t g : all_groups(s)) {
        if (group_load(scene, g) != Load::live) others.push_back(g); // its bodies would come later, without the filter
        else for_group_vehicles(scene, g, [&](uintptr_t rec) { if (!rdv<uint8_t>(rec)) vids.push_back(rdv<uint32_t>(rec + kRecId)); });
    }
    if (!let_through(h, vids, false)) return false;
    for (uint32_t g : others) despawn_copy(scene, s, g); // (an edit's, just before End: what it replaces is still there)
    return true;
}
void keep(std::unique_ptr<Session> s, uint32_t fresh) {
    Old o;
    o.s = std::move(s), o.fresh = fresh, o.since = GetTickCount64();
    g_old.push_back(std::move(o));
}
void remove(const Host& h, Old& o) {
    const uintptr_t scene = h.app + kAppScene;
    if (o.s) {
        despawn_copies(scene, *o.s);
        sweep_mod_files(scene, *o.s);
        return;
    }
    std::vector<uint32_t> there;
    for (uint32_t v : o.vids) {
        const uintptr_t rec = find_vehicle(scene, v);
        if (!rec || rdv<uint8_t>(rec) || rdv<uint32_t>(rec + kRecGroup) != o.gid) continue; // cleaned up meanwhile
        const uintptr_t e = find_entry(scene, v);
        if (e && !rdv<uint8_t>(e) && rdv<uint32_t>(e + 0x10) == 5) there.push_back(v);
        else removals::remove(h.app, v); // everyone went away: it is only a record now, and would come back
    }
    if (!there.empty() && !despawn_foreign(h, there.data(), int(there.size()))) swlog("swap: removing the old vehicle (group %u) faulted", o.gid);
}
// The released vehicle didn't load. (One that something removed while it was loading still has its entry.)
bool failed(uintptr_t scene, const Old& o) {
    if (o.live_at || !o.loading) return false;
    bool taken = false;
    for_group_vehicles(scene, o.fresh, [&](uintptr_t rec) { taken = taken || (rdv<uint8_t>(rec) && rd(rec + kRecLoaded)); });
    return !taken;
}
// Every host tick, after the sessions.
void tick(const Host& h) {
    const uintptr_t scene = h.app + kAppScene;
    const ULONGLONG now = GetTickCount64();
    for (size_t i = 0; i < g_old.size();) {
        Old& o = g_old[i];
        const Load l = group_load(scene, o.fresh);
        if (l == Load::live && !o.live_at) o.live_at = now;
        o.loading = o.loading || l == Load::loading;
        const bool gone = l == Load::gone;
        const bool ready = o.live_at && ready_for_players(h, o.fresh);
        const bool slow = (o.live_at && now - o.live_at > kSwapPeerMs) || now - o.since > kSwapMaxMs;
        if (!gone && !slow && !(ready && ++o.margin > 2)) {
            ++i;
            continue;
        }
        Old was = std::move(o);
        g_old.erase(g_old.begin() + ptrdiff_t(i));
        if (gone && was.s && failed(scene, was) && was.s->big.gid && group_load(scene, was.s->big.gid) != Load::gone) {
            // The build is still there, so it stays one (nobody works on it; Insert does).
            swlog("swap: group %u, released, failed to load: its build stays", was.fresh);
            std::unique_ptr<Session> s = std::move(was.s);
            s->id = g_next_session++;
            s->builders.clear();
            s->redo = s->dirty = true;
            if (!s->release_static) note_dynamic_copy(s->m.anchor + 12, true);
            g_sessions.push_back(std::move(s));
            continue;
        }
        swlog("swap: group %u %s after %llu ms: the old one goes", was.fresh, gone ? "gone" : slow ? "not ready everywhere" : "there for everyone", now - was.since);
        remove(h, was);
    }
}
// The mod turns itself off: what is held can't stay that way.
void remove_all(const Host& h) {
    std::vector<Old> all = std::move(g_old);
    g_old.clear();
    for (Old& o : all) remove(h, o);
}
bool safe_remove_all(uintptr_t app) {
    __try {
        remove_all(Host{app, nullptr, nullptr});
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct Code { uint32_t client, server; uint8_t len; uint8_t b[24]; };
const Code kCode[] = {
    {0x185430, 0xe07a0, 7, {0x8b, 0x47, 0x08, 0x85, 0xc0, 0x75, 0x1c}}, // the wait, past where another mod's hook of it goes
    {0x3a241d, 0x2a43cd, 11, {0x41, 0xc7, 0x86, 0xc8, 0x02, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00}}, // a rotor's info
    {0x7a6203, 0x614719, 16, {0x80, 0xbb, 0xa0, 0x6a, 0x00, 0x00, 0x00, 0x74, 0x0c, 0x48, 0x8d, 0x8b, 0xd8, 0x68, 0x00, 0x00}}, // when and on what the game waits
    {0xe26e4, 0x7c1789, 7, {0x49, 0x89, 0x86, 0x80, 0x01, 0x00, 0x00}}, // proxy
    {0xd7090, 0x7ea480, 16, {0x8b, 0x42, 0x08, 0x41, 0x85, 0x40, 0x0c, 0x74, 0x0c, 0x8b, 0x42, 0x0c, 0x41, 0x85, 0x40, 0x08}}, // group and mask
    {0x13c896, 0x8a104f, 24, {0x48, 0x63, 0x8b, 0xc4, 0x01, 0x00, 0x00, 0x48, 0x8b, 0x83, 0xd0, 0x01, 0x00, 0x00, 0x48, 0x89, 0x3c, 0xc8, 0xff, 0x83, 0xc4, 0x01, 0x00, 0x00}}, // the world's bodies
    {0x50e818, 0x40e6a6, 21, {0x49, 0x8d, 0x8e, 0x08, 0x02, 0x00, 0x00, 0x49, 0x8b, 0x86, 0xc0, 0x06, 0x00, 0x00, 0x48, 0x89, 0x88, 0xc0, 0x00, 0x00, 0x00}}, // a body's info
    {0x52198b, 0x42187b, 23, {0xc7, 0x83, 0x08, 0x02, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x41, 0x8b, 0x86, 0x78, 0x01, 0x00, 0x00, 0x89, 0x83, 0x0c, 0x02, 0x00, 0x00}}, // what is in it
    {0x1a89e0, 0x1023c0, 4, {0x48, 0x8b, 0x4f, 0x20}}, // the world
    {0x13c3ba, 0x8a677a, 10, {0xf7, 0x81, 0xa0, 0x01, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00}}, // driven bodies
    {0x13e0ed, 0x8a4c8a, 5, {0x83, 0xf8, 0x05, 0x0f, 0x84}}, // state 5 isn't moved
    {0x1a8d65, 0x10273d, 7, {0x48, 0x81, 0xc2, 0x70, 0x02, 0x00, 0x00}}, // a driven body's target
};
void setup(bool base_ok) { // after g_dedicated and g_addr are set; base_ok: the checks it shares with the overlap test and the edits
    const uintptr_t base = game_base();
    g_ok = base_ok;
    for (const Code& c : kCode) {
        const uint32_t rva = g_dedicated ? c.server : c.client;
        if (memcmp(reinterpret_cast<const void*>(base + rva), c.b, c.len) != 0) {
            swlog("swap without a gap: the code at %x differs", rva);
            g_ok = false;
        }
    }
    g_wait = reinterpret_cast<WaitFn>(base + (g_dedicated ? 0xe0750 : 0x1853e0));
    swlog("swap without a gap when opening and releasing: %s", g_ok ? "on" : "off");
}
} // namespace leaving
