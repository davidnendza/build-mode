// Taking vehicles out of the world. The game removes a vehicle whose record's first byte is set, in the next host tick
// (server 0x7031ac, client 0x8ce84b): it lets everyone aboard go, unties ropes, lets joined vehicles go and frees the
// rest. One still loading goes once it has loaded. Its own "clean up all" does nothing but tell the addons and set that byte.
// Addons are told (onVehicleDespawn) inside the tick: their server.* calls write into the players' packets, which only
// exist there; some of them fault without. The byte is set at once and the addons hear of it at money.inc's hook in the
// next tick, before the game removes the record. Included by build_mode.cpp before despawn_foreign.
namespace removals {
struct Told { uintptr_t app; uint32_t vid; };
std::vector<Told> g_told;
struct Watch { uint32_t gid; ULONGLONG since; };
std::vector<Watch> g_watch; // forced ones, until they are gone (for the log)
bool tell(uintptr_t app, uint32_t vid) {
    __try {
        const uint16_t peer = 0xffff; // as a script despawn
        g_despawn_cb(reinterpret_cast<void*>(app + kAppScene + kSceneLua), &vid, &peer);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void deliver(uintptr_t app) { // inside the tick
    if (g_told.empty()) return;
    const std::vector<Told> v = std::move(g_told);
    g_told.clear();
    for (const Told& t : v)
        if (t.app == app && !tell(app, t.vid)) swlog("vehicle %u: an addon's onVehicleDespawn faulted", t.vid);
}
// Marks a vehicle's record; false: there is none, or it is on its way out already.
bool mark(uintptr_t scene, uint32_t vid) {
    __try {
        const uintptr_t rec = find_vehicle(scene, vid);
        if (!rec || rdv<uint8_t>(rec)) return false;
        *reinterpret_cast<uint8_t*>(rec) = 1;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void remove(uintptr_t app, uint32_t vid) {
    if (!money::g_hooked) tell(app, vid); // no way into the tick: at once
    if (mark(app + kAppScene, vid) && money::g_hooked) g_told.push_back({app, vid});
}
std::vector<uint32_t> vids_of(uintptr_t scene, uint32_t gid) {
    std::vector<uint32_t> v;
    for_group_vehicles(scene, gid, [&](uintptr_t rec) { v.push_back(rdv<uint32_t>(rec + kRecId)); });
    return v;
}
void watch(uintptr_t scene) {
    for (size_t i = 0; i < g_watch.size();) {
        const Watch& w = g_watch[i];
        const bool gone = !find_group(scene, w.gid);
        if (!gone && GetTickCount64() - w.since < 60000) { ++i; continue; }
        if (gone) swlog("forced removal: group %u is gone after %llu ms", w.gid, GetTickCount64() - w.since);
        else for_group_vehicles(scene, w.gid, [&](uintptr_t rec) {
            const uintptr_t e = rd(rec + kRecLoaded);
            swlog("forced removal: vehicle %u of group %u is still there after a minute (entry state %u)", rdv<uint32_t>(rec + kRecId), w.gid, e ? rdv<uint32_t>(e + 0x10) : 0);
        });
        g_watch.erase(g_watch.begin() + ptrdiff_t(i));
    }
}
void clear() { g_told.clear(), g_watch.clear(); }
} // namespace removals
