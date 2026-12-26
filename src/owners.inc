// ---- whose vehicle it is ----
// Included by build_mode.cpp before pull_vehicle. The game keeps no owner of a vehicle, so the host notes who spawned each
// one: a workbench's spawn request names the player, a released build keeps its session's owner. Opening someone's vehicle
// and releasing it again doesn't change whose it is. Not kept over a restart: vehicles that were in the world when it was
// loaded have no known owner. Static RE 2026-12-23.
uint64_t owner_id(uint16_t who); // coop.inc: a builder as an owner
namespace owners {
constexpr uint64_t kHost = 1; // the host's own player; everyone else: their SteamID
std::unordered_map<uint32_t, uint64_t> g_of; // group -> owner, for the loaded world
uint64_t of(uint32_t gid) {
    const auto it = g_of.find(gid);
    return it == g_of.end() ? 0 : it->second;
}
void note(uint32_t gid, uint64_t owner) {
    if (gid && owner) g_of[gid] = owner;
    else g_of.erase(gid);
}

// The workbench's spawn request on the host: request +0x100 is the player's peer id. The group it makes gets the next
// number of the counter at scene+0x14 (ctx[0] = scene).
using SpawnReqFn = void(__fastcall*)(void* ctx, void* b, void* c, void* net, void* req);
SpawnReqFn g_spawn_req = nullptr;
struct Seen { uint32_t gid = 0; uint16_t peer = 0; uint64_t steam = 0; bool ok = false; };
Seen before(void* ctx, void* net, void* req) {
    Seen s;
    __try {
        s.gid = rdv<uint32_t>(rd(uintptr_t(ctx)) + 0x14);
        s.peer = rdv<uint16_t>(uintptr_t(req) + 0x100);
        const uintptr_t ring = uintptr_t(net) + 0x190; // the peers, as in coop::game_peer
        const auto* r = reinterpret_cast<const Ring*>(ring);
        if (r->data && r->count <= 256 && r->count <= r->cap)
            for (uint32_t i = 0; i < r->count; ++i)
                if (const uintptr_t p = ring_at(ring, i); p && rdv<uint16_t>(p + 0x178) == s.peer) s.steam = rdv<uint64_t>(p + 0x250);
        s.ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { s.ok = false; }
    return s;
}
uint32_t last_group(void* ctx) {
    __try { return rdv<uint32_t>(rd(uintptr_t(ctx)) + 0x14); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
void __fastcall spawn_req(void* ctx, void* b, void* c, void* net, void* req) {
    const Seen s = before(ctx, net, req); // (the request may be freed by the call)
    g_spawn_req(ctx, b, c, net, req);
    if (!s.ok) return;
    if (last_group(ctx) <= s.gid) return; // refused
    const uint32_t now = s.gid + 1; // the first group made in there (an addon may spawn more when it hears of this one)
    const uint64_t who = !s.peer && !g_dedicated ? kHost : s.steam;
    note(now, who);
    swlog("owners: group %u was spawned by peer %u%s", now, s.peer, who ? "" : " (no SteamID: owner unknown)");
}

struct OwnerCheck { uintptr_t rva[2]; uint8_t len; uint8_t b[2][40]; }; // client, server
const OwnerCheck kChecks[] = {
    {{0x7e8090, 0x653720}, 29, // the request handler
     {{0x48, 0x8b, 0xc4, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0xa8, 0x18, 0xff, 0xff, 0xff, 0x48, 0x81, 0xec, 0xa8, 0x01, 0x00, 0x00},
      {0x48, 0x8b, 0xc4, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0xa8, 0x18, 0xff, 0xff, 0xff, 0x48, 0x81, 0xec, 0xa8, 0x01, 0x00, 0x00}}},
    {{0x7e80d8, 0x653768}, 39, // its arguments, the peer id at +0x100
     {{0x4d, 0x8b, 0xe9, 0x4c, 0x89, 0x4c, 0x24, 0x68, 0x4c, 0x89, 0x45, 0x90, 0x48, 0x89, 0x54, 0x24, 0x60, 0x4c, 0x8b, 0xf9, 0x4c, 0x8b, 0xb5, 0x10, 0x01, 0x00, 0x00, 0x4c, 0x89, 0x75, 0x88, 0x45, 0x0f, 0xb7, 0x96, 0x00, 0x01, 0x00, 0x00},
      {0x4d, 0x8b, 0xe9, 0x4c, 0x89, 0x4c, 0x24, 0x68, 0x4c, 0x89, 0x45, 0x90, 0x48, 0x89, 0x54, 0x24, 0x60, 0x4c, 0x8b, 0xf9, 0x4c, 0x8b, 0xb5, 0x10, 0x01, 0x00, 0x00, 0x4c, 0x89, 0x75, 0x88, 0x45, 0x0f, 0xb7, 0x96, 0x00, 0x01, 0x00, 0x00}}},
    {{0x7e86ab, 0x653d3b}, 16, // the new group: scene + 0x10
     {{0x49, 0x8b, 0x0f, 0x48, 0x83, 0xc1, 0x10, 0x48, 0x8d, 0x55, 0xc0, 0xe8, 0xd5, 0x0d, 0xdd, 0xff},
      {0x49, 0x8b, 0x0f, 0x48, 0x83, 0xc1, 0x10, 0x48, 0x8d, 0x55, 0xc0, 0xe8, 0xf5, 0x37, 0xe6, 0xff}}},
    {{0x5b94d7, 0x4b7587}, 12, // ... its number: ++[that + 4]
     {{0xff, 0x45, 0x04, 0x8b, 0x4d, 0x04, 0x89, 0x88, 0xc4, 0x00, 0x00, 0x00},
      {0xff, 0x45, 0x04, 0x8b, 0x4d, 0x04, 0x89, 0x88, 0xc4, 0x00, 0x00, 0x00}}},
};
// Without it only builds started or loaded in build mode have a known owner: the others can be saved by the host's own player only.
void install() {
    const int k = g_dedicated ? 1 : 0;
    bool ok = true;
    for (const OwnerCheck& c : kChecks) ok = ok && !memcmp(reinterpret_cast<const void*>(game_base() + c.rva[k]), c.b[k], c.len);
    ok = ok && hook_address(game_base() + kChecks[0].rva[k], reinterpret_cast<void*>(&spawn_req), reinterpret_cast<void**>(&g_spawn_req));
    swlog("owners: who spawns a vehicle at a workbench is %s", ok ? "noted" : "NOT known (game code differs, or no hook)");
}
} // namespace owners
