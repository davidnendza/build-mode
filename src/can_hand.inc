// ---- the spray can in the character's hand (this machine's player only) ----
// Included by build_mode.cpp before tick_detour. While the game's tick queues the characters for drawing (0x720d00), five
// small functions it asks about the held item answer "a rope end, in the paint colour, with this mesh" for our own
// character. The inventory itself is never written, so nothing of it is saved, used or sent; other players see the item
// that is really selected. A rope end because its hand pose fits a can and the game draws nothing extra for it.
// Any mismatch: the flat picture (can.h) stays.
namespace canhand {
constexpr uintptr_t kIndexRva = 0x2cda70, kSlotRva = 0x2cda80, kSelRva = 0x2cda90, kMeshRva = 0x7200f0, kArmRva = 0x53e620;
constexpr uintptr_t kGeomNewRva = 0x2712e0, kGeomDataRva = 0x95a660, kBufRva = 0x1835d0;
constexpr uintptr_t kItemDefs = 0xdc9f10, kItemDefSize = 0xc8; // item definitions
constexpr int kRope = 22;
const Check kChecks[] = {
    {kIndexRva, 16, {0x80, 0x79, 0x08, 0x00, 0x74, 0x07, 0x84, 0xd2, 0x75, 0x03, 0x33, 0xc0, 0xc3, 0x8b, 0x01, 0xc3}},
    {kSlotRva, 14, {0x8b, 0xc2, 0x48, 0x6b, 0xd0, 0x1c, 0x48, 0x8d, 0x41, 0x0c, 0x48, 0x03, 0xc2, 0xc3}},
    {kSelRva, 16, {0x80, 0x79, 0x08, 0x00, 0x4c, 0x8b, 0xc1, 0x74, 0x12, 0x84, 0xd2, 0x75, 0x0e, 0x33, 0xc0, 0x48}},
    {kMeshRva, 16, {0x48, 0x63, 0x02, 0x83, 0xf8, 0x21, 0x75, 0x17, 0x83, 0x7a, 0x08, 0x00, 0xb8, 0xe8, 0x07, 0x00}},
    {kArmRva, 16, {0x40, 0x55, 0x57, 0x48, 0x8d, 0xac, 0x24, 0x68, 0xfe, 0xff, 0xff, 0x48, 0x81, 0xec, 0x98, 0x02}},
    {kGeomNewRva, 24, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xfa,
                       0x48, 0x8b, 0xd9, 0x48, 0x83, 0x3a}},
    {kGeomDataRva, 27, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x56, 0x57, 0x41, 0x56, 0x48, 0x83, 0xec, 0x20,
                        0x49, 0x8b, 0xf8, 0x48, 0x8b, 0xda, 0x48, 0x8b, 0xf1}},
    {kBufRva, 20, {0x48, 0x89, 0x5c, 0x24, 0x20, 0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0x8b, 0xf2, 0x39, 0x51, 0x08, 0x74, 0x60}},
    // the calls inside 0x720d00 that get our answers (each return address is the call + 5)
    {0x72252f, 5, {0xe8, 0x3c, 0xb5, 0xba, 0xff}},
    {0x722544, 5, {0xe8, 0x37, 0xb5, 0xba, 0xff}},
    {0x7227b4, 5, {0xe8, 0xb7, 0xb2, 0xba, 0xff}},
    {0x7227c9, 5, {0xe8, 0xb2, 0xb2, 0xba, 0xff}},
    {0x723a3e, 5, {0xe8, 0x4d, 0xa0, 0xba, 0xff}},
    {0x723eb0, 5, {0xe8, 0xcb, 0x9b, 0xba, 0xff}},
    {0x723ede, 5, {0xe8, 0x8d, 0x9b, 0xba, 0xff}},
    {0x7246e9, 5, {0xe8, 0x02, 0xba, 0xff, 0xff}},
    {0x53dc09, 5, {0xe8, 0x12, 0x0a, 0x00, 0x00}},
    {0x7246ac, 4, {0x41, 0x8b, 0x5e, 0x0d}},                               // the item's colour at record +0xd
    {0x723a54, 10, {0x83, 0xf9, 0x16, 0x77, 0x14, 0xb8, 0x80, 0x00, 0x41, 0x00}}, // types 7, 0x10, 0x16 need the active byte
    {0x7a8263, 6, {0x89, 0x87, 0x10, 0x45, 0x00, 0x00}},                   // the arm's reach and two-handed byte,
    {0x7a8276, 6, {0x88, 0x87, 0x98, 0x45, 0x00, 0x00}},                   // written again every tick
    {0x8b0ba7, 7, {0x41, 0xff, 0x86, 0x38, 0xdd, 0x0c, 0x00}},             // the app's own tick count
    {0x8ce524, 7, {0x4c, 0x8d, 0xa3, 0x30, 0xe8, 0x0c, 0x00}},             // the tick's render events: app+0xce830,
    {0x8d0cba, 7, {0x48, 0x8d, 0xbe, 0x30, 0xe8, 0x0c, 0x00}},             // in the client pump too
};

