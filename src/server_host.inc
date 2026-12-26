// ---- dedicated server: hosts the builds of the players on it ----
// Included by build_mode.cpp before tick_detour. server64 has no player, screen or input of its own, so only the host
// half runs there: the sessions, their respawns and the network host (coop::host_tick). Every player on a server is a
// remote player to it. Addresses: static RE 2026-12-21, reads confirmed on a running server the same day (v0.13.1, log
// only); byte checks in server_table.h.
#include "server_table.h"

namespace srv {
constexpr uint32_t kServerBuild = 0x6b21adec;
constexpr uintptr_t kTick = 0x702510;
constexpr Addr kServerAddr = {
    0xce720, 0xce750, 0xce258, 0xbbb50, 0xbb7b8, // app event ring, ropes, ctx; scene spawn argument, definition manager
    0x205060,                                    // settings getter
    0x97b6b0, 0x994518,                          // character, electric component
    0x9740d0, 0x93be38, 0x93caa0, 0x93ded8, 0x99aa98, 0x93cf58, // physics: compound object, compound, box, body, 2 hulls
};
bool g_on = false; // setup passed
TickFn g_orig = nullptr;

// One tick of the host half (the same order as step()).
void server_step(uintptr_t app, void* a, void* net) {
    if (app != g_world_app) {
        if (g_world_app) forget_build("the world changed");
        g_world_app = app;
        swlog("role: dedicated server");
        mod_status("OK - players on this server can build together (who may: [coop] build = %s)%s%s%s%s", coop::build_rule_name(),
                   g_pull_ok ? "" : "; editing placed vehicles off (server code differs)",
                   g_map_ok ? "" : "; builds not on the map (server code differs)",
                   g_overlap_ok ? "" : "; no check for other vehicles in the way (server code differs)",
                   money::g_ok ? "" : "; no building where it costs money (server code differs)");
    }
    const Host host{app, a, net};
    refresh_catalog(app); // before the first WELCOME: it carries which parts are unlocked
    host_builds(host);
    coop::host_tick(host);
}
bool safe_server_step(uintptr_t app, void* a, void* net) {
    __try {
        server_step(app, a, net);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void __fastcall detour(void* app, void* a, void* b, void* net, void* s5, void* s6, void* s7, void* s8) {
    {
        const money::TickScope t(app, net);
        g_orig(app, a, b, net, s5, s6, s7, s8);
    }
    if (!g_ready || !app || !net) return;
    if (!safe_server_step(reinterpret_cast<uintptr_t>(app), a, net)) turn_off_after_fault();
}

// (Returns false when the mod stays off: true would let the SDK replace the status with "OK".)
bool setup() {
    if (game_build() != kServerBuild) {
        swlog("server build %08x, made for %08x: off", game_build(), kServerBuild);
        mod_status("Off: made for server build %08x only", kServerBuild);
        return false;
    }
    const uintptr_t base = game_base();
    auto group_ok = [base](const char* group) {
        bool ok = true;
        for (const ServerCheck& c : kServerChecks)
            if (!strcmp(c.group, group) && memcmp(reinterpret_cast<const void*>(base + c.rva), c.b, c.len) != 0) {
                swlog("server: %s: %s: the code at %x differs", c.group, c.what, c.rva);
                ok = false;
            }
        return ok;
    };
    auto class_ok = [base](size_t first, size_t last) {
        bool ok = true;
        for (size_t i = first; i <= last; ++i)
            if (native_find_vtable(kServerClasses[i].rtti) != base + kServerClasses[i].rva) {
                swlog("server: class %s isn't at %x", kServerClasses[i].label, kServerClasses[i].rva);
                ok = false;
            }
        return ok;
    };
    // Needed for any building: without one of these the mod stays off.
    const bool core = group_ok("core"), peers = group_ok("peers"), parts_ok = group_ok("parts"), ch = class_ok(0, 0);
    if (!core || !peers || !parts_ok || !ch) {
        mod_status("Off: the server code it needs looks different (see build_mode.log)");
        return false;
    }
    g_addr = kServerAddr;
    g_peer_ok = g_catalog_ok = true;
    g_pull_ok = group_ok("pull");
    g_map_ok = group_ok("map");
    g_overlap_ok = group_ok("overlap") && class_ok(2, 7);
    coop::g_ready_ok = group_ok("ready");
    g_fast_ok = group_ok("fast");
    leaving::setup(g_overlap_ok && coop::g_ready_ok);
    money::setup();
    events::setup();
    g_hull_ok = money::checks_ok("hull");
    g_vt_char = base + kServerAddr.vt_character;
    g_spawn = reinterpret_cast<SpawnFn>(base + 0x4b4e10);
    g_reserve = reinterpret_cast<ReserveFn>(base + 0xe0040);
    g_ring_free = reinterpret_cast<RingFreeFn>(base + 0x70fd20);
    g_free = reinterpret_cast<FreeFn>(base + 0x87e63c);
    g_group_path = reinterpret_cast<GroupPathFn>(base + 0x42b450);
    g_str_init = reinterpret_cast<StrInitFn>(base + 0xdec80);
    g_read_file = reinterpret_cast<ReadFileFn>(base + 0x17b2a0);
    g_ser_vehicle = reinterpret_cast<SerVehicleFn>(base + 0x42a700);
    g_occupied = reinterpret_cast<OccupiedFn>(base + 0x42acb0);
    g_body_clear = reinterpret_cast<BodyClearFn>(base + 0x40cf10);
    g_detach = reinterpret_cast<DetachFn>(base + 0x483140);
    g_despawn_cb = reinterpret_cast<DespawnCbFn>(base + 0x52ff40);
    g_release_chars = reinterpret_cast<ReleaseCharsFn>(base + 0x637fb0);
    // No part may be placed until the server's own list of parts was read (refresh_catalog).
    for (int i = 0; i < parts::kPartCount; ++i) g_part_vis[i].store(0), g_by_stem.emplace(parts::kParts[i].stem, i);
    load_host_settings();
    if (!coop::g_sdk_ok) {
        swlog("server: no SWML network: off");
        mod_status("Off: SWML's network isn't available on this server");
        return false;
    }
    g_ready = g_on = true;
    swlog("server: ready; editing placed vehicles %s, map %s, check for other vehicles %s", g_pull_ok ? "on" : "off",
          g_map_ok ? "on" : "off", g_overlap_ok ? "on" : "off");
    return true;
}
bool install() {
    if (!g_on) return true;
    if (hook_address(game_base() + kTick, reinterpret_cast<void*>(&detour), reinterpret_cast<void**>(&g_orig))) {
        money::install();
        owners::install();
        return true;
    }
    g_ready = false;
    swlog("server: couldn't hook the host tick");
    mod_status("Off: couldn't hook the server tick (see build_mode.log)");
    return false;
}
} // namespace srv
