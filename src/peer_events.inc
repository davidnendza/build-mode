// What the game's spawn tells the other players. A vehicle whose ropes, hoses or cables are already tied makes the spawn
// (client 0x5b6da0, server 0x4b4e10: events 0xb8, 0xbb, 0xbf) put an event for each into every remote player's packet, at
// [peer+0x218]+0x18. Those packets only exist inside the host tick, and Build Mode spawns after it: the first such vehicle
// on a server ended in a fault (2026-12-24, a helicopter with 88 ropes). So each player gets a stand-in packet while the
// spawn runs, and what the game put into it goes into the real one inside the next tick. Included by build_mode.cpp after
// money.inc, whose hook in the tick calls deliver().
namespace events {
struct StandIn { uint8_t before[0x18]; Ring queue; uint8_t after[0x400]; };
constexpr uintptr_t kPeerIdAt = 0x178, kPeerStateAt = 0x228; // state 2: in the world
constexpr size_t kMaxPeers = 64, kMaxWaiting = 20000;
StandIn g_stand[kMaxPeers];       // static: a fault inside the spawn may leave a player pointing here until the next tick
uintptr_t g_of[kMaxPeers];        // ... whose it is
size_t g_n = 0;
struct Event { uintptr_t net, peer; uint16_t id; void* e; };
std::vector<Event> g_waiting;     // the game's own objects: its packet frees them
using GrowFn = void(__fastcall*)(Ring*, uint32_t);
GrowFn g_grow = nullptr;
void setup() { // after g_dedicated is set
    static const uint8_t code[19] = {0x40, 0x56, 0x57, 0x48, 0x83, 0xec, 0x28, 0x48, 0x8b, 0xf9, 0x8b, 0xf2, 0x3b, 0x51, 0x08, 0x0f, 0x84, 0xe9, 0x00};
    const uintptr_t at = game_base() + (g_dedicated ? 0x74e6c0 : 0x9458c0);
    if (memcmp(reinterpret_cast<const void*>(at), code, sizeof code) == 0) g_grow = reinterpret_cast<GrowFn>(at);
    else swlog("rope events: the game's code differs: other players don't see the ropes of a vehicle that comes with some");
}

void give_back() { // no player keeps a stand-in
    __try {
        for (size_t i = 0; i < g_n; ++i)
            if (rd(g_of[i] + money::kPeerPacket) == reinterpret_cast<uintptr_t>(&g_stand[i])) *reinterpret_cast<uintptr_t*>(g_of[i] + money::kPeerPacket) = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    g_n = 0;
}
// Before the spawn. False: there are more players than stand-ins (nothing changed; don't spawn).
bool begin(uintptr_t net) {
    g_n = 0;
    if (!net) return true;
    const auto* r = reinterpret_cast<const Ring*>(net + money::kNetPeers);
    for (uint32_t i = 0; i < r->count; ++i) {
        const uintptr_t p = ring_at(net + money::kNetPeers, i);
        if (!p || rdv<uint8_t>(p + money::kPeerLocal) || rd(p + money::kPeerPacket)) continue; // (a real one: inside a tick)
        if (g_n == kMaxPeers) { give_back(); return false; }
        memset(&g_stand[g_n], 0, sizeof g_stand[g_n]);
        g_of[g_n] = p;
        *reinterpret_cast<uintptr_t*>(p + money::kPeerPacket) = reinterpret_cast<uintptr_t>(&g_stand[g_n]);
        ++g_n;
    }
    return true;
}
// After it: what the spawn said waits for the tick.
void end(uintptr_t net) {
    const size_t n = g_n;
    give_back();
    size_t got = 0;
    for (size_t i = 0; i < n; ++i) {
        Ring& q = g_stand[i].queue;
        // still joining: the world they are sent when they are in has these ropes
        const bool in = rdv<uint32_t>(g_of[i] + kPeerStateAt) == 2;
        for (uint32_t k = 0; in && g_grow && money::g_hooked && k < q.count && g_waiting.size() < kMaxWaiting; ++k, ++got)
            g_waiting.push_back({net, g_of[i], rdv<uint16_t>(g_of[i] + kPeerIdAt), q.data[(q.head + k) % q.cap]});
        if (q.cap) g_ring_free(&q);
        q = Ring{};
    }
    if (got) swlog("the spawn has %zu rope event(s) for %zu other player(s)", got, n);
}
bool push(uintptr_t packet, void* e) { // as the game does it
    __try {
        Ring* q = reinterpret_cast<Ring*>(packet + 0x18);
        if (q->count == q->cap) g_grow(q, std::max(q->cap * 2, 32u));
        ++q->count;
        q->data[(q->head + q->count - 1) % q->cap] = e;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
uintptr_t packet_of(const Event& w) { // 0: that player is gone
    __try {
        const auto* r = reinterpret_cast<const Ring*>(w.net + money::kNetPeers);
        for (uint32_t i = 0; i < r->count; ++i)
            if (ring_at(w.net + money::kNetPeers, i) == w.peer) return rdv<uint16_t>(w.peer + kPeerIdAt) == w.id ? rd(w.peer + money::kPeerPacket) : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return 0;
}
void deliver(uintptr_t net) { // inside the tick, after its packets were made
    if (g_waiting.empty()) return;
    const std::vector<Event> v = std::move(g_waiting);
    g_waiting.clear();
    for (const Event& w : v)
        if (w.net == net)
            if (const uintptr_t p = packet_of(w); p && !push(p, w.e)) { swlog("sending rope events faulted: other players may not see some ropes"); return; }
}
} // namespace events