#pragma pack(push, 1)
struct Item { int32_t type, x4, ammo; uint8_t active, rgba[4], pad[7]; uint32_t blocked; }; // an inventory record
#pragma pack(pop)
static_assert(sizeof(Item) == 0x1c && offsetof(Item, rgba) == 0xd && offsetof(Item, blocked) == 0x18);
struct Geom { void *obj, *mgr; };
struct GeomData { void* v; uint32_t vb, p0; void* i; uint32_t ib, p1, nv, ni; };
struct Sub { Geom g; double mn[3], mx[3]; uint16_t type; uint8_t pad[6]; };
struct Mesh { uint64_t loaded; Sub* sub; uint32_t n, pad; double mn[3], mx[3]; uint64_t name[2]; };
struct Handle { Mesh* m; int32_t refs, pad; };
static_assert(sizeof(GeomData) == 0x28 && sizeof(Sub) == 0x48 && offsetof(Mesh, mn) == 0x18);

using IndexFn = uint32_t(__fastcall*)(uintptr_t inv, uint8_t);
using SlotFn = uintptr_t(__fastcall*)(uintptr_t inv, int idx);
using SelFn = uintptr_t(__fastcall*)(uintptr_t inv, uint8_t);
using MeshFn = uintptr_t(__fastcall*)(uintptr_t assets, uintptr_t rec);
using ArmFn = void(__fastcall*)(uintptr_t ch);
using GeomNewFn = void*(__fastcall*)(uintptr_t mgr, Geom*);
using BufFn = void*(__fastcall*)(void* buf, uint32_t bytes);
using GeomDataFn = void*(__fastcall*)(uintptr_t mgr, Geom*, GeomData*);
IndexFn g_index = nullptr;
SlotFn g_slot = nullptr;
SelFn g_sel = nullptr;
MeshFn g_mesh_of = nullptr;
ArmFn g_arm = nullptr;

bool g_ok = false;             // everything checked and hooked, and no fault since
double g_hold[3] = {-0.02, 0.12, 0.40}; // where the hand is held, metres from the shoulder: right, up, forward
// The mesh. Its geometry belongs to the game and is never freed: the draw queue keeps plain pointers to it.
Sub g_sub{};
Mesh g_mesh{};
Handle g_handle{};
Handle* g_cell = nullptr;      // what 0x7200f0 points at
bool g_built = false;
uintptr_t g_app = 0;
uint32_t g_app_ticks = 0;
// What the hooks answer; set before the game's tick and cleared after it, on its thread (which can change).
std::atomic<uintptr_t> g_inv{0}, g_char{0};
std::atomic<DWORD> g_tid{0};
int g_k = 0;                   // the slot the can takes the place of
bool g_in = false, g_drawn = false;
Item g_item{};
float g_raise = 0;             // how far the arm is up
bool g_raised = false;
ULONGLONG g_out_at = 0, g_try_at = 0, g_rest_until = 0;
int g_misses = 0;
bool g_ever = false;

bool g_allowed = false;        // the character could hold it now
int g_good = 0;                // ticks in a row that was so
int g_undrawn = 0;             // ticks in a row without the can in the hand

