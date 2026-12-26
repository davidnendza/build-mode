// ---- co-op: the host's sessions reach every player as replicas ----
// Included by build_mode.cpp after host_request (one translation unit: it uses the host side's types and helpers).
//
// Every player's side, the host's own player too, reads only replicas built from host messages. The host's own player
// gets them through a loopback: the same bytes, queued and delivered on the next tick, so single player runs the whole
// protocol (handshake, snapshots, deltas, asynchronous replies) and can be tested alone. Remote players get them over
// the SWML network transport (Network Fixes), topics build_mode.net.h2c (host to player) and .c2h (player to host).
//
// Threads: the SDK's receive callback only copies bytes into an inbox. The host tick (host) or the client pump detour
// (client) drains it, so sessions and replicas are only touched on those game ticks.

void save_tick(); // files.inc
namespace coop {

#ifndef BM_VERSION
#define BM_VERSION "dev"
#endif
constexpr const char* kTopicH2C = "build_mode.net.h2c";
constexpr const char* kTopicC2H = "build_mode.net.c2h";
constexpr uintptr_t kAuthorityRva = 0xdc35af; // byte: this machine runs the world (single player, listen host)
constexpr uintptr_t kNetState = 0x420, kNetLocalSteam = 0x168, kNetPeers = 0x190;
constexpr uintptr_t kPeerId = 0x178, kPeerObj = 0x190, kPeerLocal = 0x198, kPeerAdmin = 0x19a, kPeerAuth = 0x19b, kPeerState = 0x228,
                    kPeerSteam = 0x250;
constexpr uintptr_t kSceneObjects = 0x6418;   // ring of the scene's objects (sorted by object id +0x98)
constexpr uintptr_t kSetSpawning = 0x3a;      // settings byte: vehicle_spawning
constexpr size_t kMaxQueue = 4000;            // per remote peer, besides snapshots: past this it resyncs instead
constexpr int kSendsPerTick = 24;             // remote sends per tick, all peers together (shared fairly)
constexpr size_t kSnapLowWater = 64;          // a peer's next snapshot is encoded once its queue is this short
constexpr size_t kMaxDeltas = 60;             // one change in more messages than this goes as a whole snapshot (if smaller)
constexpr ULONGLONG kPingMs = 2000;           // an idle peer gets a PING this often (a lost last message shows as a gap)
constexpr size_t kRingDeltas = 256;           // per session: deltas a returning player can be caught up with

// ---- settings ----
enum class Build { spawners, everyone, admins, off } g_build_rule = Build::spawners;
const char* build_rule_name() {
    switch (g_build_rule) {
    case Build::everyone: return "everyone";
    case Build::admins: return "admins";
    case Build::off: return "off";
    default: return "spawners";
    }
}
// Who may save a build as a file on their computer. The host's own player always may, and admins unless it is off.
enum class Save { owner, everyone, admins, off } g_save_rule = Save::owner;
ULONGLONG g_respawn_min_ms = 1000; // respawn delay floor while remote players are connected
int g_sim_delay_ms = 0, g_sim_drop_n = 0, g_sim_regen_s = 0;
bool g_selftest = false;
bool g_sdk_ok = false; // subscribed to both topics

// ---- inbox (filled by the SDK callback on its lane, drained on a game tick) ----
struct InMsg { swml_peer peer; std::vector<uint8_t> b; };
std::mutex g_in_mu;
std::vector<InMsg> g_in_h2c, g_in_c2h;
swml_handle g_sub_h2c = 0, g_sub_c2h = 0;
void on_net(const swml_event* ev, void* ctx) {
    if (!ev || !ev->data || ev->data_size < offsetof(swml_network_message, data)) return;
    const auto* m = static_cast<const swml_network_message*>(ev->data);
    if (m->data_size > SWML_NET_MAX_PAYLOAD || ev->data_size < offsetof(swml_network_message, data) + m->data_size) return;
    InMsg in;
    in.peer = m->peer;
    in.b.assign(m->data, m->data + m->data_size);
    std::lock_guard<std::mutex> lk(g_in_mu);
    auto& q = ctx ? g_in_c2h : g_in_h2c;
    if (q.size() < 4096) q.push_back(std::move(in));
}
uint64_t steam_of(const swml_peer& p) {
    uint64_t s = 0;
    memcpy(&s, p.identity + 8, 8);
    return s;
}
bool is_steam_id(const swml_peer& p) { // SteamNetworkingIdentity type 16
    uint32_t t = 0;
    memcpy(&t, p.identity, 4);
    return t == 16;
}
bool same_endpoint(const swml_peer& a, const swml_peer& b) { return !memcmp(&a, &b, sizeof a); }

// ---- loopback: host <-> its own player, delivered on a later tick ----
struct LoopMsg { ULONGLONG at; std::vector<uint8_t> b; };
std::deque<LoopMsg> g_loop_h2c, g_loop_c2h;
uint64_t g_rng = 0x9e3779b97f4a7c15ull;
uint32_t rnd() { g_rng ^= g_rng << 13, g_rng ^= g_rng >> 7, g_rng ^= g_rng << 17; return uint32_t(g_rng); }

void set_seq(std::vector<uint8_t>& m, uint32_t seq) {
    if (m.size() >= wire::kHeader) m[8] = uint8_t(seq), m[9] = uint8_t(seq >> 8), m[10] = uint8_t(seq >> 16), m[11] = uint8_t(seq >> 24);
}

// =====================================================================================================================
// host side
// =====================================================================================================================
// Pieces of a file as they come, in any order.
struct Pieces {
    std::string got;
    std::vector<bool> in;
    size_t have = 0; // all of it up to here
    void add(uint32_t size, uint32_t at, const std::string& b) {
        if (got.size() != size) got.assign(size, 0), in.assign((size + wire::kChunk - 1) / wire::kChunk, false), have = 0;
        const size_t k = at / wire::kChunk;
        if (k >= in.size() || in[k] || b.size() != wire::piece(size, at)) return;
        memcpy(got.data() + at, b.data(), b.size()), in[k] = true;
        while (have < size && in[have / wire::kChunk]) have += wire::piece(size, uint32_t(have));
    }
};
uint32_t g_epoch = 1; // changes with the world (set from the clock at the first world)
struct Peer {
    bool loop = false;      // the host's own player
    uint64_t steam = 0;
    swml_peer sp{};         // the endpoint messages go to (its generation changes on reconnect or lag)
    uint16_t builder = 0;   // stable for this SteamID while the world is loaded (0 = the host's own player)
    bool welcomed = false;  // a WELCOME went to it since its last HELLO (else it only gets REFUSE)
    uint32_t seq_out = 0, seq_in = 0;
    std::deque<std::vector<uint8_t>> out;
    std::vector<uint32_t> want; // sessions it gets a snapshot of next (encoded when its queue is short, at the latest rev)
    ULONGLONG seen = 0, absent_since = 0, hello_at = 0, perm_at = 0, win_at = 0, last_scrap = 0, last_start = 0, last_save = 0, new_file_at = 0;
    ULONGLONG refuse_at = 0, log_at = 0, sent_at = 0;
    size_t snap_chunks = 0; // snapshot chunks queued (about: counted down per send), outside the kMaxQueue limit
    int win_reqs = 0, log_drops = 0;
    uint8_t bits = 0;
    uint32_t unlocked_hash = 0;
    struct Sent1 { uint32_t req_id, session; std::vector<uint8_t> msg; };
    std::deque<Sent1> replies; // the last replies by request id (a resent request gets the same answer)
    // A vehicle file on its way from this player (load) and the last one made for it (save). Both packed (pack.h).
    struct File { uint32_t id = 0, size = 0, raw = 0, sum = 0; Pieces p; ULONGLONG at = 0; } inbox, outbox;
    std::map<uint16_t, uint64_t> told; // the parts from mods it knows of, by number: a hash of what it was told
    ULONGLONG kget_at = 0;
    std::vector<std::pair<uint32_t, std::shared_ptr<const ChipDef>>> chips; // the microcontrollers it placed or took in hand last, newest last
};
constexpr size_t kPeerChips = 16;
uint32_t g_next_chip = 1000; // (1 in a reply means "send it again")
std::vector<Peer> g_peers; // [0] is always the loopback
std::unordered_map<uint64_t, uint16_t> g_builder_of; // SteamID -> builder id, for the loaded world
uint16_t g_next_builder = 1;
struct Sent { wire::Image img; std::deque<std::pair<uint32_t, std::vector<uint8_t>>> ring; };
std::map<uint32_t, Sent> g_sent; // per session: the image every player has (or is being sent), and its last deltas
uint32_t g_resyncs = 0;
size_t g_rr = 0; // the remote peer that sends first next tick (round robin)

Peer& loop_peer() {
    if (g_peers.empty() || !g_peers[0].loop) {
        Peer p;
        p.loop = true;
        g_peers.insert(g_peers.begin(), p);
    }
    return g_peers[0];
}
bool remotes_present() {
    for (const Peer& p : g_peers)
        if (!p.loop && p.welcomed) return true;
    return false;
}
// REFUSE: retry (the player HELLOs again soon) or not; nonce = the HELLO it answers, 0 = unasked ("resync").
std::vector<uint8_t> refuse_msg(bool retry, uint32_t nonce, const char* text) {
    wire::Writer w;
    wire::put_header(w, wire::REFUSE, g_epoch, 0);
    w.u8(retry ? 1 : 0), w.u32(nonce), w.str(text);
    return std::move(w.b);
}
// A remote peer that is too far behind starts over: its queue goes, and a REFUSE "resync" makes it HELLO again (the
// drain sends whatever is queued, welcomed or not). The loopback is drained in full every tick: no limit.
void overflow(Peer& p) {
    swlog("net: builder %u is %zu messages behind: resync", p.builder, p.out.size());
    p.out.clear(), p.want.clear(), p.snap_chunks = 0;
    p.welcomed = false;
    p.out.push_back(refuse_msg(true, 0, "resync"));
}
void queue(Peer& p, std::vector<uint8_t> m) {
    if (!p.welcomed) return;
    if (!p.loop && p.out.size() >= kMaxQueue + p.snap_chunks) { overflow(p); return; }
    p.out.push_back(std::move(m));
}
// A message to a peer that isn't welcomed (a REFUSE), at most one a second.
void refuse(Peer& p, bool retry, uint32_t nonce, const char* text) {
    const ULONGLONG now = GetTickCount64();
    if (!p.loop && nonce == 0 && now - p.refuse_at < 1000) return;
    p.refuse_at = now;
    if (!p.loop && p.out.size() >= kMaxQueue + p.snap_chunks) p.out.clear(), p.want.clear(), p.snap_chunks = 0;
    p.out.push_back(refuse_msg(retry, nonce, text));
}
bool wants(const Peer& p, uint32_t id) { return std::find(p.want.begin(), p.want.end(), id) != p.want.end(); }
void want_snapshot(Peer& p, uint32_t id) {
    if (p.welcomed && !wants(p, id)) p.want.push_back(id);
}
// A delta goes to every welcomed peer, except those that will get the whole session anyway (it is in their `want`).
void broadcast_delta(uint32_t id, const std::vector<uint8_t>& m) {
    for (Peer& p : g_peers)
        if (!wants(p, id)) queue(p, m);
}
std::vector<uint8_t> end_msg(uint32_t session) {
    wire::Writer w;
    wire::put_header(w, wire::END, g_epoch, 0);
    w.u32(session);
    return std::move(w.b);
}
void broadcast_end(uint32_t id) {
    for (Peer& p : g_peers) {
        p.want.erase(std::remove(p.want.begin(), p.want.end(), id), p.want.end());
        queue(p, end_msg(id));
    }
}

// The game's settings and the peer a SteamID belongs to (this tick only: never keep the pointer).
using GameSettingsFn = const uint8_t*(__fastcall*)();
const uint8_t* game_settings() { return reinterpret_cast<GameSettingsFn>(game_base() + g_addr.settings_fn)(); }
uintptr_t game_peer(uintptr_t net, uint64_t steam) {
    __try {
        const auto* r = reinterpret_cast<const Ring*>(net + kNetPeers);
        if (!r->data || r->count > 256 || r->count > r->cap) return 0;
        for (uint32_t i = 0; i < r->count; ++i) {
            const uintptr_t p = ring_at(net + kNetPeers, i);
            if (p && rdv<uint64_t>(p + kPeerSteam) == steam) return p;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return 0;
}
// Anyone else in the game, with Build Mode or not (every respawn is sent to them): a peer that isn't the host's own.
bool others_connected(uintptr_t net) {
    if (!g_peer_ok) return remotes_present();
    __try {
        const auto* r = reinterpret_cast<const Ring*>(net + kNetPeers);
        if (!r->data || r->count > 256 || r->count > r->cap) return remotes_present();
        for (uint32_t i = 0; i < r->count; ++i) {
            const uintptr_t p = ring_at(net + kNetPeers, i);
            if (p && !rdv<uint8_t>(p + kPeerLocal) && rdv<uint16_t>(p + kPeerId) != 0) return true;
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return true; }
}
int game_peers(uintptr_t net, uintptr_t (&out)[256]) { // every remote player in the game
    if (!g_peer_ok) return 0;
    int n = 0;
    __try {
        const auto* r = reinterpret_cast<const Ring*>(net + kNetPeers);
        if (!r->data || r->count > 256 || r->count > r->cap) return 0;
        for (uint32_t i = 0; i < r->count; ++i) {
            const uintptr_t p = ring_at(net + kNetPeers, i);
            if (p && !rdv<uint8_t>(p + kPeerLocal) && rdv<uint16_t>(p + kPeerId) != 0) out[n++] = p;
        }
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// Whether every player in the game has a group's vehicles loaded. The host keeps a list per player (peer +0x258: ring of
// 0x20-byte elements, +0 vehicle id, +0x18 set once that player reported it loaded). A vehicle that isn't on a player's list isn't waited for.
constexpr uintptr_t kPeerVehicles = 0x258;
bool g_ready_ok = false;
bool all_ready(uintptr_t net, const std::vector<uint32_t>& vids) {
    __try {
        const auto* r = reinterpret_cast<const Ring*>(net + kNetPeers);
        if (!r->data || r->count > 256 || r->count > r->cap) return true;
        for (uint32_t i = 0; i < r->count; ++i) {
            const uintptr_t p = ring_at(net + kNetPeers, i);
            if (!p || rdv<uint8_t>(p + kPeerLocal) || rdv<uint32_t>(p + kPeerState) != 2) continue;
            const uintptr_t data = rd(p + kPeerVehicles);
            const uint32_t cap = rdv<uint32_t>(p + kPeerVehicles + 8), head = rdv<uint32_t>(p + kPeerVehicles + 12), n = rdv<uint32_t>(p + kPeerVehicles + 16);
            if (!data || !cap || n > cap || n > 100000) continue;
            for (uint32_t k = 0; k < n; ++k) {
                const uintptr_t e = data + 0x20 * uintptr_t((head + k) % cap);
                for (uint32_t v : vids)
                    if (rdv<uint32_t>(e) == v && !rdv<uint8_t>(e + 0x18)) return false;
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return true; }
}
bool peer_in_game(uintptr_t gp) {
    __try { return gp && rdv<uint32_t>(gp + kPeerState) == 2; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint64_t safe_u64(uintptr_t a) {
    __try { return rdv<uint64_t>(a); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// A remote player's character position as the host sees it: the peer's player object, found again in
// the scene's object list (the peer's pointer is never cleared), then its character at +0x68.
bool peer_char_pos(uintptr_t app, uintptr_t gp, double out[3]) {
    __try {
        if (!gp || rdv<uint32_t>(gp + kPeerState) != 2) return false;
        const uintptr_t obj = rd(gp + kPeerObj);
        if (!obj) return false;
        const uintptr_t ring = app + kAppScene + kSceneObjects;
        const auto* r = reinterpret_cast<const Ring*>(ring);
        if (!r->data || r->count > 200000 || r->count > r->cap) return false;
        bool found = false;
        for (uint32_t i = 0; i < r->count && !found; ++i) found = ring_at(ring, i) == obj;
        if (!found || rdv<uint32_t>(obj) != 4 || rdv<uint16_t>(obj + 0x42c) != rdv<uint16_t>(gp + kPeerId)) return false;
        const uintptr_t holder = rd(obj + 0x90);
        const uintptr_t ch = holder ? rd(holder) : 0;
        if (!ch || rd(ch) != game_base() + g_addr.vt_character) return false;
        memcpy(out, reinterpret_cast<const double*>(ch + kCharPos), 3 * sizeof(double));
        return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// What a player may do on this host: the host's own player always; others by coop_build.
uint8_t perm_bits(uintptr_t net, const Peer& p) {
    if (p.loop) return wire::kCanBuild | wire::kAdmin | wire::kSpawning;
    uint8_t admin = 0, auth = 0, spawning = 0;
    __try {
        if (const uintptr_t gp = game_peer(net, p.steam)) admin = rdv<uint8_t>(gp + kPeerAdmin), auth = rdv<uint8_t>(gp + kPeerAuth);
        if (const uint8_t* s = game_settings()) spawning = s[kSetSpawning];
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    bool can = false;
    switch (g_build_rule) {
    case Build::everyone: can = true; break;
    case Build::admins: can = admin != 0; break;
    case Build::off: can = false; break;
    default: can = spawning && (admin || auth); break; // what the workbench needs
    }
    return uint8_t((can ? wire::kCanBuild : 0) | (admin ? wire::kAdmin : 0) | (spawning ? wire::kSpawning : 0));
}
// null: that builder may save the build; else why not.
const char* save_refused(const Session& s, uint16_t who) {
    if (g_save_rule == Save::owner) { // nobody saves someone else's, admins and the host's own player included
        if (s.owner ? s.owner == ::owner_id(who) : who == kLocalBuilder) return nullptr;
        return s.owner ? "that isn't your vehicle: only whoever brought it out can save it"
                       : "the host doesn't know whose vehicle this is (it was here before the world was loaded), so it can't be saved from build mode";
    }
    if (who == kLocalBuilder) return nullptr;
    if (g_save_rule == Save::off) return "this host doesn't let players save vehicles (its Build Mode setting coop save is off)";
    for (const Peer& p : g_peers)
        if (!p.loop && p.builder == who && (p.bits & wire::kAdmin)) return nullptr;
    return g_save_rule == Save::admins ? "only admins may save vehicles on this host" : nullptr;
}
std::vector<uint8_t> unlocked_bits() {
    std::vector<uint8_t> b((parts::kPartCount + 7) / 8, 0);
    for (int i = 0; i < parts::kPartCount; ++i)
        if (g_part_vis[i].load()) b[size_t(i / 8)] |= uint8_t(1u << (i % 8));
    return b;
}
uint32_t hash_bytes(const std::vector<uint8_t>& b) {
    uint32_t h = 2166136261u;
    for (uint8_t c : b) h = (h ^ c) * 16777619u;
    return h;
}
// WELCOME (answering HELLO `nonce`) or PERMS: the player's builder id, permissions and the host's career locks.
std::vector<uint8_t> perms_msg(uint8_t kind, const Peer& p, uint32_t nonce = 0) {
    wire::WPerms pm;
    pm.builder = p.builder, pm.bits = p.bits, pm.host_version = BM_VERSION, pm.unlocked = unlocked_bits();
    wire::Writer w;
    wire::put_header(w, kind, g_epoch, 0);
    if (kind == wire::WELCOME) w.u32(nonce);
    wire::put_perms(w, pm);
    return std::move(w.b);
}

// ---- the parts from mods, the host's end (wire.h: KINDS) ----
std::vector<wire::WKind> kind_rows() {
    std::vector<wire::WKind> v;
    for (const auto& [name, i] : g_mods_here)
        if (const modpool::Part* p = modpool::part(i)) v.push_back({uint16_t(i), p->print, money::g_cost[i].load(), uint8_t(g_part_vis[i].load() ? 1 : 0), name});
    std::sort(v.begin(), v.end(), [](const wire::WKind& a, const wire::WKind& b) { return a.n < b.n; });
    return v;
}
void tell_kinds(Peer& p, const std::vector<wire::WKind>& rows) { // what is new to this player, before anything that uses it
    if (p.loop || !p.welcomed) return; // (the host's own player reads the same list)
    std::vector<wire::WKind> v;
    std::unordered_set<uint16_t> now;
    const auto add = [&](const wire::WKind& k) {
        const uint64_t h = (k.print ^ uint32_t(k.price) * 0x9e3779b97f4a7c15ull) * 2 + k.open;
        const auto [at, fresh] = p.told.try_emplace(k.n, h);
        if (fresh || at->second != h) at->second = h, v.push_back(k);
    };
    for (const wire::WKind& k : rows) now.insert(k.n), add(k);
    std::vector<uint16_t> gone; // no longer in the game's list: builds may have it still, but no more can be placed
    for (const auto& [n, h] : p.told) if (!now.count(n)) gone.push_back(n);
    for (const uint16_t n : gone)
        if (const modpool::Part* k = modpool::part(int(n))) add({n, k->print, -1, 0, k->s.id});
    for (size_t at = 0; at < v.size();) {
        wire::Writer w;
        wire::put_header(w, wire::KINDS, g_epoch, 0);
        wire::put_kinds(w, v, at);
        queue(p, std::move(w.b));
    }
}
void tell_all_kinds() {
    if (!remotes_present()) return;
    const std::vector<wire::WKind> rows = kind_rows();
    for (Peer& p : g_peers) tell_kinds(p, rows);
}
void on_kget(Peer& p, std::vector<uint16_t> want) {
    const ULONGLONG now = GetTickCount64();
    // (one answer at a time, and not all of a big one: it asks for the rest)
    if (std::any_of(p.out.begin(), p.out.end(), [](const std::vector<uint8_t>& m) { return m.size() > 3 && m[3] == wire::KDATA; })) return;
    std::sort(want.begin(), want.end()), want.erase(std::unique(want.begin(), want.end()), want.end());
    size_t pieces = 0;
    if (now - p.kget_at < 200) return; // (it asks again)
    p.kget_at = now;
    for (const uint16_t n : want) {
        if (pieces >= 200) break;
        const modpool::Part* k = p.told.count(n) ? modpool::part(int(n)) : nullptr;
        if (!k) continue;
        const std::string raw = modpool::bytes(k->s), z = pack::squeeze(raw);
        if (z.empty() || z.size() > wire::kMaxShape || raw.size() > wire::kMaxShape) continue;
        for (size_t at = 0; at < z.size(); at += wire::kChunk) {
            wire::Writer w;
            wire::put_header(w, wire::KDATA, g_epoch, 0);
            wire::put_shape(w, {n, uint32_t(z.size()), uint32_t(raw.size()), uint32_t(at), z.substr(at, wire::kChunk)});
            ++pieces, ++p.snap_chunks, p.out.push_back(std::move(w.b)); // (outside the queue's limit, like a snapshot)
        }
    }
}

// A session as it goes on the wire.
wire::WComp to_wcomp(const Comp& c) {
    wire::WComp w;
    w.part = known(c.def) ? uint16_t(parts::index_of(c.def)) : chips::is_chip(c.def) ? chips::code(c.def) : wire::kUnknownPart;
    const int r = wire::rot_index(c.R);
    w.rot = uint8_t(r < 0 ? 0 : r);
    w.t = c.t;
    auto clamp16 = [](int v) { return int16_t(v < -32768 ? -32768 : v > 32767 ? 32767 : v); };
    w.x = clamp16(c.vp.x), w.y = clamp16(c.vp.y), w.z = clamp16(c.vp.z);
    w.id = c.id, w.body = uint16_t(c.body), w.child_body = uint16_t(c.child_body), w.by = c.by;
    w.flags = uint8_t((c.pending ? wire::kPending : 0) | (c.write_child ? wire::kWriteChild : 0));
    return w;
}
wire::Image to_image(const Session& s) {
    wire::Image im;
    im.session = s.id;
    memcpy(im.anchor, s.m.anchor, sizeof im.anchor);
    for (int k = 0; k < 3; ++k) im.moved[k] = int8_t(s.moved[k]);
    im.comps.reserve(s.m.comps.size());
    for (const Comp& c : s.m.comps) im.comps.push_back(to_wcomp(c));
    for (const Comp& c : s.removed) im.removed.push_back(to_wcomp(c));
    auto add = [&im](uint32_t g) {
        if (g && im.gids.size() < wire::kMaxGids && std::find(im.gids.begin(), im.gids.end(), g) == im.gids.end()) im.gids.push_back(g);
    };
    for (uint32_t g : all_groups(s)) add(g);
    add(leaving::of(s.id));
    for (uint16_t b : s.builders)
        if (im.builders.size() < wire::kMaxBuilders) im.builders.push_back(b);
    if (!s.sprays.empty()) {
        for (const Comp& c : s.m.comps)
            if (const auto k = s.sprays.find(c.id); k != s.sprays.end())
                for (const auto& [what, rgb] : k->second.list) im.sprayed.push_back({c.id, what, rgb});
        std::sort(im.sprayed.begin(), im.sprayed.end(), wire::before);
        if (im.sprayed.size() > wire::kMaxSprayed) im.sprayed.resize(wire::kMaxSprayed); // (the rest shows with the respawn)
    }
    auto clamp16 = [](int v) { return int16_t(std::clamp(v, -32768, 32767)); };
    for (uint32_t i : live_links(s)) {
        const Link& l = s.links[i];
        if (!wire_type(l.type)) continue; // (a rope, or an old file's power line: kept, not shown)
        im.links.push_back({l.id, l.type, {clamp16(l.a.x), clamp16(l.a.y), clamp16(l.a.z)}, {clamp16(l.b.x), clamp16(l.b.y), clamp16(l.b.z)}});
    }
    std::sort(im.links.begin(), im.links.end(), [](const wire::WLink& a, const wire::WLink& b) { return a.id < b.id; });
    if (im.links.size() > wire::kMaxLinks) im.links.resize(wire::kMaxLinks);
    for (const Comp& c : s.m.comps) {
        if (!c.nodes || im.nodes.size() + c.nodes->size() > wire::kMaxNodes) continue;
        uint8_t k = 0;
        for (const OwnNode& n : *c.nodes) im.nodes.push_back({c.id, k++, {n.x, n.y, n.z}, uint8_t(n.type | (n.chip ? 0x40 : 0) | (n.out ? 0x80 : 0)), n.label});
    }
    if (!im.nodes.empty()) std::sort(im.nodes.begin(), im.nodes.end(), [](const wire::WNode& a, const wire::WNode& b) { return wire::node_before(a, b); });
    return im;
}
// After anything that may have changed a session: every change goes to every player as deltas (or the whole session
// when that is no more to send), and a session that is gone as END.
void commit() {
    tell_all_kinds();
    for (auto& sp : g_sessions) {
        const Session& s = *sp;
        wire::Image now = to_image(s);
        auto it = g_sent.find(s.id);
        if (it == g_sent.end()) {
            Sent st;
            now.rev = 1;
            st.img = std::move(now);
            g_sent.emplace(s.id, std::move(st));
            for (Peer& p : g_peers) want_snapshot(p, s.id);
            continue;
        }
        Sent& st = it->second;
        std::vector<std::vector<uint8_t>> msgs;
        wire::put_deltas(msgs, g_epoch, st.img, now);
        if (msgs.empty()) continue; // nothing changed
        const uint32_t first = st.img.rev + 1;
        now.rev = st.img.rev + uint32_t(msgs.size());
        st.img = std::move(now);
        if (msgs.size() > kMaxDeltas && msgs.size() * 38 > st.img.comps.size() + st.img.removed.size()) { // the whole session is no more
            st.ring.clear();
            for (Peer& p : g_peers) want_snapshot(p, s.id);
            continue;
        }
        for (size_t i = 0; i < msgs.size(); ++i) {
            broadcast_delta(s.id, msgs[i]);
            st.ring.emplace_back(first + uint32_t(i), std::move(msgs[i]));
        }
        while (st.ring.size() > kRingDeltas) st.ring.pop_front();
    }
    for (auto it = g_sent.begin(); it != g_sent.end();) {
        if (find_session(it->first)) { ++it; continue; }
        broadcast_end(it->first);
        it = g_sent.erase(it);
    }
}

std::vector<uint8_t> reply_msg(const wire::WReply& r) {
    wire::Writer w;
    wire::put_header(w, wire::REPLY, g_epoch, 0);
    wire::put_reply(w, r);
    return std::move(w.b);
}

// A HELLO: who it is, what it may do, then the deltas it missed (from the ring) or each session it lacks (whole).
void on_hello(const Host& h, Peer& p, const wire::WHello& hello) {
    if (!p.loop && !g_peer_ok) {
        refuse(p, false, hello.nonce, "the host's game build differs from the one Build Mode co-op knows");
        return;
    }
    if (!p.loop) {
        if (!peer_in_game(game_peer(uintptr_t(h.net), p.steam))) {
            p.out.clear(), p.want.clear(), p.snap_chunks = 0;
            p.welcomed = false;
            refuse(p, true, hello.nonce, "not in game yet");
            return;
        }
        if (hello.version != BM_VERSION) swlog("net: builder %u runs Build Mode %s (host %s)", p.builder, hello.version.c_str(), BM_VERSION);
    }
    p.out.clear(), p.want.clear(), p.snap_chunks = 0;
    p.seq_out = 0;
    p.welcomed = true;
    p.told.clear();
    p.bits = perm_bits(uintptr_t(h.net), p);
    p.unlocked_hash = hash_bytes(unlocked_bits());
    queue(p, perms_msg(wire::WELCOME, p, hello.nonce));
    if (!p.loop) tell_kinds(p, kind_rows());
    int replayed = 0, snaps = 0;
    for (auto& [id, st] : g_sent) {
        uint32_t have = 0;
        bool has = false;
        for (const auto& hr : hello.have)
            if (hr.first == id) has = true, have = hr.second;
        if (has && have == st.img.rev) continue;
        // catch up from the ring if it still holds every delta after `have`
        // (within half the queue limit for all sessions together: past that, the whole session is cheaper)
        if (has && have < st.img.rev && !st.ring.empty() && st.ring.front().first <= have + 1 &&
            (p.loop || size_t(replayed) + (st.img.rev - have) <= kMaxQueue / 2)) {
            for (const auto& d : st.ring)
                if (d.first > have) queue(p, d.second), ++replayed;
            continue;
        }
        want_snapshot(p, id), ++snaps;
    }
    for (const auto& hr : hello.have)
        if (!g_sent.count(hr.first)) queue(p, end_msg(hr.first));
    swlog("net: welcome %s (builder %u, permissions %u): %d delta(s) replayed, %d snapshot(s)", p.loop ? "local player" : "remote player",
          p.builder, p.bits, replayed, snaps);
}

double dist3(const double a[3], const double b[3]) {
    const double x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}
// How far `pos` is from the nearest part of a session (anchor cells in the world).
double dist_to_session(const Session& s, const double pos[3]) {
    double best = 1e30;
    for (const Comp& c : s.m.comps) {
        double w[3];
        world_of_m(s.m.anchor, c.vp, w);
        best = std::min(best, dist3(pos, w));
    }
    return best;
}
Req to_req(const wire::WReq& w) {
    Req q{Op(w.op)};
    q.session = w.session, q.part = w.part, q.t = w.t;
    memcpy(q.R, wire::rotations().m[w.rot], sizeof q.R);
    q.vp = {w.vp[0], w.vp[1], w.vp[2]}, q.cell = {w.cell[0], w.cell[1], w.cell[2]};
    q.axis = w.axis, q.out = w.out;
    if (w.has_anchor) memcpy(q.anchor, w.anchor, sizeof q.anchor); // else all zero: start refuses it (not a frame)
    q.vid = w.vid, q.force = w.force, q.aim_id = w.aim_id;
    q.drag = w.drag, q.end = {w.end[0], w.end[1], w.end[2]};
    q.sym.mode = w.sym, q.sym.c2 = w.sym_c2;
    return q;
}
// A remote request: the player must be allowed to build and stand near what it changes.
Reply check_remote(const Host& h, Peer& p, const Req& q) {
    if (!(p.bits & wire::kCanBuild))
        return fail("this host doesn't let you build (its Build Mode setting coop_build is %s)", build_rule_name());
    const ULONGLONG now = GetTickCount64();
    if (q.op == Op::start || q.op == Op::pull || q.op == Op::scrap || q.op == Op::load) {
        if (now - p.last_start < 1000) return fail("one new build or removed vehicle a second");
    }
    if (q.op == Op::save) { // (writing and packing a big one takes the host tens of milliseconds)
        if (now - p.last_save < 2000) return fail("one save every 2 seconds: try again");
        p.last_save = now;
    }
    double pos[3];
    if (!peer_char_pos(h.app, game_peer(uintptr_t(h.net), p.steam), pos)) return fail("the host can't see your character yet: try again");
    const double reach = std::max(25.0, g_reach);
    auto too_far = [](double d, double lim) { return !(d <= lim); };
    switch (q.op) {
    case Op::start: {
        // the first part sits next to the anchor (first_cand), and both must be near the player
        if (std::abs(q.vp.x) > 16 || std::abs(q.vp.y) > 16 || std::abs(q.vp.z) > 16) return fail("bad part placement");
        double w[3];
        world_of_m(q.anchor, q.vp, w);
        if (too_far(dist3(pos, q.anchor + 12), reach + 5) || too_far(dist3(pos, w), reach + 5))
            return fail("too far from where the build would start");
        break;
    }
    case Op::place: case Op::remove: case Op::join: case Op::spray: case Op::eyedrop: case Op::link: case Op::move: case Op::settings: case Op::set: {
        const Session* s = find_session(q.session);
        if (s && too_far(dist_to_session(*s, pos), reach + 3)) return fail("you're too far from that build");
        break;
    }
    case Op::pull: case Op::scrap: {
        double f[16];
        if (!vehicle_frame(h.app + kAppScene, q.vid, f)) {
            const uintptr_t rec = q.force ? find_vehicle(h.app + kAppScene, q.vid) : 0; // (not loaded: where its record says)
            if (!rec) return fail("that vehicle is gone");
            memcpy(f, reinterpret_cast<const void*>(rec + kRecMatrix), sizeof f);
        }
        if (too_far(dist3(pos, f + 12), reach + 40)) return fail("you're too far from that vehicle");
        break;
    }
    default: break;
    }
    if (q.op == Op::start || q.op == Op::pull || q.op == Op::scrap || q.op == Op::load) p.last_start = now;
    return Reply{true};
}
void push_snapshot(Peer& p, uint32_t id);

// ---- vehicle files, the host's end (wire.h: whole vehicle files) ----
void send_ack(Peer& p) {
    wire::Writer w;
    wire::put_header(w, wire::XACK, g_epoch, 0);
    wire::put_ack(w, {p.inbox.id, uint32_t(p.inbox.p.have)});
    queue(p, std::move(w.b));
}
void on_put(Peer& p, const wire::WPut& f) {
    if (!p.loop && !(p.bits & wire::kCanBuild)) return;
    Peer::File& in = p.inbox;
    const ULONGLONG now = GetTickCount64();
    if (in.id != f.id || in.size != f.size || in.raw != f.raw || in.sum != f.sum) { // another file
        if (!p.loop && now - p.new_file_at < 250) return; // (room for it is made at once: not for every message. The player sends it again)
        p.new_file_at = now;
        in = {f.id, f.size, f.raw, f.sum, {}, 0};
    }
    in.at = now;
    in.p.add(f.size, f.at, f.bytes);
    // An answer now and then, and when it is all here.
    if (in.p.have == in.size || (f.at / wire::kChunk) % 8 == 7 || f.at + f.bytes.size() == f.size) send_ack(p);
}
void on_get(Peer& p, const wire::WGet& g) {
    Peer::File& out = p.outbox;
    if (!out.id || g.id != out.id) return; // (the player gives up by itself)
    out.at = GetTickCount64();
    for (uint32_t k = 0, at = g.at; k < g.n && at < out.size; ++k, at += uint32_t(wire::kChunk)) {
        wire::Writer w;
        wire::put_header(w, wire::XDATA, g_epoch, 0);
        wire::put_data(w, {out.id, at, out.p.got.substr(at, wire::piece(out.size, at))});
        queue(p, std::move(w.b));
    }
}
// The vehicle file a load is about. False, with the answer in `r`: it isn't all here, or broken.
bool take_file(Peer& p, uint32_t id, std::string& xml, Reply& r) {
    const Peer::File& in = p.inbox;
    if (!id || in.id != id || in.p.have != in.size) { r = fail("the vehicle hasn't arrived at the host yet: try again"); r.value = 1; return false; }
    if (!pack::unsqueeze(in.p.got, in.raw, xml) || pack::sum(xml) != in.sum) {
        p.inbox = {};
        r = fail("the vehicle arrived broken: try again"), r.value = 1; // value 1: send it again
        return false;
    }
    return true;
}
void give_file(Peer& p, Reply& r) { // a save's answer: which transfer, and the unpacked size and sum in the blob
    static uint32_t next = uint32_t(GetTickCount64()) * 2654435761u;
    if (r.file.size() > wire::kMaxVehicle) { r = fail("that vehicle is too big to send"); return; }
    std::string z = pack::squeeze(r.file);
    if (z.size() > wire::kMaxPacked) { r = fail("that vehicle is too big to send"); return; }
    if (!++next) ++next;
    p.outbox = {next, uint32_t(z.size()), uint32_t(r.file.size()), pack::sum(r.file), {}, GetTickCount64()};
    p.outbox.p.got = std::move(z);
    r.value = p.outbox.size, r.ver = next, r.blob.clear();
    for (const uint32_t v : {p.outbox.raw, p.outbox.sum})
        for (int k = 0; k < 4; ++k) r.blob += char(v >> 8 * k);
}
// A microcontroller the player has in hand: kept, and named by a number (Reply::value) for its start and place requests.
Reply take_chip_file(Peer& p, uint32_t id) {
    Reply r;
    if (id && p.inbox.id == id && p.inbox.raw > kMaxChipText) { p.inbox = {}; return fail("the host can't use that microcontroller: it is too big"); } // (before unpacking it)
    auto d = std::make_shared<ChipDef>();
    if (!take_file(p, id, d->text, r)) return r;
    p.inbox = {};
    std::string err;
    if (!chip_text_ok(d->text, d->info, err)) { swlog("net: builder %u's microcontroller refused: %s", p.builder, err.c_str()); return fail("the host can't use that microcontroller: %s", err.c_str()); }
    for (size_t i = 0; i < p.chips.size(); ++i)
        if (p.chips[i].second->text == d->text) d = nullptr, std::rotate(p.chips.begin() + ptrdiff_t(i), p.chips.begin() + ptrdiff_t(i) + 1, p.chips.end()), i = p.chips.size();
    if (d) {
        p.chips.push_back({++g_next_chip, std::move(d)});
        if (p.chips.size() > kPeerChips) p.chips.erase(p.chips.begin());
    }
    r = Reply{true};
    r.value = p.chips.back().first;
    return r;
}
std::shared_ptr<const ChipDef> peer_chip(Peer& p, uint32_t n) {
    for (size_t i = 0; i < p.chips.size(); ++i)
        if (p.chips[i].first == n) {
            std::rotate(p.chips.begin() + ptrdiff_t(i), p.chips.begin() + ptrdiff_t(i) + 1, p.chips.end());
            return p.chips.back().second;
        }
    return nullptr;
}
void drop_old_files(Peer& p, ULONGLONG now) { // nobody asked for it, or sent more of it, for a while
    for (Peer::File* f : {&p.inbox, &p.outbox})
        if (f->id && now - f->at > (f == &p.inbox ? 600000u : 60000u)) *f = {};
}
// Runs a request (w: its id and op, q: all of it; q null: an op this host doesn't know) and queues the answer.
void on_req(const Host& h, Peer& p, const wire::WReq& w, const Req* q) {
    const ULONGLONG now = GetTickCount64();
    for (const auto& r : p.replies) // the same request again (its reply was lost): the same answer, after its build
        if (r.req_id == w.req_id) {
            if (r.session && wants(p, r.session)) push_snapshot(p, r.session);
            queue(p, r.msg);
            return;
        }
    if (!p.loop) {
        if (now - p.win_at >= 1000) p.win_at = now, p.win_reqs = 0;
        if (++p.win_reqs > 20) return; // more than 20 a second: dropped
    }
    Reply r;
    bool ran = false;
    if (!q) r = fail("unknown request");
    else if (q->op == Op::chip) {
        r = p.loop || (p.bits & wire::kCanBuild) ? take_chip_file(p, q->vid) : fail("this host doesn't let you build (its Build Mode setting coop_build is %s)", build_rule_name());
    } else {
        r = p.loop ? Reply{true} : check_remote(h, p, *q);
        if (r.ok && q->op == Op::load) {
            Req with = *q;
            if (!p.loop) with.has_from = peer_char_pos(h.app, game_peer(uintptr_t(h.net), p.steam), with.from);
            if (!p.loop && !with.has_from) r = fail("the host can't see your character yet: try again");
            else if (take_file(p, q->vid, with.text, r)) r = host_request(h, p.builder, with), ran = true;
        } else if (r.ok && (q->op == Op::start || q->op == Op::place) && q->part == kChipPart) {
            Req with = *q;
            with.chip = peer_chip(p, q->vid);
            if (with.chip) r = host_request(h, p.builder, with), ran = true;
            else r = fail("the host needs that microcontroller again: click once more in a moment"), r.value = 1;
        } else if (r.ok) {
            r = host_request(h, p.builder, *q), ran = true;
        }
        if (r.ok && q->op == Op::save) give_file(p, r);
        if (r.ok && q->op == Op::load) p.inbox = {};
    }
    if (ran) commit(); // the changes go before the reply, so the reply finds the replica up to date
    if (r.ok && r.session && wants(p, r.session)) push_snapshot(p, r.session); // (a new build's snapshot too)
    wire::WReply wr;
    wr.req_id = w.req_id, wr.ok = r.ok, wr.session = r.session, wr.msg = r.msg, wr.clash_ms = uint32_t(r.clash_ms), wr.value = r.value, wr.ver = r.ver, wr.blob = r.blob;
    for (const Vox& v : r.clash) {
        if (wr.clash.size() >= wire::kMaxClash) break;
        wr.clash.push_back({v.x, v.y, v.z});
    }
    std::vector<uint8_t> m = reply_msg(wr);
    p.replies.push_back({w.req_id, r.ok ? r.session : 0u, m});
    if (p.replies.size() > 32) p.replies.pop_front();
    queue(p, std::move(m));
}
Peer* peer_by_steam(uint64_t steam) {
    for (Peer& p : g_peers)
        if (!p.loop && p.steam == steam) return &p;
    return nullptr;
}
void host_receive(const Host& h, Peer& p, const std::vector<uint8_t>& b) {
    wire::Reader r(b.data(), b.size());
    wire::Header hd;
    uint8_t proto = 0;
    const ULONGLONG now = GetTickCount64();
    if (!wire::get_header(r, hd, &proto)) {
        if (b.size() >= 4 && b[0] == 0x42 && b[1] == 0x4d && b[3] == wire::HELLO && proto != wire::kProto) { // another version
            char t[160];
            snprintf(t, sizeof t, "the host runs Build Mode %s (protocol %u, yours %u): use the same version", BM_VERSION, wire::kProto, proto);
            refuse(p, false, 0, t);
        }
        return;
    }
    if (!p.loop && hd.seq != p.seq_in && hd.kind != wire::HELLO) { // a gap: logged, at most once in 5 s
        if (now - p.log_at >= 5000) {
            swlog("net: builder %u: message %u, expected %u (%d more not logged)", p.builder, hd.seq, p.seq_in, p.log_drops);
            p.log_at = now, p.log_drops = 0;
        } else {
            ++p.log_drops;
        }
    }
    p.seq_in = hd.seq + 1;
    if (hd.kind == wire::HELLO) {
        if (!p.loop && now - p.hello_at < 3000) return; // a remote's HELLO at most every 3 s
        p.hello_at = now;
        wire::WHello hello;
        if (!wire::get_hello(r, hello)) return;
        ++g_resyncs;
        on_hello(h, p, hello);
        return;
    }
    if (!p.welcomed || hd.epoch != g_epoch) { // the player thinks it is in step, the host doesn't: it must HELLO
        refuse(p, true, 0, "resync");
        return;
    }
    if (hd.kind == wire::REQ) {
        wire::WReq w;
        if (!wire::get_req(r, w)) return;
        const bool known = (w.op <= uint8_t(Op::settings) && w.op != uint8_t(Op::spray)) || w.op == uint8_t(Op::save) || w.op == uint8_t(Op::load) || w.op == uint8_t(Op::chip);
        const Req q = known ? to_req(w) : Req{};
        on_req(h, p, w, known ? &q : nullptr);
    } else if (hd.kind == wire::SPRAY) {
        wire::WSprayReq w;
        if (!wire::get_spray(r, w)) return;
        wire::WReq id;
        id.req_id = w.req_id, id.op = uint8_t(Op::spray), id.session = w.session;
        Req q{Op::spray};
        q.session = w.session, q.stroke = w.stroke, q.rgb = w.rgb, q.faces = std::move(w.faces);
        on_req(h, p, id, &q);
    } else if (hd.kind == wire::XPUT) {
        if (wire::WPut f; wire::get_put(r, f)) on_put(p, f);
    } else if (hd.kind == wire::XGET) {
        if (wire::WGet g; wire::get_get(r, g)) on_get(p, g);
    } else if (hd.kind == wire::KGET) {
        if (std::vector<uint16_t> v; !p.loop && wire::get_ask(r, v)) on_kget(p, v);
    } else if (hd.kind == wire::SETPROP) {
        wire::WSetReq w;
        if (!wire::get_set(r, w)) return;
        wire::WReq id;
        id.req_id = w.req_id, id.op = uint8_t(Op::set), id.session = w.session;
        Req q{Op::set};
        q.session = w.session, q.aim_id = w.part, q.part = w.key, q.text = std::move(w.text);
        on_req(h, p, id, &q);
    }
}
// Puts a session's snapshot (its latest image) into a peer's queue now.
void push_snapshot(Peer& p, uint32_t id) {
    p.want.erase(std::remove(p.want.begin(), p.want.end(), id), p.want.end());
    const auto it = g_sent.find(id);
    if (it == g_sent.end()) return;
    std::vector<std::vector<uint8_t>> msgs;
    wire::put_snapshot(msgs, g_epoch, it->second.img);
    p.snap_chunks += msgs.size();
    for (auto& m : msgs) p.out.push_back(std::move(m)); // past kMaxQueue is fine: a snapshot is sent whole
}
// Sends what a peer has queued: snapshots it wants are encoded (at the latest rev) once its queue is short; an idle
// peer gets a PING. Returns how many remote sends it used.
int drain(Peer& p, int budget, ULONGLONG now) {
    int used = 0;
    for (;;) {
        while (p.welcomed && p.out.size() < kSnapLowWater && !p.want.empty()) push_snapshot(p, p.want.front());
        if (p.welcomed && p.out.empty() && now - p.sent_at >= kPingMs) {
            wire::Writer w;
            wire::put_header(w, wire::PING, g_epoch, 0);
            p.out.push_back(std::move(w.b));
        }
        if (p.out.empty()) return used;
        std::vector<uint8_t>& m = p.out.front();
        const bool piece = m.size() > 3 && (m[3] == wire::XDATA || m[3] == wire::KDATA); // (outside the numbered stream: a lost one is asked for again)
        set_seq(m, p.seq_out);
        if (p.loop) {
            p.seq_out += !piece;
            p.sent_at = now;
            if (p.snap_chunks) --p.snap_chunks;
            // simulated loss spares snapshot chunks (else a big build could never arrive whole at 1 in 5)
            const bool snap = m.size() > 3 && (m[3] == wire::SNAP_BEGIN || m[3] == wire::SNAP_COMPS || m[3] == wire::SNAP_END);
            if (snap || !(g_sim_drop_n > 0 && rnd() % uint32_t(g_sim_drop_n) == 0)) g_loop_h2c.push_back({now + ULONGLONG(g_sim_delay_ms), std::move(m)});
            p.out.pop_front();
            continue;
        }
        if (used >= budget || !g_sdk_ok) return used;
        swml_handle op = 0;
        const swml_result res = swml2::send(p.sp, kTopicH2C, m.data(), uint32_t(m.size()), op);
        if (res == SWML_OK) {
            p.seq_out += !piece, ++used, p.sent_at = now;
            if (p.snap_chunks) --p.snap_chunks;
            p.out.pop_front();
            continue;
        }
        if (res == SWML_LIMIT) return -1; // the shared queue is full: everyone waits for the next tick
        swlog("net: send to builder %u failed (%d): it starts over", p.builder, int(res));
        p.out.clear(), p.want.clear(), p.snap_chunks = 0;
        p.welcomed = false;
        return used;
    }
}
// The host's network work for one tick: messages in, peers polled, permissions refreshed, queues sent.
ULONGLONG g_poll_at = 0, g_commit_at = 0;
void host_tick(const Host& h) {
    loop_peer().builder = kLocalBuilder;
    ULONGLONG now = GetTickCount64();
    // from the host's own player (loopback)
    while (!g_loop_c2h.empty() && g_loop_c2h.front().at <= now) {
        std::vector<uint8_t> b = std::move(g_loop_c2h.front().b);
        g_loop_c2h.pop_front();
        host_receive(h, loop_peer(), b);
    }
    // from remote players
    std::vector<InMsg> in;
    {
        std::lock_guard<std::mutex> lk(g_in_mu);
        in.swap(g_in_c2h);
        g_in_h2c.clear(); // host to player: not for the host
    }
    for (InMsg& m : in) {
        const uint64_t steam = steam_of(m.peer);
        // Players are known by SteamID; anything else could be taken for a dedicated server's own entry (SteamID 0, admin).
        if (!steam || !is_steam_id(m.peer)) continue;
        Peer* p = peer_by_steam(steam);
        if (!p) {
            if (g_peers.size() >= 64) continue;
            Peer np;
            np.steam = steam, np.sp = m.peer;
            auto it = g_builder_of.find(steam);
            if (it == g_builder_of.end()) {
                if (g_builder_of.size() >= 1024) continue;
                it = g_builder_of.emplace(steam, g_next_builder++).first;
            }
            np.builder = it->second;
            if (np.builder == kLocalBuilder || np.builder == kNobody) continue; // never runs as the host's player
            g_peers.push_back(np);
            p = &g_peers.back();
            swlog("net: remote player %016llx is builder %u", static_cast<unsigned long long>(steam), np.builder);
        }
        if (!same_endpoint(p->sp, m.peer)) { // reconnected or lagged: a new endpoint, a fresh start
            p->sp = m.peer;
            p->out.clear(), p->want.clear(), p->snap_chunks = 0;
            if (p->welcomed) p->welcomed = false, refuse(*p, true, 0, "resync");
        }
        p->seen = now, p->absent_since = 0;
        host_receive(h, *p, m.b);
    }
    now = GetTickCount64(); // again, as client_tick does: the requests above stamped files later than the first reading
    // peers that are gone: after 10 s their builder slot leaves the sessions (their undo list stays for a return)
    if (now >= g_poll_at) {
        g_poll_at = now + 250;
        std::vector<swml_peer> list;
        const bool listed = g_sdk_ok && swml2::peers(list) == SWML_OK;
        for (size_t i = 0; i < g_peers.size();) {
            Peer& p = g_peers[i];
            if (p.loop || !listed) { ++i; continue; }
            const swml_peer* cur = nullptr;
            for (const swml_peer& sp : list)
                if (steam_of(sp) == p.steam) cur = &sp;
            if (cur && !same_endpoint(*cur, p.sp)) {
                p.sp = *cur, p.out.clear(), p.want.clear(), p.snap_chunks = 0;
                if (p.welcomed) p.welcomed = false, refuse(p, true, 0, "resync");
            }
            if (cur) { p.absent_since = 0; ++i; continue; }
            if (!p.absent_since) p.absent_since = now;
            if (now - p.absent_since < 10000) { ++i; continue; }
            swlog("net: builder %u left", p.builder);
            for (auto& s : g_sessions) {
                auto& b = s->builders;
                b.erase(std::remove(b.begin(), b.end(), p.builder), b.end());
            }
            g_peers.erase(g_peers.begin() + ptrdiff_t(i));
        }
        // permissions and career locks: a change goes out
        const uint32_t uh = hash_bytes(unlocked_bits());
        for (Peer& p : g_peers) {
            drop_old_files(p, now);
            if (!p.welcomed || now < p.perm_at) continue;
            p.perm_at = now + 1000;
            const uint8_t bits = perm_bits(uintptr_t(h.net), p);
            if (bits != p.bits || uh != p.unlocked_hash) {
                p.bits = bits, p.unlocked_hash = uh;
                queue(p, perms_msg(wire::PERMS, p));
            }
        }
    }
    if (now >= g_commit_at) g_commit_at = now + 50, commit(); // requests commit at once; the rest (respawns) 20 a second
    if (const bool o = others_connected(uintptr_t(h.net)); o != g_remotes) {
        g_remotes = o;
        swlog("respawn wait: %s", o ? "other players connected, longer for big builds" : "alone, short");
    }
    g_respawn_floor = g_remotes ? g_respawn_min_ms : 0;
    // send: the loopback in full (with the simulated delay and loss); remote peers share the budget, round robin
    drain(loop_peer(), 0, now);
    const size_t n = g_peers.size() - 1;
    if (n == 0) return;
    int active = 0;
    for (size_t i = 1; i < g_peers.size(); ++i) active += !g_peers[i].out.empty() || !g_peers[i].want.empty();
    int budget = kSendsPerTick;
    const int share = std::max(1, kSendsPerTick / std::max(1, active));
    g_rr = (g_rr + 1) % n;
    // first a fair share each, then what is left to whoever still has messages (same rotating order)
    for (int pass = 0; pass < 2 && budget > 0; ++pass)
        for (size_t k = 0; k < n && budget > 0; ++k) {
            Peer& p = g_peers[1 + (g_rr + k) % n];
            const int used = drain(p, pass == 0 ? std::min(share, budget) : budget, now);
            if (used < 0) { budget = 0; break; }
            budget -= used;
        }
}
} // namespace coop
bool ready_for_players(const Host& h, uint32_t gid) {
    if (!g_remotes) return true;
    if (!coop::g_ready_ok || !g_peer_ok) return false; // (watch_copies stops waiting by itself)
    std::vector<uint32_t> vids;
    for_group_vehicles(h.app + kAppScene, gid, [&](uintptr_t rec) { vids.push_back(rdv<uint32_t>(rec + kRecId)); });
    return coop::all_ready(uintptr_t(h.net), vids);
}
bool local_char_pos(uintptr_t app, double out[3]) { // this machine's own player
    __try {
        const uintptr_t lp = rd(app + kAppLocalPlayer), slot = lp && rdv<uint32_t>(lp) == 4 ? rd(lp + 0x90) : 0, ch = slot ? rd(slot) : 0;
        if (!ch || rd(ch) != game_base() + g_addr.vt_character) return false;
        memcpy(out, reinterpret_cast<const double*>(ch + kCharPos), 3 * sizeof(double));
        return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
std::vector<std::array<double, 3>> people(const Host& h) {
    std::vector<std::array<double, 3>> v;
    std::array<double, 3> p;
    if (!g_dedicated && local_char_pos(h.app, p.data())) v.push_back(p);
    uintptr_t peers[256]; // the game's own list: players without Build Mode, too
    for (int i = 0, n = coop::game_peers(uintptr_t(h.net), peers); i < n; ++i)
        if (coop::peer_char_pos(h.app, peers[i], p.data())) v.push_back(p);
    return v;
}
uint64_t owner_id(uint16_t who) {
    if (who == kLocalBuilder) return owners::kHost;
    for (const auto& [steam, b] : coop::g_builder_of)
        if (b == who) return steam;
    return 0;
}
const char* save_refused(const Session& s, uint16_t who) { return coop::save_refused(s, who); }
// Who may remove a vehicle whatever the checks say: the host's own player and admins; its owner too, unless it is
// `special` (a mission's, or marked as not editable).
bool may_force(uint16_t who, uint32_t gid, bool special) {
    if (who == kLocalBuilder) return true;
    for (const coop::Peer& p : coop::g_peers)
        if (!p.loop && p.builder == who && (p.bits & wire::kAdmin)) return true;
    const uint64_t o = owners::of(gid);
    return !special && o && o == owner_id(who);
}
namespace coop {
// The world changed (or the host role ended): every session, peer and replica is gone.
void host_reset() {
    g_sent.clear();
    for (Peer& p : g_peers) p.out.clear(), p.want.clear(), p.snap_chunks = 0, p.welcomed = false, p.replies.clear();
    g_peers.erase(std::remove_if(g_peers.begin(), g_peers.end(), [](const Peer& p) { return !p.loop; }), g_peers.end());
    g_builder_of.clear();
    g_next_builder = 1;
    g_loop_h2c.clear();
    g_epoch = g_epoch * 1664525u + 1013904223u + uint32_t(GetTickCount64());
    if (!g_epoch) g_epoch = 1;
}

// Notes for a session's builders: remote ones get a NOTE message (the host's own player sees it directly).
void note(uint16_t builder, const char* text) {
    for (Peer& p : g_peers)
        if (!p.loop && p.builder == builder) {
            wire::Writer w;
            wire::put_header(w, wire::NOTE, g_epoch, 0);
            w.str(text);
            queue(p, std::move(w.b));
        }
}
// Build Mode turned itself off here: the last thing it sends, so nobody waits for an answer.
void say_off() {
    for (Peer& p : g_peers) { // (a remote player has only its own)
        if (p.loop) continue;
        p.out.clear(), p.want.clear();
        note(p.builder, "Build Mode stopped on the host after a fault: it works again once the host has restarted");
        drain(p, 4, GetTickCount64());
    }
}
void tell_off() {
    __try { say_off(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// =====================================================================================================================
// player side (every player, the host's own one through the loopback)
// =====================================================================================================================
struct Replica {
    uint32_t id = 0;
    wire::Image img;
    Model m;
    std::vector<Comp> removed;
    std::vector<Vox> clash; // a refused release of this player: the cells inside another vehicle, for a while
    ULONGLONG clash_until = 0;
    bool stale = false; // img is newer than m (built again after the tick's messages: a big change comes in many)
};
std::map<uint32_t, Replica> g_reps;
std::map<uint32_t, wire::SnapBuild> g_snaps;
std::map<uint32_t, ULONGLONG> g_snap_at; // when each snapshot being assembled began
std::unordered_map<uint32_t, std::pair<uint32_t, ULONGLONG>> g_linger; // gid -> (session, until): copies just replaced
struct Pending {
    bool active = false;
    uint32_t id = 0;
    Op op = Op::start;
    bool force = false;
    bool quiet = false; // sent by the mod itself (re-joining your build): no message, build mode stays as it is
    uint32_t session = 0;
    uint32_t vid = 0; // pull, scrap: the vehicle
    ULONGLONG at = 0, first_at = 0;
    int tries = 0;
    int slot = 0; // eyedrop: the colour key lit when it was sent
    std::vector<uint8_t> msg;
};
struct Client {
    bool host_role = false;  // this machine is the host: talks to it through the loopback
    bool synced = false;     // the WELCOME to the latest HELLO came
    uint32_t epoch = 0, seq_in = 0, seq_out = 0;
    uint32_t hello_nonce = uint32_t(GetTickCount64()) * 2246822519u; // from a random start, like request ids
    uint32_t synced_nonce = 0;
    // Request ids: from a random start, so a player who resets (another world, rejoining within the host's 10 s grace)
    // never repeats an id the host still remembers an answer for.
    uint32_t next_req = (uint32_t(GetTickCount64()) * 2654435761u) | 1u;
    uint16_t builder = kNobody;
    uint8_t bits = 0;
    std::string host_version;
    ULONGLONG hello_at = 0, hello_wait = 2000, since = 0, peers_at = 0, regen_at = 0, join_at = 0;
    bool have_host = false, told_no_peer = false, told_no_welcome = false, welcomed_once = false, told_refused = false;
    swml_peer host{};
    Pending pend;
    struct Puff { uint32_t part = 0; uint16_t what = 0; float cover = 1; }; // cover: how much of the face, 0..1
    struct Coat { uint32_t session, stroke, rgb; std::vector<Puff> faces; };
    std::deque<Coat> coats;   // sprayed here and not sent yet
    Coat sent_coat{};         // on its way: this player sees both at once, before the host's answer
    ULONGLONG coat_at = 0;
    bool sent_seen = false;   // the host's list already has it (its answer comes a message later)
    uint32_t paint_rev = 0;   // counts changes of the two
    bool late = false;        // a wire waits to be sent (wiring.inc: send_late_wire)
    size_t late_coats = 0;    // ... after this many of `coats`, which were sprayed before it was made
    struct Setting { uint32_t session, part; uint16_t key; std::string text; };
    std::deque<Setting> sets; // settings changed here and not sent yet
    Setting sent_set{};       // on its way
    uint32_t defer_release = 0, defer_flush = 0; // End / Esc while a request was on its way: sent after its answer
    bool defer_force = false;
    bool release_after_open = false; // End while a start / pull / join was on its way: release that build once it opens
    ULONGLONG release_on_adopt = 0;  // ... and that request went unanswered: release the build if it turns up (until then)
    ULONGLONG last_rx = 0;           // the last message from the host (it PINGs every 2 s: silence means trouble)
    // A vehicle file going to the host (up: packed, `have` is how far the host has it, `sent` how far it was sent) and one
    // coming from it (down: `sent` was asked for).
    struct Up { uint32_t id = 0, raw = 0, sum = 0, have = 0, sent = 0; std::string z; ULONGLONG at = 0; } up;
    struct Down { uint32_t id = 0, size = 0, raw = 0, sum = 0, sent = 0; Pieces p; ULONGLONG at = 0; int tries = 0; } down;
} g_cl;
uint32_t g_my_session = 0; // the build this player works on (0 none); kept while its replica is being fetched again
ULONGLONG g_release_refused = 0;

// ---- the parts from mods, the player's end: the host's numbers and what they are here ----
struct HostKind { wire::WKind k; int here = -1; bool bad = false; int tries = 0; }; // tries: asked for in vain // here: its number in this pool, -1 its shape isn't here
std::map<uint16_t, HostKind> g_kinds;
struct ShapeIn { uint32_t size = 0, raw = 0; Pieces p; };
std::map<uint16_t, ShapeIn> g_shapes; // those asked for; the pieces that came stay when others are lost
ULONGLONG g_shape_at = 0, g_ask_at = 0, g_kinds_at = 0; // the last request or piece; the last request; when the first kind came
int g_from_hosts = 0;                 // shapes taken from hosts since the game started
constexpr int kMostFromHosts = 512;   // (they stay for good: a host can't fill the room up)
const parts::PartDef* def_of(uint16_t part) {
    if (const parts::PartDef* c = chips::from_code(part)) return c;
    if (part < parts::kPartCount) return &parts::kParts[part];
    if (g_cl.host_role) return parts::valid(part) ? &parts::at(part) : &g_unknown_def;
    const auto k = g_kinds.find(part);
    return k != g_kinds.end() && k->second.here >= 0 ? &parts::at(k->second.here) : &g_unknown_def;
}
// The host's number for a part of this pool, -1 it has none.
int host_number(int part) {
    if (g_cl.host_role || part < parts::kPartCount) return part;
    int n = -1;
    for (const auto& [num, k] : g_kinds)
        if (k.here == part && (n < 0 || k.k.open)) n = num;
    return n;
}
// The panel, the prices and the builds follow the host's list. shapes: some came, or stand for something else now.
void kinds_changed(bool shapes) {
    std::unordered_map<std::string, int> list;
    for (int i = parts::kPartCount; i < parts::kAll; ++i) g_part_vis[i].store(0), money::g_cost[i].store(-1);
    for (const bool open : {true, false})
        for (const auto& [n, k] : g_kinds)
            if (k.here >= 0 && (k.k.open != 0) == open && list.emplace(k.k.name, k.here).second)
                g_part_vis[k.here].store(k.k.open), money::g_cost[k.here].store(k.k.price);
    if (shapes)
        for (auto& [id, rep] : g_reps) rep.stale = true;
    mods_from_host(std::move(list));
}
void kinds_again() { // this game read its own list: the prices and locks are the host's again
    if (!g_cl.host_role && !g_kinds.empty()) kinds_changed(false);
}
void on_kinds(const std::vector<wire::WKind>& v) {
    bool shapes = false;
    if (g_kinds.empty()) g_kinds_at = GetTickCount64();
    for (const wire::WKind& k : v) {
        if (k.n < parts::kPartCount || k.n >= parts::kAll) continue;
        HostKind& h = g_kinds[k.n];
        if (h.k.print != k.print || h.k.name != k.name) h.here = modpool::find(k.name, k.print), h.bad = false, h.tries = 0, g_shapes.erase(k.n), shapes = true;
        h.k = k;
    }
    kinds_changed(shapes);
}
void on_shape(const wire::WShape& s) {
    const auto k = g_kinds.find(s.n);
    if (k == g_kinds.end() || k->second.here >= 0 || k->second.bad) return;
    const auto asked = g_shapes.find(s.n);
    if (asked == g_shapes.end()) return;
    ShapeIn& in = asked->second;
    g_shape_at = GetTickCount64(), k->second.tries = 0;
    if (in.size != s.size || in.raw != s.raw) in = {s.size, s.raw, {}};
    in.p.add(s.size, s.at, s.bytes);
    if (in.p.have < in.size) return;
    std::string raw;
    modpool::Shape shape;
    HostKind& h = k->second;
    if (pack::unsqueeze(in.p.got, in.raw, raw) && modpool::from_bytes(raw, shape) && shape.id == h.k.name && modpool::print_of(shape) == h.k.print && g_from_hosts < kMostFromHosts) h.here = modpool::add(shape);
    g_shapes.erase(s.n);
    if (h.here < 0) { h.bad = true, swlog("mod parts: the host's %s can't be shown here", h.k.name.c_str()); return; }
    ++g_from_hosts;
    swlog("mod parts: %s \"%s\" came from the host", h.k.name.c_str(), shape.title.c_str());
    kinds_changed(true);
}
bool kinds_missing() { // this game's own list may have them
    if (g_cl.host_role) return false;
    return std::any_of(g_kinds.begin(), g_kinds.end(), [](const auto& k) { return k.second.here < 0 && !k.second.bad; });
}
bool transmit(std::vector<uint8_t> m, bool file);
void kinds_tick(ULONGLONG now) {
    if (g_cl.host_role || !g_cl.synced || !kinds_missing()) return;
    static int seen = 0;
    if (parts::count() != seen) { // the game's list was read
        seen = parts::count();
        bool any = false;
        for (auto& [n, k] : g_kinds)
            if (k.here < 0 && (k.here = modpool::find(k.k.name, k.k.print)) >= 0) any = true, g_shapes.erase(n);
        if (any) { kinds_changed(true); return; }
    }
    if (money::g_def_cost.empty() && now - g_kinds_at < 5000) return; // (not read yet)
    if (!g_shapes.empty() ? now - g_shape_at < 1500 : now - g_ask_at < 300) return; // (the host takes one in 200 ms)
    std::vector<uint16_t> want;
    for (auto& [n, k] : g_kinds)
        if (k.here < 0 && !k.bad && want.size() < wire::kMaxAsk) {
            if (++k.tries > 40) k.bad = true, g_shapes.erase(n);
            else want.push_back(n);
        }
    if (want.empty()) return;
    for (const uint16_t n : want) g_shapes[n];
    g_shape_at = g_ask_at = now;
    wire::Writer w;
    wire::put_header(w, wire::KGET, g_cl.epoch, 0);
    wire::put_ask(w, want);
    transmit(std::move(w.b), false);
}
Comp from_wcomp(const wire::WComp& w) {
    Comp c{def_of(w.part), {}, w.t, {w.x, w.y, w.z}};
    memcpy(c.R, wire::rotations().m[w.rot < 24 ? w.rot : 0], sizeof c.R);
    c.pending = (w.flags & wire::kPending) != 0, c.write_child = (w.flags & wire::kWriteChild) != 0;
    c.id = w.id, c.body = w.body, c.child_body = w.child_body, c.by = w.by;
    return c;
}
uint32_t g_rebuilds = 1; // counts rebuild (the wiring tool lists the nodes again)
void rebuild(Replica& r) {
    ++g_rebuilds;
    if (memcmp(r.m.anchor, r.img.anchor, sizeof r.m.anchor)) { // it moved: what was inside another vehicle may not be now
        r.clash.clear(), r.clash_until = 0;
        if (r.id == g_my_session) g_release_refused = 0;
    }
    r.m.comps.clear();
    r.m.comps.reserve(r.img.comps.size());
    for (const wire::WComp& w : r.img.comps) r.m.comps.push_back(from_wcomp(w));
    if (!r.img.nodes.empty()) { // in order of part
        std::unordered_map<uint32_t, std::vector<OwnNode>> of;
        for (const wire::WNode& n : r.img.nodes) of[n.part].push_back({n.at[0], n.at[1], n.at[2], uint8_t(n.kind & 0x3f), uint8_t(n.kind >> 7), (n.kind & 0x40) != 0, n.label});
        for (Comp& c : r.m.comps)
            if (const auto k = of.find(c.id); k != of.end()) c.nodes = std::make_shared<const std::vector<OwnNode>>(std::move(k->second));
    }
    memcpy(r.m.anchor, r.img.anchor, sizeof r.m.anchor);
    rebuild_occ(r.m);
    r.removed.clear();
    for (const wire::WComp& w : r.img.removed) r.removed.push_back(from_wcomp(w));
}
void linger_gids(const wire::Image& im, const std::vector<uint32_t>& now_gids) {
    const ULONGLONG until = GetTickCount64() + 10000;
    for (uint32_t g : im.gids)
        if (std::find(now_gids.begin(), now_gids.end(), g) == now_gids.end()) g_linger[g] = {im.session, until};
}
const Replica* my_rep() {
    if (!g_my_session) return nullptr;
    auto it = g_reps.find(g_my_session);
    return it == g_reps.end() ? nullptr : &it->second;
}
Replica* my_rep_mut() { return const_cast<Replica*>(my_rep()); }
// The session a group belongs to (a build's current copy, or one replaced in the last 10 s), 0 none.
uint32_t session_of_gid(uint32_t gid) {
    if (!gid) return 0;
    for (const auto& [id, r] : g_reps)
        if (std::find(r.img.gids.begin(), r.img.gids.end(), gid) != r.img.gids.end()) return id;
    const auto it = g_linger.find(gid);
    return it != g_linger.end() && GetTickCount64() < it->second.second && g_reps.count(it->second.first) ? it->second.first : 0; // (an ended build's copies: the host says)
}
std::vector<uint32_t> rep_groups(const Replica* r) {
    std::vector<uint32_t> g;
    if (!r) return g;
    g = r->img.gids;
    const ULONGLONG now = GetTickCount64();
    for (const auto& [gid, v] : g_linger)
        if (v.first == r->id && now < v.second) g.push_back(gid);
    return g;
}
bool is_mine(const Replica& r) {
    return std::find(r.img.builders.begin(), r.img.builders.end(), g_cl.builder) != r.img.builders.end();
}
// "Syncing": this player has a build whose replica isn't here (yet, or again), or the host hasn't welcomed it.
bool syncing() { return !g_cl.synced || (g_my_session && !my_rep()); }

bool transmit(std::vector<uint8_t> m, bool file = false) { // file: a piece of a vehicle file, which is sent again anyway
    set_seq(m, g_cl.seq_out);
    if (g_cl.host_role) {
        ++g_cl.seq_out;
        if (file && g_sim_drop_n > 0 && rnd() % uint32_t(g_sim_drop_n) == 0) return true;
        g_loop_c2h.push_back({GetTickCount64() + ULONGLONG(g_sim_delay_ms), std::move(m)});
        return true;
    }
    if (!g_cl.have_host || !g_sdk_ok) return false;
    swml_handle op = 0;
    const swml_result r = swml2::send(g_cl.host, kTopicC2H, m.data(), uint32_t(m.size()), op);
    if (file && r == SWML_LIMIT) return false; // the queue is full: the next tick
    ++g_cl.seq_out;
    if (r != SWML_OK) swlog("net: send to the host failed (%d)", int(r));
    return r == SWML_OK;
}

// ---- vehicle files, the player's end ----
void file_came(std::string xml); // files.inc: a saved build arrived
void file_lost(const char* why);
constexpr ULONGLONG kAgainMs = 400;
bool up_done() { return g_cl.up.id && g_cl.up.have == g_cl.up.z.size(); }
void send_file(const std::string& xml, std::string z = {}) { // starts at once, while the player still looks for a place for it (z: squeezed already)
    static uint32_t next = uint32_t(GetTickCount64()) * 2246822519u;
    if (!++next) ++next;
    g_cl.up = {next, uint32_t(xml.size()), pack::sum(xml), 0, 0, z.empty() ? pack::squeeze(xml) : std::move(z), 0};
}
void file_tick(ULONGLONG now) {
    if (!g_cl.synced) return;
    if (Client::Up& u = g_cl.up; u.id && !up_done() && (g_cl.host_role || g_cl.bits & wire::kCanBuild)) { // (the host takes none from others)
        const uint32_t size = uint32_t(u.z.size()), ahead = uint32_t(wire::kChunk) * 64;
        if (now - u.at > kAgainMs && (u.sent == size || u.sent >= u.have + ahead)) u.sent = u.have, u.at = now; // some got lost: again from where the host is
        for (int n = g_cl.host_role ? 64 : 12; n > 0 && u.sent < size && u.sent < u.have + ahead; --n) {
            wire::Writer w;
            wire::put_header(w, wire::XPUT, g_cl.epoch, 0);
            wire::put_put(w, {u.id, size, u.raw, u.sum, u.sent, u.z.substr(u.sent, wire::kChunk)});
            if (!transmit(std::move(w.b), true)) break;
            u.at = now;
            u.sent += uint32_t(wire::piece(size, u.sent));
        }
    }
    if (Client::Down& d = g_cl.down; d.id) {
        const uint32_t have = uint32_t(d.p.have), step = uint32_t(wire::kChunk) * wire::kMaxGet;
        if (now - d.at > kAgainMs) { // nothing came for a while: some got lost
            if (++d.tries > 40) { d = {}; file_lost("the host stopped sending the vehicle"); return; }
            d.sent = have, d.at = now;
        }
        if (d.sent < d.size && d.sent <= have + step / 2) { // the next lot before the last one is all here
            wire::Writer w;
            wire::put_header(w, wire::XGET, g_cl.epoch, 0);
            wire::put_get(w, {d.id, d.sent, uint8_t(wire::kMaxGet)});
            if (transmit(std::move(w.b), true)) d.sent = std::min(d.size, d.sent + step);
        }
    }
}
void on_ack(const wire::WAck& a) {
    Client::Up& u = g_cl.up;
    if (a.id != u.id || a.have > u.z.size() || (a.have % wire::kChunk && a.have != u.z.size())) return;
    u.have = a.have; // (less than before: the host forgot what it had)
    if (u.sent < u.have || !u.have) u.sent = u.have;
}
void on_data(const wire::WData& f) {
    Client::Down& d = g_cl.down;
    if (!f.id || f.id != d.id) return;
    const size_t was = d.p.have;
    d.p.add(d.size, f.at, f.bytes);
    d.at = GetTickCount64();
    if (d.p.have != was) d.tries = 0;
    if (d.p.have < d.size) return;
    std::string xml;
    const bool ok = pack::unsqueeze(d.p.got, d.raw, xml) && pack::sum(xml) == d.sum;
    d = {};
    if (ok) file_came(std::move(xml));
    else file_lost("the vehicle arrived broken");
}
// HELLO: the replicas it still has (your own build first; any it can't list are dropped and come again whole).
void send_hello() {
    wire::WHello h;
    h.nonce = ++g_cl.hello_nonce;
    if (!h.nonce) h.nonce = ++g_cl.hello_nonce;
    h.version = BM_VERSION;
    if (const auto it = g_reps.find(g_my_session); it != g_reps.end()) h.have.push_back({it->first, it->second.img.rev});
    for (auto it = g_reps.begin(); it != g_reps.end();) {
        if (it->first == g_my_session) { ++it; continue; }
        if (h.have.size() < wire::kMaxHelloReps) h.have.push_back({it->first, it->second.img.rev}), ++it;
        else it = g_reps.erase(it);
    }
    wire::Writer w;
    wire::put_header(w, wire::HELLO, g_cl.epoch, 0);
    wire::put_hello(w, h);
    g_cl.synced = false;
    g_cl.seq_out = 0;
    g_snaps.clear(), g_snap_at.clear();
    transmit(std::move(w.b));
    g_cl.hello_at = GetTickCount64() + g_cl.hello_wait;
    g_cl.hello_wait = std::min<ULONGLONG>(g_cl.hello_wait * 2, 8000); // 2, 4, 8, 8 s while no answer comes
}
void resync(const char* why) {
    if (!g_cl.synced) return;
    swlog("net: resync (%s)", why);
    g_cl.hello_wait = 2000;
    send_hello();
}

// Requests: one at a time; resent with the same id every 2 s while in step with the host (given up after 3 tries),
// held while catching up (resent once welcomed; given up after 15 s).
void finish_pending(bool ok, const wire::WReply* r); // build_mode.cpp: acts on the answer
bool send_req(const Req& q, uint32_t aim_id = 0, bool quiet = false) {
    if (g_cl.pend.active) return false;
    if (!g_cl.synced) {
        if (!quiet) say("waiting for the host (Build Mode co-op)");
        return false;
    }
    wire::WReq w;
    w.req_id = g_cl.next_req++, w.op = uint8_t(q.op), w.session = q.session, w.part = q.part;
    const int ri = wire::rot_index(q.R);
    w.rot = uint8_t(ri < 0 ? 0 : ri), w.t = q.t;
    w.vp[0] = q.vp.x, w.vp[1] = q.vp.y, w.vp[2] = q.vp.z, w.cell[0] = q.cell.x, w.cell[1] = q.cell.y, w.cell[2] = q.cell.z;
    w.axis = uint8_t(q.axis), w.out = int8_t(q.out);
    w.has_anchor = q.op == Op::start || q.op == Op::load;
    if (w.has_anchor) memcpy(w.anchor, q.anchor, sizeof w.anchor);
    w.vid = q.vid, w.force = q.force, w.aim_id = aim_id;
    w.drag = q.drag, w.end[0] = q.end.x, w.end[1] = q.end.y, w.end[2] = q.end.z;
    w.sym = uint8_t(q.sym.mode), w.sym_c2 = q.sym.c2;
    const auto rit = q.session ? g_reps.find(q.session) : g_reps.end();
    w.rev = rit != g_reps.end() ? rit->second.img.rev : 0;
    wire::Writer wr;
    wire::put_header(wr, wire::REQ, g_cl.epoch, 0);
    wire::put_req(wr, w);
    Pending& p = g_cl.pend;
    p = Pending{};
    p.active = true, p.id = w.req_id, p.op = q.op, p.force = q.force, p.quiet = quiet, p.session = q.session, p.vid = q.vid;
    if (!quiet && (q.op == Op::start || q.op == Op::pull || q.op == Op::join || q.op == Op::load)) g_cl.release_on_adopt = 0; // a new choice
    p.at = p.first_at = GetTickCount64(), p.msg = wr.b;
    transmit(std::move(wr.b));
    return true;
}
bool busy() { return g_cl.pend.active; }
// Paint or a wire waiting to be sent: End, Esc and undo wait for it like for a request on its way.
bool unsent() { return !g_cl.coats.empty() || g_cl.late || !g_cl.sets.empty(); }
void add_paint(uint32_t session, uint32_t stroke, uint32_t rgb, const std::vector<Client::Puff>& faces) {
    if (faces.empty()) return;
    if (g_cl.coats.empty() || g_cl.coats.back().stroke != stroke || g_cl.coats.back().rgb != rgb || g_cl.coats.back().session != session)
        g_cl.coats.push_back({session, stroke, rgb, {}});
    auto& f = g_cl.coats.back().faces;
    // Soft paint comes every tick while the button is down: more of it on a face that hasn't been sent yet is one puff.
    static std::unordered_map<uint64_t, size_t> at;
    at.clear();
    if (faces.front().cover < 1 || (!f.empty() && f.back().cover < 1))
        for (size_t i = 0; i < f.size(); ++i) at[uint64_t(f[i].part) << 16 | f[i].what] = i;
    for (const Client::Puff& p : faces) {
        const auto k = at.find(uint64_t(p.part) << 16 | p.what);
        if (k == at.end()) f.push_back(p);
        else f[k->second].cover = 1 - (1 - f[k->second].cover) * (1 - p.cover);
    }
    ++g_cl.paint_rev;
}
// Sends the next lot, at most ten a second (the host drops a player's 21st request in one). While anything is on its way
// the rest collects.
void coat_gone() {
    g_cl.coats.pop_front();
    if (g_cl.late_coats) --g_cl.late_coats;
}
void send_paint(ULONGLONG now) {
    auto rep = g_reps.end();
    while (!g_cl.coats.empty()) {
        rep = g_reps.find(g_cl.coats.front().session);
        if (rep != g_reps.end() && (is_mine(rep->second) || rep->first == g_my_session)) break;
        coat_gone(), ++g_cl.paint_rev; // that build is gone, or not this player's any more
    }
    if (g_cl.coats.empty() || !is_mine(rep->second) || busy() || (g_cl.late && !g_cl.late_coats) || !g_cl.synced || now - g_cl.coat_at < 100) return; // (not in its builders: joins again first)
    Client::Coat& c = g_cl.coats.front();
    wire::WSprayReq w;
    w.req_id = g_cl.next_req++, w.session = c.session, w.stroke = c.stroke, w.rgb = c.rgb;
    const size_t n = std::min(c.faces.size(), wire::kMaxFaces);
    g_cl.sent_coat = {c.session, c.stroke, c.rgb, {c.faces.begin(), c.faces.begin() + ptrdiff_t(n)}};
    g_cl.sent_seen = false;
    c.faces.erase(c.faces.begin(), c.faces.begin() + ptrdiff_t(n));
    for (const Client::Puff& p : g_cl.sent_coat.faces) w.faces.push_back({p.part, p.what, uint8_t(std::clamp(int(std::lround(p.cover * 255)), 1, 255))});
    if (c.faces.empty()) coat_gone();
    wire::Writer wr;
    wire::put_header(wr, wire::SPRAY, g_cl.epoch, 0);
    wire::put_spray(wr, w);
    Pending& p = g_cl.pend;
    p = Pending{};
    p.active = true, p.id = w.req_id, p.op = Op::spray, p.session = w.session;
    p.at = p.first_at = g_cl.coat_at = now, p.msg = wr.b;
    transmit(std::move(wr.b));
}
bool send_set(uint32_t session, uint32_t part, uint16_t key, const std::string& text) {
    if (g_cl.pend.active || !g_cl.synced) return false;
    wire::WSetReq w;
    w.req_id = g_cl.next_req++, w.session = session, w.part = part, w.key = key, w.text = text;
    wire::Writer wr;
    wire::put_header(wr, wire::SETPROP, g_cl.epoch, 0);
    wire::put_set(wr, w);
    Pending& p = g_cl.pend;
    p = Pending{};
    p.active = true, p.id = w.req_id, p.op = Op::set, p.session = session;
    p.at = p.first_at = GetTickCount64(), p.msg = wr.b;
    transmit(std::move(wr.b));
    return true;
}
void add_setting(uint32_t session, uint32_t part, uint16_t key, const std::string& text) {
    if (!g_cl.sets.empty()) // set again before it was sent
        if (Client::Setting& b = g_cl.sets.back(); b.session == session && b.part == part && b.key == key) { b.text = text; return; }
    g_cl.sets.push_back({session, part, key, text});
}
bool setting_waits(uint32_t part, uint16_t key) {
    if (g_cl.pend.active && g_cl.pend.op == Op::set && g_cl.sent_set.part == part && g_cl.sent_set.key == key) return true;
    return std::any_of(g_cl.sets.begin(), g_cl.sets.end(), [&](const Client::Setting& s) { return s.part == part && s.key == key; });
}
void send_settings() { // every tick, after paint
    if (g_cl.sets.empty() || busy() || !g_cl.synced || !g_cl.coats.empty()) return;
    const auto rep = g_reps.find(g_cl.sets.front().session);
    if (rep == g_reps.end() && g_cl.sets.front().session == g_my_session) return; // being fetched again
    if (rep == g_reps.end() || (!is_mine(rep->second) && rep->first != g_my_session)) { g_cl.sets.pop_front(); return; }
    if (!is_mine(rep->second)) return; // joins again first
    const Client::Setting& s = g_cl.sets.front();
    if (!send_set(s.session, s.part, s.key, s.text)) return;
    g_cl.sent_set = std::move(g_cl.sets.front());
    g_cl.sets.pop_front();
}
// End or Esc while a request is on its way: done right after its answer.
void defer_release(uint32_t session, bool force) { g_cl.defer_release = session, g_cl.defer_force = force; }
void defer_flush(uint32_t session) { g_cl.defer_flush = session; }

void say_note(const std::string& s) {
    if (!s.empty()) say("%s", s.c_str());
}
// The host's new list shows this player's paint before the answer to it comes: drawn twice, it would look too strong.
void see_own_paint(uint32_t sid, const wire::Image& was, const wire::Image& now) {
    if (!g_cl.pend.active || g_cl.pend.op != Op::spray || g_cl.pend.session != sid || g_cl.sent_seen) return;
    std::unordered_set<uint32_t> parts;
    for (const Client::Puff& p : g_cl.sent_coat.faces) parts.insert(p.part);
    auto shown = [&](const wire::Image& im) {
        std::vector<std::array<uint32_t, 3>> v;
        for (const wire::WSpray& w : im.sprayed)
            if (parts.count(w.part)) v.push_back({w.part, w.what, w.rgb});
        return v;
    };
    if (shown(was) != shown(now)) g_cl.sent_seen = true, ++g_cl.paint_rev;
}
void client_receive(const std::vector<uint8_t>& b) {
    wire::Reader r(b.data(), b.size());
    wire::Header hd;
    if (!wire::get_header(r, hd)) return;
    g_cl.last_rx = GetTickCount64();
    if (hd.kind == wire::WELCOME) {
        const uint32_t nonce = r.u32();
        wire::WPerms pm;
        if (!wire::get_perms(r, pm)) return;
        // The answer to one of the last HELLOs (an earlier one may answer first when the round trip is long). While in
        // step, only a newer one counts: the host started its stream over for it (deltas it repeats are skipped).
        if (uint32_t(g_cl.hello_nonce - nonce) >= 8) return;
        if (g_cl.synced && int32_t(nonce - g_cl.synced_nonce) <= 0) return;
        g_cl.synced_nonce = nonce;
        g_snaps.clear(), g_snap_at.clear(); // a fresh stream from the host: no half snapshot from before can finish
        if (g_cl.epoch && g_cl.epoch != hd.epoch) { // another world on the host: every replica is stale
            g_reps.clear(), g_snaps.clear(), g_snap_at.clear(), g_my_session = 0;
            g_cl.defer_release = g_cl.defer_flush = 0;
            g_cl.sets.clear(), g_cl.coats.clear(), g_cl.late = false, g_cl.late_coats = 0;
            g_kinds.clear(), g_shapes.clear();
            if (g_cl.pend.active) finish_pending(false, nullptr);
        }
        g_cl.epoch = hd.epoch, g_cl.seq_in = hd.seq + 1, g_cl.synced = true, g_cl.hello_wait = 2000;
        g_cl.builder = pm.builder, g_cl.bits = pm.bits, g_cl.host_version = pm.host_version;
        g_cl.told_refused = false;
        if (!g_cl.host_role) apply_host_locks(pm.unlocked), kinds_changed(false);
        g_shape_at = g_ask_at = 0; // (what is still missing is asked for at once)
        g_cl.welcomed_once = true;
        swlog("net: welcomed as builder %u (permissions %u, host %s)", pm.builder, pm.bits, pm.host_version.c_str());
        if (!g_cl.host_role && !(pm.bits & wire::kCanBuild)) say("Build Mode co-op: this host doesn't let you build");
        if (g_cl.pend.active && GetTickCount64() - g_cl.pend.first_at > 8000) { // too old to send again safely
            if (!g_cl.pend.quiet) say("the host didn't answer");
            finish_pending(false, nullptr);
        } else if (g_cl.pend.active) { // a request held while catching up: again, with the same id (the host answers once)
            g_cl.pend.at = GetTickCount64(), g_cl.pend.tries = 0;
            transmit(g_cl.pend.msg);
        }
        return;
    }
    if (hd.kind == wire::REFUSE) {
        const uint8_t retry = r.u8();
        const uint32_t nonce = r.u32();
        const std::string text = r.str();
        if (nonce == 0) { // unasked: the host lost track of this player
            if (g_cl.synced) resync("the host asked");
            return;
        }
        if (uint32_t(g_cl.hello_nonce - nonce) >= 8 || g_cl.synced) return;
        swlog("net: the host refused: %s", text.c_str());
        g_cl.hello_at = GetTickCount64() + (retry ? 3500 : 60000); // past the host's limit of one HELLO in 3 s
        g_cl.hello_wait = 2000;
        if (!retry && !g_cl.told_refused) g_cl.told_refused = true, say("Build Mode co-op: %s", text.c_str());
        return;
    }
    if (!g_cl.synced || hd.epoch != g_cl.epoch) return; // before the WELCOME (or another world): stale
    if (hd.kind == wire::XDATA) { // (not numbered)
        if (wire::WData d; wire::get_data(r, d)) on_data(d);
        return;
    }
    if (hd.kind == wire::KDATA) { // (nor this)
        if (wire::WShape s; !g_cl.host_role && wire::get_shape(r, s)) on_shape(s);
        return;
    }
    if (hd.seq != g_cl.seq_in) {
        swlog("net: message %u from the host, expected %u", hd.seq, g_cl.seq_in);
        resync("a message was lost");
        return;
    }
    ++g_cl.seq_in;
    switch (hd.kind) {
    case wire::PING: return;
    case wire::KINDS:
        if (std::vector<wire::WKind> v; !g_cl.host_role && wire::get_kinds(r, v)) on_kinds(v);
        return;
    case wire::PERMS: {
        wire::WPerms pm;
        if (!wire::get_perms(r, pm)) return;
        if ((pm.bits ^ g_cl.bits) & wire::kCanBuild && !g_cl.host_role)
            say(pm.bits & wire::kCanBuild ? "Build Mode co-op: you may build now" : "Build Mode co-op: the host no longer lets you build");
        g_cl.bits = pm.bits;
        if (!g_cl.host_role) apply_host_locks(pm.unlocked);
        return;
    }
    case wire::SNAP_BEGIN: case wire::SNAP_COMPS: case wire::SNAP_END: {
        wire::Reader peek(b.data() + wire::kHeader, b.size() - wire::kHeader);
        const uint32_t sid = peek.u32();
        if (hd.kind == wire::SNAP_BEGIN) {
            if (g_snaps.size() >= 64 && !g_snaps.count(sid)) { resync("too many snapshots at once"); return; }
            g_snap_at[sid] = GetTickCount64();
        } else if (!g_snaps.count(sid)) {
            resync("a snapshot without its start");
            return;
        } else {
            g_snap_at[sid] = GetTickCount64(); // the timeout is for a stalled snapshot, not a long one
        }
        wire::SnapBuild& sb = g_snaps[sid];
        const int res = wire::feed_snapshot(sb, hd.kind, r);
        if (res < 0) { g_snaps.erase(sid), g_snap_at.erase(sid); resync("a bad snapshot"); return; }
        if (res == 0) return;
        Replica& rep = g_reps[sid];
        const wire::Image old = rep.img;
        rep.id = sid;
        rep.img = std::move(sb.im);
        g_snaps.erase(sid), g_snap_at.erase(sid);
        linger_gids(old, rep.img.gids);
        see_own_paint(sid, old, rep.img);
        rep.stale = true;
        if (g_selftest && g_cl.host_role) {
            const auto it = g_sent.find(sid);
            if (it != g_sent.end() && it->second.img.rev == rep.img.rev && wire::checksum(it->second.img) != wire::checksum(rep.img))
                swlog("selftest: session %u snapshot rev %u differs from the host", sid, rep.img.rev);
        }
        return;
    }
    case wire::DELTA: {
        const uint32_t sid = r.u32(), rev = r.u32();
        auto it = g_reps.find(sid);
        if (it != g_reps.end() && int32_t(rev - it->second.img.rev) <= 0) return; // one this replica already has (a replay)
        if (it == g_reps.end() || rev != it->second.img.rev + 1) { resync("a delta out of step"); return; }
        wire::Image next = it->second.img;
        if (!wire::apply_diff(r, next)) { resync("a delta that doesn't apply"); return; }
        next.rev = rev;
        linger_gids(it->second.img, next.gids);
        see_own_paint(sid, it->second.img, next);
        it->second.img = std::move(next);
        it->second.stale = true;
        if (g_selftest && g_cl.host_role) {
            const auto st = g_sent.find(sid);
            if (st != g_sent.end() && st->second.img.rev == rev && wire::checksum(st->second.img) != wire::checksum(it->second.img))
                swlog("selftest: session %u rev %u differs from the host", sid, rev);
        }
        return;
    }
    case wire::END: {
        const uint32_t sid = r.u32();
        auto it = g_reps.find(sid);
        if (it != g_reps.end()) {
            linger_gids(it->second.img, {});
            g_reps.erase(it);
        }
        g_snaps.erase(sid), g_snap_at.erase(sid);
        if (g_my_session == sid) {
            g_my_session = 0;
            // The host sends END before the reply, so this player's own request is still pending here. A remove or
            // undo that lost the race with someone else's release is told apart by its answer (finish_pending).
            const bool own = g_cl.pend.active && g_cl.pend.session == sid &&
                             (g_cl.pend.op == Op::release || g_cl.pend.op == Op::remove || g_cl.pend.op == Op::undo || g_cl.pend.op == Op::redo);
            if (!own) build_ended_by_other();
        }
        if (g_cl.defer_release == sid) g_cl.defer_release = 0;
        if (g_cl.defer_flush == sid) g_cl.defer_flush = 0;
        return;
    }
    case wire::NOTE: say_note(r.str()); return;
    case wire::XACK: if (wire::WAck a; wire::get_ack(r, a)) on_ack(a); return;
    case wire::REPLY: {
        wire::WReply rp;
        if (!wire::get_reply(r, rp)) return;
        if (!g_cl.pend.active || rp.req_id != g_cl.pend.id) return; // an old one
        finish_pending(true, &rp);
        return;
    }
    default: return;
    }
}
// The player side's network work for one tick (host or client).
void client_tick(uintptr_t net) {
    ULONGLONG now = GetTickCount64();
    if (!g_cl.since) g_cl.since = now;
    if (g_cl.host_role) {
        while (!g_loop_h2c.empty() && g_loop_h2c.front().at <= now) {
            std::vector<uint8_t> b = std::move(g_loop_h2c.front().b);
            g_loop_h2c.pop_front();
            client_receive(b);
        }
        if (g_sim_regen_s > 0 && g_cl.synced) { // a simulated reconnect: HELLO again, keeping the replicas
            if (!g_cl.regen_at) g_cl.regen_at = now + ULONGLONG(g_sim_regen_s) * 1000;
            if (now >= g_cl.regen_at) g_cl.regen_at = 0, resync("simulated reconnect");
        }
    } else {
        if (now >= g_cl.peers_at) { // the host's endpoint: a client sees only the host
            g_cl.peers_at = now + 250;
            std::vector<swml_peer> list;
            if (g_sdk_ok && swml2::peers(list) == SWML_OK) {
                bool found = false;
                const uint64_t host_steam = safe_u64(net + kNetLocalSteam);
                for (const swml_peer& p : list)
                    if (!found && (steam_of(p) == host_steam || list.size() == 1)) {
                        if (g_cl.have_host && !same_endpoint(p, g_cl.host)) { // a new endpoint: start over
                            g_cl.synced = false;
                            g_cl.hello_at = 0, g_cl.hello_wait = 2000;
                        }
                        g_cl.host = p, g_cl.have_host = true, found = true;
                    }
                if (!found && g_cl.have_host) g_cl.have_host = false, g_cl.synced = false;
            }
        }
        std::vector<InMsg> in;
        {
            std::lock_guard<std::mutex> lk(g_in_mu);
            in.swap(g_in_h2c);
            g_in_c2h.clear(); // player to host: not for a player
        }
        for (InMsg& m : in)
            if (g_cl.have_host && same_endpoint(m.peer, g_cl.host)) client_receive(m.b);
        if (!g_cl.have_host && !g_cl.told_no_peer && now - g_cl.since > 15000) {
            g_cl.told_no_peer = true;
            say("Build Mode co-op needs Network Fixes (with redundancy on) on the host and on every player");
            swlog("net: no SWML peer after 15 s");
        }
        if (g_cl.have_host && !g_cl.synced && !g_cl.welcomed_once && !g_cl.told_no_welcome && !g_cl.told_refused && now - g_cl.since > 20000) {
            g_cl.told_no_welcome = true;
            say("Build Mode co-op: the host doesn't run Build Mode %s (or runs another version)", BM_VERSION);
        }
    }
    for (auto& [id, rep] : g_reps)
        if (rep.stale) rebuild(rep), rep.stale = false;
    // Read the clock again: the receives above stamped times (last_rx, g_snap_at, pend.at) that may be later than the
    // first reading, and "now - stamp" is unsigned (a stamp 1 ms ahead would look like an endless silence).
    now = GetTickCount64();
    if (!g_cl.synced && (g_cl.host_role || g_cl.have_host) && now >= g_cl.hello_at) send_hello();
    for (auto it = g_linger.begin(); it != g_linger.end();)
        it = now >= it->second.second ? g_linger.erase(it) : std::next(it);
    for (const auto& [sid, at] : g_snap_at) // a snapshot whose end never came
        if (now - at > 8000) { resync("a snapshot that stopped coming"); break; }
    if (g_cl.synced && g_cl.last_rx && now - g_cl.last_rx > 3 * kPingMs) resync("the host went quiet");
    // a request without an answer: again with the same id, then give up
    Pending& p = g_cl.pend;
    if (p.active && !g_cl.synced) { // catching up: held (sent again once welcomed), up to 8 s (the host forgets a
        if (now - p.first_at > 8000) { // player and its answers after 10 s away: a later resend could run twice)
            swlog("net: request %u got no answer (not in step with the host)", p.id);
            if (!p.quiet) say("the host didn't answer");
            finish_pending(false, nullptr);
        }
    } else if (p.active && now - p.at >= 2000) {
        if (++p.tries >= 3) {
            swlog("net: request %u got no answer", p.id);
            if (!p.quiet) say("the host didn't answer");
            finish_pending(false, nullptr);
            resync("a request got no answer");
        } else {
            p.at = now;
            transmit(p.msg);
        }
    }
    send_paint(now);
    send_settings();
    file_tick(now);
    kinds_tick(now);
    ::save_tick(); // before an End that waited: the save goes first
    // Re-joining your build if the host dropped you from it (you were away more than 10 s); then the paint not sent yet;
    // then End / Esc that came while waiting for an answer.
    const auto back = g_reps.find(g_cl.defer_release ? g_cl.defer_release : g_my_session);
    if (!busy() && g_cl.synced && g_cl.builder != kNobody && back != g_reps.end() && !is_mine(back->second)) {
        if (now >= g_cl.join_at) {
            g_cl.join_at = now + 3000;
            swlog("net: not a builder of session %u any more: joining it again", back->first);
            Req q{Op::join};
            q.session = back->first;
            send_req(q, 0, true);
        }
    } else if (!busy() && !unsent() && g_cl.synced) {
        if (g_cl.defer_release) {
            Req q{Op::release};
            q.session = g_cl.defer_release, q.force = g_cl.defer_force;
            g_cl.defer_release = 0, g_cl.defer_flush = 0;
            send_req(q);
        } else if (g_cl.defer_flush) {
            Req q{Op::flush};
            q.session = g_cl.defer_flush;
            g_cl.defer_flush = 0;
            send_req(q, 0, true);
        } else if (!g_my_session && g_cl.builder != kNobody) { // the host has you on a build you lost track of (an
            for (const auto& [id, rep] : g_reps)                // answer that never came): it is yours again
                if (is_mine(rep)) {
                    g_my_session = id;
                    swlog("net: the host lists this player on session %u: it is this player's build again", id);
                    if (g_cl.release_on_adopt && now < g_cl.release_on_adopt) { // End came while it was opening
                        g_cl.release_on_adopt = 0;
                        defer_release(id, false);
                    }
                    break;
                }
        }
    }
}
void client_reset() {
    g_reps.clear(), g_snaps.clear(), g_linger.clear();
    g_kinds.clear(), g_shapes.clear(), g_shape_at = g_ask_at = 0;
    g_my_session = 0;
    const bool host_role = g_cl.host_role;
    g_cl = Client{};
    g_cl.host_role = host_role;
    g_loop_h2c.clear(), g_loop_c2h.clear();
}

bool setup_net() {
    if (!swml2::api()) { swlog("net: no SDK v2: co-op off (single player still works)"); return false; }
    const swml_result a = swml2::on(kTopicH2C, &on_net, nullptr, g_sub_h2c);
    const swml_result b = swml2::on(kTopicC2H, &on_net, reinterpret_cast<void*>(1), g_sub_c2h);
    g_sdk_ok = a == SWML_OK && b == SWML_OK;
    swlog("net: subscribe h2c %d, c2h %d: co-op transport %s", int(a), int(b), g_sdk_ok ? "on" : "off");
    return g_sdk_ok;
}

} // namespace coop
void coop_note(uint16_t builder, const char* text) { coop::note(builder, text); }
