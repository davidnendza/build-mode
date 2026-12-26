// ---- money: the game's career and classic modes ----
// Included by build_mode.cpp before the host side. In a save without infinite money every part placed costs its price
// and every part taken out pays it back, as if the whole vehicle were returned to a workbench and spawned again after
// each edit. The build's own copies cost nothing; the released vehicle's ammo is bought by the game as it loads.
// Static RE 2026-12-22: one balance shared by
// all players, int32 at scene + spawn argument + 0x120, research points after it; settings +8 infinite money (creative),
// +0x31 everything unlocked (off in classic). The host decides everything here; players see their own game's copy of the
// balance, which the host's game sends them (event 0x62). Same layout in both programs, byte checks in money_checks.h.
#include "money_checks.h"

using SettingsFn = uint8_t*(__fastcall*)();
void refresh_catalog(uintptr_t app);

namespace money {
constexpr uintptr_t kBalance = 0x120, kResearch = 0x124; // from scene + g_addr.scene_spawn_arg
constexpr uintptr_t kSetInfinite = 0x08;
constexpr uintptr_t kDefPrice = 0x2b4, kDefFlags = 0x2b8;
constexpr uint64_t kFree = 0x80 | 0x800 | 0x20000000; // a moving half, one the game never charges for, a retired part
constexpr uintptr_t kRecFirstLoad = 0xd4, kRecEditable = 0xd6;
constexpr uintptr_t kPeerPacket = 0x218, kPeerLocal = 0x198, kNetPeers = 0x1c0;
bool g_ok = false;      // the code matches: money can be read and changed
bool g_hooked = false;  // in_tick runs
bool g_sync_ok = false; // the balance can be sent to the other players from inside the host tick
std::atomic<int> g_cost[parts::kAll];       // each part's price; -1 not known
std::unordered_map<std::string, const uint8_t*> g_def_at; // ... and where the game keeps it (as g_part_def)
std::unordered_map<std::string, int> g_def_cost;  // every definition's price, by name (parts the table doesn't have)

bool checks_ok(const char* group) {
    const uintptr_t base = game_base();
    bool ok = true;
    for (const PairCheck& c : kPairChecks)
        if (!strcmp(c.group, group) && memcmp(reinterpret_cast<const void*>(base + c.rva[g_dedicated]), c.b[g_dedicated], c.len) != 0) {
            swlog("%s: %s: the code at %x differs", c.group, c.what, c.rva[g_dedicated]);
            ok = false;
        }
    return ok;
}
void clear_costs() {
    for (auto& c : g_cost) c.store(-1);
    g_def_cost.clear(), g_def_at.clear();
}
int cost_from_def(const uint8_t* d) {
    if (*reinterpret_cast<const uint64_t*>(d + kDefFlags) & kFree) return 0;
    const int v = *reinterpret_cast<const int*>(d + kDefPrice);
    return v < 0 || v > 100000000 ? -1 : v;
}
void note_def(const char* name, uint32_t len, const uint8_t* d) { // (first one of a name counts, as in refresh_catalog)
    g_def_cost.emplace(std::string(name, len), std::max(0, cost_from_def(d)));
    g_def_at.emplace(std::string(name, len), d);
}

volatile LONG* balance_at(uintptr_t app) {
    return reinterpret_cast<volatile LONG*>(app + kAppScene + g_addr.scene_spawn_arg + kBalance);
}
// This save's money, read live. charge: parts cost money here (not creative). Safe in either role.
struct Purse { bool charge = false; int64_t money = 0; };
bool read_purse(uintptr_t app, Purse& p) {
    __try {
        const uint8_t* s = reinterpret_cast<SettingsFn>(game_base() + g_addr.settings_fn)();
        p.charge = s && !s[kSetInfinite];
        p.money = g_ok ? *balance_at(app) : 0;
        return s != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        p.charge = true, p.money = 0;
        return false;
    }
}
bool charging(uintptr_t app) {
    Purse p;
    return !read_purse(app, p) || p.charge;
}
bool g_dirty = false; // the balance changed: send it (in_tick)
// Host only, game thread: adds `delta` to the balance; false, and nothing changed, when it doesn't cover it. The game's
// load worker buys ammo with the same number, so the change is one atomic step. Never below 0: the game divides by it.
bool change(uintptr_t app, int64_t delta) {
    if (!g_ok || delta == 0) return g_ok;
    __try {
        volatile LONG* m = balance_at(app);
        for (;;) {
            const LONG now = *m;
            int64_t next = int64_t(now) + delta;
            if (delta < 0 && next < 0) return false;
            if (next > INT32_MAX) next = INT32_MAX;
            if (InterlockedCompareExchange(m, LONG(next), now) == now) break;
        }
        g_dirty = true;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// A price already checked against the balance: taken in full, or what there is should the game have spent some since.
void charge(uintptr_t app, int64_t cost) {
    while (cost > 0 && !change(app, -cost)) {
        Purse p;
        if (!read_purse(app, p) || p.money <= 0) return;
        swlog("money: %lld due, %lld left", static_cast<long long>(cost), static_cast<long long>(p.money));
        cost = std::min(cost - 1, p.money);
    }
    if (cost < 0) change(app, -cost);
}

int part_cost(const parts::PartDef* d) {
    if (chips::is_chip(d)) {
        const auto it = g_def_cost.find("microprocessor");
        return it == g_def_cost.end() ? -1 : it->second;
    }
    return known(d) ? g_cost[parts::index_of(d)].load() : -1;
}
// What a part of a build is worth (0 when nothing is known about it).
int64_t comp_cost(const Comp& c) {
    if (in_table(c.def)) return std::max(0, part_cost(c.def));
    if (known(c.def))
        if (const int v = part_cost(c.def); v >= 0) return v;
    if (!c.raw && !known(c.def)) return 0;
    std::string_view d = known(c.def) ? c.def->stem : "";
    if (d.empty() && !xattr(first_tag(*c.raw), "d", d)) return std::max(0, part_cost(parts::find("01_block"))); // (a plain block, stretched)
    const auto it = g_def_cost.find(std::string(d));
    return it == g_def_cost.end() ? 0 : it->second;
}
int64_t cost_of(const std::vector<Comp>& v) {
    int64_t n = 0;
    for (const Comp& c : v) n += comp_cost(c);
    return n;
}
// Before a request that costs or pays: false when this save uses money and it can't be handled (no price is known, or
// the game's code differs). Building stays off then, or vehicles would be free here and still pay when returned.
bool usable(uintptr_t app, const Purse& p) {
    if (!p.charge) return true;
    if (!g_ok) return false;
    g_catalog_next = 0; // now, not once a second: a vehicle just loaded can have brought a mod's part with it
    refresh_catalog(app);
    return !g_def_cost.empty();
}
std::string amount(int64_t v) { // 1234567 -> $1,234,567
    std::string d = std::to_string(v < 0 ? -v : v);
    for (int i = int(d.size()) - 3; i > 0; i -= 3) d.insert(size_t(i), ",");
    return (v < 0 ? "-$" : "$") + d;
}
// For the end of an answer: " (-$12)", " (+$12)", or nothing.
std::string change_text(const Purse& p, int64_t delta) {
    if (!p.charge || !delta) return {};
    return (delta < 0 ? " (-" : " (+") + amount(delta < 0 ? -delta : delta) + ")";
}

// ---- a vehicle in the world: what returning it pays (the game's refund 0x7e6b90 / server 0x652220 does the same) ----
using RefundFn = void(__fastcall*)(void** scene_slot, void* vehicle, void* box);
using AmmoPriceFn = int(__fastcall*)(int calibre, int type);
RefundFn g_refund = nullptr;
AmmoPriceFn g_ammo_price = nullptr;
int64_t ammo_value(uintptr_t w) { // w: a component's inventory (its virtual +0x130)
    const auto n = [w](uintptr_t off) { const int v = rdv<int>(w + off); return v < 0 || v > 1000000 ? 0 : v; };
    const uintptr_t d = rd(w + 0x58);
    const uint32_t kind = d ? rdv<uint32_t>(d + 0x2938) : 0;
    int64_t sum = 0;
    if (kind == 5) {
        for (int t = 0; t < 5; ++t)
            if (const int c = n(0x4f4 + uintptr_t(t) * 4)) sum += int64_t(c) * g_ammo_price(rdv<int>(w + 0x328), t);
    } else if (kind == 2 || kind == 3) {
        if (const int c = n(0x3f0)) sum += int64_t(c) * g_ammo_price(rdv<int>(w + 0x3e8), rdv<int>(w + 0x3ec));
    } else if (kind == 6) {
        sum += int64_t(n(0x3f0)) * 50;
    }
    return sum;
}
// The parts still on these vehicles, and the ammo in them. False: couldn't be read.
bool live_value(uintptr_t scene, const uint32_t* vids, int nvid, int64_t& parts_sum, int64_t& ammo) {
    parts_sum = ammo = 0;
    __try {
        for (int i = 0; i < nvid; ++i) {
            const uintptr_t e = find_entry(scene, vids[i]);
            const uintptr_t v = e ? rd(e + 8) : 0;
            if (!v) return false;
            const uint32_t bodies = reinterpret_cast<const Ring*>(v)->count;
            for (uint32_t b = 0; b < bodies; ++b) {
                const uintptr_t body = ring_at(v, b);
                if (!body) continue;
                for (uint32_t k = 0, n = reinterpret_cast<const Ring*>(body + 0x398)->count; k < n; ++k) {
                    const uintptr_t c = ring_at(body + 0x398, k);
                    const uintptr_t d = c ? rd(c + 0x58) : 0; // a mirrored variant: +0 is the plain definition
                    if (!d || (rdv<uint64_t>(d + kDefFlags) & (kFree & ~0x80ull))) continue;
                    parts_sum += std::max(0, rdv<int>(rd(d) + kDefPrice));
                }
                for (uint32_t k = 0, n = reinterpret_cast<const Ring*>(body + 0x3b0)->count; k < n; ++k) {
                    const uintptr_t c = ring_at(body + 0x3b0, k);
                    if (!c) continue;
                    const uintptr_t w = (*reinterpret_cast<uintptr_t(__fastcall**)(uintptr_t)>(rd(c) + 0x130))(c);
                    if (w) ammo += ammo_value(w);
                }
            }
        }
        return parts_sum >= 0 && ammo >= 0 && parts_sum < INT32_MAX && ammo < INT32_MAX;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// Stands in for the workbench's box in the game's refund, which only reads the map tile at +0x108 from it: the base
// whose stock gets the fuel back.
struct RefundBox { uint8_t b[0x140]; };
RefundBox refund_box(const double bench_pos[3]) {
    RefundBox r{};
    const int t[2] = {int(std::floor(bench_pos[0] * 0.001 + 0.5)), int(std::floor(bench_pos[2] * 0.001 + 0.5))};
    memcpy(r.b + 0x108, t, sizeof t);
    return r;
}

// A build's static copies: not loaded as new (the game would buy their ammo again with every copy, and fill their
// tanks) and not editable (a workbench for static vehicles would take one, and pay for it, while the build goes on).
// Between the spawn call and the next tick, when the game reads these. Inserting on a leftover copy still works
// (group_gates).
void mark_copy(uintptr_t app, uint32_t gid) {
    if (!g_ok || !charging(app)) return;
    __try {
        for_group_vehicles(app + kAppScene, gid, [](uintptr_t rec) {
            *reinterpret_cast<uint8_t*>(rec + kRecFirstLoad) = 0;
            *reinterpret_cast<uint8_t*>(rec + kRecEditable) = 0;
        });
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        swlog("money: marking group %u faulted", gid);
    }
}

// ---- telling the other players ----
// A player's packet for the tick only exists inside the host tick, so the balance is sent from there: a function the tick
// calls once, after the packets were made (client 0x5b9710 at 0x8ce2a7, server 0x4b77c0 at 0x702c9e).
using SendFn = void(__fastcall*)(void* queue, int money, int research);
using InTickFn = void*(__fastcall*)(void*, void*, void*, void*);
SendFn g_send = nullptr;
InTickFn g_in_tick = nullptr;
uintptr_t g_tick_app = 0, g_tick_net = 0; // the host tick going on (0 outside it)
} // namespace money
namespace events { void deliver(uintptr_t net); }
namespace removals { void deliver(uintptr_t app); }
namespace money {
bool send_balance(uintptr_t app, uintptr_t net) {
    __try {
        const uintptr_t w = app + kAppScene + g_addr.scene_spawn_arg;
        const int m = rdv<int>(w + kBalance), r = rdv<int>(w + kResearch);
        for (uint32_t i = 0, n = reinterpret_cast<const Ring*>(net + kNetPeers)->count; i < n; ++i) {
            const uintptr_t p = ring_at(net + kNetPeers, i);
            if (!p || rdv<uint8_t>(p + kPeerLocal)) continue;
            if (const uintptr_t pkt = rd(p + kPeerPacket)) g_send(reinterpret_cast<void*>(pkt + 0x18), m, r);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void* __fastcall in_tick(void* a, void* b, void* c, void* d) {
    void* const r = g_in_tick(a, b, c, d);
    if (g_tick_net) events::deliver(g_tick_net);
    if (g_tick_app) removals::deliver(g_tick_app);
    if (g_dirty && g_ready && g_sync_ok && g_tick_app && g_tick_net) {
        g_dirty = false;
        if (!send_balance(g_tick_app, g_tick_net)) {
            g_sync_ok = false;
            swlog("money: sending the balance faulted: players see it when the next vehicle loads");
        }
    }
    return r;
}
struct TickScope { // around the game's host tick
    TickScope(void* app, void* net) { g_tick_app = uintptr_t(app), g_tick_net = uintptr_t(net); }
    ~TickScope() { g_tick_app = g_tick_net = 0; }
};
void setup() { // after g_dedicated and g_addr are set
    clear_costs();
    const uintptr_t base = game_base();
    g_ok = checks_ok("money");
    g_sync_ok = g_ok && checks_ok("sync");
    g_refund = reinterpret_cast<RefundFn>(base + (g_dedicated ? 0x652220 : 0x7e6b90));
    g_ammo_price = reinterpret_cast<AmmoPriceFn>(base + (g_dedicated ? 0x392950 : 0x491680));
    g_send = reinterpret_cast<SendFn>(base + (g_dedicated ? 0x1af100 : 0x28eeb0));
    swlog("money: %s, telling other players %s", g_ok ? "on" : "off (no building in saves without infinite money)", g_sync_ok ? "on" : "off");
}
void install() {
    g_hooked = g_sync_ok;
    if (g_sync_ok && !hook_address(game_base() + (g_dedicated ? 0x4b77c0 : 0x5b9710), reinterpret_cast<void*>(&in_tick), reinterpret_cast<void**>(&g_in_tick))) {
        g_sync_ok = false;
        g_hooked = false;
        swlog("money: couldn't hook the tick: players see the balance when the next vehicle loads");
    }
}
} // namespace money
int part_price(int part) { return parts::valid(part) ? money::g_cost[part].load() : -1; }