bool mine(uintptr_t inv) { return inv && inv == g_inv.load(std::memory_order_relaxed) && GetCurrentThreadId() == g_tid.load(std::memory_order_relaxed); }
// 0x7d462f, the simulation of the items, keeps values in r8-r11 and xmm0-xmm5 across its call to 0x2cda70, which the
// original leaves alone and C++ doesn't: the hook goes through the SDK's preserving thunk. So the return address here is the
// thunk's; the game's lies above the thunk's frame and the rbp it saved.
uint32_t __fastcall index_detour(uintptr_t inv, uint8_t raw) {
    if (mine(inv)) {
        const auto top = reinterpret_cast<uintptr_t>(_AddressOfReturnAddress()) + 8 + preserving_thunk::kFrame;
        const uintptr_t r = *reinterpret_cast<const uintptr_t*>(top + 8) - game_base();
        if (r == 0x722534 || r == 0x7227b9 || r == 0x723ee3) return uint32_t(g_k);
    }
    return g_index(inv, raw);
}
uintptr_t __fastcall slot_detour(uintptr_t inv, int idx) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (g_inv.load(std::memory_order_relaxed) && GetCurrentThreadId() == g_tid.load(std::memory_order_relaxed)) {
        const uintptr_t r = ret - game_base();
        const bool own = mine(inv);
        if (own && (r == 0x722549 || r == 0x7227ce)) return reinterpret_cast<uintptr_t>(&g_item);
        if (r == 0x723eb5) { // the loop over every character's slots: the next mesh lookup belongs to this one
            g_in = own && idx == g_k;
            if (g_in) return reinterpret_cast<uintptr_t>(&g_item);
        }
    }
    return g_slot(inv, idx);
}
uintptr_t __fastcall sel_detour(uintptr_t inv, uint8_t raw) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (mine(inv) && ret - game_base() == 0x723a43) return reinterpret_cast<uintptr_t>(&g_item);
    return g_sel(inv, raw);
}
uintptr_t __fastcall mesh_detour(uintptr_t assets, uintptr_t rec) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (g_inv.load(std::memory_order_relaxed) && ret - game_base() == 0x7246ee && GetCurrentThreadId() == g_tid.load(std::memory_order_relaxed) && g_in) {
        g_in = false, g_drawn = true;
        return reinterpret_cast<uintptr_t>(&g_cell);
    }
    return g_mesh_of(assets, rec);
}
// The right arm's solver. The game writes all of these again every tick from the real item, so nothing is put back.
void __fastcall arm_detour(uintptr_t ch) {
    if (ch && ch == g_char.load(std::memory_order_relaxed)) {
        if (!g_raised) g_raised = true, g_raise = std::clamp(rdv<float>(ch + 0x457c), 0.f, 1.f);
        g_raise = std::fmin(1.f, g_raise + 0.1f);
        *reinterpret_cast<float*>(ch + 0x4510) = 1.f;
        *reinterpret_cast<float*>(ch + 0x4514) = float(g_hold[0]);
        *reinterpret_cast<float*>(ch + 0x4518) = float(g_hold[1]) - (rdv<uint8_t>(ch + kCharEyeFlag) ? 0.15f * rdv<float>(ch + 0x268) : 0.f);
        *reinterpret_cast<float*>(ch + 0x451c) = float(g_hold[2]);
        *reinterpret_cast<uint8_t*>(ch + 0x4598) = 0;
        *reinterpret_cast<float*>(ch + 0x4578) = g_raise;
        *reinterpret_cast<float*>(ch + 0x458c) = 0;
    }
    g_arm(ch);
}

void off(const char* why) {
    g_ok = false, g_inv = 0, g_char = 0;
    g_hand_wait.store(0), g_hand_on.store(false), g_hand_ready.store(false);
    swlog("can in hand: off (%s); the flat picture is used", why);
}
// Our character's inventory, when it could hold the can now, and the slot the can takes.
bool find_hand(uintptr_t app, uintptr_t& ch, uintptr_t& inv) {
    const uintptr_t lp = rd(app + kAppLocalPlayer), slot = lp && rdv<uint32_t>(lp) == 4 ? rd(lp + 0x90) : 0;
    ch = slot ? rd(slot) : 0;
    if (!ch || rd(ch) != g_vt_char || !rdv<uint8_t>(ch + 0x2438) || !rd(ch + 0x258)) return false;
    inv = rd(ch + 0x258) + 0x240;
    const int32_t sel = rdv<int32_t>(inv);
    const uint32_t st = rdv<uint32_t>(ch + 0x28c), mv = rdv<uint32_t>(ch + 0x468);
    // Not while seated, with a line out, climbing, carried or swimming ...
    if (rdv<uint8_t>(inv + 8) || sel < 0 || sel > 10 || rd(ch + kCharSeat) || rd(ch + 0x4088) || st == 2 || st == 4 || st == 6 || st == 7 ||
        mv == 3 || (rdv<uint32_t>(ch + 0x46c) == 6 && mv != 0))
        return false;
    const auto type = [&](int i) { return rdv<int32_t>(inv + 0xc + uintptr_t(i) * 0x1c); };
    const int32_t t = type(sel);
    if (t == 7 || t == 0x10 || t == 0x16 || t == 0x51) return false; // ... or with a cable, hose, rope or rod: its line hangs on the hand
    g_k = sel >= 1 && sel <= 9 ? sel : 9;
    if (sel < 1 || sel > 9)
        for (int i = 1; i <= 9; ++i)
            if (!type(i)) { g_k = i; break; }
    return true;
}
// Before the game's tick: whose hand, which slot, which colour.
void before(uintptr_t app) {
    g_inv = 0, g_char = 0, g_in = false, g_drawn = false;
    g_tid = GetCurrentThreadId();
    const uint32_t ticks = rdv<uint32_t>(app + 0xcdd38);
    if (app != g_app || ticks < g_app_ticks) g_built = false, g_cell = nullptr, g_sub.g = {}, g_hand_on.store(false); // a new game: the old geometry went with the last one
    g_app = app, g_app_ticks = ticks;
    const ULONGLONG now = GetTickCount64();
    uintptr_t ch = 0, inv = 0;
    g_allowed = g_mode && find_hand(app, ch, inv);
    g_good = g_allowed ? std::min(g_good + 1, 1000) : 0;
    const bool model = g_built && g_sub.g.obj && *reinterpret_cast<void* volatile*>(static_cast<char*>(g_sub.g.obj) + 8);
    g_hand_ready.store(g_allowed);
    if (!g_can || !g_mode) { g_out_at = 0, g_try_at = 0, g_rest_until = 0, g_raised = false, g_hand_on.store(false); return; }
    if (!g_out_at) g_out_at = now;
    if (now < g_rest_until) { g_raised = false; return; }
    if (g_allowed && now - g_out_at < 700) g_hand_wait.store(now); // it is coming: no flat can meanwhile
    // Half a second of being allowed first: at the water's edge that can change from tick to tick.
    if (!model || g_good < 30) { g_raised = false, g_try_at = 0; return; }
    if (!g_try_at) g_try_at = now;
    const uint32_t c = can_rgb();
    g_item = {};
    g_item.type = kRope, g_item.active = 1;
    g_item.rgba[0] = uint8_t(c >> 16), g_item.rgba[1] = uint8_t(c >> 8), g_item.rgba[2] = uint8_t(c), g_item.rgba[3] = 255;
    g_char = ch, g_inv = inv;
}
bool build_mesh(uintptr_t app) {
    const uintptr_t base = game_base(), mgr = app + g_addr.app_ropes; // app+0xce830: the tick's own events
    const auto buf = reinterpret_cast<BufFn>(base + kBufRva);
    g_sub = {}, g_mesh = {}, g_handle = {};
    GeomData d{};
    buf(&d.v, sizeof can_mesh::kVertexData), buf(&d.i, sizeof can_mesh::kIndexData);
    if (!d.v || !d.i) return false;
    memcpy(d.v, can_mesh::kVertexData, sizeof can_mesh::kVertexData);
    memcpy(d.i, can_mesh::kIndexData, sizeof can_mesh::kIndexData);
    d.nv = can_mesh::kVerts, d.ni = can_mesh::kIndices;
    reinterpret_cast<GeomNewFn>(base + kGeomNewRva)(mgr, &g_sub.g);
    if (!g_sub.g.obj) return false;
    reinterpret_cast<GeomDataFn>(base + kGeomDataRva)(mgr, &g_sub.g, &d);
    for (int k = 0; k < 3; ++k) g_sub.mn[k] = g_mesh.mn[k] = can_mesh::kMin[k], g_sub.mx[k] = g_mesh.mx[k] = can_mesh::kMax[k];
    g_mesh.loaded = 1, g_mesh.sub = &g_sub, g_mesh.n = 1;
    g_handle.m = &g_mesh, g_handle.refs = 1;
    g_cell = &g_handle, g_built = true;
    return true;
}
// After it: where the hand was drawn, and the mesh when build mode has just come on.
void after(uintptr_t app) {
    const uintptr_t ch = g_char.load();
    const bool drawn = g_drawn;
    g_inv = 0, g_char = 0, g_in = false, g_drawn = false;
    const ULONGLONG now = GetTickCount64();
    if (!drawn) {
        publish_hand(nullptr, 0);
        if (++g_undrawn >= 9) g_hand_on.store(false);
    }
    if (ch && drawn && rd(ch) == g_vt_char) {
        g_try_at = now, g_misses = 0;
        if (!g_ever) g_ever = true, swlog("can in hand: drawn");
        const float* h = reinterpret_cast<const float*>(ch + 0x1ee4);   // the hand, in the character (row vectors)
        const double* w = reinterpret_cast<const double*>(ch + 0x88);   // the character, in the world
        double m[12];                                                  // hand to world: three axes, then the place
        bool fine = true;
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 3; ++c) {
                double v = r == 3 ? w[12 + c] : 0;
                for (int k = 0; k < 3; ++k) v += double(h[4 * r + k]) * w[4 * k + c];
                m[3 * r + c] = v, fine = fine && std::isfinite(v);
            }
        if (fine) publish_hand(m, g_timer ? g_timer() : 0);
        g_undrawn = 0, g_hand_on.store(true);
    } else if (ch && g_try_at && now - g_try_at > 1000) { // asked for, never drawn: don't hold the arm up around the real item
        g_try_at = 0, g_raised = false, g_rest_until = now + 2000;
        if (!g_ever && ++g_misses >= 3) off("the game never drew it");
    }
    if (g_ok && g_mode && !g_built && !build_mesh(app)) off("no memory for its model");
}
bool safe_before(uintptr_t app) {
    __try { before(app); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool safe_after(uintptr_t app) {
    __try { after(app); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// Around the game's tick, on either pump. ours: this pump is the one that runs the world now.
struct Around {
    uintptr_t app;
    bool on;
    Around(void* a, bool ours) : app(reinterpret_cast<uintptr_t>(a)), on(g_ok && g_ready && a && ours) {
        if (on && !safe_before(app)) on = false, off("a memory access faulted");
    }
    ~Around() {
        if (on && !safe_after(app)) off("a memory access faulted");
    }
};

bool checked() { // the rope end's hand pose has no turn or offset of its own: the mesh is made for that
    const float* f = reinterpret_cast<const float*>(game_base() + kItemDefs + kRope * kItemDefSize + 0x64);
    for (int i = 0; i < 12; ++i)
        if (f[i] != 0) return false;
    return true;
}
void install() {
    if (!g_ok) return;
    const uintptr_t b = game_base();
    void* const thunk = preserving_thunk::build(reinterpret_cast<const void*>(&index_detour));
    if (!thunk) { off("no memory for a hook"); return; }
    const bool h[5] = {hook_address(b + kArmRva, reinterpret_cast<void*>(&arm_detour), reinterpret_cast<void**>(&g_arm)),
                       hook_address(b + kIndexRva, thunk, reinterpret_cast<void**>(&g_index)),
                       hook_address(b + kSlotRva, reinterpret_cast<void*>(&slot_detour), reinterpret_cast<void**>(&g_slot)),
                       hook_address(b + kSelRva, reinterpret_cast<void*>(&sel_detour), reinterpret_cast<void**>(&g_sel)),
                       hook_address(b + kMeshRva, reinterpret_cast<void*>(&mesh_detour), reinterpret_cast<void**>(&g_mesh_of))};
    if (!(h[0] && h[1] && h[2] && h[3] && h[4])) {
        swlog("can in hand: hooks %d %d %d %d %d", h[0], h[1], h[2], h[3], h[4]);
        off("a hook failed");
    } else {
        swlog("can in hand: ready");
    }
}
} // namespace canhand
