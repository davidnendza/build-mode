// Build Mode: build a new vehicle in the world, block by block, without a workbench.
//
// Keys (settings.default.ini): Insert = build mode on (a ghost shows where a block would go; Insert again also
// places; Insert looking at a placed vehicle, twice, pulls it in as a build to edit); in build mode LMB places, RMB removes the block you look at, wheel / 1-9 pick a slot, Esc leaves (those are
// taken away from the game while building, see "Build mode input"); Delete = remove the last block; End = release the
// build as a normal (dynamic) vehicle.
//
// How (game build 0x6b21ad68 = v1.15.33 only; found by static analysis, 2026-12-18):
// - The mod keeps its own list of blocks. Every change writes a fresh vehicle XML to
//   %APPDATA%/Stormworks/data/vehicles/bm_<session>_<n>.xml and spawns it with the game's own spawn core 0x5b6da0,
//   the function server.spawnVehicle and the debug spawn use, at the build's anchor matrix. The root attribute
//   is_static="true" makes it hang in the air (proven in game with the Build Test addon). The previous copy is
//   despawned once the new one has streamed in (or after 3 s).
// - The host's half runs inside a hook on 0x8cdaa0, its per-tick function, right after the original: the same
//   thread and phase as the game's own debug spawn (case 0x23 in 0x8b9e40, called from inside 0x8cdaa0). Host and
//   single player only: a remote player's side runs in the client pump (client_pump_detour).
// - 5b6da0(scene+0x10, a, net, scene+0x6358, app+0xce800, scene+0xbbc20, scene+0x1888, path, matrix, out, mode 4),
//   scene = app+0x12060, a / net = 0x8cdaa0's rdx / r9. It takes ownership of the path string (frees it with the
//   game's _aligned_free), so the string is built with the game's reserve 0x184cc0. The out ring is freed with 0x900d20.
// - Look direction: character yaw +0x23f0 / pitch +0x23f4 (radians; what server.getPlayerLookDirection reads), eye
//   position from 0x5457d0, called exactly as the game's crosshair code does at 0x7f42b7.
// - Despawn: walk the group ring (scene+0x18) to the group's vehicle ids and set each vehicle record's byte +0 (the
//   game's own despawn operator 0x78fc40 does the same; addon despawn callbacks are skipped).
#include "game.h"
#include "hooks.h"
#include "input_bindings.h"
#include "log.h"
#include "present.h"
#include "preserving_thunk.h"
#include "resolve.h"
#include "gl_text.h"
#include "gl_ui.h"
#include "version.h"
#include "sdk.h"
#include "sdk_v2.hpp"
#include "sdk_v4.hpp"
#include "parts_table.h"
#include "nodes_table.h"
#include "ropes.h"
#include "pieces.h"
#include "face_pick.h"
#include "can.h"
#include "paint_xml.h"
#include "props_rules.h"
#include "wire.h"
#include "gizmo.h"
#include "pack.h"
#include "outline.h"
#include "strict.h"
#include "chips.h"
#include "xtag.h"
#include "mod_parts.h"
#include "mod_pool.h"
#include "part_info.h"

#include <windows.h>
#include <shlobj.h>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {
constexpr uint32_t kBuild = 0x6b21ad68;

// Functions (RVAs on kBuild).
constexpr uintptr_t kTickRva = 0x8cdaa0, kSpawnRva = 0x5b6da0, kReserveRva = 0x184cc0, kRingFreeRva = 0x900d20,
                    kEyeRva = 0x5457d0;
// App / scene / character offsets.
constexpr uintptr_t kAppScene = 0x12060, kAppLocalPlayer = 0xcdc70;
constexpr uintptr_t kSceneGroups = 0x18, kSceneVehicles = 0x30, kSceneFiles = 0x6358, kSceneArg7 = 0x1888;
constexpr uintptr_t kGroupId = 0xc4, kRecId = 0x04, kRecLoaded = 0xe0, kRecMatrix = 0x10;
constexpr uintptr_t kAppCtx = 0xce338, kCtxUiBlock = 0x494; // ctx = [app+0xce338]+0x38; byte +0x494 = a game menu has input
constexpr uintptr_t kChatBoxVt = 0xc562a0, kChatUpdateRva = 0x802240, kChatOpen = 0x78; // chat box slot 0x1e, open byte
constexpr uintptr_t kGroupPos = 0xa0; // group +0x40 spawn matrix, translation at +0xa0
// Game states: the current one, its index and the requested index; and the workbench editor's state.
constexpr uintptr_t kAppStateCur = 0x2f0, kAppStateIdx = 0x2f8, kAppStateReq = 0x2fc, kAppEditor = 0xce320;
constexpr uintptr_t kFreeRva = 0xa679c8;
constexpr uintptr_t kCharPos = 0x68, kCharSeat = 0x2100, kCharYaw = 0x23f0, kCharPitch = 0x23f4, kCharEyeFlag = 0x44b4;

// What the host half (sessions, respawns, coop::host_tick) uses and server64.exe has elsewhere: the client's values here,
// the server's in server_host.inc. Offsets not in here are the same in both. The player half never runs on a server, so
// it keeps its own constants (kAppCtx, kAppEditor, ...).
struct Addr {
    uintptr_t app_events, app_ropes, app_ctx, scene_spawn_arg, scene_defs;
    uintptr_t settings_fn;
    uintptr_t vt_character, vt_electric;
    uintptr_t vt_scene_compound, vt_bt_compound, vt_bt_box, vt_bt_rigid, vt_hull_game, vt_hull_bt;
};
Addr g_addr = {
    0xce800, 0xce830, 0xce338, 0xbbc20, 0xbb888,
    0x2f88a0,
    0xc31060, 0xc4bfc0,
    0xc28b88, 0xba8ad8, 0xba85d0, 0xba9af8, 0xc53690, 0xba8ca8,
};
bool g_dedicated = false; // running in server64.exe (setup)

struct Check { uintptr_t rva; uint8_t len; uint8_t b[100]; };
const Check kChecks[] = {
    // 0x8cdaa0 keeps its args: rdi = r9 (net), r15 = r8, [rbp-0x60] = rdx (a), rbx = rcx (app)
    {0x8cdadb, 19, {0x49, 0x8b, 0xf9, 0x4c, 0x89, 0x4d, 0xb0, 0x4d, 0x8b, 0xf8, 0x4c, 0x89, 0x45, 0xc0, 0x48, 0x89, 0x55,
                    0xa0, 0x48}},
    // the debug-spawn call of 5b6da0 inside 0x8b9e40: every argument we copy (scene offsets, mode at [rsp+0x50])
    {0x8bbd88, 99, {0x48, 0x8d, 0x56, 0x10, 0x4d, 0x8d, 0x87, 0xe8, 0x38, 0x01, 0x00, 0x4d, 0x8d, 0x97, 0x80, 0xdc, 0x0c,
                    0x00, 0x4d, 0x8d, 0x9f, 0x00, 0xe8, 0x0c, 0x00, 0x4d, 0x8d, 0x8f, 0xb8, 0x83, 0x01, 0x00, 0xc7, 0x44,
                    0x24, 0x50, 0x01, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x8d, 0xa0, 0x02, 0x00, 0x00, 0x48, 0x89, 0x4c, 0x24,
                    0x48, 0x48, 0x89, 0x54, 0x24, 0x40, 0x48, 0x89, 0x44, 0x24, 0x38, 0x4c, 0x89, 0x44, 0x24, 0x30, 0x4c,
                    0x89, 0x54, 0x24, 0x28, 0x4c, 0x89, 0x5c, 0x24, 0x20, 0x48, 0x8b, 0x7d, 0x80, 0x4c, 0x8b, 0xc7, 0x49,
                    0x8b, 0xd6, 0x49, 0x8d, 0x8f, 0x70, 0x20, 0x01, 0x00, 0xe8, 0xb5, 0xaf, 0xcf, 0xff}},
    {kSpawnRva, 20, {0x48, 0x89, 0x5c, 0x24, 0x10, 0x4c, 0x89, 0x4c, 0x24, 0x20, 0x4c, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89,
                     0x4c, 0x24, 0x08}},
    {kReserveRva, 18, {0x48, 0x89, 0x5c, 0x24, 0x18, 0x56, 0x48, 0x83, 0xec, 0x20, 0xbb, 0x20, 0x00, 0x00, 0x00, 0x48,
                       0x8b, 0xf1}},
    {kRingFreeRva, 13, {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0x83, 0x79, 0x08, 0x00}},
    {kEyeRva, 16, {0x40, 0x55, 0x53, 0x57, 0x48, 0x8d, 0xac, 0x24, 0x20, 0xfe, 0xff, 0xff, 0x48, 0x81, 0xec, 0xe0}},
    // the crosshair code's eye call: r9b = 1, r8d = byte [char+0x44b4], rdx = out, rcx = char
    {0x7f42b7, 18, {0x41, 0xb1, 0x01, 0x44, 0x0f, 0xb6, 0x83, 0xb4, 0x44, 0x00, 0x00, 0x48, 0x8d, 0x55, 0x30, 0x48, 0x8b,
                    0xcb}},
    // view angles read by the look-direction builder 0x53f5b0: pitch +0x23f4, yaw +0x23f0
    {0x53f619, 8, {0xf3, 0x0f, 0x10, 0xbd, 0xf4, 0x23, 0x00, 0x00}},
    {0x53f691, 8, {0xf3, 0x0f, 0x10, 0xbd, 0xf0, 0x23, 0x00, 0x00}},
    // the local player at app+0xcdc70, character slot at +0x90
    {0x8cbd66, 7, {0x48, 0x8b, 0x81, 0x70, 0xdc, 0x0c, 0x00}},
    {0x8cbd7a, 7, {0x48, 0x8b, 0x98, 0x90, 0x00, 0x00, 0x00}},
    // (from Ladder Grab) the interact handler blocks input while ctx+0x494 is set; chat box setup clears its open byte
    {0x7efc31, 13, {0x45, 0x38, 0xa5, 0x94, 0x04, 0x00, 0x00, 0x0f, 0x85, 0xc3, 0x01, 0x00, 0x00}},
    {0x803a24, 4, {0xc6, 0x43, 0x78, 0x00}},
    {0x8ce070, 7, {0x48, 0x8b, 0x8b, 0x38, 0xe3, 0x0c, 0x00}}, // the pump's ctx load [app+0xce338]
    {kFreeRva, 16, {0x48, 0x83, 0xec, 0x28, 0x48, 0x85, 0xc9, 0x74, 0x0d, 0x48, 0x83, 0xe1, 0xf8, 0x48, 0x8b, 0x49}},
    // 5b6da0 copies the spawn matrix into the group at +0x40 (5b9490: group created with the caller's matrix)
};

// Build mode input (optional: without it, Insert still places). The game's own GLFW callbacks, stored into the
// GLFWwindow by 0x21d5d0: key 0x21c970 at +0x328, mouse button 0x21d2b0 at +0x308, scroll 0x21d3f0 at +0x320.
// GLFWwindow +0x74 = cursor mode, 0x34003 (disabled = mouse look) unless a game UI wants the cursor (0x21de60).
constexpr uintptr_t kKeyCbRva = 0x21c970, kMouseCbRva = 0x21d2b0, kScrollCbRva = 0x21d3f0;
constexpr uintptr_t kWinCursorMode = 0x74;
constexpr int kCursorDisabled = 0x34003;
const Check kInputChecks[] = {
    {kKeyCbRva, 17, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48}},
    {kMouseCbRva, 17, {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20, 0x41, 0x56}},
    {kScrollCbRva, 19, {0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x83, 0x3d, 0xd3, 0x41, 0xba, 0x00, 0x00, 0x0f, 0x29, 0x74, 0x24,
                        0x20, 0x0f}},
    {0x21d7f9, 14, {0x48, 0x8d, 0x0d, 0x70, 0xf1, 0xff, 0xff, 0x48, 0x89, 0x88, 0x28, 0x03, 0x00, 0x00}}, // key -> +0x328
    {0x21d87d, 14, {0x48, 0x8d, 0x0d, 0x2c, 0xfa, 0xff, 0xff, 0x48, 0x89, 0x88, 0x08, 0x03, 0x00, 0x00}}, // mouse -> +0x308
    {0x21d8a9, 14, {0x48, 0x8d, 0x15, 0x40, 0xfb, 0xff, 0xff, 0x48, 0x89, 0x90, 0x20, 0x03, 0x00, 0x00}}, // scroll -> +0x320
    {0x21ded5, 3, {0x89, 0x7b, 0x74}},                  // 0x21de60 stores the cursor mode at window+0x74 ...
    {0x21dee7, 6, {0x81, 0xff, 0x03, 0x40, 0x03, 0x00}}, // ... and treats 0x34003 as disabled
};
// Parts panel (optional: needs the input hooks too). Every frame 0x8b1270 calls 0x21de60(P, locked) (call at 0x8b1d5e,
// locked = the game state wants mouse look); it sets GLFW's cursor mode 0x34001 + 2 * locked on window [P+0x780].
// Passing locked = 0 while the panel is open frees the cursor the way the game's own menus do. The cursor callback
// 0x21d1e0 (window+0x310) stores the position, normalised, at P+0x5a8 and adds the change to the look delta at P+0x774
// (P = [window+0x20]); while the cursor is free for the panel, the delta it adds is taken back out.
constexpr uintptr_t kCursorModeRva = 0x21de60, kCursorPosCbRva = 0x21d1e0;
constexpr uintptr_t kWinUser = 0x20, kUserLook = 0x774;
constexpr int kCursorNormal = 0x34001;
const Check kCursorChecks[] = {
    {kCursorModeRva, 17, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x83, 0x3d, 0x5f, 0x37, 0xba, 0x00, 0x00}},
    {0x21de71, 17, {0x48, 0x8b, 0x99, 0x80, 0x07, 0x00, 0x00, 0x0f, 0xb6, 0xc2, 0x8d, 0x3c, 0x45, 0x01, 0x40, 0x03, 0x00}},
    {kCursorPosCbRva, 22, {0x48, 0x83, 0xec, 0x48, 0x83, 0x3d, 0xe5, 0x43, 0xba, 0x00, 0x00, 0x0f, 0x29, 0x74, 0x24, 0x30, 0x0f,
                           0x28, 0xf2, 0x0f, 0x29, 0x7c}},
    {0x21d20d, 4, {0x48, 0x8b, 0x49, 0x20}},                                            // P = [window+0x20]
    {0x21d278, 8, {0xf3, 0x0f, 0x58, 0x81, 0x74, 0x07, 0x00, 0x00}},                    // += [P+0x774]
    {0x21d29b, 8, {0xf3, 0x0f, 0x58, 0x81, 0x78, 0x07, 0x00, 0x00}},                    // += [P+0x778]
    {0x21d851, 14, {0x48, 0x8d, 0x0d, 0x88, 0xf9, 0xff, 0xff, 0x48, 0x89, 0x88, 0x10, 0x03, 0x00, 0x00}}, // cursor -> +0x310
    {0x8b1d58, 11, {0x0f, 0xb6, 0xd0, 0x49, 0x8b, 0xcc, 0xe8, 0xfd, 0xc0, 0x96, 0xff}}, // the per-frame call
};

// The game's own part definitions (optional: without them, no game thumbnails and no career locks). The workbench
// inventory reads them: editor state ed = [app+0xce320], scene
// = [ed+0x70], definition manager = scene+0xbb888 with its ring of every definition at +0xf8 (0x4d3f60 walks it:
// data +0xf8, cap +0x100, head +0x104, count +0x108; name char* def+0x288, length +0x290). Each definition's
// thumbnail: a 128 px render target at def+0x278 (c_resource_object_target vt 0xc5ab50, +8 mm_resource_target vt
// 0xbaf178, +0x48 GL texture name), drawn by the game every frame 0x8b2320 -> 0x835980 until all are done. Hidden in
// the inventory (0x66c400): def+0x338 set, or def+0x270 (unlocked) clear while the settings byte [0x2f88a0()+0x31]
// (everything unlocked) is clear.
constexpr uintptr_t kEdScene = 0x70, kDefMgrRing = 0xf8;
constexpr uintptr_t kDefName = 0x288, kDefNameLen = 0x290, kDefThumb = 0x278, kDefUnlocked = 0x270, kDefHidden = 0x338, kDefType = 0x2ac;
constexpr uintptr_t kVtThumbTarget = 0xc5ab50, kVtResTarget = 0xbaf178, kResGlName = 0x48;
constexpr uintptr_t kSettingsRva = 0x2f88a0, kSetAllUnlocked = 0x31;
const Check kCatalogChecks[] = {
    {0x8b23fc, 7, {0x48, 0x8b, 0x8e, 0x20, 0xe3, 0x0c, 0x00}},                         // ed = [app+0xce320]
    {0x836c9d, 11, {0x4d, 0x8b, 0x46, 0x70, 0x49, 0x81, 0xc0, 0x88, 0xb8, 0x0b, 0x00}}, // [ed+0x70] + 0xbb888
    {0x4d3fbc, 7, {0x49, 0x8b, 0x80, 0xf8, 0x00, 0x00, 0x00}},                         // ring data defmgr+0xf8
    {0x4d3fdd, 6, {0x8b, 0x93, 0x90, 0x02, 0x00, 0x00}},                               // name length +0x290
    {0x4d3ffd, 7, {0x48, 0x8b, 0x93, 0x88, 0x02, 0x00, 0x00}},                         // name +0x288
    {0x8364f2, 7, {0x48, 0x8b, 0x96, 0x78, 0x02, 0x00, 0x00}},                         // thumbnail def+0x278
    {0x2a9c34, 12, {0x48, 0x8b, 0x08, 0x48, 0x85, 0xc9, 0x74, 0x4a, 0x4c, 0x8b, 0x41, 0x08}}, // -> +8
    {0x23203f, 3, {0x8b, 0x53, 0x48}},                                                 // -> +0x48 GL name
    {0x66c418, 26, {0x80, 0xb8, 0x38, 0x03, 0x00, 0x00, 0x00, 0x75, 0x14, 0x80, 0xb8, 0x70, 0x02, 0x00, 0x00, 0x00, 0x75,
                    0x45, 0xe8, 0x71, 0xc4, 0xc8, 0xff, 0x80, 0x78, 0x31}},             // the hide rule
    {kSettingsRva, 9, {0x48, 0x83, 0xec, 0x28, 0xba, 0x04, 0x00, 0x00, 0x00}},
};

// Ghost (optional): the sim's world render 0x813340(rcx = sim state, rdx = renderer) calls the timer 0x17d0a0 at
// 0x814314 right after its debug-line block; the SDK's native_draw draws there too. Lines go through 0x21e410
// (renderer, camera block, a, b, &abgr); the camera block is sim+0x1020 (matrix float[16] at +0x108), as the game's own
// debug draw passes it at 0x8141fa. Depth test is off there: the lines are always on top.
constexpr uintptr_t kRenderRva = 0x813340, kTimerRva = 0x17d0a0, kTimerRetRva = 0x814319, kLineRva = 0x21e410;
constexpr uintptr_t kSimCamera = 0x1020, kCamMatrix = 0x108;
const Check kDrawChecks[] = {
    {0x813499, 7, {0x49, 0x2b, 0x8f, 0xd0, 0x0e, 0x00, 0x00}},
    {0x8133b3, 3, {0x4d, 0x8b, 0xf9}}, // the frame: r15 = r9
    {0x81350b, 9, {0xf3, 0x41, 0x0f, 0x11, 0x87, 0x9c, 0x08, 0x00, 0x00}},
    {kRenderRva, 16, {0x48, 0x8b, 0xc4, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48}},
    {0x8133be, 11, {0x48, 0x8b, 0xf2, 0x48, 0x89, 0x54, 0x24, 0x48, 0x4c, 0x8b, 0xf1}}, // rsi = renderer, r14 = sim
    {0x8141fa, 10, {0x4d, 0x8d, 0x86, 0x20, 0x10, 0x00, 0x00, 0x48, 0x8b, 0xd6}},       // camera = sim+0x1020
    {0x814314, 8, {0xe8, 0x87, 0x8d, 0x96, 0xff, 0x4c, 0x8b, 0xc8}},                    // call 0x17d0a0
    {kTimerRva, 9, {0x48, 0x83, 0xec, 0x28, 0xba, 0x04, 0x00, 0x00, 0x00}},
    {kLineRva, 24, {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x6c, 0x24, 0x20, 0x56, 0x57, 0x41, 0x56, 0x48, 0x81, 0xec, 0x90,
                    0x00, 0x00, 0x00, 0x48, 0x8b, 0x05}},
};

// World ray (optional: without it the first part uses a flat ground plane below the eye). ray_closest 0x1abd80
// (physics scene, const double seg[6] from/to world, double hit[3], void** user, int group, int mask) -> bool, on the
// scene at app+0x185c8 (= scene+0x6568). The game's host handler 0x8b9e40, called from 0x8cdaa0, makes exactly this
// call (0x8c0974), so calling it from our tick detour is the same thread and phase. Static RE 2026-12-19.
constexpr uintptr_t kRayRva = 0x1abd80, kAppPhys = 0x185c8, kPhysWorld = 0x20, kSoftWorldVtRva = 0xbaa4c0,
                    kDiscreteWorldVtRva = 0xba9e08;
const Check kRayChecks[] = {
    {kRayRva, 21, {0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x55, 0x56, 0x57, 0x48, 0x8d, 0x68, 0xa8, 0x48, 0x81, 0xec, 0x40,
                   0x01, 0x00, 0x00}},
    // world = [scene+0x20], rayTest = its vtable slot +0x38
    {0x1abe9e, 23, {0x48, 0x8b, 0x49, 0x20, 0x48, 0x8b, 0x01, 0x4c, 0x8d, 0x4c, 0x24, 0x20, 0x4c, 0x8d, 0x45, 0xd0, 0x48, 0x8d,
                    0x55, 0xf0, 0xff, 0x50, 0x38}},
    // the host handler's call: lea rcx,[r15+0x185c8] ... call 0x1abd80
    {0x8c0974, 41, {0x49, 0x8d, 0x8f, 0xc8, 0x85, 0x01, 0x00, 0x89, 0x5c, 0x24, 0x28, 0x89, 0x44, 0x24, 0x20, 0x4c, 0x8d,
                    0x8d, 0x20, 0x07, 0x00, 0x00, 0x4c, 0x8d, 0x85, 0x18, 0x01, 0x00, 0x00, 0x48, 0x8d, 0x95, 0x08, 0x12,
                    0x00, 0x00, 0xe8, 0xe3, 0xb3, 0x8e, 0xff}},
};
using RayFn = bool(__fastcall*)(void*, const double*, double*, void**, int, int);
RayFn g_ray = nullptr;
bool g_ray_ok = false;

// Pulling a placed vehicle into a build (optional: without it, Insert on a vehicle just turns build mode on). Static RE
// 2026-12-20: the hit -> vehicle chain of the game's crosshair code,
// and the calls the workbench grab 0x7e71c0 makes (same host tick phase as our detour) to read a group's design and
// to despawn a vehicle the mod didn't spawn.
constexpr uintptr_t kSceneEntries = 0x4d48, kScenePhys = 0x6568, kSceneLua = 0x188;
constexpr uintptr_t kUserLink = 0xc0, kGroupStatic = 0xc0, kRecGroup = 0x08, kRecMission = 0xd8;
constexpr uintptr_t kBodyPhys = 0x6c0, kPhysMatrix = 0x18, kBodyLocal = 0x270;
constexpr uintptr_t kGroupPathRva = 0x52b450, kStrInitRva = 0x1837c0, kReadFileRva = 0x252990, kSerVehicleRva = 0x52a550,
                    kOccupiedRva = 0x52ab00, kBodyClearRva = 0x50cff0, kDetachRva = 0x584ea0, kDespawnCbRva = 0x637450,
                    kReleaseCharsRva = 0x7cc9c0;
const Check kPullChecks[] = {
    // prologues (0x584ea0 and 0x52ab00 share theirs, so a few instructions more)
    {kStrInitRva, 15, {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x83, 0x79, 0x0c, 0x20, 0x48, 0x8b, 0xd9, 0x74, 0x5b}},
    {kGroupPathRva, 16, {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x4c, 0x24, 0x08, 0x55}},
    {kReadFileRva, 16, {0x48, 0x89, 0x5c, 0x24, 0x20, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57}},
    {kSerVehicleRva, 16, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x18, 0x55, 0x57, 0x41, 0x56, 0x48, 0x8b}},
    {kDespawnCbRva, 16, {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41}},
    {kReleaseCharsRva, 16, {0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48}},
    {kBodyClearRva, 25, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b,
                         0xd9, 0x48, 0x81, 0xc1, 0xd0, 0x11, 0x00, 0x00}},
    {kDetachRva + 0x18, 15, {0x45, 0x33, 0xf6, 0x41, 0x8b, 0xf9, 0x49, 0x8b, 0xe8, 0x4c, 0x8b, 0xfa, 0x48, 0x8b, 0xd9}},
    {kOccupiedRva + 0x10, 14, {0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x20, 0x45, 0x33, 0xf6, 0x4c, 0x8b, 0xf9}},
    // the crosshair chain: link = [user+0xc0], vid = [link+4], entry ring scene+0x4d48 (+0x4d50 cap, +0x4d54 head,
    // +0x4d58 count), [E+4] == vid, [E+0x10] == 5, V = [E+8]
    {0x7f437b, 20, {0x48, 0x8b, 0xb0, 0xc0, 0x00, 0x00, 0x00, 0x48, 0x85, 0xf6, 0x0f, 0x84, 0xba, 0x01, 0x00, 0x00, 0x44, 0x8b,
                    0x5e, 0x04}},
    {0x7f43a9, 26, {0x41, 0x8b, 0x81, 0x54, 0x4d, 0x00, 0x00, 0x41, 0x03, 0xc0, 0x33, 0xd2, 0x41, 0xf7, 0xb1, 0x50, 0x4d, 0x00,
                    0x00, 0x49, 0x8b, 0x81, 0x48, 0x4d, 0x00, 0x00}},
    {0x7f43c7, 25, {0x44, 0x39, 0x5a, 0x04, 0x74, 0x05, 0x41, 0xff, 0xc0, 0xeb, 0xce, 0x83, 0x7a, 0x10, 0x05, 0x0f, 0x85, 0x69,
                    0x01, 0x00, 0x00, 0x48, 0x8b, 0x42, 0x08}},
    // the workbench grab's calls: group path + file read with fs = a+8 ...
    {0x7e7aec, 38, {0x41, 0x8b, 0x96, 0xc4, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x4d, 0x10, 0xe8, 0x54, 0x39, 0xd4, 0xff, 0x90, 0x48,
                    0x8b, 0x4d, 0xa0, 0x48, 0x83, 0xc1, 0x08, 0x4c, 0x8d, 0x44, 0x24, 0x68, 0x48, 0x8b, 0xd0, 0xe8, 0x7e, 0xae,
                    0xa6, 0xff}},
    // ... per body 0x50cff0, then 0x584ea0(scene+0x6358, app+0xce830, scene+0x6568, [V+0x178]) ...
    {0x7e7a37, 12, {0x48, 0x8b, 0x0f, 0x48, 0x8b, 0x0c, 0xd1, 0xe8, 0xad, 0x55, 0xd2, 0xff}},
    {0x7e7a47, 42, {0x4c, 0x8b, 0x7c, 0x24, 0x60, 0x4d, 0x8b, 0x07, 0x49, 0x8d, 0x88, 0x58, 0x63, 0x00, 0x00, 0x49, 0x8b, 0x46,
                    0x08, 0x49, 0x81, 0xc0, 0x68, 0x65, 0x00, 0x00, 0x44, 0x8b, 0x88, 0x78, 0x01, 0x00, 0x00, 0x48, 0x8b, 0x55,
                    0x10, 0xe8, 0x2f, 0xd4, 0xd9, 0xff}},
    // ... 0x637450(scene+0x188, &rec->id, &peer), rec byte = 1, ... 0x7cc9c0(slot holding scene, vid)
    {0x7e7a76, 29, {0x49, 0x8b, 0x0f, 0x48, 0x81, 0xc1, 0x88, 0x01, 0x00, 0x00, 0x48, 0x8d, 0x56, 0x04, 0x4c, 0x8d, 0x85, 0x78,
                    0x02, 0x00, 0x00, 0xe8, 0xc0, 0xf9, 0xe4, 0xff, 0xc6, 0x06, 0x01}},
    {0x7e7acb, 8, {0x49, 0x8b, 0xcf, 0xe8, 0xed, 0x4e, 0xfe, 0xff}},
    // the one-vehicle fallback: 0x52a550(V, scene+0x6568, scene+0xbb888, &out)
    {0x7e7e69, 30, {0x49, 0x8b, 0x07, 0x4c, 0x8d, 0x80, 0x88, 0xb8, 0x0b, 0x00, 0x48, 0x8d, 0x90, 0x68, 0x65, 0x00, 0x00, 0x4c,
                    0x8d, 0x4d, 0x80, 0x49, 0x8b, 0x4e, 0x08, 0xe8, 0xc9, 0x26, 0xd4, 0xff}},
    // voxel frame: vd+0x190 = [body0+0x6c0]+0x18 (the physics matrix)
    {0x522e1e, 30, {0x4c, 0x8b, 0x81, 0xc0, 0x06, 0x00, 0x00, 0x4d, 0x85, 0xc0, 0x74, 0x4d, 0x80, 0xbc, 0x24, 0x90, 0x01, 0x00,
                    0x00, 0x00, 0x75, 0x43, 0x49, 0x83, 0xc0, 0x18, 0x48, 0x8d, 0x8b, 0x90}},
};
bool g_pull_ok = false;
// Map and clean-up (static RE 2026-12-20). The game keeps
// no owner on a vehicle. The map lists a vehicle when its record byte +0xd0 (scene.xml "on_map") is set: the record
// constructor clears it, the workbench spawn sets it (0x7e9129), 5b6da0 leaves it, and every tick 0x6408f0 sends each
// peer add_map_vehicle for records with it set. Clicking one on the map (request 0x59 -> 0x7eea40) only opens the
// "take to workbench" popup with its Cleanup button when the group names a workbench: edit area name game string at
// group +0x18 (length +0x20), its world position at +0x28/+0x30/+0x38 (picks the tile), and Return teleports the vehicle
// to group +0x40 (16 doubles). The workbench spawn copies the name and position at 0x7e86c9.
constexpr uintptr_t kRecOnMap = 0xd0, kGroupBench = 0x18, kGroupBenchPos = 0x28, kGroupSpawnM = 0x40;
const Check kMapChecks[] = {
    {0x7e9129, 8, {0x41, 0xc6, 0x85, 0xd0, 0x00, 0x00, 0x00, 0x01}},                // workbench spawn: on_map = 1
    {0x644632, 8, {0x41, 0x80, 0xbf, 0xd0, 0x00, 0x00, 0x00, 0x00}},                // add_map_vehicle only when set
    {0x5aaab5, 14, {0x4c, 0x8d, 0x8f, 0xd0, 0x00, 0x00, 0x00, 0x4c, 0x8d, 0x05, 0x5d, 0x2e, 0x6c, 0x00}}, // saved as on_map
    {0x7eee1a, 8, {0x41, 0x8b, 0x45, 0x20, 0x3b, 0xc3, 0x75, 0x17}},                // map click: group name length
    {0x7ece20, 9, {0x49, 0x8b, 0x44, 0x08, 0x40, 0x48, 0x89, 0x01, 0x48}},          // Return: group +0x40 matrix
    // the workbench spawn's copy: reserve(&grp+0x18, cap), memcpy len+1, grp+0x20 = len, position to +0x28..+0x38
    {0x7e86c9, 84, {0x41, 0x8b, 0x54, 0x24, 0x0c, 0x48, 0x8d, 0x48, 0x18, 0xe8, 0xe9, 0xc5, 0x99, 0xff, 0x41, 0x83, 0x7c, 0x24,
                    0x0c, 0x00, 0x74, 0x15, 0x45, 0x8b, 0x44, 0x24, 0x08, 0x41, 0xff, 0xc0, 0x49, 0x8b, 0x14, 0x24, 0x48, 0x8b,
                    0x4e, 0x18, 0xe8, 0xcc, 0x98, 0x26, 0x00, 0x41, 0x8b, 0x44, 0x24, 0x08, 0x89, 0x46, 0x20, 0x49, 0x8b, 0x86,
                    0xd0, 0x00, 0x00, 0x00, 0x48, 0x89, 0x46, 0x28, 0x49, 0x8b, 0x86, 0xd8, 0x00, 0x00, 0x00, 0x48, 0x89, 0x46,
                    0x30, 0x49, 0x8b, 0x86, 0xe0, 0x00, 0x00, 0x00, 0x48, 0x89, 0x46, 0x38}},
};
// Co-op, a remote player: the client pump runs its player side.
const Check kClientChecks[] = {
    // the client pump 0x8d0bf0 keeps its args: rbp = r9 (net), r13 = r8, r15 = rdx (a), rsi = rcx (app)
    {0x8d0bf0, 37, {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x70, 0x49, 0x8b, 0xe9, 0x4d, 0x8b, 0xe8, 0x4c, 0x8b, 0xfa, 0x48, 0x8b, 0xf1}},
    // its only call (from the client frame), 4 register args
    {0x8b0d7b, 17, {0x4d, 0x8b, 0xcd, 0x4d, 0x8b, 0xc4, 0x48, 0x8b, 0xd6, 0x49, 0x8b, 0xce, 0xe8, 0x64, 0xfe, 0x01, 0x00}},
    // a read of the authority byte 0xdc35af (single player / host)
    {0x5dbb8a, 7, {0x80, 0x3d, 0x1e, 0x7a, 0x7e, 0x00, 0x00}},
};
constexpr uintptr_t kClientPumpRva = 0x8d0bf0;
// The host's list of vehicles per player: ring peer+0x258 (lookup 0x29ffa0), +0x18 set when that player has loaded one.
const Check kReadyChecks[] = {
    {0x29ffa0, 7, {0x44, 0x8b, 0x89, 0x68, 0x02, 0x00, 0x00}},
    {0x29ffb5, 6, {0x8b, 0x81, 0x64, 0x02, 0x00, 0x00}},
    {0x29ffc8, 11, {0x48, 0xc1, 0xe0, 0x05, 0x48, 0x03, 0x81, 0x58, 0x02, 0x00, 0x00}},
    {0x8bc010, 4, {0xc6, 0x47, 0x18, 0x01}},
};
// The countdown to the game's next look for vehicles to load, app+0x12130: cleared by the game itself here.
const Check kFastChecks[] = {{0x8d0558, 7, {0x45, 0x89, 0xaf, 0x30, 0x21, 0x01, 0x00}}};
// Co-op, the host: remote players' permissions and character positions.
const Check kPeerChecks[] = {
    // server peers are 0x2b8 objects in the ring net+0x190
    {0x2a1839, 13, {0x48, 0x8d, 0x99, 0x90, 0x01, 0x00, 0x00, 0xb9, 0xb8, 0x02, 0x00, 0x00, 0xe8}},
    // ?add_admin: peer +0x178 id, +0x19a admin, +0x250 SteamID
    {0x2a3517, 30, {0x66, 0x45, 0x39, 0x86, 0x78, 0x01, 0x00, 0x00, 0x74, 0x05, 0x41, 0xff, 0xc1, 0xeb, 0xcc, 0x41, 0xc6, 0x86, 0x9a, 0x01, 0x00, 0x00, 0x01, 0x49, 0x8b, 0x96, 0x50, 0x02, 0x00, 0x00}},
    // peer +0x190 = the player object
    {0x6558ae, 7, {0x48, 0x89, 0x9f, 0x90, 0x01, 0x00, 0x00}},
    // player object: type 4, +0x90 holder, [holder] character
    {0x6559e0, 40, {0x48, 0x8b, 0x81, 0x10, 0xbc, 0x0b, 0x00, 0x48, 0x85, 0xc0, 0x74, 0x19, 0x83, 0x38, 0x04, 0x75, 0x14, 0x48, 0x8b, 0x80, 0x90, 0x00, 0x00, 0x00, 0x48, 0x85, 0xc0, 0x74, 0x08, 0x48, 0x8b, 0x00, 0x48, 0x85, 0xc0, 0x75, 0x02, 0x33, 0xc0, 0xc3}},
    // character position at +0x68
    {0x3093c0, 21, {0x0f, 0x10, 0x41, 0x68, 0x48, 0x8b, 0xc2, 0xf2, 0x0f, 0x10, 0x49, 0x78, 0x0f, 0x11, 0x02, 0xf2, 0x0f, 0x11, 0x4a, 0x10, 0xc3}},
    // the workbench rule: auth +0x19b, admin +0x19a, settings +0x3a vehicle_spawning
    {0x7e80f7, 75, {0x45, 0x0f, 0xb7, 0x96, 0x00, 0x01, 0x00, 0x00, 0x45, 0x33, 0xc0, 0x45, 0x8b, 0x89, 0xe8, 0x01, 0x00, 0x00, 0x0f, 0x1f, 0x80, 0x00, 0x00, 0x00, 0x00, 0x45, 0x3b, 0xc1, 0x74, 0x65, 0x41, 0x8b, 0x85, 0xe4, 0x01, 0x00, 0x00, 0x41, 0x03, 0xc0, 0x33, 0xd2, 0x41, 0xf7, 0xb5, 0xe0, 0x01, 0x00, 0x00, 0x49, 0x8b, 0x85, 0xd8, 0x01, 0x00, 0x00, 0x48, 0x8b, 0x14, 0xd0, 0x66, 0x44, 0x39, 0x92, 0x78, 0x01, 0x00, 0x00, 0x74, 0x05, 0x41, 0xff, 0xc0, 0xeb, 0xce}},
    {0x7e8142, 50, {0x80, 0xba, 0x98, 0x01, 0x00, 0x00, 0x00, 0x75, 0x2f, 0x80, 0xba, 0x9b, 0x01, 0x00, 0x00, 0x00, 0x75, 0x0d, 0x80, 0xba, 0x9a, 0x01, 0x00, 0x00, 0x00, 0x75, 0x04, 0x32, 0xdb, 0xeb, 0x02, 0xb3, 0x01, 0xe8, 0x38, 0x07, 0xb1, 0xff, 0x80, 0x78, 0x3a, 0x00, 0x0f, 0x84, 0xf4, 0x09, 0x00, 0x00, 0x84, 0xdb}},
};
bool g_map_ok = false;
bool g_peer_ok = false; // kPeerChecks passed: this host can check remote players (permissions, where they stand)

struct GStr { char* buf; uint32_t len; uint32_t cap; };
struct Ring { void** data; uint32_t cap; uint32_t head; uint32_t count; uint32_t pad; };
struct U32Ring { uint32_t* data; uint32_t cap; uint32_t head; uint32_t count; };
using SpawnFn = void*(__fastcall*)(void*, void*, void*, void*, void*, void*, void*, GStr*, const double*, Ring*, uint32_t);
using ReserveFn = void(__fastcall*)(GStr*, uint32_t);
using RingFreeFn = void(__fastcall*)(Ring*);
using EyeFn = void*(__fastcall*)(void*, double*, uint8_t, uint8_t);
using TickFn = void(__fastcall*)(void*, void*, void*, void*, void*, void*, void*, void*);

TickFn g_tick = nullptr;
SpawnFn g_spawn = nullptr;
ReserveFn g_reserve = nullptr;
RingFreeFn g_ring_free = nullptr;
EyeFn g_eye = nullptr;
uintptr_t g_vt_char = 0;
bool g_ready = false;

uint32_t g_vk_place = VK_INSERT, g_vk_undo = VK_DELETE, g_vk_release = VK_END;
double g_start_distance = 4.0, g_reach = 12.0;
constexpr double kVoxel = 0.25;     // one block = 0.25 m
constexpr ULONGLONG kSwapPeerMs = 10000; // a copy that is live here waits this long for slow players before the old one goes
constexpr ULONGLONG kSwapMaxMs = 30000;  // and this long for a copy that doesn't stream in (nobody near) or load

// ---- on-screen message (written on the game thread, drawn on the render thread) ----
std::mutex g_msg_mu;
std::string g_msg;
ULONGLONG g_msg_until = 0;
std::string shown_key(uint32_t vk);
bool word_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }
// The messages, the host's too, name the keys as they are by default: here they get the names of the keys this player has
// set. Not inside a name: in double quotes, or a part's ("Rotor End (Light)").
std::string own_keys(const std::string& s) {
    const struct { const char* word; uint32_t def, vk; } keys[] = {
        {"Insert", VK_INSERT, g_vk_place}, {"Delete", VK_DELETE, g_vk_undo}, {"End", VK_END, g_vk_release}};
    if (std::all_of(std::begin(keys), std::end(keys), [](const auto& k) { return k.vk == k.def; })) return s;
    static const std::vector<std::string> names = [&] {
        std::vector<std::string> v;
        for (const parts::PartDef& d : parts::kParts)
            if (std::any_of(std::begin(keys), std::end(keys), [&](const auto& k) { return strstr(d.name, k.word) != nullptr; })) v.push_back(d.name);
        std::sort(v.begin(), v.end(), [](const std::string& a, const std::string& b) { return a.size() > b.size(); }); // the longest first
        return v;
    }();
    std::string o;
    bool quoted = false;
    for (size_t i = 0; i < s.size();) {
        size_t n = 1;
        std::string put(1, s[i]);
        if (s[i] == '"') quoted = !quoted;
        else if (!quoted && (i == 0 || !word_char(s[i - 1]))) {
            const auto part = std::find_if(names.begin(), names.end(), [&](const std::string& p) { return s.compare(i, p.size(), p) == 0; });
            if (part != names.end()) n = part->size(), put = *part;
            else
                for (const auto& k : keys)
                    if (const size_t w = strlen(k.word); k.vk != k.def && s.compare(i, w, k.word) == 0 && (i + w == s.size() || !word_char(s[i + w]))) {
                        n = w, put = k.vk ? shown_key(k.vk) : std::string("(no key set)");
                        break;
                    }
        }
        o += put, i += n;
    }
    return o;
}
std::atomic<uint32_t> g_says{0}; // how many messages so far
void say(const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    ++g_says;
    swlog("%s", buf);
    std::string shown = own_keys(buf);
    std::lock_guard<std::mutex> lk(g_msg_mu);
    g_msg = std::move(shown);
    g_msg_until = GetTickCount64() + 3000;
}
std::atomic<bool> g_hud_on{false};
std::atomic<ULONGLONG> g_hud_until{0}; // the HUD shows only while step() keeps it alive
std::atomic<int> g_hud_slot{1};
std::atomic<ULONGLONG> g_capture_until{0}; // build mode input swallows only before this (see "Build mode input")
std::atomic<bool> g_hud_eraser{false}; // the eraser is on
// Hotbar contents for the HUD: index into kParts, -1 empty. Written on the game thread (setup, the
// parts panel), read by the render thread.
std::atomic<int> g_hud_icon[9] = {-1, -1, -1, -1, -1, -1, -1, -1, -1};
const char* hud_name(int slot) { // 1..9
    const int i = slot >= 1 && slot <= 9 ? g_hud_icon[slot - 1].load() : -1;
    return parts::valid(i) ? parts::at(i).name : nullptr;
}
std::atomic<bool> g_hud_gone[9] = {}; // that key keeps a mod part this world doesn't have
std::atomic<bool> g_hud_mouse{false}; // the input hooks are on (else only the keys work)
std::atomic<bool> g_hud_panel{false}; // the parts panel can open
char g_hint_keys[128] = "Insert place   Delete undo   End release"; // (no mouse)
std::atomic<bool> g_hud_help{false};  // the card with all keys shows
std::atomic<bool> g_hud_build{false}; // a build is open
char g_help_close[160] = "";          // how it closes
// The tools' buttons in the parts panel's title row, for who doesn't know the keys.
enum Tool { kToolCan, kToolWire, kToolMove, kToolMirror, kToolFiles, kToolHelp, kTools };
std::string g_tool_key[kTools]; // their keys (setup); empty: that one is off
std::atomic<int64_t> g_hud_money{-1}; // the balance (-1: this save doesn't use money)
std::atomic<int> g_hud_cost{-1};      // what the next click costs: the part, or everything a drag places (-1: nothing to say)
std::atomic<int> g_hud_mirror{0};    // the mirror plane: 0 off, 1-3 across x, y, z
std::atomic<uint32_t> g_hud_size{0}; // a drag going on: 7 bits each x, y, z, then 11 bits: how many parts (0 none)
char g_hint_panel[192] = "click a part: hold it   drag it onto a slot: keep it there   wheel: scroll   1-9 over a part: that key   Esc close";
// Parts panel: open (game thread), drawn while the HUD shows. The cursor (window pixels, from the GLFW callback) and
// the window size (from the present callback) are shared so both threads find the same cell under the cursor.
std::atomic<bool> g_panel_show{false};
std::atomic<bool> g_cursor_freed{false}; // the cursor is free only for the panel (set by cursor_mode_detour)
std::atomic<int> g_cur_x{-1}, g_cur_y{-1}, g_win_w{0}, g_win_h{0};
// A part in hand (picked in the panel, on no hotbar key: index into kParts, -1 none) and what a panel drag carries
// (icon index, -1 none) with where the drag started (window pixels). Written on the game thread.
std::atomic<int> g_hud_held{-1}, g_hud_drag{-1}, g_drag_x0{0}, g_drag_y0{0};

// Screen layout, shared by the HUD (render thread) and the panel's clicks (game thread): window pixels, origin top-left.
// The hotbar sits above the game's own toolbar. The parts panel, above the hotbar, copies the game's workbench inventory
// (c_ui_component_chooser): the 16 drawers in the
// game's order with a header each, square cells about 11 to a row, the game's colours, and an info panel on the right
// for the part under the cursor. A list of the drawers on the left jumps to one; the wheel scrolls.
constexpr int kPanelCols = 11;
// The panel's search box (top right). The text: game thread writes, render thread reads (both under g_search_mu).
// While it has focus, key presses type into it instead of reaching the game (see key_detour).
std::mutex g_search_mu;
char g_search[40] = {};
std::atomic<bool> g_search_focus{false};
std::atomic<uint8_t> g_part_match[parts::kAll]; // the part's name matches the search (1 with no search)
// The panel's scroll offset in pixels (game thread writes, both read) and the parts it shows (game thread: locked
// career parts hidden, like the workbench; 1 until the game's definitions are read).
std::atomic<int> g_panel_scroll{0};
std::atomic<int> g_drawer_pick{-1}, g_drawer_pick_at{0}; // the drawer last clicked in the list, and the scroll that gave
std::atomic<uint8_t> g_part_vis[parts::kAll];
// Every part in the order of the panel, as of the last mod parts that came (game thread writes).
std::mutex g_order_mu;
std::shared_ptr<const std::vector<uint16_t>> g_order = [] { // (kParts is in that order)
    std::vector<uint16_t> v;
    for (int i = 0; i < parts::kPartCount; ++i) v.push_back(uint16_t(i));
    return std::make_shared<const std::vector<uint16_t>>(std::move(v));
}();
std::shared_ptr<const std::vector<uint16_t>> part_order() {
    std::lock_guard<std::mutex> lk(g_order_mu);
    return g_order;
}
// Each part's thumbnail: the GL texture the game renders for its workbench inventory (0 = not found: a text tile).
std::atomic<uint32_t> g_part_tex[parts::kAll];
std::atomic<bool> g_tex_flat[parts::kMostMods]; // a mod part's picture is empty (mod_pics.inc)
#include "chips_view.inc"
struct Layout {
    float k;              // text and boxes grow with the window past 1080p
    float S, gap, pad;    // hotbar slot size, the gap between slots, the padding inside the bar
    float bx, by, bw, bh; // hotbar box
    float px, py, pw, ph; // panel box
    float title;          // title row height
    float lx, lw, lrow;   // drawer list: x, width, row height (rows from gy)
    float gx, gy, gw, gh; // grid area (scrolled, clipped)
    float C, cg, head_h;  // cell size, gap between cells, drawer header height
    float ix, iw;         // info panel x, width (iw 0: no room for it)
    float sx, sy, sw, sh; // search box, in the title row at the right
    int ntool, tool[kTools];           // the tools' buttons between title and search box (0: no room)
    float tx[kTools], ty, tw, th;
    int scroll, max_scroll;
    int ncat;                                // drawers with parts shown
    int cat[kDrawers];                       // their indices, in order (the last ones: kChipDrawer, kShopDrawer)
    float cat_top[kDrawers]; // content offset of each listed drawer's header (unscrolled)
    int items;                               // the parts, then the microcontrollers shown
    float cx[parts::kAll + kMaxChipRows], cy[parts::kAll + kMaxChipRows]; // each one's cell, top-left (scrolled); cy < 0: not shown
};
ULONGLONG g_catalog_next = 0; // when refresh_catalog reads the game's part definitions again
int part_price(int part); // money.inc: what a part costs, -1 not known
std::atomic<int> g_chip_price{-1}; // what a microcontroller costs, -1 not known
std::string hud_dollars(int64_t v) {
    std::string d = std::to_string(v);
    for (int i = int(d.size()) - 3; i > 0; i -= 3) d.insert(size_t(i), ",");
    return "$" + d;
}
Layout layout(int w, int h, int scroll) {
    Layout L{};
    L.k = std::fmax(1.f, h / 1080.f);
    const float k = L.k;
    // Slot size: 6.5% of the height (44-76 px at 1080p, growing past 1080p), and never wider than the window.
    float S = std::fmin(std::fmax(h * 0.065f, 44.f), 76.f * k);
    L.S = S = std::floor(std::fmin(S, (w - 24.f) / 10.2f));
    L.gap = std::floor(S * 0.1f), L.pad = std::floor(S * 0.12f);
    L.bw = 9 * S + 8 * L.gap + 2 * L.pad, L.bh = S + 2 * L.pad;
    // Above the game's own toolbar (bottom ~13% of the screen) and its held-item hint above that (~8% more), which
    // stay on screen in build mode: the bar's bottom edge sits 24% up from the bottom (seen in game 2026-12-19).
    L.bx = std::floor((w - L.bw) * 0.5f), L.by = std::floor(h * 0.76f - L.bh);
    // Panel: between the hint and message boxes at the top and the selected part's name over the bar.
    const float pad = std::floor(10 * k);
    const float top = std::floor(88 * k), bottom = L.by - std::floor(38 * k);
    L.py = top, L.ph = std::fmax(bottom - top, 120.f);
    L.title = std::floor(30 * k), L.head_h = std::floor(26 * k), L.lrow = std::floor(26 * k);
    L.cg = std::fmax(2.f, std::floor(4 * k));
    float lw = std::floor(170 * k), iw = std::floor((w >= 1500 * k ? 300 : 230) * k);
    float C = std::floor(std::fmin(std::fmax((L.ph - L.title - 2 * pad) * 0.16f, 28.f), 64.f * k));
    auto width = [&](float c) { return pad + lw + pad + kPanelCols * c + (kPanelCols - 1) * L.cg + (iw > 0 ? pad + iw : 0) + pad; };
    if (width(C) > w - 24) C = std::floor((w - 24 - width(0)) / kPanelCols); // width(0): everything but the cells
    if (C < 28 && iw > 0) { // narrow window: drop the info panel first, then shrink the drawer list
        iw = 0;
        C = std::floor(std::fmin(64.f * k, (w - 24 - width(0)) / kPanelCols));
    }
    if (C < 24) lw = std::floor(110 * k), C = std::floor((w - 24 - width(0)) / kPanelCols);
    L.C = C = std::fmax(C, 16.f);
    L.lw = lw, L.iw = iw;
    L.pw = width(C);
    L.px = std::floor((w - L.pw) * 0.5f);
    L.lx = L.px + pad;
    L.gx = L.lx + lw + pad, L.gw = kPanelCols * C + (kPanelCols - 1) * L.cg;
    L.gy = L.py + pad + L.title, L.gh = L.py + L.ph - pad - L.gy;
    L.ix = L.gx + L.gw + pad;
    L.sw = std::floor(std::fmin(std::fmax(L.iw, 240 * k), L.pw * 0.4f)), L.sh = std::floor(L.title - 4 * k);
    L.sx = L.px + L.pw - pad - L.sw, L.sy = L.py + pad + std::floor((L.title - L.sh) * 0.5f) - std::floor(3 * k);
    for (int t = 0; t < kTools; ++t)
        if (!g_tool_key[t].empty()) L.tool[L.ntool++] = t;
    if (L.ntool) {
        const float gap = std::floor(6 * k), from = std::fmax(L.gx, L.lx + std::floor(118 * k)), room = L.sx - std::floor(12 * k) - from;
        L.tw = std::floor(std::fmin(128 * k, (room - (L.ntool - 1) * gap) / L.ntool)), L.ty = L.sy, L.th = L.sh;
        if (L.tw < 56 * k) L.ntool = 0;
        for (int i = 0; i < L.ntool; ++i) L.tx[i] = from + i * (L.tw + gap);
    }
    // Content: per drawer with parts shown, a header and its rows.
    int n[kDrawers] = {};
    L.items = parts::kAll + std::clamp(g_chip_n.load(), 0, kMaxChipRows);
    const auto order = part_order();
    auto shown = [](int i) {
        return i >= parts::kAll || (g_part_vis[i].load(std::memory_order_relaxed) && g_part_match[i].load(std::memory_order_relaxed));
    };
    const int own = parts::kAll + g_chip_own.load();
    auto drawer = [own](int i) { return i >= own ? kShopDrawer : i >= parts::kAll ? kChipDrawer : int(parts::at(i).cat); };
    for (const uint16_t i : *order)
        if (shown(i)) ++n[drawer(i)];
    for (int i = parts::kAll; i < L.items; ++i) ++n[drawer(i)];
    float y = 0;
    for (int c = 0; c < kDrawers; ++c) {
        if (!n[c]) continue;
        L.cat[L.ncat] = c, L.cat_top[L.ncat] = y, ++L.ncat;
        y += L.head_h + ((n[c] + kPanelCols - 1) / kPanelCols) * (C + L.cg);
    }
    L.max_scroll = int(std::fmax(0.f, y - L.gh));
    // Drawer list rows shrink to fit every drawer in the grid's height (small windows).
    if (L.ncat) L.lrow = std::fmax(12.f, std::fmin(L.lrow, std::floor(L.gh / L.ncat)));
    L.scroll = scroll < 0 ? 0 : scroll > L.max_scroll ? L.max_scroll : scroll;
    int col = 0, prev = -1, li = -1;
    for (int i = 0; i < L.items; ++i) L.cy[i] = -1e9f;
    const auto put = [&](int i) { // (in drawer order)
        if (!shown(i)) return;
        const int c = drawer(i);
        if (c != prev) prev = c, col = 0, ++li, y = L.cat_top[li] + L.head_h;
        else if (col == kPanelCols) col = 0, y += C + L.cg;
        L.cx[i] = L.gx + col * (C + L.cg), L.cy[i] = L.gy + y - L.scroll;
        ++col;
    };
    for (const uint16_t i : *order) put(i);
    for (int i = parts::kAll; i < L.items; ++i) put(i);
    return L;
}
int part_at(const Layout& L, float x, float y) { // the part whose panel cell is under (x, y), else -1
    if (x < L.gx || x >= L.gx + L.gw || y < L.gy || y >= L.gy + L.gh) return -1; // the grid is clipped
    for (int i = 0; i < L.items; ++i)
        if (x >= L.cx[i] && x < L.cx[i] + L.C && y >= L.cy[i] && y < L.cy[i] + L.C) return i;
    return -1;
}
int tool_at(const Layout& L, float x, float y) { // the tool whose button is there, -1 none
    for (int i = 0; i < L.ntool; ++i)
        if (x >= L.tx[i] && x < L.tx[i] + L.tw && y >= L.ty && y < L.ty + L.th) return L.tool[i];
    return -1;
}
bool in_card(const Layout& L, float x, float y) { return L.iw > 0 && x >= L.ix - 5 * L.k && x < L.px + L.pw && y >= L.gy && y < L.gy + L.gh; }
bool in_search(const Layout& L, float x, float y) { return x >= L.sx && x < L.sx + L.sw && y >= L.sy && y < L.sy + L.sh; }
int slot_at(const Layout& L, float x, float y) { // the hotbar slot (1..9) under (x, y), else 0
    for (int i = 0; i < 9; ++i) {
        const float sx = L.bx + L.pad + i * (L.S + L.gap), sy = L.by + L.pad;
        if (x >= sx && x < sx + L.S && y >= sy && y < sy + L.S) return i + 1;
    }
    return 0;
}
int drawer_at(const Layout& L, float x, float y) { // row in the drawer list under (x, y) (index into L.cat), else -1
    if (x < L.lx || x >= L.lx + L.lw || y < L.gy) return -1;
    const int r = int((y - L.gy) / L.lrow);
    return r < L.ncat && L.gy + (r + 1) * L.lrow <= L.gy + L.gh ? r : -1; // only rows drawn whole (see draw_hud)
}
int drawer_shown(const Layout& L) { // row of the drawer to light, -1 none
    // The last drawers can't scroll up to the top: a clicked one is lit until the list moves on, and at the end the last one.
    if (const int c = g_drawer_pick.load(); c >= 0 && int(L.scroll) == g_drawer_pick_at.load())
        for (int i = 0; i < L.ncat; ++i)
            if (L.cat[i] == c) return i;
    if (L.ncat && L.max_scroll > 0 && L.scroll >= L.max_scroll) return L.ncat - 1;
    int r = L.ncat ? 0 : -1;
    for (int i = 0; i < L.ncat; ++i)
        if (L.cat_top[i] <= L.scroll + 1) r = i;
    return r;
}

// The old HUD (gltext): one texture, so each distinct string is rasterized again every frame. Used only when glui
// can't start (no usable GL).
void draw_hud_fallback(HDC dc, int slot, const char* name, const std::string& m) {
    if (name) {
        char line[240];
        if (slot) snprintf(line, sizeof line, "BUILD MODE   %d: %s", slot, name);
        else snprintf(line, sizeof line, "BUILD MODE   %s (in hand)", name); // slot 0: a part in hand, on no key
        gltext::draw_top(dc, line, 18, 30, {0.6f, 1.f, 0.6f, 1.f});
    }
    if (!m.empty()) gltext::draw_top(dc, ("Build Mode: " + m).c_str(), 22, 60, {1.f, 0.85f, 0.3f, 1.f});
}

// The game's workbench inventory colours (exe 0x672bf0, ABGR there): panel 0xeb141616, highlight 0xff5678c0,
// separators 0x32ffffff.
const glui::Color kUiPanel = glui::rgb(0x161614, 0.92f), kUiOrange = glui::rgb(0xc07856), kUiSep = glui::rgb(0xffffff, 0.2f);
const glui::Color kUiCell = glui::rgb(0x24272b, 0.95f), kUiCellHover = glui::rgb(0x34383e, 0.98f);

// What stands for a mod part without a picture: its size ("1x1") if its name says one, else the first letters of its words.
std::string short_name(const char* name) {
    const std::string_view s(name);
    const auto digit = [&](size_t k) { return k < s.size() && s[k] >= '0' && s[k] <= '9'; };
    for (size_t k = 1; k + 1 < s.size(); ++k)
        if (s[k] == 'x' && digit(k - 1) && digit(k + 1)) {
            size_t a = k, z = k + 1;
            while (a > 0 && digit(a - 1)) --a;
            while (digit(z)) ++z;
            if (z - a <= 6) return std::string(s.substr(a, z - a));
        }
    std::string o;
    for (size_t k = 0; k < s.size() && o.size() < 3; ++k) {
        const char c = s[k];
        const bool first = k == 0 || s[k - 1] == ' ' || s[k - 1] == '(' || s[k - 1] == ')' || s[k - 1] == '-';
        if (first && ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) o += c;
        else if (first && c >= 'a' && c <= 'z') o += char(c - 32);
    }
    return o.empty() ? "?" : o;
}
// A part's picture: the game's own thumbnail when we have it, else its name's first letters.
void part_icon(int i, float x, float y, float size, float alpha) {
    using namespace glui;
    if (!parts::valid(i)) return;
    const modpool::Part* mod = modpool::part(i); // (with a hidden cell far away, the game's picture shows a dot)
    if (const uint32_t tex = g_part_tex[i].load(std::memory_order_relaxed); tex && !(mod && (mod->ghosts || g_tex_flat[i - parts::kPartCount].load()))) {
        const float in = std::floor(size * 0.04f);
        // The game renders it into a framebuffer texture: row 0 is the bottom, so flip v for glui (row 0 at the top).
        image(tex, x + in, y + in, size - 2 * in, size - 2 * in, ImageRegion{0.f, 1.f, 1.f, 0.f}, rgb(0xffffff, alpha));
        return;
    }
    if (i >= parts::kPartCount) {
        const std::string s = short_name(parts::at(i).name);
        text(s.c_str(), x + size * 0.5f, y + size * 0.58f, std::fmax(9.f, size * (s.size() > 3 ? 0.22f : 0.28f)), Weight::Semibold, rgb(0xd8d8d8, alpha), Align::Center);
        return;
    }
    char t[4] = {};
    int n = 0;
    for (const char* p = parts::kParts[i].name; *p && n < 3; ++p)
        if ((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || (n == 0 && *p >= 'a' && *p <= 'z')) t[n++] = *p;
    text(t, x + size * 0.5f, y + size * 0.58f, std::fmax(9.f, size * 0.28f), Weight::Semibold, rgb(0xd8d8d8, alpha), Align::Center);
}

// Fits s into width wmax at size sz (shrinks the size, never below 60%; then cuts the end with "...").
float fit_text(char* s, size_t cap, float sz, float wmax, glui::Weight wt) {
    using namespace glui;
    const float tw = text_width(s, sz, wt);
    if (tw <= wmax || tw <= 0) return sz;
    const float shrunk = std::floor(sz * wmax / tw);
    if (shrunk >= sz * 0.6f) return shrunk;
    sz = std::floor(sz * 0.6f);
    size_t len = strlen(s);
    while (len > 1 && text_width(s, sz, wt) > wmax) {
        while (len > 1 && (static_cast<unsigned char>(s[len - 1]) & 0xc0) == 0x80) --len; // (whole letters)
        s[--len] = 0;
        if (len >= 3 && len + 1 < cap) {
            size_t to = len - 3;
            while (to > 0 && (static_cast<unsigned char>(s[to]) & 0xc0) == 0x80) --to;
            s[to] = s[to + 1] = s[to + 2] = '.', s[len = to + 3] = 0;
        }
    }
    return sz;
}

// Text in lines as wide as w, at most `rows` of them; line(text) draws one. The view is what is left over.
template <class F> std::string_view wrap_text(std::string_view left, float size, float w, int rows, glui::Weight wt, F line) {
    char b[200];
    for (int row = 0; row < rows && !left.empty(); ++row) {
        size_t take = 0;
        for (size_t e = 0; e <= left.size() && e < sizeof b - 1; ++e) {
            if (e < left.size() && left[e] != ' ') continue;
            snprintf(b, sizeof b, "%.*s", int(e), left.data());
            if (take && glui::text_width(b, size, wt) > w) break;
            take = e;
        }
        const size_t word = std::min(left.find(' '), left.size());
        snprintf(b, sizeof b, "%.*s", int(std::min(word, sizeof b - 1)), left.data());
        if (!take || (take == word && glui::text_width(b, size, wt) > w)) // no space in reach (Japanese, say): as many whole letters as fit
            for (take = 0; take < word && take < sizeof b - 5;) {
                size_t e = take + 1;
                while (e < left.size() && (static_cast<unsigned char>(left[e]) & 0xc0) == 0x80) ++e;
                snprintf(b, sizeof b, "%.*s", int(e), left.data());
                if (take && glui::text_width(b, size, wt) > w) break;
                take = e;
            }
        if (!take) break;
        snprintf(b, sizeof b, "%.*s", int(take), left.data());
        line(b);
        left.remove_prefix(take);
        while (!left.empty() && left.front() == ' ') left.remove_prefix(1);
    }
    return left;
}
std::string plain_text(std::string_view v, size_t most); // chips_hand.inc
#include "money_box.inc"
#include "can_mesh.h"
#include "can_hand_shape.h"
#include "lit_paint.h"
#include "can_hud.inc"
#include "props_hud.inc"
#include "files_hud.inc"
#include "wire_hud.inc"
#include "info_card.inc"
#include "help_hud.inc"
#include "mod_pics.inc"
// The control hints ('\n' starts a second row): right under the hotbar, in the gap above the game's held-item box (its top
// is 7% of the height below the hotbar with two lines of text, 5% with three; seen in game 2026-12-23). With a panel
// open they go at the top, next to it. Shrunk to fit a narrow window.
void draw_hints(const Layout& L, int w, int h, const char* hint, bool below) {
    using namespace glui;
    char row[2][384] = {};
    const char* nl = strchr(hint, '\n');
    snprintf(row[0], sizeof row[0], "%.*s", nl ? int(nl - hint) : int(strlen(hint)), hint);
    if (nl) snprintf(row[1], sizeof row[1], "%s", nl + 1);
    const float k = below ? std::fmax(h / 1080.f, 0.7f) : L.k; // (the gap shrinks with the window, unlike the rest)
    float hs = (below ? 14 : 15) * k;
    const float wide = std::fmax(text_width(row[0], hs, Weight::Regular), nl ? text_width(row[1], hs, Weight::Regular) : 0.f);
    const float room = below ? L.bw + 24 * L.k : float(w - 24); // (the price tag starts 14 k right of the hotbar)
    const float fit = std::fmin(1.f, (room - 24 * k) / std::fmax(wide, 1.f));
    hs *= fit;
    const float line = (below ? 19 : 26) * k, bw = wide * fit + 24 * k, bh = (nl ? 2 : 1) * line + (below ? 6 * k : 0);
    const float y = below ? std::floor(L.by + L.bh + 5 * k) : 14 * k;
    rect(std::floor((w - bw) * 0.5f), y, bw, bh, 6 * k, rgb(0x161614, 0.7f));
    for (int i = 0; i < (nl ? 2 : 1); ++i)
        text(row[i], w * 0.5f, y + (below ? 3 * k : 0) + (float(i) + 0.5f) * line + 0.35f * hs, hs, Weight::Regular, rgb(0xe0d4c8), Align::Center);
}

// The hotbar: nine slots along the bottom, each with the part's thumbnail and its number; the selected slot is lit
// and its name sits above the strip, the control hints below it. Messages go at the top. With the parts panel open, the
// panel sits above the hotbar.
void draw_hud(int w, int h, int slot, bool show_bar, const std::string& m) {
    using namespace glui;
    const bool with_can = g_hud_can.load(), wiring = g_hud_wire.load(), moves = g_hud_move.load(), loads = g_hud_load.load();
    const bool any_panel = show_bar && g_panel_show.load(), setup = any_panel && g_hud_props.load(), files = any_panel && g_hud_files.load(), panel = any_panel && !with_can && !setup && !files;
    const Layout L = layout(w, h, g_panel_scroll.load());
    const float k = L.k;
    const float mx = float(g_cur_x.load()), my = float(g_cur_y.load());
    const bool live = any_panel && g_cursor_freed.load(); // the cursor coordinates are window pixels only while it's free
    const int hover_part = live && panel ? part_at(L, mx, my) : -1, hover_slot = live ? slot_at(L, mx, my) : 0;
    const int hover_drawer = live && panel ? drawer_at(L, mx, my) : -1;
    const int held = g_hud_held.load(), drag = live && panel ? g_hud_drag.load() : -1;
    const ChipSnap chips_now = chip_snap();
    const ChipRef held_chip = chip_item(chips_now, held == kHeldChip ? held : -1);
    const bool held_ok = held_chip || parts::valid(held);
    g_chip_uploads = 0;
    float list_scroll = float(g_panel_scroll.load());
    if (files) { std::lock_guard<std::mutex> lk(g_files_mu); list_scroll = g_fv.scroll; }
    texts_frame(list_scroll);
    if (show_bar) {
        const float S = L.S;
        shadow(L.bx, L.by, L.bw, L.bh, 8, 12, rgb(0x000000, 0.35f));
        rect(L.bx, L.by, L.bw, L.bh, 6, kUiPanel, 1, kUiSep);
        for (int i = 0; i < 9; ++i) {
            const bool sel = with_can ? i + 1 == g_hud_cslot.load() : i + 1 == slot && !held_ok && !wiring && !moves && !setup && !files && !loads, hov = i + 1 == hover_slot; // a part in hand: no slot lit
            const float x = L.bx + L.pad + i * (S + L.gap), y = L.by + L.pad;
            rect(x, y, S, S, 4, hov ? kUiCellHover : kUiCell, sel || hov ? 2.f : 1.f,
                 sel ? kUiOrange : hov ? rgb(0xffffff, 0.6f) : rgb(0xffffff, 0.12f));
            if (with_can) {
                const float in = std::floor(S * 0.14f);
                rect(x + in, y + in, S - 2 * in, S - 2 * in, 4, rgb(g_hud_color[i].load()), 1.f, rgb(0xffffff, 0.25f));
            } else {
                if (g_hud_gone[i].load()) text("mod", x + S * 0.5f, y + S * 0.58f, std::fmax(9.f, S * 0.24f), Weight::Semibold, rgb(0x808080, 0.8f), Align::Center);
                else part_icon(g_hud_icon[i].load(), x, y, S, sel ? 1.f : 0.8f);
            }
            char num[2] = {char('1' + i), 0};
            text(num, x + (with_can ? 0.03f : 0.1f) * S, y + (with_can ? 0.2f : 0.27f) * S, std::fmax(10.f, 0.2f * S), Weight::Semibold,
                 sel ? kUiOrange : rgb(0xffffff, 0.6f));
        }
        char held_name[96];
        if (with_can) snprintf(held_name, sizeof held_name, "Spray can: #%06X, %s%s", g_hud_color[std::clamp(g_hud_cslot.load(), 1, 9) - 1].load(), kWidthName[g_hud_width.load() & 3], g_hud_soft.load() ? ", soft" : ", solid");
        else if (held_ok) snprintf(held_name, sizeof held_name, "%.80s (in hand)", held_chip ? held_chip->file.c_str() : parts::at(held).name);
        const bool eraser = g_hud_eraser.load();
        const int wk = g_hud_wire_kind.load();
        if (wiring) snprintf(held_name, sizeof held_name, "Wiring: %s", wk < 0 ? "all types" : wk < kWireKinds ? wire_kind_text(kWireKind[wk]) : "");
        const char* name = setup ? "Part settings" : files ? "Vehicles" : loads ? "Place the vehicle" : eraser ? "Eraser (X: back to placing)" : moves ? "Move the build" : wiring || with_can || held_ok ? held_name : hud_name(slot);
        if (const int64_t cash = g_hud_money.load(); cash >= 0) { // right of the hotbar: the balance, and what a click costs
            money_box(L.bx + L.bw + 14 * k, L.by + L.bh * 0.5f, k, cash, g_hud_cost.load());
        }
        text(name ? name : slot >= 1 && slot <= 9 && g_hud_gone[slot - 1].load() ? "(a mod part this world doesn't have)" : "(empty slot)", w * 0.5f, L.by - 10 * k, 18 * k, Weight::Semibold,
             eraser ? rgb(0xff7060) : wiring && wk >= 0 && wk < kWireKinds ? rgb(wire_rgb(kWireKind[wk])) : rgb(0xf0e6dc), Align::Center);
        const char* hint = setup ? (g_search_focus.load() ? "type   Backspace delete   Enter done   Esc leave it as it was" : g_hint_props)
                           : files              ? (g_files_save.load() ? g_hint_files_save : g_hint_files_load)
                           : loads              ? g_hint_load
                           : with_can && any_panel ? (g_search_focus.load() ? "type the colour: six digits 0-9 A-F   Enter / Esc done"
                                                                         : "click: this colour   1-9 over a colour: on that key   box: type a colour   Esc close")
                           : with_can           ? g_hint_can
                           : wiring             ? g_hint_wire
                           : moves              ? g_hint_move
                           : panel && g_search_focus.load() ? "type to search   Backspace delete   Enter / Esc done"
                           : panel                ? g_hint_panel
                           : g_hud_mouse.load() ? nullptr // the short line with key caps
                                                : g_hint_keys;
        if (hint) draw_hints(L, w, h, hint, !any_panel);
        else draw_key_line(L, w, h, eraser ? g_line_erase : g_hud_build.load() ? g_line_build : g_line_new);
    }
    if (const int mi = g_hud_mirror.load(); show_bar && mi >= 1 && mi <= 3) { // left of the hotbar, in the plane's colour
        static const char* const kName[] = {"MIRROR LEFT / RIGHT", "MIRROR UP / DOWN", "MIRROR FRONT / BACK"};
        static const uint32_t kRgb[] = {0xe05050, 0x50d050, 0x5a90f0};
        text(kName[mi - 1], L.bx - 14 * k, L.by + L.bh * 0.5f + 6 * k, 15 * k, Weight::Semibold, rgb(kRgb[mi - 1]), Align::Right);
    }
    if (const uint32_t sz = g_hud_size.load(); show_bar && sz && !panel) { // a drag: its size under the crosshair
        char t[64];
        int d[3] = {int(sz & 127), int(sz >> 7 & 127), int(sz >> 14 & 127)}, n = 0;
        t[0] = 0;
        for (int v : d)
            if (v > 1) n += snprintf(t + n, sizeof t - size_t(n), "%s%d", n ? " x " : "", v);
        const int parts_n = int(sz >> 21);
        snprintf(t + n, sizeof t - size_t(n), "%s%d part%s", n ? "   " : "", parts_n, parts_n == 1 ? "" : "s");
        text(t, w * 0.5f, h * 0.5f + 44 * k, 17 * k, Weight::Semibold, rgb(0xf0e6dc), Align::Center);
        text("Shift: other direction   Esc: cancel", w * 0.5f, h * 0.5f + 64 * k, 13 * k, Weight::Regular, rgb(0xe0d4c8, 0.8f), Align::Center);
    }
    if (show_bar && !any_panel && g_hud_help.load()) draw_help_card(L, w, g_help_close);
    if (setup) draw_props_panel(L, w, live, mx, my);
    if (files) draw_files_panel(L, w, live, mx, my);
    if (any_panel && with_can) draw_color_panel(L, w, live, mx, my);
    if (panel) {
        shadow(L.px, L.py, L.pw, L.ph, 8, 14, rgb(0x000000, 0.45f));
        rect(L.px, L.py, L.pw, L.ph, 6, kUiPanel, 1, kUiSep);
        const float ts = 18 * k;
        text("INVENTORY", L.lx, L.py + std::floor(10 * k) + L.title * 0.5f + 0.35f * ts, ts, Weight::Semibold, kUiOrange);
        rect(L.px + std::floor(10 * k), L.gy - std::floor(4 * k), L.pw - 2 * std::floor(10 * k), 1, 0, kUiSep);
        // Search box: the text (its end, if long) and a blinking caret while typing, else a grey prompt.
        char q[sizeof g_search];
        {
            std::lock_guard<std::mutex> lk(g_search_mu);
            memcpy(q, g_search, sizeof q);
        }
        const bool typing = g_search_focus.load(), hov_search = live && in_search(L, mx, my);
        rect(L.sx, L.sy, L.sw, L.sh, 4, hov_search || typing ? kUiCellHover : kUiCell, typing ? 2.f : 1.f,
             typing ? kUiOrange : rgb(0xffffff, hov_search ? 0.5f : 0.18f));
        {
            const float qs = std::fmin(15 * k, L.sh * 0.55f), tx = L.sx + 9 * k, by = L.sy + L.sh * 0.5f + 0.35f * qs;
            const float room = L.sw - 18 * k - (q[0] ? 18 * k : 0);
            const char* shown_q = q;
            while (*shown_q && text_width(shown_q, qs, Weight::Regular) > room) ++shown_q;
            if (q[0] || typing) {
                char line[sizeof g_search + 2];
                snprintf(line, sizeof line, "%s%s", shown_q, typing && (GetTickCount64() / 500) % 2 ? "|" : "");
                text(line, tx, by, qs, Weight::Regular, rgb(0xf0e6dc));
            } else {
                text("Search parts", tx, by, qs, Weight::Regular, rgb(0x8a8a8a));
            }
            if (q[0]) text("x", L.sx + L.sw - 12 * k, by, qs, Weight::Semibold, rgb(0xb0b0b0), Align::Center); // clear
            if (q[0] && !L.ncat)
                text("No parts match", L.gx + L.gw * 0.5f, L.gy + 40 * k, 16 * k, Weight::Regular, rgb(0xa0a0a0), Align::Center);
        }
        // The tools' buttons: name and key; dim while there is no build to use them on.
        for (int i = 0, over = live ? tool_at(L, mx, my) : -1; i < L.ntool; ++i) {
            const int t = L.tool[i];
            const bool build = g_hud_build.load(), can_use = build || t == kToolFiles || t == kToolHelp, hov = t == over && drag < 0;
            const bool lit = t == kToolMirror && g_hud_mirror.load() > 0;
            static const char* const kName[kTools] = {"Spray can", "Wiring", "Move", "Mirror", "", "All keys"};
            rect(L.tx[i], L.ty, L.tw, L.th, 4, hov ? kUiCellHover : kUiCell, lit ? 2.f : 1.f, lit ? kUiOrange : rgb(0xffffff, hov ? 0.5f : 0.18f));
            char nm[32];
            snprintf(nm, sizeof nm, "%s", t == kToolFiles ? (build ? "Save" : "Load") : kName[t]);
            const float cs = 11 * k, cw = key_cap(g_tool_key[t].c_str(), 0, 0, cs, false), mid = L.ty + L.th * 0.5f;
            const bool cap = cw < L.tw * 0.45f;
            const float sz = fit_text(nm, sizeof nm, 14 * k, L.tw - 12 * k - (cap ? cw + 4 * k : 0), Weight::Regular);
            text(nm, L.tx[i] + 7 * k, mid + 0.35f * sz, sz, Weight::Regular, can_use ? rgb(0xe8e0d8) : rgb(0x808080));
            if (cap) key_cap(g_tool_key[t].c_str(), L.tx[i] + L.tw - cw - 5 * k, mid, cs);
        }
        // Drawer list: the one at the top of the grid lit.
        const int shown = drawer_shown(L);
        const float ls = std::fmin(14 * k, L.lrow * 0.55f);
        for (int r = 0; r < L.ncat; ++r) {
            const float y = L.gy + r * L.lrow;
            if (y + L.lrow > L.gy + L.gh) break;
            if (r == shown || r == hover_drawer)
                rect(L.lx, y + 1, L.lw, L.lrow - 2, 4, r == hover_drawer ? kUiCellHover : kUiCell);
            if (r == shown) rect(L.lx, y + 3, std::floor(3 * k), L.lrow - 6, 1, kUiOrange);
            char nm[48];
            snprintf(nm, sizeof nm, "%s", drawer_name(L.cat[r]));
            const float sz = fit_text(nm, sizeof nm, ls, L.lw - 14 * k, Weight::Regular);
            text(nm, L.lx + 9 * k, y + L.lrow * 0.5f + 0.35f * sz, sz, Weight::Regular, r == shown ? kUiOrange : rgb(0xd8d8d8));
        }
        rect(L.gx - std::floor(5 * k), L.gy, 1, L.gh, 0, kUiSep);
        // Grid: drawer headers and cells, clipped to the grid area.
        set_clip(L.gx, L.gy, L.gw, L.gh);
        const float hs = std::fmin(14 * k, L.head_h * 0.55f);
        for (int r = 0; r < L.ncat; ++r) {
            const float y = L.gy + L.cat_top[r] - L.scroll;
            if (y > L.gy + L.gh || y + L.head_h < L.gy) continue;
            text(drawer_name(L.cat[r]), L.gx, y + L.head_h * 0.55f + 0.35f * hs, hs, Weight::Semibold, kUiOrange);
            rect(L.gx, y + L.head_h - 3, L.gw, 1, 0, kUiSep);
        }
        const int cur = held_chip ? kHeldChip : held_ok ? held : slot >= 1 && slot <= 9 ? g_hud_icon[slot - 1].load() : -1;
        for (int i = 0; i < L.items; ++i) {
            const float x = L.cx[i], y = L.cy[i];
            if (y + L.C < L.gy || y > L.gy + L.gh) continue;
            const ChipRef chip_c = i >= parts::kAll ? chip_item(chips_now, i) : nullptr;
            const bool hov = i == hover_part, lit = chip_c ? chip_c == held_chip : i == cur;
            rect(x, y, L.C, L.C, 3, hov ? kUiCellHover : kUiCell, hov || lit ? 2.f : 1.f,
                 lit ? kUiOrange : hov ? rgb(0xffffff, 0.6f) : rgb(0xffffff, 0.08f));
            if (chip_c) chip_icon(*chip_c, x, y, L.C, hov || lit ? 1.f : 0.9f, true);
            else part_icon(i, x, y, L.C, hov || lit ? 1.f : 0.9f);
        }
        clear_clip();
        // Scroll bar.
        if (L.max_scroll > 0) {
            const float total = L.gh + L.max_scroll, bh = std::fmax(20 * k, L.gh * L.gh / total);
            const float by = L.gy + (L.gh - bh) * L.scroll / L.max_scroll;
            rect(L.gx + L.gw + std::floor(2 * k), by, std::floor(3 * k), bh, 1, rgb(0xffffff, 0.35f));
        }
        // Info panel: the part under the cursor, else the one a click places now.
        if (L.iw > 0) {
            const bool on_card = live && drag < 0 && g_card_item != INT_MIN && in_card(L, mx, my); // (so that it can be scrolled)
            const int info = drag >= 0 ? drag : on_card ? g_card_item : hover_part >= 0 ? hover_part : cur;
            rect(L.ix - std::floor(5 * k), L.gy, 1, L.gh, 0, kUiSep);
            const ChipRef chip_here = on_card ? g_card_chip : chip_item(chips_now, info);
            draw_info_card(info, chip_here, L.ix, L.gy, L.iw - std::floor(4 * k), L.gy + L.gh - 42 * k, k);
            const char* how = chip_here && !chip_here->text ? "" : chip_here ? "Click: take it in hand" : drag >= 0 ? "Drop it on a hotbar slot to keep it there" : "Click: take it in hand";
            char hb[64];
            snprintf(hb, sizeof hb, "%s", how);
            const float hsz = fit_text(hb, sizeof hb, 13 * k, L.iw, Weight::Regular);
            text(hb, L.ix, L.gy + L.gh - 22 * k, hsz, Weight::Regular, rgb(0x909090));
            if (drag < 0 && !chip_here) {
                snprintf(hb, sizeof hb, "Drag: onto a hotbar slot");
                text(hb, L.ix, L.gy + L.gh - 4 * k, fit_text(hb, sizeof hb, 13 * k, L.iw, Weight::Regular), Weight::Regular, rgb(0x909090));
            }
        }
        // A drag: its icon follows the cursor once it has moved off the press point.
        const float dx = mx - g_drag_x0.load(), dy = my - g_drag_y0.load();
        if (parts::valid(drag) && dx * dx + dy * dy > 25 * k * k) {
            const float d = std::fmax(L.C, L.S * 0.8f);
            rect(mx - d * 0.5f, my - d * 0.5f, d, d, 4, rgb(0x24272b, 0.8f), 2.f, kUiOrange);
            part_icon(drag, mx - d * 0.5f, my - d * 0.5f, d, 0.95f);
        }
    }
    if (!m.empty()) {
        const std::string line = "Build Mode: " + m;
        const float ms = 18 * k;
        const float mw = text_width(line.c_str(), ms, Weight::Semibold) + 24 * k;
        rect(std::floor((w - mw) * 0.5f), 48 * k, mw, 30 * k, 6 * k, rgb(0x161614, 0.7f));
        text(line.c_str(), w * 0.5f, 48 * k + 15 * k + 0.35f * ms, ms, Weight::Semibold, rgb(0xffd94d), Align::Center);
    }
}

void lit_tick(bool building); // lit_glue.inc
void on_present(HDC dc) {
    const bool show_bar = g_hud_on.load() && GetTickCount64() < g_hud_until.load();
    lit_tick(show_bar);
    struct End { ~End() { lit::g.shown = false; } } end; // the next frame's picture starts without paint
    std::string m;
    {
        std::lock_guard<std::mutex> lk(g_msg_mu);
        if (GetTickCount64() <= g_msg_until) m = g_msg;
    }
    RECT rc{};
    HWND wnd = WindowFromDC(dc);
    const bool have_size = wnd && GetClientRect(wnd, &rc);
    if (have_size) g_win_w.store(rc.right - rc.left), g_win_h.store(rc.bottom - rc.top);
    if (!show_bar && m.empty()) return;
    const int slot = g_hud_slot.load();
    if (have_size && glui::begin(rc.right - rc.left, rc.bottom - rc.top)) {
        draw_can(rc.right - rc.left, rc.bottom - rc.top, show_bar);
        draw_wires(rc.right - rc.left, rc.bottom - rc.top, show_bar);
        draw_hud(rc.right - rc.left, rc.bottom - rc.top, slot, show_bar, m);
        glui::end();
        if (show_bar) look_at_mod_pics();
        return;
    }
    const int held = g_hud_held.load();
    const ChipRef chip_c = held == kHeldChip ? chip_snap().held : nullptr;
    const bool held_ok = chip_c || parts::valid(held);
    const char* name = chip_c ? chip_c->file.c_str() : held_ok ? parts::at(held).name : hud_name(slot);
    draw_hud_fallback(dc, held_ok ? 0 : slot, show_bar ? (name ? name : "-") : nullptr, m);
}

// ---- the build model (game thread only) ----
// A build is a list of components (parts from parts_table.h), each with a rotation, a cell in the voxel grid of the
// anchor frame (the vehicle's own frame: voxel (0,0,0) is the vehicle origin, confirmed in game 2026-12-19) and the body
// it is in. Body 0 is the main one. A part with a moving half (pivot, turret ring, hinge, linear track) writes that half
// into its child_body, and parts built on the moving half are in that body too. Several parts can share a child body
// (game saves have two pivot halves in one body: an axle between two pivots).
//
// Host and builders (the shape of a hosted server): every build is a Session the host
// owns. A player only reads a session's model (to aim and to draw the ghost) and asks the host for every change with a
// Req (start, place, remove, undo, release, pull, join); the host checks it against its own model, applies it and
// respawns. Several players can be builders of one session. In single player and for the host's own player both sides
// run here and a Req is a function call (send); for a client it will be a network message (step 2).
using geo::Vox; // (pieces.h has the cell and rotation helpers, and what a click or a drag places)
using geo::cell_key;
using geo::rot_apply;
using geo::vax;
using geo::vset;
constexpr uint16_t kLocalBuilder = 0;  // the player on this machine (a client's peer id later)
constexpr uint16_t kNobody = 0xffff;   // Comp::by of a part that came with a pulled vehicle
// A node wires go to, of a part whose definition doesn't say (a chip has its own) or isn't in parts_table.h: its place seen
// from the part's anchor cell, already turned the way the part is.
struct OwnNode { int8_t x, y, z; uint8_t type, out; bool chip; std::string label; };
struct Comp {
    const parts::PartDef* def;
    int R[9];   // rotation, column-major (R[3*j+i] = row i, column j): written as <o r=...> in this order
    uint8_t t;  // mirror bits (0 for parts placed here; pulled parts keep theirs)
    Vox vp;     // the part's anchor cell
    bool pending = false;     // changed since the last respawn: not in the spawned copy yet (the ghost outlines it)
    uint32_t id = 0;          // stable name for this part within its session (indices shift when parts go)
    uint32_t body = 0;        // the body it is in (0 main)
    uint32_t child_body = 0;  // a part with a moving half: the body that half is in
    bool write_child = true;  // false: a pulled part whose moving half wasn't found in the file (nothing is written)
    uint16_t by = kNobody;    // the builder who placed it (undo takes back only your own)
    std::shared_ptr<const std::string> raw, child_raw; // pulled: the file's own <c>..</c> (all its settings), written as is
    uint32_t home = 0;        // host: the moving half it sat on is gone (undone or removed): that half's body, to go back to if it returns
    uint32_t in = 0;          // host: the number (Copy::n) of the copy in the world it was spawned in, 0 none yet
    // host: that copy shows it in older paint. Not `pending`: paint can wait, moves no walls and never makes a boat whole
    // again (may_split).
    bool stale = false;
    bool reset = false;       // host: ... or with older settings (props_host.inc)
    std::shared_ptr<const std::vector<OwnNode>> nodes; // see OwnNode
};
// A part a pulled vehicle has that parts_table.h doesn't know (workshop, legacy): kept as it was in the file, and only
// its anchor cell counts as taken (its real footprint isn't known). Filled from 01_block in setup.
parts::PartDef g_unknown_def{};
// The body a part's cell belongs to: a part's own child cells (pivot head, turret plate) are in its child body, the
// rest in the body the part is in.
uint32_t body_of_cell(const Comp& o, int vox) { return vox >= o.def->nvox_parent ? o.child_body : o.body; }
constexpr int kIdentity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
// Every node of a part that a wire can go to: f(cell, type, output?, label).
template <class F>
void for_nodes(const Comp& c, F f) {
    if (c.nodes)
        for (const OwnNode& n : *c.nodes) f(Vox{c.vp.x + n.x, c.vp.y + n.y, c.vp.z + n.z}, int(n.type), n.out != 0, n.label.c_str());
    def_nodes(c.def, [&](int x, int y, int z, int type, bool out, const char* label, int) {
        const int l[3] = {(c.t & 1) ? -x : x, (c.t & 2) ? -y : y, (c.t & 4) ? -z : z};
        int w[3];
        rot_apply(c.R, l, w);
        f(Vox{c.vp.x + w[0], c.vp.y + w[1], c.vp.z + w[2]}, type, out, label);
    });
}
// The kind of a part's rope node in a cell (ropes.h), -1 none known.
int rope_kind(const Comp& c, const Vox& v) {
    int kind = -1;
    if (!in_table(c.def)) return kind; // (a mod part's: not known)
    def_nodes(c.def, [&](int x, int y, int z, int type, bool, const char*, int rope) {
        if (type != 8 || kind >= 0) return;
        const int l[3] = {(c.t & 1) ? -x : x, (c.t & 2) ? -y : y, (c.t & 4) ? -z : z};
        int w[3];
        rot_apply(c.R, l, w);
        if (v == Vox{c.vp.x + w[0], c.vp.y + w[1], c.vp.z + w[2]}) kind = rope;
    });
    return kind;
}
// cell -> the part there: index into comps, and which of its cells (index into PartDef::vox) it is
struct OccRef { int comp; int vox; };
// What a player needs of a build to aim at it and draw it.
struct Model {
    std::vector<Comp> comps;
    std::unordered_map<uint64_t, OccRef> occ;
    double anchor[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; // column-major, translation at [12..14]
    uint32_t rev = 0; // counts rebuild_occ, so every change of which parts there are
};
const Model kEmptyModel{};
// A build's copies in the world, all static and at the same anchor. The big copy is the vehicle itself: everything that
// has to stay in one vehicle (moving halves and what sits on them, linked parts, see core_bound), the file's extras, and
// in a small build or one nothing was taken out of yet every other part too. Taking a part out means spawning its copy
// again, so the first time that happens to a big build its plain parts are split over chunks (split_parts), and from then
// on only the part's own chunk is spawned and sent. Parts placed since go in small add-on copies.
// Copies are numbered in the order they were made.
struct Copy { uint32_t n = 0, gid = 0; bool live = false, ready = false, chunk = false; }; // gid 0: not spawned yet
enum class Kind { release, big, merge, add, chunk };
// Copies that replace others: the old ones stay until every new one is live here and for every player near, so nothing
// flickers. The files are all made at the start, then one is spawned a tick (a spawn call takes 8 ms or more).
struct Swap {
    struct Todo { uint32_t n; Kind kind; std::string xml; size_t parts; };
    std::vector<Copy> fresh;  // empty: no swap going on
    std::vector<Todo> todo;
    std::vector<Copy> old;
    ULONGLONG since = 0, live_at = 0, ready_at = 0;
    int margin = 0;
    double at[16] = {};       // the anchor they are all spawned at (the build may be moved meanwhile)
    bool on() const { return !fresh.empty(); }
};
constexpr size_t kMaxAdds = 8;      // small add-on copies at once, then they are merged into one
constexpr size_t kSplitMin = 500;   // plain parts a big copy needs before it is split
constexpr size_t kChunkMin = 150;   // parts a chunk aims for at least, and at which a merged add-on counts as one
constexpr size_t kChunkGoal = 12;   // chunks a split aims for
constexpr size_t kMaxChunks = 24;   // more than this (parts kept being added): split anew
// What a copy says about itself on <vehicle> (see make_xml), read back when a save made while building is loaded.
struct Mark {
    bool dynamic = false;
    std::string set, kind;
    uint32_t n = 0;
    int v = 0;                 // 0: 0.15.0 or older
    uint32_t swap = 0, of = 0; // the swap it came with (its first copy's number) and how many copies that had
    std::vector<uint32_t> old; // the copies that swap replaced
};
// A wire: a <logic_node_link>. raw: as the file had it, empty for one made here. For all types but electric `a` is the
// output and `b` the input. pa, pb: the parts at its ends (0: none known there).
struct Link { std::string raw; Vox a, b; uint8_t type = 0; uint32_t pa = 0, pb = 0, id = 0; bool one = false; }; // one: a rope that has both its nodes to itself
// One thing a builder did, for undo.
uint64_t g_coat_seq = 0;
struct Step {
    std::vector<uint32_t> added;                     // ids of the parts it placed
    std::vector<Comp> removed;                       // the parts it took out
    struct Rode { uint32_t id, before, after; };
    std::vector<Rode> rode;                          // parts that changed body with them
    struct Coat { uint32_t id; bool half; paint::Look before, after; uint64_t seq = 0; }; // seq: which coat came later
    std::vector<Coat> painted;                       // the parts (or their moving halves) it painted
    bool buried = false;                             // (from undo_step) its paint is on parts still there, but none of it shows
    uint32_t stroke = 0;                             // the spray stroke it was, 0 none
    std::vector<Link> wired, unwired;                // the wires it made and took out
    int moved[3] = {};                               // it moved the build: blocks along gizmo::axes
    struct Set { uint32_t id; uint16_t key; props::Raw before, after; }; // key: index into props::kDefs
    std::vector<Set> set;                            // the settings it changed
    bool rewired = false;                            // (from undo_step) nothing of its wires was there to take back or put back
    bool reset_since = false;                        // (from undo_step) a setting of it was changed again since: left alone
};
// A part whose paint differs from what its copy in the world shows: the players draw the difference themselves.
struct Spray {
    paint::Look shown[2], next[2];  // [0] the part, [1] its moving half: as the copy players see has it, and as the one that replaces it will
    bool has_next = false;
    std::vector<std::pair<uint16_t, uint32_t>> list; // wire::What and colour
};
// A build the host owns: the model plus everything about its copies in the world.
constexpr size_t kMaxBuildChips = 16u << 20;   // the text of all of a build's microcontrollers together
struct Session {
    size_t chip_room = kMaxBuildChips;   // text its microcontrollers may have together (more if it came with more)
    uint32_t id = 0;
    Model m;
    uint32_t file_n = 0, next_id = 1, next_body = 1;
    int moved[3] = {};            // blocks from where it was opened, along gizmo::axes
    std::map<std::array<int, 3>, std::vector<uint32_t>> been; // the places it has moved from, and the parts (ids, sorted) it had there
    std::unordered_map<uint32_t, std::array<double, 3>> at; // where each copy's group was spawned
    Copy big;                     // see Copy
    std::vector<Copy> adds;       // chunks and add-ons
    // Bodies whose moving half is gone, and the body its joint was in: what was on it was moved off, and nothing goes back
    // in until the half returns.
    std::unordered_map<uint32_t, uint32_t> dead;
    uint32_t live(uint32_t body) const { // the body itself, or the nearest one below it that is still there
        for (int i = 0; i < 64; ++i) {
            const auto k = dead.find(body);
            if (k == dead.end()) return body;
            body = k->second;
        }
        return 0;
    }
    Swap swap;
    bool split = false;           // the big copy's plain parts are in chunks
    bool no_split = false;        // never split (again): it failed, or the build is to end up as one copy
    uint32_t rooms = 0, rooms_of = 0; // closed rooms the game found in the hull, and the copy they were last counted in
    bool rooms_old = true;        // the build may have parts that count didn't see
    std::vector<Copy> strays;     // copies whose replacement failed to load: they stay until a full respawn works
    uint32_t next_copy = 1;
    std::vector<Vox> clash;    // cells a refused release found inside another vehicle (outlined red for a while)
    ULONGLONG clash_until = 0;
    // Edits mark the session dirty; it is brought up to date once no edit came for a while (flush_respawn), so a burst
    // of clicks costs one spawn instead of one each.
    bool dirty = false, flush_now = false;
    bool redo = false;          // the big copy is lost or out of date: only a full respawn helps
    ULONGLONG soft_at = 0, soft_from = 0; // the last and the first paint no copy has yet (soft_from 0: none), see flush_respawn
    std::unordered_map<uint32_t, Spray> sprays; // by part id
    ULONGLONG edited_at = 0, retry_at = 0, last_full = 0; // last_full: a flush still waits out the co-op respawn floor
    int spawn_fails = 0, load_fails = 0;
    std::vector<Comp> removed;      // parts taken out since the last respawn that are still in the spawned copy
    std::vector<uint16_t> builders; // who works on it
    uint64_t owner = 0;             // whose vehicle it is, see owners (files_host.inc)
    std::unordered_map<uint16_t, std::vector<Step>> steps; // per builder: what they did, newest last (undo)
    std::unordered_map<uint16_t, std::vector<Step>> undone; // per builder: how to do again what they undid (cleared by their next edit)
    // From a pulled vehicle (else these defaults): what its file had besides the parts, written back as it was.
    bool release_static = false;  // it was a static vehicle: End puts it back static
    Mark mark;                    // read from the file: it was a copy of a build
    std::string root_attrs;       // <vehicle> attributes other than data_version, is_static, bodies_id
    std::string authors = "<authors/>", root_extra; // <authors> and any other <vehicle> children
    std::string main_tag = "<body>";                // body 0's own start tag
    std::map<uint32_t, std::string> body_tag;       // other bodies' start tags (new ones get <body unique_id=id>)
    std::map<uint32_t, std::string> body_extra;     // a body's children other than <components>
    std::vector<Link> links;        // see links.inc
    uint32_t next_link = 1, link_ver = 1; // link_ver: counts changes of `links`
    std::vector<uint32_t> big_links; // the wires the big copy was written with (ids, sorted)
    mutable std::vector<uint32_t> live_list; // live_links, and what it was made from
    mutable uint32_t live_ver = 0, live_rev = 0;
    mutable std::unordered_set<uint32_t> wired; // has_wire, the same
    mutable uint32_t wired_ver = 0;
    uint32_t pulled_max_id = 0;                     // parts with id <= this came with the pulled vehicle
    modparts::Files mods;                           // the files of its mod parts that came with a loaded vehicle
    std::unordered_map<uint32_t, std::vector<std::wstring>> mod_files; // the ones written for each copy's group
    uint32_t bodies_floor = 0;                      // the file's bodies_id: new body ids go above it
    // The workbench a pulled vehicle came from (its group's edit area name, position and spawn matrix), given back to
    // the released vehicle so the map's popup (Cleanup, Return) and the workbench link still work. Empty: none.
    std::string bench;
    double bench_pos[3] = {}, bench_m[16] = {};
};
std::vector<std::unique_ptr<Session>> g_sessions;
uint32_t g_next_session = 1;
Session* find_session(uint32_t id) {
    for (auto& s : g_sessions)
        if (s->id == id) return s.get();
    return nullptr;
}
uint32_t g_file_tag = 0; // in the file names, so two game runs never share one
// The world the builds belong to: group ids only mean something inside one loaded world.
uintptr_t g_world_app = 0, g_world_lp = 0;
ULONGLONG g_respawn_delay = 300;      // after the last edit, for a small build
ULONGLONG g_respawn_per_part = 1;     // more per part of the build: a big vehicle costs more to respawn (and to send)
ULONGLONG g_respawn_max = 4000;       // never longer than this
// How long a session waits after its last edit before a full respawn: that writes and spawns the whole vehicle (about
// 125 bytes of XML and 15 us of spawn call per part, measured on a 1570-part ship) and sends it to every player, so a
// big build batches more changes per respawn. Add-on copies are small and wait much less (flush_respawn).
bool g_remotes = false; // other players are connected, with Build Mode or not (coop::host_tick): respawns go to them too
ULONGLONG g_respawn_floor = 0; // co-op: while remote players are connected, respawns wait at least this long
ULONGLONG respawn_wait(const Session& s) {
    if (g_respawn_delay == 0 && g_respawn_floor == 0) return 0;
    if (!g_remotes) return g_respawn_delay; // alone: the same short wait at any size
    ULONGLONG w = g_respawn_delay + g_respawn_per_part * ULONGLONG(s.m.comps.size());
    if (w > g_respawn_max) w = g_respawn_max;
    return w < g_respawn_floor ? g_respawn_floor : w;
}

bool same_comp(const Comp& a, const Comp& b) {
    if (chips::is_chip(a.def) && !(a.raw && b.raw && *a.raw == *b.raw)) return false; // another one of its size
    return a.def == b.def && a.t == b.t && a.body == b.body && a.vp.x == b.vp.x && a.vp.y == b.vp.y && a.vp.z == b.vp.z &&
           memcmp(a.R, b.R, sizeof a.R) == 0;
}
// After an edit: note what the copies in the world still have that the model doesn't. A part that was never spawned
// leaves nothing behind.
void note_removed(Session& s, const Comp& gone) {
    if (gone.in) s.removed.push_back(gone);
}
void spray_adopt(Session& s, const Comp& was, Comp& c);
// After placing: putting back exactly a part that is still in a copy just cancels its removal (and gets back what it
// had: a pulled part's own settings, its moving half's body).
void note_placed(Session& s, Comp& added) {
    for (size_t i = 0; i < s.removed.size(); ++i) {
        const Comp& r = s.removed[i];
        // Back on the moving half it had lost before it went: the copy still has it, but in another body by now.
        Comp on = r;
        const bool rejoins = r.home && r.home == added.body && r.body != added.body;
        if (rejoins) on.body = r.home;
        if (same_comp(on, added)) {
            added.raw = r.raw, added.child_raw = r.child_raw, added.child_body = r.child_body, added.write_child = r.write_child;
            added.id = r.id; // its wires come back with it
            added.pending = r.pending || rejoins, added.in = r.in, added.reset = r.reset;
            spray_adopt(s, r, added);
            s.removed.erase(s.removed.begin() + i);
            return;
        }
    }
}
// Every group a session's copies are in: the current ones, those waiting for their replacement, and strays.
std::vector<uint32_t> all_groups(const Session& s) {
    std::vector<uint32_t> g;
    auto add = [&g](uint32_t x) { if (x && std::find(g.begin(), g.end(), x) == g.end()) g.push_back(x); };
    add(s.big.gid);
    for (const Copy& c : s.adds) add(c.gid);
    for (const Copy& c : s.swap.fresh) add(c.gid);
    for (const Copy& c : s.swap.old) add(c.gid);
    for (const Copy& c : s.strays) add(c.gid);
    return g;
}

// What the next click places: hotbar part and rotation (game thread; the HUD reads copies).
const parts::PartDef* g_hotbar[9] = {};
std::string g_hot_name[9]; // what each key keeps: also a mod part this world doesn't have (g_hotbar: none)
int g_rot[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
uint8_t g_flip = 0; // mirror bits of the next part (1 x, 2 y, 4 z, its own axes)
bool g_eraser = false; // X: the left button removes too (off again once a part is chosen or the panel opens, as in the workbench)
int g_slot = 1; // 1..9
constexpr int kSlots = 9;
int g_held = -1; // a part in hand from the parts panel (its number, parts_all.h), used instead of the slot's; -1 none
bool part_allowed(const parts::PartDef* def); // the career has it unlocked (see refresh_catalog)
ChipRef g_held_chip; // ... or one of the player's microcontrollers
const parts::PartDef* cur_def() {
    if (g_held_chip) return chips::def(g_held_chip->info.w, g_held_chip->info.l);
    return parts::valid(g_held) ? &parts::at(g_held) : g_hotbar[g_slot - 1];
}
void select_slot(int slot) { // a hotbar slot is picked (key, wheel, click): the part in hand goes back
    g_slot = slot, g_held = -1, g_held_chip = nullptr, g_eraser = false;
    g_hud_slot.store(slot), g_hud_held.store(-1);
}

uintptr_t rd(uintptr_t a) { return *reinterpret_cast<const uintptr_t*>(a); }
template <class T> T rdv(uintptr_t a) { return *reinterpret_cast<const T*>(a); }

// Ring element i (logical), or 0.
uintptr_t ring_at(uintptr_t ring, uint32_t i) {
    const auto* r = reinterpret_cast<const Ring*>(ring);
    if (!r->data || !r->cap || i >= r->count) return 0;
    return reinterpret_cast<uintptr_t>(r->data[(r->head + i) % r->cap]);
}
uintptr_t find_group(uintptr_t scene, uint32_t gid) {
    const auto* r = reinterpret_cast<const Ring*>(scene + kSceneGroups);
    for (uint32_t i = 0; i < r->count; ++i) {
        const uintptr_t g = ring_at(scene + kSceneGroups, i);
        if (g && rdv<uint32_t>(g + kGroupId) == gid) return g;
    }
    return 0;
}
uintptr_t find_vehicle(uintptr_t scene, uint32_t vid) {
    const auto* r = reinterpret_cast<const Ring*>(scene + kSceneVehicles);
    for (uint32_t i = 0; i < r->count; ++i) {
        const uintptr_t v = ring_at(scene + kSceneVehicles, i);
        if (v && rdv<uint32_t>(v + kRecId) == vid) return v;
    }
    return 0;
}
// The live vehicle entry E for a vehicle id (ring at scene+0x4d48, see kPullChecks): +4 vid, +8 the c_vehicle_data,
// +0x10 state (5 live), +0x40 group id, +0x47 is_editable; byte +0 set while despawning.
uintptr_t find_entry(uintptr_t scene, uint32_t vid) {
    const auto* r = reinterpret_cast<const Ring*>(scene + kSceneEntries);
    for (uint32_t i = 0; i < r->count; ++i) {
        const uintptr_t e = ring_at(scene + kSceneEntries, i);
        if (e && rdv<uint32_t>(e + 4) == vid) return e;
    }
    return 0;
}
template <class F> void for_group_vehicles(uintptr_t scene, uint32_t gid, F f) {
    const uintptr_t g = find_group(scene, gid);
    if (!g) return;
    const auto* ids = reinterpret_cast<const U32Ring*>(g); // group +0: ring of u32 vehicle ids
    for (uint32_t i = 0; ids->data && ids->cap && i < ids->count; ++i) {
        const uintptr_t v = find_vehicle(scene, ids->data[(ids->head + i) % ids->cap]);
        if (v) f(v);
    }
}
// A group is one of our copies only if it still sits where we spawned it (guards against a reused id).
bool is_ours(uintptr_t scene, uint32_t gid, const double pos[3]) {
    const uintptr_t g = find_group(scene, gid);
    if (!g) return false;
    const double* t = reinterpret_cast<const double*>(g + kGroupPos);
    const double dx = t[0] - pos[0], dy = t[1] - pos[1], dz = t[2] - pos[2];
    return dx * dx + dy * dy + dz * dz < 1e-4;
}
void despawn_group(uintptr_t scene, uint32_t gid, const double pos[3]) {
    if (!is_ours(scene, gid, pos)) {
        swlog("group %u is not where our copy was: leaving it alone", gid);
        return;
    }
    int n = 0;
    for_group_vehicles(scene, gid, [&](uintptr_t v) { *reinterpret_cast<uint8_t*>(v) = 1; ++n; }); // despawn now
    swlog("despawned group %u (%d vehicle(s))", gid, n);
}
// How far a spawned group is. Its record gets its entry when the
// load is only queued; the bodies are there, and drawn from the next frame on, once the entry's state is 5. The game
// removes the record of a vehicle that fails to load. away: no entry, it hasn't been streamed in (yet).
enum class Load { gone, away, loading, live };
Load group_load(uintptr_t scene, uint32_t gid) {
    bool any = false;
    Load all = Load::live;
    for_group_vehicles(scene, gid, [&](uintptr_t rec) {
        if (rdv<uint8_t>(rec)) return; // on its way out
        any = true;
        const uintptr_t e = rd(rec + kRecLoaded);
        Load l = Load::away;
        if (e) {
            const uintptr_t v = rdv<uint32_t>(e + 0x10) == 5 && !rdv<uint8_t>(e) ? rd(e + 8) : 0;
            l = v && rdv<uint32_t>(v + 0x10) ? Load::live : Load::loading;
        }
        if (int(l) < int(all)) all = l;
    });
    return any ? all : Load::gone;
}
// The session that owns a group (its current copy or one still waiting to be replaced), or nullptr.
namespace leaving { uint32_t of(uint32_t session); bool is(uint32_t gid); void add_groups(std::vector<uint32_t>& to); } // leaving.inc
Session* session_of_group(uint32_t gid) {
    if (!gid) return nullptr;
    for (auto& s : g_sessions) {
        const std::vector<uint32_t> g = all_groups(*s);
        if (std::find(g.begin(), g.end(), gid) != g.end() || leaving::of(s->id) == gid) return s.get();
    }
    return nullptr;
}

// The workbench a group names (see kMapChecks), copied out: false when it names none or the read faults.
struct Bench { char name[256]; uint32_t len; double pos[3], m[16]; };
bool read_bench(uintptr_t scene, uint32_t gid, Bench& b) {
    b.len = 0;
    __try {
        const uintptr_t g = find_group(scene, gid);
        if (!g) return false;
        const GStr* n = reinterpret_cast<const GStr*>(g + kGroupBench);
        if (!n->buf || !n->len || n->len >= sizeof b.name || n->len >= n->cap) return false;
        memcpy(b.name, n->buf, n->len);
        b.name[n->len] = 0;
        b.len = n->len;
        memcpy(b.pos, reinterpret_cast<const void*>(g + kGroupBenchPos), sizeof b.pos);
        memcpy(b.m, reinterpret_cast<const void*>(g + kGroupSpawnM), sizeof b.m);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        b.len = 0;
        return false;
    }
}
// A released build as the workbench would leave it: on the map (every record's on_map), and, when it came from a
// workbench, that workbench's name, position and spawn matrix in its group. Same host tick as the spawn, before the
// records load (as 0x7e8bb0 does). The name goes in with the game's allocator (0x184cc0), as 0x7e86c9 does.
bool finish_release(uintptr_t scene, uint32_t gid, const Session& s) {
    if (!g_map_ok) return false;
    __try {
        int n = 0;
        for_group_vehicles(scene, gid, [&](uintptr_t rec) { *reinterpret_cast<uint8_t*>(rec + kRecOnMap) = 1; ++n; });
        bool bench = false;
        const uintptr_t g = find_group(scene, gid);
        if (g && !s.bench.empty()) {
            GStr* name = reinterpret_cast<GStr*>(g + kGroupBench);
            const uint32_t len = uint32_t(s.bench.size());
            if (!name->len) { // a fresh group's name is empty; never touch one that isn't
                g_reserve(name, len + 1);
                if (name->buf && name->cap > len) {
                    memcpy(name->buf, s.bench.c_str(), len + 1);
                    name->len = len;
                    memcpy(reinterpret_cast<void*>(g + kGroupBenchPos), s.bench_pos, sizeof s.bench_pos);
                    memcpy(reinterpret_cast<void*>(g + kGroupSpawnM), s.bench_m, sizeof s.bench_m);
                    bench = true;
                }
            }
        }
        swlog("release: group %u on the map (%d vehicle(s))%s", gid, n, bench ? ", workbench link kept" : "");
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        swlog("release: marking group %u for the map faulted", gid);
        return false;
    }
}

// ---- part geometry ----
void rot_mul(const int A[9], const int B[9], int C[9]) { // C = A * B (all column-major)
    int tmp[9];
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i) tmp[3 * j + i] = A[i] * B[3 * j] + A[3 + i] * B[3 * j + 1] + A[6 + i] * B[3 * j + 2];
    memcpy(C, tmp, sizeof tmp);
}
// A rotation the game writes: each column a signed unit axis, all three different, determinant +1.
bool valid_rotation(const int R[9]) {
    int used = 0;
    for (int j = 0; j < 3; ++j) {
        int nz = 0, axis = -1;
        for (int i = 0; i < 3; ++i) {
            const int v = R[3 * j + i];
            if (v < -1 || v > 1) return false;
            if (v) ++nz, axis = i;
        }
        if (nz != 1 || (used >> axis) & 1) return false;
        used |= 1 << axis;
    }
    const int det = R[0] * (R[4] * R[8] - R[7] * R[5]) - R[3] * (R[1] * R[8] - R[7] * R[2]) + R[6] * (R[1] * R[5] - R[4] * R[2]);
    return det == 1;
}
// The part's cells relative to its anchor cell: R * Mir(t) * local voxel (verified on 186 game-written saves).
int part_cells(const parts::PartDef* def, const int R[9], uint8_t t, std::vector<Vox>& out) {
    const int n = def->nvox;
    out.resize(n);
    for (int i = 0; i < n; ++i) {
        const int l[3] = {(t & 1) ? -def->vox[i][0] : def->vox[i][0], (t & 2) ? -def->vox[i][1] : def->vox[i][1],
                          (t & 4) ? -def->vox[i][2] : def->vox[i][2]};
        int w[3];
        rot_apply(R, l, w);
        out[i] = {w[0], w[1], w[2]};
    }
    return n;
}
// The parts from mods this world has, by their names in vehicle files (mods.inc; on a remote player: the host's).
std::unordered_map<std::string, int> g_mods_here;
const parts::PartDef* mod_part(std::string_view name) {
    const auto k = g_mods_here.find(std::string(name));
    return k == g_mods_here.end() ? nullptr : &parts::at(k->second);
}
int owner_of(const Model& m, const Vox& v) {
    const auto it = m.occ.find(cell_key(v));
    return it == m.occ.end() ? -1 : it->second.comp;
}
int vox_of(const Model& m, const Vox& v) { // which cell of its part (index into PartDef::vox), -1 empty
    const auto it = m.occ.find(cell_key(v));
    return it == m.occ.end() ? -1 : it->second.vox;
}
void rebuild_occ(Model& m) {
    ++m.rev;
    m.occ.clear();
    std::vector<Vox> rel;
    for (size_t i = 0; i < m.comps.size(); ++i) {
        const Comp& c = m.comps[i];
        part_cells(c.def, c.R, c.t, rel);
        const int n = c.write_child ? c.def->nvox : c.def->nvox_parent; // a missing moving half takes no cells
        for (int k = 0; k < n; ++k)
            m.occ.emplace(cell_key({c.vp.x + rel[k].x, c.vp.y + rel[k].y, c.vp.z + rel[k].z}), OccRef{int(i), k});
    }
}
// What a build has in a cell, for geo::contact and geo::plan.
auto look_in(const Model& m) {
    return [&m](const Vox& v, geo::At& o) {
        const auto it = m.occ.find(cell_key(v));
        if (it == m.occ.end()) return false;
        const Comp& c = m.comps[size_t(it->second.comp)];
        o = {c.def, c.R, c.t, it->second.vox, body_of_cell(c, it->second.vox)};
        return true;
    };
}

// A part a click would place: its cells, whether they are free, the body it goes in.
struct Cand {
    const parts::PartDef* def = nullptr;
    int R[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    uint8_t t = 0;       // mirror bits (a flipped part)
    Vox vp{0, 0, 0};
    int n = 0;
    std::vector<Vox> cells; // cell i = voxel i of the part (part_cells order)
    bool free = false;
    bool mates = false;  // a face of it connects to a face of the build (see cand_mates)
    uint32_t body = 0;   // the body it goes in (Comp::body): that of the cell it was aimed at
    Vox from{0, 0, 0};   // the build's cell it was aimed at, and the face (the host works the spot out again)
    int axis = 0, out = 1;
};
void make_cand_at(const Model& m, const parts::PartDef* def, const int R[9], uint8_t t, const Vox& vp, Cand& c) {
    c.def = def, c.t = t;
    memcpy(c.R, R, sizeof c.R);
    c.vp = vp;
    std::vector<Vox> rel;
    c.n = part_cells(def, R, t, rel);
    c.cells.resize(c.n);
    c.free = true;
    for (int i = 0; i < c.n; ++i) {
        c.cells[i] = {vp.x + rel[i].x, vp.y + rel[i].y, vp.z + rel[i].z};
        if (owner_of(m, c.cells[i]) >= 0) c.free = false;
    }
}
// Where a part goes when you aim at a face: its near edge in the empty cell `at` beside the face (SWBuild flushShift:
// the lowest cell along `axis` when out = +1, the highest when out = -1), so parts that reach in negative directions
// from their anchor (08_wedge_4, windows) still sit against the face instead of in it.
void make_cand(const Model& m, const parts::PartDef* def, const int R[9], uint8_t t, const Vox& at, int axis, int out, Cand& c) {
    std::vector<Vox> rel;
    const int n = part_cells(def, R, t, rel);
    int lo = 1 << 30, hi = -(1 << 30);
    for (int i = 0; i < n; ++i) {
        if (parts::ghost_cell(def, i)) continue;
        const int v = vax(rel[i], axis);
        lo = v < lo ? v : lo;
        hi = v > hi ? v : hi;
    }
    Vox vp = at;
    vset(vp, axis, vax(at, axis) - (out > 0 ? lo : hi));
    make_cand_at(m, def, R, t, vp, c);
}

// Why a part doesn't fit: a cell in the way is one that a part from a mod only keeps free (nothing to be seen there).
std::string taken_by(const Model& m, const Cand& c) {
    for (int i = 0; i < c.n; ++i) {
        const int o = owner_of(m, c.cells[size_t(i)]);
        if (o < 0) continue;
        const parts::PartDef* d = m.comps[size_t(o)].def;
        if (parts::ghost_cell(c.def, i)) return "no room: " + std::string(c.def->name) + " also takes up a hidden block further away, and " + (known(d) ? d->name : "another part") + " is there";
        if (parts::ghost_cell(d, vox_of(m, c.cells[size_t(i)]))) return "that spot is taken by a hidden block of " + std::string(d->name);
    }
    return "that spot is taken";
}

// Copies a game string: its length, 0 empty, ~0 when it can't be read or doesn't fit.
uint32_t copy_game_str(uintptr_t at, char* out, uint32_t size) {
    __try {
        const GStr s = rdv<GStr>(at);
        if (!s.buf || !s.len) return 0;
        if (s.len >= size) return ~0u;
        memcpy(out, s.buf, s.len);
        out[s.len] = 0;
        return s.len;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return ~0u;
    }
}
// The game's user folder, with a trailing separator. A server started with +server_dir keeps its files there instead
// (0x17d8d0: the string at 0xb25dd0 when it isn't empty).
std::wstring appdata_dir() {
    if (g_dedicated) {
        char u8[520];
        const uint32_t n = copy_game_str(game_base() + 0xb25dd0, u8, sizeof u8);
        if (n == ~0u) return L"";
        if (n) {
            wchar_t w[520];
            const int k = MultiByteToWideChar(CP_UTF8, 0, u8, int(n), w, 520);
            if (k <= 0) return L"";
            std::wstring d(w, size_t(k));
            if (d.back() != L'/' && d.back() != L'\\') d += L'/';
            return d;
        }
    }
    wchar_t buf[MAX_PATH];
    // the game's own call: an APPDATA variable changed by whatever starts the server doesn't count
    if (SHGetFolderPathW(nullptr, CSIDL_APPDATA | CSIDL_FLAG_CREATE, nullptr, SHGFP_TYPE_CURRENT, buf) != S_OK) return L"";
    return std::wstring(buf) + L"\\Stormworks\\";
}
std::wstring vehicles_dir() {
    const std::wstring d = appdata_dir();
    return d.empty() ? d : d + L"data\\vehicles\\";
}

// What the mod keeps for itself: <mod folder>\data\, which an SWML update leaves as it is.
std::wstring own_dir() {
    const std::wstring d = std::wstring(mod_dir()) + L"\\data";
    CreateDirectoryW(d.c_str(), nullptr);
    return d + L"\\";
}

// Component XML as the game writes it: <c d= t=><o r= sc= settings><vp/>children</o></c>; no d for 01_block, no t
// when 0, r always. The settings are what saved parts of the type carry (parts_table.h, from game saves), so a part
// starts the way a freshly placed one does (tanks take fluid, engines have force, levers have their range).
void comp_xml(std::string& s, const char* d, const int R[9], uint8_t t, const Vox& vp, unsigned sc, const char* attrs,
              const char* children) {
    char b[200];
    s += "<c";
    if (d) { s += " d=\""; s += d; s += "\""; }
    if (t) { snprintf(b, sizeof b, " t=\"%d\"", t); s += b; }
    snprintf(b, sizeof b, "><o r=\"%d,%d,%d,%d,%d,%d,%d,%d,%d\" sc=\"%u\"", R[0], R[1], R[2], R[3], R[4], R[5], R[6], R[7], R[8], sc);
    s += b;
    if (attrs[0]) { s += ' '; s += attrs; }
    s += "><vp";
    if (vp.x) { snprintf(b, sizeof b, " x=\"%d\"", vp.x); s += b; }
    if (vp.y) { snprintf(b, sizeof b, " y=\"%d\"", vp.y); s += b; }
    if (vp.z) { snprintf(b, sizeof b, " z=\"%d\"", vp.z); s += b; }
    s += "/>";
    s += children;
    s += "</o></c>";
}
// Where a part's moving half goes: vp + R * Mir(t) * child_at, with the same r and t (the game's rule).
Vox child_vp(const Comp& c) {
    const int l[3] = {(c.t & 1) ? -c.def->child_at[0] : c.def->child_at[0], (c.t & 2) ? -c.def->child_at[1] : c.def->child_at[1],
                      (c.t & 4) ? -c.def->child_at[2] : c.def->child_at[2]};
    int w[3];
    rot_apply(c.R, l, w);
    return Vox{c.vp.x + w[0], c.vp.y + w[1], c.vp.z + w[2]};
}
void part_xml(std::string& s, const Comp& c) {
    if (c.raw) s += *c.raw;
    else if (const props::New* n = in_table(c.def) ? props::fresh(int(c.def - parts::kParts), false) : nullptr)
        comp_xml(s, c.def->xml_d, c.R, c.t, c.vp, c.def->sc, n->attrs, n->children);
    else comp_xml(s, c.def->xml_d, c.R, c.t, c.vp, c.def->sc, c.def->attrs, c.def->children);
}
void child_xml(std::string& s, const Comp& c) {
    if (c.child_raw) s += *c.child_raw;
    else if (const props::New* n = in_table(c.def) ? props::fresh(int(c.def - parts::kParts), true) : nullptr)
        comp_xml(s, c.def->child, c.R, c.t, child_vp(c), c.def->child_sc, n->attrs, n->children);
    else comp_xml(s, c.def->child, c.R, c.t, child_vp(c), c.def->child_sc, c.def->child_attrs, c.def->child_children);
}
// ---- paint: a part's colours are in its XML text (Comp::raw), so copies, undo and saves carry them ----
bool look_of(const Comp& c, bool half, paint::Look& out) {
    if (!known(c.def) || (half && (!c.def->child || !c.write_child))) return false;
    std::string x;
    half ? child_xml(x, c) : part_xml(x, c);
    return paint::read_any(x, half ? c.def->child_sc : c.def->sc, out);
}
bool set_look(Comp& c, bool half, const paint::Look& to) {
    std::string x;
    half ? child_xml(x, c) : part_xml(x, c);
    if (!paint::write(x, half ? c.def->child_sc : c.def->sc, to)) return false;
    (half ? c.child_raw : c.raw) = std::make_shared<const std::string>(std::move(x));
    return true;
}
bool same_look(const paint::Look& a, const paint::Look& b) {
    return paint::bc_of(a) == paint::bc_of(b) && paint::bc2_of(a) == paint::bc2_of(b) && paint::bc3_of(a) == paint::bc3_of(b) && a.sc == b.sc && a.odd_sc == b.odd_sc;
}
// Works out what the players have to draw over the copies, and whether the part's copy is out of date.
void spray_update(Session& s, Comp& c) {
    const auto k = s.sprays.find(c.id);
    if (k == s.sprays.end()) { c.stale = false; return; }
    Spray& p = k->second;
    p.list.clear();
    bool stale = false;
    for (const bool half : {false, true}) {
        paint::Look now;
        if (!look_of(c, half, now)) continue;
        const paint::Look &shown = p.shown[half], &next = p.has_next ? p.next[half] : shown;
        stale = stale || !same_look(now, next);
        if (same_look(now, shown) && same_look(now, next)) continue;
        const uint16_t bit = half ? wire::kHalf : 0;
        if (now.bare && now.bc2 == paint::kNone && now.bc3 == paint::kNone) {
            p.list.push_back({uint16_t(wire::kWhole | bit), paint::bc_of(now)});
            continue;
        }
        for (size_t i = 0; i < now.sc.size() && i <= wire::kFaceMax; ++i)
            if (i >= shown.sc.size() || i >= next.sc.size() || now.sc[i] != shown.sc[i] || now.sc[i] != next.sc[i]) p.list.push_back({uint16_t(i | bit), now.sc[i]});
        auto slot = [&](uint16_t what, uint32_t a, uint32_t b, uint32_t d) { if (a != b || a != d) p.list.push_back({uint16_t(what | bit), a}); };
        slot(wire::kBc, paint::bc_of(now), paint::bc_of(shown), paint::bc_of(next));
        slot(wire::kBc2, paint::bc2_of(now), paint::bc2_of(shown), paint::bc2_of(next));
        slot(wire::kBc3, paint::bc3_of(now), paint::bc3_of(shown), paint::bc3_of(next));
    }
    c.stale = stale && c.in;
    if (!stale && !p.has_next && p.list.empty()) s.sprays.erase(k); // painted back to what it was
}
// Before a part's paint changes: remember how its copy shows it.
void spray_note(Session& s, const Comp& c) {
    if (s.sprays.count(c.id)) return;
    Spray p;
    look_of(c, false, p.shown[0]), look_of(c, true, p.shown[1]);
    s.sprays.emplace(c.id, std::move(p));
}
// `c` takes the place of `was`, which was taken out but is still in the copy: what the copy shows there is known from it.
void spray_adopt(Session& s, const Comp& was, Comp& c) {
    Spray p;
    if (const auto k = s.sprays.find(was.id); k != s.sprays.end()) p = std::move(k->second), s.sprays.erase(k);
    else look_of(was, false, p.shown[0]), look_of(was, true, p.shown[1]);
    s.sprays[c.id] = std::move(p);
    spray_update(s, c);
}
// A copy with these parts was made just now. in_swap: the old one is still there until the swap is done.
void spray_written(Session& s, Comp& c, bool in_swap) {
    c.stale = c.reset = false;
    const auto k = s.sprays.find(c.id);
    if (k == s.sprays.end()) return;
    if (!in_swap) { s.sprays.erase(k); return; }
    look_of(c, false, k->second.next[0]), look_of(c, true, k->second.next[1]);
    k->second.has_next = true;
    spray_update(s, c);
}
// The swap is over: the new copies are what players see (done), or they never came.
void spray_swapped(Session& s, bool done) {
    if (s.sprays.empty()) return;
    std::unordered_set<uint32_t> gone;
    for (auto& [id, p] : s.sprays) {
        gone.insert(id);
        if (p.has_next && done) p.shown[0] = std::move(p.next[0]), p.shown[1] = std::move(p.next[1]);
        p.has_next = false;
    }
    for (const Comp& r : s.removed) gone.erase(r.id); // (an undo may bring it back into its copy)
    for (Comp& c : s.m.comps) {
        if (!gone.erase(c.id)) continue;
        spray_update(s, c);
    }
    if (!done) return; // (the old copies still show parts taken out since, and an undo may bring them back: spray_prune)
    for (uint32_t id : gone) s.sprays.erase(id);
}
// Forgets the paint of parts no copy shows any more.
void spray_prune(Session& s) {
    if (s.sprays.empty() || s.swap.on() || !s.strays.empty()) return; // (older copies still show them)
    std::unordered_set<uint32_t> shown;
    for (const std::vector<Comp>* v : {&s.m.comps, &s.removed})
        for (const Comp& c : *v)
            if (c.in) shown.insert(c.id);
    std::erase_if(s.sprays, [&](const auto& p) { return !shown.count(p.first); });
}
// Paints places of a part (wire::What; the whole part takes its moving half along) and notes it in `st`. False: none
// changed. why: the reason, if the part can't be painted so.
bool paint_part(Session& s, Comp& c, const std::vector<wire::Face>& places, uint32_t rgb, Step& st, const char*& why) {
    bool any = false;
    for (const bool half : {false, true}) {
        paint::Look now;
        bool wanted = false;
        for (const wire::Face& f : places) wanted = wanted || f.what == wire::kWhole || ((f.what & wire::kHalf) != 0) == half;
        if (!wanted) continue;
        if (!look_of(c, half, now)) {
            if (!half) why = "Build Mode can't paint that part";
            continue;
        }
        const paint::Look was = now;
        for (const auto& [part, w, amount] : places) {
            const uint16_t k = uint16_t(w & ~wire::kHalf);
            if (k == wire::kWhole) paint::mix_whole(now, rgb, amount);
            else if (((w & wire::kHalf) != 0) != half) continue;
            else if (k == wire::kBc) paint::mix_bc(now, rgb, amount);
            else if (k <= wire::kFaceMax && k < now.sc.size() && c.def->nsurf == c.def->sc + c.def->child_sc) paint::mix_face(now, k, rgb, amount);
            else why = "that part can only be painted whole (X)"; // (its face list isn't the table's)
        }
        if (same_look(was, now)) continue;
        spray_note(s, c);
        if (!set_look(c, half, now)) { why = "Build Mode can't paint that part"; continue; }
        const auto k = std::find_if(st.painted.rbegin(), st.painted.rend(), [&](const Step::Coat& p) { return p.id == c.id && p.half == half; });
        if (k == st.painted.rend() || !same_look(k->after, was)) st.painted.push_back({c.id, half, was, now, ++g_coat_seq}); // (another player painted it in between: a coat of its own)
        else k->after = now;
        any = true;
    }
    spray_update(s, c);
    return any;
}

#include "links.inc"
// The vehicle file: body 0 first, then every other body that has something in it. A part with a moving half writes that
// half into its child body (a lone first half is dropped when the vehicle is saved and loaded again).
// Every copy of an open build says so on <vehicle>. The game ignores attributes it doesn't know and keeps a spawned file
// word for word in its save (vehicle_groups/<gid>.xml.bin, seen 2026-12-22), so copies loaded from any save, however old,
// can be told apart from real vehicles and put together again (find_family):
//   bm_build   "dynamic": the build is a vehicle that falls when released; "static": it was a static one
//   bm_set     the same for every copy of one build
//   bm_n       the copy's number; bm_kind "big", "chunk", "merge" (every add-on up to then in one) or "add"
//   bm_v       "2" since 0.16.0
//   bm_swap, bm_of, bm_old   it came with a swap: the number of that swap's first copy, how many copies it had and the
//              numbers of the copies they replaced (a save made half way has some of both, see pick_copies)
constexpr char kDynMark[] = "bm_build";
const char* kind_name(Kind k) {
    static const char* const n[] = {"release", "big", "merge", "add", "chunk"};
    return n[int(k)];
}
// The vehicle file. only: just these parts (a big copy still gets everything else of the file; the other kinds hold
// nothing but parts of the main body, see core_bound). lineage: the bm_swap attributes.
std::string make_xml(const Session& s, Kind kind, bool is_static, uint32_t n, const std::vector<const Comp*>* only, const std::string& lineage = {}) {
    const bool full = kind == Kind::release || kind == Kind::big; // the vehicle itself
    std::map<uint32_t, std::vector<std::pair<const Comp*, bool>>> bodies; // body -> (part, its moving half?) in order
    bodies[0];
    uint32_t max_body = full ? s.bodies_floor : 0;
    auto put = [&](const Comp& c) {
        bodies[c.body].push_back({&c, false});
        if (c.def->child && c.write_child) bodies[c.child_body].push_back({&c, true});
    };
    if (only)
        for (const Comp* c : *only) put(*c);
    else
        for (const Comp& c : s.m.comps) put(c);
    for (const auto& b : bodies) max_body = b.first > max_body ? b.first : max_body;
    char tmp[200];
    std::string x = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><vehicle data_version=\"3\"";
    if (full) x += s.root_attrs;
    x += " is_static=\"";
    x += is_static ? "true" : "false";
    x += '"';
    if (kind != Kind::release) {
        snprintf(tmp, sizeof tmp, " %s=\"%s\" bm_set=\"%x-%u\" bm_n=\"%u\" bm_kind=\"%s\" bm_v=\"2\"", kDynMark, s.release_static ? "static" : "dynamic",
                 g_file_tag, s.id, n, kind_name(kind));
        x += tmp;
        x += lineage;
    }
    if (max_body) { snprintf(tmp, sizeof tmp, " bodies_id=\"%u\"", max_body); x += tmp; }
    x += '>';
    x += full ? s.authors : "<authors/>";
    if (full) x += s.root_extra;
    x += "<bodies>";
    for (const auto& b : bodies) {
        if (b.first && b.second.empty()) continue;
        if (!b.first) x += full ? s.main_tag : "<body>";
        else if (const auto it = s.body_tag.find(b.first); it != s.body_tag.end()) x += it->second;
        else { snprintf(tmp, sizeof tmp, "<body unique_id=\"%u\">", b.first); x += tmp; }
        x += "<components>";
        for (const auto& [c, half] : b.second) half ? child_xml(x, *c) : part_xml(x, *c);
        x += "</components>";
        if (const auto it = s.body_extra.find(b.first); full && it != s.body_extra.end()) x += it->second;
        x += "</body>";
    }
    x += "</bodies><logic_node_links>";
    if (full)
        for (uint32_t i : live_links(s)) link_xml(x, s.links[i]);
    x += "</logic_node_links></vehicle>";
    return x;
}

// ---- reading a vehicle file (a pulled vehicle's design) ----
// A small reader for the game's own XML: elements, attributes in double quotes, comments, <?..?>. It keeps the text of
// every part as it was, so nothing the mod doesn't understand is lost.
struct XTag { size_t start = 0, open_end = 0, close_start = 0, end = 0; std::string_view name; bool empty = false; };
// The next element starting at or after p and before lim: its tag, body and end. False when there is none.
bool next_elem(std::string_view x, size_t p, size_t lim, XTag& t) {
    for (;;) {
        p = x.find('<', p);
        if (p == std::string_view::npos || p >= lim) return false;
        if (x.compare(p, 4, "<!--") == 0) { p = x.find("-->", p); if (p == std::string_view::npos) return false; p += 3; continue; }
        if (p + 1 < x.size() && (x[p + 1] == '?' || x[p + 1] == '!' || x[p + 1] == '/')) { p = tag_close(x, p); if (p == std::string_view::npos) return false; continue; }
        break;
    }
    t.start = p;
    size_t n = p + 1;
    while (n < x.size() && !strchr(" \t\r\n/>", x[n])) ++n;
    t.name = x.substr(p + 1, n - p - 1);
    t.open_end = tag_close(x, p);
    if (t.open_end == std::string_view::npos || t.open_end > lim) return false;
    t.empty = x[t.open_end - 2] == '/';
    if (t.empty) { t.close_start = t.end = t.open_end; return true; }
    int depth = 1;
    size_t i = t.open_end;
    while (depth > 0) {
        i = x.find('<', i);
        if (i == std::string_view::npos || i >= lim) return false;
        if (x.compare(i, 4, "<!--") == 0) { i = x.find("-->", i); if (i == std::string_view::npos) return false; i += 3; continue; }
        const size_t e = tag_close(x, i);
        if (e == std::string_view::npos) return false;
        if (x[i + 1] == '/') {
            if (--depth == 0) { t.close_start = i, t.end = e; return true; }
        } else if (x[i + 1] != '?' && x[i + 1] != '!' && x[e - 2] != '/') {
            ++depth;
        }
        i = e;
    }
    return false;
}
int xint(std::string_view tag, const char* name, int def) {
    std::string_view v;
    if (!xattr(tag, name, v)) return def;
    return atoi(std::string(v).c_str());
}
// What a build's copy says about itself (make_xml), from its <vehicle> tag.
Mark read_mark(std::string_view tag) {
    Mark m;
    std::string_view v;
    if (xattr(tag, kDynMark, v)) m.dynamic = v == "dynamic";
    if (xattr(tag, "bm_set", v)) m.set = v;
    if (xattr(tag, "bm_kind", v)) m.kind = v;
    m.n = uint32_t(std::max(0, xint(tag, "bm_n", 0)));
    m.v = xint(tag, "bm_v", 0);
    m.swap = uint32_t(std::max(0, xint(tag, "bm_swap", 0))), m.of = uint32_t(std::max(0, xint(tag, "bm_of", 0)));
    if (xattr(tag, "bm_old", v))
        for (size_t p = 0; p < v.size() && m.old.size() < 1000;) {
            m.old.push_back(uint32_t(strtoul(std::string(v.substr(p, 10)).c_str(), nullptr, 10)));
            p = v.find(',', p);
            if (p == std::string_view::npos) break;
            ++p;
        }
    return m;
}
// The nodes of a part Build Mode's table doesn't have: a chip's are in its own design, a retired part's in nodes_table.h.
std::string clean_label(std::string_view v) {
    std::string s;
    for (size_t i = 0; i < v.size() && s.size() < wire::kMaxLabel; ++i) {
        const unsigned char c = static_cast<unsigned char>(v[i]);
        if (c == '&') { // &amp; and the like
            static const struct { const char* in; char out; } k[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
            for (const auto& e : k)
                if (v.substr(i, strlen(e.in)) == e.in) { s += e.out, i += strlen(e.in) - 1; break; }
            continue;
        }
        if (c < 0x80) s += c < 0x20 || c == 0x7f ? ' ' : char(c);
        else if (c >= 0xc0) s += '?'; // (one for each letter)
    }
    return s;
}
// The <microprocessor_definition> of a part's text, "" none.
std::string_view chip_definition(std::string_view text) {
    XTag c, o, m;
    if (!next_elem(text, 0, text.size(), c) || c.empty || !next_elem(text, c.open_end, c.close_start, o) || o.name != "o") return {};
    for (size_t p = o.open_end; !o.empty && next_elem(text, p, o.close_start, m); p = m.end)
        if (m.name == "microprocessor_definition") return text.substr(m.start, m.end - m.start);
    return {};
}
std::shared_ptr<const std::vector<OwnNode>> own_nodes(std::string_view text, std::string_view d, const int R[9], uint8_t t) {
    std::vector<OwnNode> v;
    if (!valid_rotation(R)) return nullptr;
    auto add = [&](int x, int y, int z, int type, bool out, bool chip, std::string label) {
        if (!wire_type(type) || v.size() >= 250) return;
        const int l[3] = {(t & 1) ? -x : x, (t & 2) ? -y : y, (t & 4) ? -z : z};
        int w[3];
        rot_apply(R, l, w);
        for (int k : w)
            if (k < -127 || k > 127) return;
        const OwnNode n{int8_t(w[0]), int8_t(w[1]), int8_t(w[2]), uint8_t(type), uint8_t(out), chip, std::move(label)};
        for (const OwnNode& o : v) // two of a kind in one cell can't be told apart in the file: the game takes the first
            if (o.x == n.x && o.y == n.y && o.z == n.z && o.type == n.type && o.out == n.out) return;
        v.push_back(n);
    };
    if (d == "microprocessor") {
        chip::Info known;
        const char* why = "";
        if (const std::string_view def = chip_definition(text); !def.empty() && chip::check(def, known, why)) {
            for (const chip::Pin& p : known.pins) add(p.x, 0, p.z, p.type, p.out, true, clean_label(p.label));
            return v.empty() ? nullptr : std::make_shared<const std::vector<OwnNode>>(std::move(v));
        }
        XTag c, o, m, ns, n, in; // (a chip the game may still know what to do with)
        auto child = [&](const XTag& of, const char* name, XTag& out) {
            for (size_t p = of.open_end; !of.empty && next_elem(text, p, of.close_start, out); p = out.end)
                if (out.name == name) return true;
            return false;
        };
        if (!next_elem(text, 0, text.size(), c) || !child(c, "o", o) || !child(o, "microprocessor_definition", m) || !child(m, "nodes", ns)) return nullptr;
        for (size_t p = ns.open_end; !ns.empty && next_elem(text, p, ns.close_start, n); p = n.end) {
            if (n.name != "n" || !child(n, "node", in)) continue;
            const std::string_view tag = text.substr(in.start, in.open_end - in.start);
            std::string_view label;
            xattr(tag, "label", label);
            XTag at;
            int x = 0, y = 0, z = 0;
            if (child(in, "position", at)) {
                const std::string_view pt = text.substr(at.start, at.open_end - at.start);
                x = std::clamp(xint(pt, "x", 0), -200, 200), y = std::clamp(xint(pt, "y", 0), -200, 200), z = std::clamp(xint(pt, "z", 0), -200, 200);
            }
            add(x, y, z, xint(tag, "type", 0), xint(tag, "mode", 0) != 1, true, clean_label(label));
        }
    } else {
        for (const nodes::Old& k : nodes::kOld)
            if (d == k.d)
                for (int i = 0; i < k.n; ++i) {
                    const nodes::NodeDef& n = nodes::kNodes[k.first + i];
                    add(n.x, n.y, n.z, n.type, n.out != 0, false, n.label);
                }
    }
    return v.empty() ? nullptr : std::make_shared<const std::vector<OwnNode>>(std::move(v));
}
// Fills a session from a vehicle file. Parts in parts_table.h become normal parts (their own text kept for writing);
// other parts are kept with an unknown footprint; a moving half is matched to the part it belongs to by where it sits.
bool parse_design(const std::string& xml, Session& s, std::string& err) {
    const std::string_view x(xml);
    XTag root;
    size_t p = 0;
    do {
        if (!next_elem(x, p, x.size(), root)) { err = "no <vehicle> element"; return false; }
        p = root.end;
    } while (root.name != "vehicle");
    s.mark = read_mark(x.substr(root.start, root.open_end - root.start));
    // Root attributes, except the ones make_xml writes itself.
    {
        const std::string_view tag = x.substr(root.start, root.open_end - root.start);
        size_t i = 1 + root.name.size();
        while (i < tag.size()) {
            while (i < tag.size() && strchr(" \t\r\n", tag[i])) ++i;
            const size_t ns = i;
            while (i < tag.size() && tag[i] != '=' && !strchr(" \t\r\n/>", tag[i])) ++i;
            const std::string_view name = tag.substr(ns, i - ns);
            if (name.empty() || i >= tag.size() || tag[i] != '=' || i + 1 >= tag.size() || tag[i + 1] != '"') break;
            const size_t ve = tag.find('"', i + 2);
            if (ve == std::string_view::npos) break;
            if (name == "data_version") {
                if (atoi(std::string(tag.substr(i + 2, ve - i - 2)).c_str()) < 2) { err = "an old file format (data_version below 2)"; return false; }
            } else if (name == "bodies_id") s.bodies_floor = uint32_t(atoi(std::string(tag.substr(i + 2, ve - i - 2)).c_str()));
            else if (name.substr(0, 3) == "bm_") {} // ours: read_mark
            else if (name != "data_version" && name != "is_static") { s.root_attrs += ' '; s.root_attrs += tag.substr(ns, ve + 1 - ns); }
            i = ve + 1;
        }
    }
    if (root.empty) { err = "empty vehicle"; return false; }
    struct Raw { uint32_t body; std::string_view d; int R[9]; uint8_t t; Vox vp; std::string_view text; bool used; };
    std::vector<Raw> raws;
    bool first_body = true;
    XTag ch;
    for (size_t q = root.open_end; next_elem(x, q, root.close_start, ch); q = ch.end) {
        const std::string_view whole = x.substr(ch.start, ch.end - ch.start);
        if (ch.name == "authors") { s.authors = whole; continue; }
        if (ch.name == "logic_node_links") {
            XTag l;
            for (size_t r = ch.open_end; !ch.empty && next_elem(x, r, ch.close_start, l); r = l.end) {
                if (l.name != "logic_node_link") continue;
                Link lk{std::string(x.substr(l.start, l.end - l.start)), {0, 0, 0}, {0, 0, 0}};
                lk.type = uint8_t(std::clamp(xint(x.substr(l.start, l.open_end - l.start), "type", 0), 0, 255)), lk.id = s.next_link++;
                XTag e;
                for (size_t r2 = l.open_end; !l.empty && next_elem(x, r2, l.close_start, e); r2 = e.end) {
                    const std::string_view et = x.substr(e.start, e.open_end - e.start);
                    Vox v{xint(et, "x", 0), xint(et, "y", 0), xint(et, "z", 0)};
                    if (e.name == "voxel_pos_0") lk.a = v;
                    else if (e.name == "voxel_pos_1") lk.b = v;
                }
                s.links.push_back(std::move(lk));
            }
            continue;
        }
        if (ch.name != "bodies") { s.root_extra += whole; continue; }
        XTag b;
        for (size_t r = ch.open_end; !ch.empty && next_elem(x, r, ch.close_start, b); r = b.end) {
            if (b.name != "body") continue;
            const std::string_view btag = x.substr(b.start, b.open_end - b.start);
            uint32_t bid = 0;
            if (first_body) s.main_tag = btag, first_body = false;
            else {
                const int uid = xint(btag, "unique_id", 0);
                bid = uid > 0 && !s.body_tag.count(uint32_t(uid)) ? uint32_t(uid) : 0;
                if (!bid) bid = 0x40000000u + uint32_t(s.body_tag.size()); // no usable id: one of ours, renumbered below
                s.body_tag[bid] = btag;
            }
            if (const int uid = xint(btag, "unique_id", 0); uid > 0 && uint32_t(uid) > s.bodies_floor) s.bodies_floor = uint32_t(uid);
            XTag bc;
            for (size_t r2 = b.open_end; !b.empty && next_elem(x, r2, b.close_start, bc); r2 = bc.end) {
                if (bc.name != "components") { s.body_extra[bid] += x.substr(bc.start, bc.end - bc.start); continue; }
                XTag c;
                for (size_t r3 = bc.open_end; !bc.empty && next_elem(x, r3, bc.close_start, c); r3 = c.end) {
                    if (c.name != "c") continue;
                    const std::string_view ctag = x.substr(c.start, c.open_end - c.start);
                    Raw rw{bid, {}, {0, 0, 1, -1, 0, 0, 0, -1, 0}, 0, {0, 0, 0}, x.substr(c.start, c.end - c.start), false};
                    xattr(ctag, "d", rw.d);
                    rw.t = uint8_t(xint(ctag, "t", 0) & 7);
                    XTag o;
                    if (!c.empty && next_elem(x, c.open_end, c.close_start, o) && o.name == "o") {
                        const std::string_view otag = x.substr(o.start, o.open_end - o.start);
                        std::string_view rv;
                        if (xattr(otag, "r", rv)) {
                            int k = 0;
                            std::string r9(rv);
                            char* ctx = nullptr;
                            for (char* tok = strtok_s(r9.data(), ",", &ctx); tok && k < 9; tok = strtok_s(nullptr, ",", &ctx)) rw.R[k++] = atoi(tok);
                        }
                        XTag v;
                        for (size_t r4 = o.open_end; !o.empty && next_elem(x, r4, o.close_start, v); r4 = v.end)
                            if (v.name == "vp") {
                                const std::string_view vt = x.substr(v.start, v.open_end - v.start);
                                rw.vp = {xint(vt, "x", 0), xint(vt, "y", 0), xint(vt, "z", 0)};
                                break;
                            }
                    }
                    raws.push_back(rw);
                }
            }
        }
    }
    if (raws.empty()) { err = "no parts in the file"; return false; }
    // Bodies whose id wasn't usable get one above every id in the file.
    {
        std::map<uint32_t, std::string> tags;
        std::map<uint32_t, uint32_t> renum;
        for (auto& [id, tag] : s.body_tag) {
            uint32_t nid = id;
            if (id >= 0x40000000u) {
                nid = ++s.bodies_floor;
                char b[64];
                snprintf(b, sizeof b, "<body unique_id=\"%u\">", nid);
                tag = b;
                renum[id] = nid;
            }
            tags[nid] = tag;
        }
        s.body_tag.swap(tags);
        std::map<uint32_t, std::string> extra;
        for (auto& [id, e] : s.body_extra) extra[renum.count(id) ? renum[id] : id] = e;
        s.body_extra.swap(extra);
        for (Raw& rw : raws)
            if (renum.count(rw.body)) rw.body = renum[rw.body];
    }
    s.next_body = s.bodies_floor + 1;
    // Parts: from the table by d (01_block has none), else unknown.
    std::unordered_map<std::string_view, const parts::PartDef*> by_d;
    for (const parts::PartDef& d : parts::kParts) by_d.emplace(d.xml_d ? std::string_view(d.xml_d) : std::string_view(), &d);
    by_d.emplace("01_block", parts::find("01_block")); // older files write the block's d too
    // Moving halves: where each half-owning part expects its half (same d, r, t, cell).
    std::unordered_map<std::string, size_t> want; // key -> raw index of the owner
    auto key_of = [](std::string_view d, const int R[9], uint8_t t, const Vox& v) {
        char b[160];
        snprintf(b, sizeof b, "|%d,%d,%d,%d,%d,%d,%d,%d,%d|%d|%d,%d,%d", R[0], R[1], R[2], R[3], R[4], R[5], R[6], R[7], R[8], t,
                 v.x, v.y, v.z);
        return std::string(d) + b;
    };
    std::vector<const parts::PartDef*> def_of(raws.size(), nullptr);
    for (size_t i = 0; i < raws.size(); ++i) {
        const auto it = by_d.find(raws[i].d);
        if (it != by_d.end() && valid_rotation(raws[i].R)) def_of[i] = it->second;
        else if (it == by_d.end() && valid_rotation(raws[i].R)) def_of[i] = mod_part(raws[i].d);
        if (raws[i].d == "microprocessor" && valid_rotation(raws[i].R)) { // its size is in its definition
            chip::Info in;
            const char* why = "";
            if (const std::string_view t = chip_definition(raws[i].text); !t.empty() && chip::check(t, in, why)) def_of[i] = chips::def(in.w, in.l);
        }
    }
    size_t mod_cells = 0;
    for (const parts::PartDef* d : def_of)
        if (parts::from_mod(d)) mod_cells += d->nvox;
    if (mod_cells > strict::kMaxCells) { err = "it is too big"; return false; }
    for (size_t i = 0; i < raws.size(); ++i) {
        const parts::PartDef* def = def_of[i];
        if (!def || !def->child) continue;
        Comp tmp{def, {}, raws[i].t, raws[i].vp};
        memcpy(tmp.R, raws[i].R, sizeof tmp.R);
        want.emplace(key_of(def->child, raws[i].R, raws[i].t, child_vp(tmp)), i);
    }
    std::vector<size_t> half_of(raws.size(), SIZE_MAX); // owner raw -> its half's raw
    for (size_t i = 0; i < raws.size(); ++i) {
        if (raws[i].d.empty()) continue;
        const auto it = want.find(key_of(raws[i].d, raws[i].R, raws[i].t, raws[i].vp));
        if (it == want.end() || half_of[it->second] != SIZE_MAX || it->second == i) continue;
        half_of[it->second] = i;
        raws[i].used = true;
    }
    int unknown = 0, no_half = 0;
    for (size_t i = 0; i < raws.size(); ++i) {
        const Raw& rw = raws[i];
        if (rw.used) continue;
        const parts::PartDef* def = def_of[i];
        Comp c{def ? def : &g_unknown_def, {}, def ? rw.t : uint8_t(0), rw.vp};
        memcpy(c.R, def ? rw.R : kIdentity, sizeof c.R);
        c.id = s.next_id++;
        c.body = rw.body;
        c.raw = std::make_shared<const std::string>(rw.text);
        if (!def) ++unknown;
        if (!def || chips::is_chip(def)) c.nodes = own_nodes(rw.text, rw.d, rw.R, rw.t);
        if (def && def->child) {
            if (half_of[i] != SIZE_MAX) {
                c.child_body = raws[half_of[i]].body;
                c.child_raw = std::make_shared<const std::string>(raws[half_of[i]].text);
            } else {
                c.child_body = c.body, c.write_child = false, ++no_half;
            }
        }
        s.m.comps.push_back(std::move(c));
    }
    s.pulled_max_id = s.next_id - 1;
    rebuild_occ(s.m);
    bind_links(s);
    swlog("design read: %zu parts (%d not in Build Mode's table, kept as they are; %d moving parts without their other "
          "half), %zu bodies, %zu logic links, bodies_id %u",
          s.m.comps.size(), unknown, no_half, s.body_tag.size() + 1, s.links.size(), s.bodies_floor);
    return true;
}

// ---- the host side: sessions, their copies in the world, and the requests that change them ----
struct Host { uintptr_t app; void* a; void* net; };

#include "money.inc"

void coop_note(uint16_t builder, const char* text); // coop.inc: a NOTE to a remote builder
// Tell a session's builders something (the host's own player sees it on screen, remote ones get a message).
void notify(const Session& s, const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    for (uint16_t b : s.builders)
        if (b == kLocalBuilder) say("%s", buf);
        else coop_note(b, buf);
}

// The game looks for vehicles to load every 61 ticks; clearing that countdown (the game does so itself at 0x8d0558) makes
// it look on the next tick. Same offset on the server.
constexpr uintptr_t kAppScanWait = 0x12130;
bool g_fast_ok = false;
#include "peer_events.inc"
// The spawn call; false: it faulted. The game registers a vehicle before all of it is there, so what it had made goes
// again: the groups numbered since (counter at scene+0x14).
// Such a build isn't tried again until its next edit; five faults within ten minutes turn the mod off (turn_off_after_fault).
int g_spawn_faults = 0;
ULONGLONG g_spawn_fault_at = 0; // the first of them
constexpr DWORD kGiveUp = 0xe0424d01;
bool spawn_guarded(const Host& h, GStr* path, double* m, Ring* out, void*& g) {
    const uintptr_t scene = h.app + kAppScene;
    __try {
        g = g_spawn(reinterpret_cast<void*>(scene + 0x10), h.a, h.net, reinterpret_cast<void*>(scene + kSceneFiles),
                    reinterpret_cast<void*>(h.app + g_addr.app_events), reinterpret_cast<void*>(scene + g_addr.scene_spawn_arg),
                    reinterpret_cast<void*>(scene + kSceneArg7), path, m, out, 4);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
int drop_groups_since(uintptr_t scene, uint32_t before) {
    int n = 0;
    __try {
        const uint32_t now = rdv<uint32_t>(scene + 0x14);
        for (uint32_t gid = before + 1; gid && gid <= now && gid - before <= 8; ++gid)
            for_group_vehicles(scene, gid, [&](uintptr_t rec) { *reinterpret_cast<uint8_t*>(rec) = 1; ++n; });
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return n;
}
#include "mod_files.inc"
// Writes a vehicle file (make_xml) under a fresh name and spawns it at the anchor (or `at`; raised by `lift` metres). Returns the
// new group id, 0 on failure.
uint32_t spawn_xml(const Host& h, Session& s, Kind kind, uint32_t copy, const std::string& xml, size_t nparts, double lift = 0, const double* at = nullptr) {
    const std::wstring dir = vehicles_dir();
    if (dir.empty()) { notify(s, "can't find the game's user folder"); return 0; }
    if (g_dedicated) { // a machine that only ever ran the server may not have it yet
        CreateDirectoryW((appdata_dir() + L"data").c_str(), nullptr);
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    char name[64];
    snprintf(name, sizeof name, "bm_%u_%u_%u.xml", g_file_tag, s.id, ++s.file_n);
    const std::wstring wname(name, name + strlen(name));
    const std::wstring file = dir + wname;
    HANDLE f = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) { notify(s, "can't write %s", name); return 0; }
    DWORD wrote = 0;
    const BOOL ok = WriteFile(f, xml.data(), DWORD(xml.size()), &wrote, nullptr);
    CloseHandle(f);
    if (!ok || wrote != xml.size()) { DeleteFileW(file.c_str()); notify(s, "can't write %s", name); return 0; }

    const std::string rel = std::string("data/vehicles/") + name;
    const uint32_t n = uint32_t(rel.size());
    GStr path{nullptr, 0, 0};
    path.len = n;
    g_reserve(&path, n + 1); // game allocator: 5b6da0 frees it
    if (!path.buf) { DeleteFileW(file.c_str()); notify(s, "out of memory"); return 0; }
    const modparts::Files mods = files_for(h, s, xml);
    std::vector<std::wstring> beside;
    if (!mods.empty()) {
        const std::wstring to = file.substr(0, file.size() - 4);
        CreateDirectoryW(to.c_str(), nullptr);
        for (const auto& [id, bytes] : mods)
            if (const std::wstring p = to + L"\\" + wide_id(id) + L".bin"; write_new(p, bytes)) beside.push_back(p);
            else swlog("can't write the file of the mod part %s (%lu)", id.c_str(), GetLastError());
    }
    memcpy(path.buf, rel.c_str(), n + 1);
    path.len = n;
    Ring out{};
    alignas(16) double m[16];
    memcpy(m, at ? at : s.m.anchor, sizeof m);
    m[13] += lift;
    const uintptr_t scene = h.app + kAppScene;
    LARGE_INTEGER fq, t0, t1;
    QueryPerformanceFrequency(&fq);
    QueryPerformanceCounter(&t0);
    const uintptr_t net = reinterpret_cast<uintptr_t>(h.net);
    const bool told = events::begin(net); // (else nobody hears of its ropes: no server has that many players)
    void* g = nullptr;
    const uint32_t gid_before = rdv<uint32_t>(scene + 0x14);
    const bool faulted = told && !spawn_guarded(h, &path, m, &out, g);
    if (faulted) {
        events::give_back();
        g = nullptr, out = Ring{}; // (half made: left alone)
        swlog("the game's spawn faulted on %s: %d half-made vehicle(s) removed", name, drop_groups_since(scene, gid_before));
    } else if (told) events::end(net);
    QueryPerformanceCounter(&t1);
    const double spawn_ms = 1000.0 * double(t1.QuadPart - t0.QuadPart) / double(fq.QuadPart);
    if (told) memset(&path, 0, sizeof path); // consumed: its buffer is already freed
    const uint32_t vehicles = out.count;
    g_ring_free(&out);
    DeleteFileW(file.c_str()); // read already (and copied to the save's working folder), or failed
    for (const std::wstring& p : beside) DeleteFileW(p.c_str());
    if (!mods.empty()) RemoveDirectoryW(file.substr(0, file.size() - 4).c_str());
    if (faulted) {
        s.spawn_fails = s.load_fails = 2; // the caller counts this one: the third
        const ULONGLONG now = GetTickCount64();
        if (!g_spawn_faults || now - g_spawn_fault_at > 600000) g_spawn_faults = 0, g_spawn_fault_at = now;
        if (++g_spawn_faults >= 5) RaiseException(kGiveUp, 0, 0, nullptr);
    }
    if (!g) { notify(s, faulted ? "the game couldn't bring this vehicle out (%s)" : "spawn failed (%s)", name); return 0; }
    const uint32_t gid = rdv<uint32_t>(reinterpret_cast<uintptr_t>(g) + kGroupId);
    if (!mods.empty()) keep_mod_files(h, s, gid, mods);
    if (kind != Kind::release) money::mark_copy(h.app, gid), s.at[gid] = {m[12], m[13], m[14]};
    if (g_fast_ok) *reinterpret_cast<uint32_t*>(h.app + kAppScanWait) = 0;
    swlog("spawned %s (%s, copy %u): group %u, %u vehicle(s), %zu part(s), %zu bytes of XML, spawn call %.1f ms", name, kind_name(kind),
          copy, gid, vehicles, nparts, xml.size(), spawn_ms);
    return gid;
}

void note_dynamic_copy(const double p[3], bool on);
// A part that has to be in the big copy: one on a moving half (it moves with it) or with one (only a vehicle's main body
// is static), one that links up with its neighbours by itself (connectors), one with a logic link, one the table doesn't
// know (its size isn't known).
bool core_bound(const Session& s, const Comp& c) {
    if (c.body || c.def->child || !known(c.def) || parts::ex(c.def).links) return true;
    return has_wire(s, c.id);
}
// Parts (indices) into groups of at most `most`, each close together: halved along the longest side, over and over.
void split_parts(const Session& s, std::vector<size_t> in, size_t most, std::vector<std::vector<size_t>>& out) {
    if (in.empty()) return;
    if (in.size() <= most) { out.push_back(std::move(in)); return; }
    int lo[3], hi[3];
    for (int k = 0; k < 3; ++k) lo[k] = INT_MAX, hi[k] = INT_MIN;
    for (size_t i : in)
        for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], vax(s.m.comps[i].vp, k)), hi[k] = std::max(hi[k], vax(s.m.comps[i].vp, k));
    int ax = 0;
    for (int k = 1; k < 3; ++k)
        if (hi[k] - lo[k] > hi[ax] - lo[ax]) ax = k;
    const auto mid = in.begin() + ptrdiff_t(in.size() / 2);
    std::nth_element(in.begin(), mid, in.end(), [&](size_t a, size_t b) {
        const int x = vax(s.m.comps[a].vp, ax), y = vax(s.m.comps[b].vp, ax);
        return x != y ? x < y : s.m.comps[a].id < s.m.comps[b].id;
    });
    std::vector<size_t> rest(mid, in.end());
    in.erase(mid, in.end());
    split_parts(s, std::move(in), most, out);
    split_parts(s, std::move(rest), most, out);
}
void note_dynamic_copy(const double p[3], bool on);
// Starts a swap: these new copies (kind, their parts) for those old ones. The first is spawned here, the rest one a tick
// (watch_copies). False, and nothing changed: the first one didn't spawn.
struct Make { Kind kind; std::vector<size_t> parts; };
void despawn_copy(uintptr_t scene, Session& s, uint32_t gid) { // where it was spawned: the build may have moved since
    const auto k = s.at.find(gid);
    despawn_group(scene, gid, k != s.at.end() ? k->second.data() : s.m.anchor + 12);
    if (k != s.at.end()) s.at.erase(k);
    drop_mod_files(s, gid); // (the game forgets them)
}
bool start_swap(const Host& h, Session& s, const std::vector<Make>& make, std::vector<Copy> old) {
    Swap w;
    const uint32_t first = s.next_copy;
    std::string line;
    if (!old.empty()) {
        line = " bm_swap=\"" + std::to_string(first) + "\" bm_of=\"" + std::to_string(make.size()) + "\" bm_old=\"";
        for (size_t i = 0; i < old.size(); ++i) line += (i ? "," : "") + std::to_string(old[i].n);
        line += '"';
    }
    for (size_t i = 0; i < make.size(); ++i) {
        std::vector<const Comp*> only;
        for (size_t k : make[i].parts) only.push_back(&s.m.comps[k]);
        const uint32_t n = first + uint32_t(i);
        w.fresh.push_back({n, 0, false, false, make[i].kind == Kind::chunk || (make[i].kind == Kind::merge && only.size() >= kChunkMin)});
        w.todo.push_back({n, make[i].kind, make_xml(s, make[i].kind, true, n, &only, line), only.size()});
    }
    const Swap::Todo& t = w.todo[0];
    const uint32_t gid = spawn_xml(h, s, t.kind, t.n, t.xml, t.parts);
    if (!gid) return false;
    w.fresh[0].gid = gid;
    w.todo.erase(w.todo.begin());
    w.since = GetTickCount64();
    memcpy(w.at, s.m.anchor, sizeof w.at);
    w.old = std::move(old);
    s.next_copy = first + uint32_t(make.size());
    for (size_t i = 0; i < make.size(); ++i) {
        if (make[i].kind == Kind::big) s.big = w.fresh[i], s.big_links = live_ids(s);
        else s.adds.push_back(w.fresh[i]);
        for (size_t k : make[i].parts) s.m.comps[k].pending = false, s.m.comps[k].in = w.fresh[i].n, spray_written(s, s.m.comps[k], true);
    }
    s.swap = std::move(w);
    return true;
}
// The game keeps the sea out of a hull's closed rooms, and finds those in one vehicle only: a boat cut into chunks would
// show water inside while it is worked on. So a build with rooms (or not counted yet) stays whole near the sea.
constexpr double kSeaMargin = 5.0; // metres above sea level (0) the waves are taken to reach
bool g_split_hulls = false;        // setting split_hulls: split them all the same
bool g_hull_ok = false;            // the room count can be read (byte checks "hull")
bool may_split(const Session& s) {
    if (s.no_split) return false;
    if (g_split_hulls) return true;
    if (g_hull_ok && s.rooms_of && !s.rooms && !s.rooms_old && std::none_of(s.m.comps.begin(), s.m.comps.end(), [](const Comp& c) { return c.pending; })) return true;
    const double* a = s.m.anchor;
    for (const Comp& c : s.m.comps)
        if (a[13] + kVoxel * (a[1] * c.vp.x + a[5] * c.vp.y + a[9] * c.vp.z) < kSeaMargin) return false;
    return true;
}
// How many closed rooms a loaded copy has: body 0 +0xf38. -1: can't tell.
int count_rooms(uintptr_t scene, uint32_t gid) {
    int n = -1;
    __try {
        for_group_vehicles(scene, gid, [&](uintptr_t rec) {
            const uintptr_t e = rd(rec + kRecLoaded), v = e ? rd(e + 8) : 0, b = v ? ring_at(v, 0) : 0;
            if (!b) return;
            const uint32_t c = rdv<uint32_t>(b + 0xf38);
            n = std::max(n, c < 100000 ? int(c) : 1);
        });
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return n;
}
// The main body's parts next to a moving half (its cells' box, 2 cells wider) stay in its copy: two halves of one
// vehicle don't push each other, a half and another vehicle do.
std::vector<uint8_t> near_moving(const Session& s) {
    struct Box { int lo[3] = {INT_MAX, INT_MAX, INT_MAX}, hi[3] = {INT_MIN, INT_MIN, INT_MIN}; };
    std::map<uint32_t, Box> box;
    std::vector<uint8_t> out(s.m.comps.size(), 0);
    std::vector<Vox> rel;
    for (const auto& [key, ref] : s.m.occ) {
        const Comp& c = s.m.comps[size_t(ref.comp)];
        const uint32_t body = body_of_cell(c, ref.vox);
        if (!body) continue;
        part_cells(c.def, c.R, c.t, rel);
        Box& b = box[body];
        for (int k = 0; k < 3; ++k) {
            const int at = vax(c.vp, k) + vax(rel[size_t(ref.vox)], k);
            b.lo[k] = std::min(b.lo[k], at - 2), b.hi[k] = std::max(b.hi[k], at + 2);
        }
    }
    if (box.empty()) return out;
    for (size_t i = 0; i < s.m.comps.size(); ++i) {
        const Comp& c = s.m.comps[i];
        part_cells(c.def, c.R, c.t, rel);
        for (const Vox& v : rel)
            for (const auto& [id, b] : box) {
                bool in = true;
                for (int k = 0; k < 3; ++k) in = in && vax(c.vp, k) + vax(v, k) >= b.lo[k] && vax(c.vp, k) + vax(v, k) <= b.hi[k];
                if (in) out[i] = 1;
            }
    }
    return out;
}
// Every copy new: the build in one, or (split, when it is big enough) a big copy with what has to be in it and chunks.
// All others go once they are live.
bool respawn(const Host& h, Session& s, bool split = false) {
    std::vector<Make> make(1);
    make[0].kind = Kind::big;
    std::vector<size_t> plain;
    if (split && s.m.comps.size() >= kSplitMin && may_split(s)) {
        const std::vector<uint8_t> beside = near_moving(s);
        for (size_t i = 0; i < s.m.comps.size(); ++i)
            if (!beside[i] && !core_bound(s, s.m.comps[i])) plain.push_back(i);
    }
    split = plain.size() >= kSplitMin;
    if (split) {
        std::vector<std::vector<size_t>> cut;
        const size_t most = std::max(kChunkMin * 4 / 3, plain.size() / kChunkGoal + 1);
        std::vector<uint8_t> is_plain(s.m.comps.size(), 0);
        for (size_t i : plain) is_plain[i] = 1;
        split_parts(s, std::move(plain), most, cut);
        for (size_t i = 0; i < s.m.comps.size(); ++i)
            if (!is_plain[i]) make[0].parts.push_back(i);
        for (std::vector<size_t>& c : cut)
            if (make[0].parts.empty()) make[0].parts = std::move(c); // a big copy is never empty
            else make.push_back({Kind::chunk, std::move(c)});
    } else {
        for (size_t i = 0; i < s.m.comps.size(); ++i) make[0].parts.push_back(i);
    }
    std::vector<Copy> old;
    auto add = [&old](const Copy& c) { if (c.gid && std::none_of(old.begin(), old.end(), [&](const Copy& o) { return o.gid == c.gid; })) old.push_back(c); };
    add(s.big);
    for (const std::vector<Copy>* v : {&s.adds, &s.swap.fresh, &s.swap.old, &s.strays})
        for (const Copy& c : *v) add(c);
    const bool fresh = std::any_of(s.m.comps.begin(), s.m.comps.end(), [](const Comp& c) { return c.pending; });
    const Copy big = s.big;
    std::vector<Copy> adds = std::move(s.adds);
    s.adds.clear();
    if (!start_swap(h, s, make, std::move(old))) {
        s.big = big, s.adds = std::move(adds);
        return false;
    }
    if (!s.release_static) note_dynamic_copy(s.m.anchor + 12, true);
    s.strays.clear(), s.removed.clear();
    s.redo = false, s.split = split;
    s.rooms_old = s.rooms_old || !split || fresh; // a whole copy is counted once it is live
    s.last_full = GetTickCount64();
    if (split) swlog("session %u: %zu parts split over %zu copies", s.id, s.m.comps.size(), make.size());
    return true;
}

// What brings the copies in the world up to date with the model: nothing, an add-on with the new parts, new ones of the
// copies that are out of date, or everything anew.
enum class Need { none, add, some, full };
struct Stale { bool core = false, fresh = false, merge = false; std::vector<uint32_t> n; size_t parts = 0; bool soft = false; }; // n: chunks and add-ons
// A part that got a wire while it was in a chunk or an add-on has to move to the big copy.
bool to_core(const Session& s, const Comp& c) { return c.in && c.in != s.big.n && has_wire(s, c.id); }
// paint: count what can wait too: copies that only show older paint or wires.
Need respawn_need(const Session& s, Stale* out = nullptr, bool paint = true) {
    if (s.redo || !s.big.gid) return Need::full;
    Stale st;
    st.soft = paint;
    auto stale = [&](uint32_t n) {
        if (n == s.big.n) st.core = true;
        else if (std::find(st.n.begin(), st.n.end(), n) == st.n.end()) st.n.push_back(n);
    };
    for (const Comp& r : s.removed) stale(r.in);
    for (const Comp& c : s.m.comps)
        if (c.pending && c.in) stale(c.in);
    bool new_core = false;
    const Stale walls = st; // out of date by more than paint
    for (const Comp& c : s.m.comps) {
        if (paint && (c.stale || c.reset) && c.in) stale(c.in);
        if (paint && !c.pending && to_core(s, c)) stale(c.in), st.core = true;
        if (!c.pending) continue;
        if (c.in) stale(c.in); // it changed body
        if (core_bound(s, c)) st.core = new_core = true;
        else if (!c.in) st.fresh = true;
    }
    if (paint && wires_stale(s)) st.core = true;
    if (!st.core && !st.fresh && st.n.empty()) return Need::none;
    size_t small_adds = 0, chunks = 0;
    bool hull = walls.core || new_core; // the big copy or a chunk is out of date (by more than paint), not just add-ons
    for (const Copy& c : s.adds) {
        ++(c.chunk ? chunks : small_adds);
        if (c.chunk) hull = hull || std::find(walls.n.begin(), walls.n.end(), c.n) != walls.n.end();
        else if (std::find(st.n.begin(), st.n.end(), c.n) != st.n.end()) st.merge = true;
    }
    st.merge = st.merge || (st.fresh && small_adds >= kMaxAdds);
    if (!st.core && !st.merge && st.n.empty()) {
        if (out) *out = std::move(st);
        return Need::add;
    }
    if (st.core && !s.split) return Need::full;
    if (hull && s.split && !may_split(s)) return Need::full; // new parts may have closed the hull: whole again, and count
    size_t in_core = 0, in_adds = 0;
    for (const Comp& c : s.m.comps) {
        const bool core = c.in == s.big.n || (c.pending && core_bound(s, c)) || (paint && to_core(s, c));
        in_core += core, in_adds += !core;
        const bool in_stale = std::find(st.n.begin(), st.n.end(), c.in) != st.n.end();
        st.parts += core ? st.core : in_stale || !c.in || (st.merge && std::any_of(s.adds.begin(), s.adds.end(), [&](const Copy& a) { return a.n == c.in && !a.chunk; }));
    }
    if (!in_core || chunks > kMaxChunks) return Need::full;
    if (!s.split && in_adds * 2 > s.m.comps.size()) return Need::full; // mostly add-on parts: one new copy of everything
    if (out) *out = std::move(st);
    return Need::some;
}
// Spawns the parts no copy has yet as an add-on.
bool spawn_add(const Host& h, Session& s) {
    std::vector<Comp*> in;
    std::vector<const Comp*> only;
    for (Comp& c : s.m.comps)
        if (!c.in) in.push_back(&c), only.push_back(&c);
    const uint32_t n = s.next_copy;
    const uint32_t gid = spawn_xml(h, s, Kind::add, n, make_xml(s, Kind::add, true, n, &only), only.size());
    if (!gid) return false;
    ++s.next_copy;
    s.adds.push_back({n, gid});
    s.rooms_old = true;
    for (Comp* c : in) c->pending = false, c->in = n, spray_written(s, *c, false);
    return true;
}
// New ones of the copies in `st`, with what they still hold; add-ons are merged into one, with the new parts.
bool respawn_some(const Host& h, Session& s, Stale st) {
    std::vector<uint8_t> beside; // a new moving half: what is next to it joins it in the big copy
    if (st.core && s.split) {
        beside = near_moving(s);
        for (size_t i = 0; i < beside.size(); ++i) {
            const uint32_t in = s.m.comps[i].in;
            if (!beside[i] || !in || in == s.big.n || std::find(st.n.begin(), st.n.end(), in) != st.n.end()) continue;
            const auto c = std::find_if(s.adds.begin(), s.adds.end(), [&](const Copy& a) { return a.n == in; });
            if (c == s.adds.end()) continue;
            if (c->chunk) st.n.push_back(in);
            else st.merge = true;
        }
    }
    const bool fresh = std::any_of(s.m.comps.begin(), s.m.comps.end(), [](const Comp& c) { return c.pending; });
    std::vector<Make> make;
    std::vector<Copy> old, keep;
    std::map<uint32_t, size_t> at; // copy -> its place in make
    if (st.core) at[s.big.n] = make.size(), make.push_back({Kind::big, {}}), old.push_back(s.big);
    const bool plain = st.fresh || st.merge;
    size_t adds_at = 0;
    if (plain) adds_at = make.size(), make.push_back({st.merge ? Kind::merge : Kind::add, {}});
    for (const Copy& c : s.adds) {
        if (!c.chunk && st.merge) at[c.n] = adds_at;
        else if (c.chunk && std::find(st.n.begin(), st.n.end(), c.n) != st.n.end()) at[c.n] = make.size(), make.push_back({Kind::chunk, {}});
        else { keep.push_back(c); continue; }
        old.push_back(c);
    }
    for (size_t i = 0; i < s.m.comps.size(); ++i) {
        const Comp& c = s.m.comps[i];
        if (st.core && ((c.pending && core_bound(s, c)) || (st.soft && to_core(s, c)) || (!beside.empty() && beside[i]))) make[at[s.big.n]].parts.push_back(i);
        else if (!c.in) make[adds_at].parts.push_back(i);
        else if (const auto k = at.find(c.in); k != at.end()) make[k->second].parts.push_back(i);
    }
    make.erase(std::remove_if(make.begin(), make.end(), [](const Make& m) { return m.parts.empty(); }), make.end());
    std::vector<Copy> was = s.adds;
    if (make.empty()) { // every part of them was taken out again
        for (const Copy& c : old) despawn_copy(h.app + kAppScene, s, c.gid);
        s.adds = std::move(keep);
        s.removed.clear();
        return true;
    }
    s.adds = std::move(keep);
    if (!start_swap(h, s, make, std::move(old))) { s.adds = std::move(was); return false; }
    s.rooms_old = s.rooms_old || fresh;
    s.removed.clear();
    return true;
}

void flush_respawn(const Host& h, Session& s);
// An edit changed the build: bring the world up to date after a short wait (at once with respawn_delay_ms=0).
// paint: that was all it changed, and that can wait (flush_respawn).
void mark_dirty(const Host& h, Session& s, bool paint = false) {
    if (respawn_need(s) == Need::none) { // back to exactly what is spawned (e.g. undo of an unspawned part)
        s.dirty = false, s.soft_from = 0;
        return;
    }
    s.dirty = true;
    if (paint) {
        s.soft_at = GetTickCount64();
        if (!s.soft_from) s.soft_from = s.soft_at;
        s.retry_at = 0, s.spawn_fails = s.load_fails = 0;
        return;
    }
    s.edited_at = GetTickCount64();
    s.retry_at = 0, s.spawn_fails = s.load_fails = 0;
    if (g_respawn_delay == 0) flush_respawn(h, s);
}
constexpr ULONGLONG kPaintWait = 3000, kPaintMax = 20000, kPaintWaitWhole = 15000, kPaintMaxWhole = 60000; // after the last paint; after the first
// Called every tick (and by mark_dirty when there's no delay). A failed spawn is retried after a second; after three
// failures it waits for the next edit.
void flush_respawn(const Host& h, Session& s) {
    const ULONGLONG now = GetTickCount64();
    if (!s.dirty || now < s.retry_at) return;
    // Paint comes along with other edits' respawns, else after a pause (the players draw it themselves meanwhile). When it
    // would take the whole build anew, a longer one.
    bool paint = s.flush_now;
    if (!paint && s.soft_from && now >= std::min(s.soft_at + kPaintWait, s.soft_from + kPaintMax)) {
        const bool whole = respawn_need(s) == Need::full && respawn_need(s, nullptr, false) != Need::full;
        paint = !whole || now >= std::min(s.soft_at + kPaintWaitWhole, s.soft_from + kPaintMaxWhole);
    }
    Stale st;
    const Need need = respawn_need(s, &st, paint);
    if (need == Need::none) {
        if (!paint && !s.soft_from && respawn_need(s) != Need::none) s.soft_at = s.soft_from = now; // an undo left older paint in a copy: due like fresh paint
        else if (paint || !s.soft_from) s.dirty = s.flush_now = false, s.soft_from = 0;
        return;
    }
    const ULONGLONG quick = std::min<ULONGLONG>(g_respawn_delay, g_remotes ? 250 : 100);
    ULONGLONG wait = need == Need::full ? respawn_wait(s) : quick;
    if (need == Need::some && g_remotes) // these go to every player: the more parts, the longer
        wait = std::min(respawn_wait(s), 2 * quick + g_respawn_per_part * ULONGLONG(st.parts));
    ULONGLONG due = s.edited_at + wait;
    if (s.flush_now) due = need == Need::full ? s.last_full + g_respawn_floor : 0;
    if (now < due) return;
    if (need != Need::add && s.swap.on()) return; // one swap at a time: the last one isn't done yet
    if (need == Need::full ? respawn(h, s, true) : need == Need::add ? spawn_add(h, s) : respawn_some(h, s, st)) {
        s.dirty = respawn_need(s) != Need::none;
        if (!wires_stale(s) && std::none_of(s.m.comps.begin(), s.m.comps.end(), [&](const Comp& c) { return c.stale || c.reset || to_core(s, c); })) s.soft_from = 0;
        s.flush_now = false;
        s.spawn_fails = 0;
        return;
    }
    if (++s.spawn_fails >= 3) {
        s.dirty = false;
        notify(s, "can't respawn the build (see build_mode.log): the outlined parts are out of date in the world; edit to retry");
    } else {
        s.retry_at = now + 1000;
    }
}
// Removes the session's copies at once, all but `keep` (before a release, or at the end of a build).
void despawn_copies(uintptr_t scene, Session& s, uint32_t keep = 0) {
    for (uint32_t g : all_groups(s))
        if (g != keep) despawn_copy(scene, s, g);
    s.adds.clear(), s.strays.clear();
    s.swap = Swap{};
    s.split = false;
    if (s.big.gid != keep) s.big = Copy{};
}
// The session is over (released, or its last part gone): its copies go (unless already handled) and so does it.
void end_session(const Host& h, uint32_t id, bool despawn) {
    Session* s = find_session(id);
    if (!s) return;
    if (despawn) despawn_copies(h.app + kAppScene, *s);
    sweep_mod_files(h.app + kAppScene, *s);
    if (!s->release_static) note_dynamic_copy(s->m.anchor + 12, false);
    swlog("session %u ends", id);
    for (size_t i = 0; i < g_sessions.size(); ++i)
        if (g_sessions[i]->id == id) { g_sessions.erase(g_sessions.begin() + i); break; }
}
// The session is over, but its copies stay for now (leaving.inc).
std::unique_ptr<Session> take_session(uint32_t id) {
    std::unique_ptr<Session> s;
    for (size_t i = 0; i < g_sessions.size(); ++i)
        if (g_sessions[i]->id == id) {
            s = std::move(g_sessions[i]);
            g_sessions.erase(g_sessions.begin() + ptrdiff_t(i));
            break;
        }
    if (s && !s->release_static) note_dynamic_copy(s->m.anchor + 12, false);
    swlog("session %u ends", id);
    return s;
}
// Every tick: how the session's copies are doing. A copy that replaces others takes over once it is live here and for
// the players near it; one that fails to load is made again and what it should replace stays; one that is gone after it
// was live was removed by the game (clean up all vehicles).
bool ready_for_players(const Host& h, uint32_t gid); // coop.inc
bool vehicle_frame(uintptr_t scene, uint32_t vid, double out[16]);
void watch_copies(const Host& h, Session& s) {
    const uintptr_t scene = h.app + kAppScene;
    const ULONGLONG now = GetTickCount64();
    auto lost = [&](uint32_t n) { // no copy has these parts any more
        for (Comp& c : s.m.comps)
            if (c.in == n) c.in = 0, c.pending = true, c.stale = c.reset = false;
        for (size_t i = s.removed.size(); i-- > 0;)
            if (s.removed[i].in == n) s.removed.erase(s.removed.begin() + ptrdiff_t(i));
        if (s.big.n == n) s.big = Copy{};
        for (size_t i = s.adds.size(); i-- > 0;)
            if (s.adds[i].n == n) s.adds.erase(s.adds.begin() + ptrdiff_t(i));
    };
    auto cleaned = [&](uint32_t n, uint32_t gid) {
        swlog("session %u: copy %u (group %u) was removed by the game", s.id, n, gid);
        if (n == s.big.n) notify(s, "the game removed the build's copy: it comes back with your next change, or End");
        lost(n);
    };
    auto give_up_or_retry = [&] {
        s.dirty = ++s.load_fails < 3;
        s.retry_at = now + 1000;
        if (!s.dirty) notify(s, "the game can't load the build's new copy (see build_mode.log): the outlined parts are out of date; edit to retry");
    };
    auto failed = [&](uint32_t n, uint32_t gid) {
        swlog("session %u: copy %u (group %u) failed to load", s.id, n, gid);
        const bool was_big = n == s.big.n;
        lost(n);
        if (was_big) s.redo = true;
        give_up_or_retry();
    };
    if (s.swap.on()) {
        Swap& w = s.swap;
        if (!w.todo.empty()) { // the next one
            const Swap::Todo t = std::move(w.todo.front());
            w.todo.erase(w.todo.begin());
            const uint32_t gid = spawn_xml(h, s, t.kind, t.n, t.xml, t.parts, 0, w.at);
            for (Copy& c : w.fresh) if (c.n == t.n) c.gid = gid, c.live = c.ready = false;
            for (Copy& c : s.adds) if (c.n == t.n) c.gid = gid;
            if (s.big.n == t.n) s.big.gid = gid;
        }
        const auto waits = [&](const Copy& c) { return std::any_of(w.todo.begin(), w.todo.end(), [&](const Swap::Todo& t) { return t.n == c.n; }); };
        const Copy* gone = nullptr;
        bool live = true, ready = true;
        for (Copy& c : w.fresh) {
            if (waits(c)) { live = ready = false; continue; }
            const Load l = c.gid ? group_load(scene, c.gid) : Load::gone;
            if (l == Load::gone) { gone = &c; break; }
            c.live = c.live || l == Load::live;
            c.ready = c.live && (c.ready || w.old.empty() || ready_for_players(h, c.gid));
            live = live && c.live, ready = ready && c.ready;
        }
        if (gone) { // the whole swap is off: what it should replace stays until everything is made anew
            const bool was_live = gone->live;
            const uint32_t n = gone->n, gid = gone->gid;
            const Swap was = std::move(w);
            s.swap = Swap{};
            swlog("session %u: copy %u (group %u) %s", s.id, n, gid, was_live ? "was removed by the game" : "failed to load");
            for (const Copy& c : was.fresh) {
                if (c.gid && find_group(scene, c.gid)) despawn_copy(scene, s, c.gid);
                lost(c.n);
            }
            for (const Copy& c : was.old)
                if (find_group(scene, c.gid)) s.strays.push_back(c);
            spray_swapped(s, false);
            s.redo = true;
            if (was_live) {
                notify(s, "the game removed the build's copy: it comes back with your next change, or End");
            } else {
                if (was.fresh.size() > 1) s.no_split = true;
                give_up_or_retry();
            }
        } else {
            if (live && !w.live_at) {
                w.live_at = now;
                swlog("%zu new cop%s (group %u%s) live after %llu ms", w.fresh.size(), w.fresh.size() == 1 ? "y" : "ies", w.fresh[0].gid,
                      w.fresh.size() == 1 ? "" : " and on", now - w.since);
            }
            if (ready && !w.ready_at) {
                w.ready_at = now;
                if (g_remotes) swlog("group %u ready for every player %llu ms later", w.fresh[0].gid, now - w.live_at);
            }
            const bool slow = !w.ready_at && w.todo.empty() && ((w.live_at && now - w.live_at > kSwapPeerMs) || now - w.since > kSwapMaxMs);
            if (slow) swlog("group %u: not ready everywhere after %llu ms: taking over anyway", w.fresh[0].gid, now - w.since);
            if (slow || (w.ready_at && ++w.margin > 2)) {
                for (const Copy& c : w.old) despawn_copy(scene, s, c.gid);
                s.swap = Swap{};
                spray_swapped(s, true);
                s.load_fails = 0;
            }
        }
    }
    auto check = [&](Copy& c) { // true: gone
        if (!c.gid || std::any_of(s.swap.fresh.begin(), s.swap.fresh.end(), [&](const Copy& f) { return f.n == c.n; })) return false;
        const Load l = group_load(scene, c.gid);
        if (l == Load::live && !c.live) c.live = true, s.load_fails = 0;
        return l == Load::gone;
    };
    if (check(s.big)) {
        const Copy c = s.big;
        c.live ? cleaned(c.n, c.gid) : failed(c.n, c.gid);
    }
    if (!s.split && s.big.live && s.rooms_of != s.big.n && g_hull_ok) { // (a hull once closed counts as one from then on)
        const int n = count_rooms(scene, s.big.gid);
        if (n >= 0) s.rooms = std::max(s.rooms, uint32_t(n)), s.rooms_of = s.big.n, s.rooms_old = !s.adds.empty();
    }
    for (size_t i = 0; i < s.adds.size();) {
        if (!check(s.adds[i])) { ++i; continue; }
        const Copy c = s.adds[i];
        c.live ? cleaned(c.n, c.gid) : failed(c.n, c.gid); // (takes it off the list)
    }
    sweep_mod_files(scene, s);
    spray_prune(s);
}

// Cell centre in the world, for an anchor matrix m.
void world_of_m(const double m[16], const Vox& v, double out[3]) {
    const double x = v.x * kVoxel, y = v.y * kVoxel, z = v.z * kVoxel;
    for (int r = 0; r < 3; ++r) out[r] = m[r] * x + m[4 + r] * y + m[8 + r] * z + m[12 + r];
}

// Voxel walk (Amanatides-Woo) from the eye along the look ray through the build's cells, in the anchor frame.
// Cells are centred on integers. Returns the first occupied cell, its owner and the face the ray came in through
// (axis, out = +1/-1: the direction away from that face).
struct Pick { int comp; Vox cell; int axis; int out; };
// from, v: the ray in cells and the build's axes. hit(comp, its cell's index, cell, axis, out) says whether to stop there.
template <class Hit>
bool walk_cells(const Model& md, const double from[3], const double v[3], double reach, Hit hit) {
    const double o[3] = {from[0] + 0.5, from[1] + 0.5, from[2] + 0.5};
    int c[3], step[3];
    double tmax[3], tdelta[3];
    for (int k = 0; k < 3; ++k) {
        c[k] = int(std::floor(o[k]));
        if (v[k] > 1e-12) { step[k] = 1; tmax[k] = (c[k] + 1 - o[k]) / v[k]; tdelta[k] = 1 / v[k]; }
        else if (v[k] < -1e-12) { step[k] = -1; tmax[k] = (o[k] - c[k]) / -v[k]; tdelta[k] = -1 / v[k]; }
        else { step[k] = 0; tmax[k] = 1e300; tdelta[k] = 1e300; }
    }
    const int max_steps = int(reach * 1.7320508) + 4; // a diagonal ray crosses up to sqrt(3) cells per unit
    for (int i = 0; i < max_steps; ++i) {
        const int k = tmax[0] < tmax[1] ? (tmax[0] < tmax[2] ? 0 : 2) : (tmax[1] < tmax[2] ? 1 : 2);
        if (tmax[k] > reach) return false;
        c[k] += step[k];
        tmax[k] += tdelta[k];
        const Vox cell{c[0], c[1], c[2]};
        const auto it = md.occ.find(cell_key(cell));
        if (it == md.occ.end()) continue;
        const int owner = it->second.comp;
        // Room a part only keeps clear (a seat's leg and head room, a propeller's sweep) is air: aim through it.
        if (!md.comps[owner].def->aim[it->second.vox]) continue;
        if (hit(owner, int(it->second.vox), cell, k, -step[k])) return true;
    }
    return false;
}
bool pick(const Model& md, const double eye[3], const double dir[3], Pick& p) {
    if (md.comps.empty()) return false;
    const double* a = md.anchor;
    const double d[3] = {eye[0] - a[12], eye[1] - a[13], eye[2] - a[14]};
    double o[3], v[3];
    for (int k = 0; k < 3; ++k) { // inverse rotation = transpose: dot with column k
        o[k] = (d[0] * a[4 * k] + d[1] * a[4 * k + 1] + d[2] * a[4 * k + 2]) / kVoxel;
        v[k] = dir[0] * a[4 * k] + dir[1] * a[4 * k + 1] + dir[2] * a[4 * k + 2];
    }
    return walk_cells(md, o, v, g_reach / kVoxel, [&](int owner, int, const Vox& cell, int axis, int out) {
        p = {owner, cell, axis, out};
        return true;
    });
}

struct View { double eye[3], dir[3]; };
bool read_view(uintptr_t app, View& view) {
    const uintptr_t lp = rd(app + kAppLocalPlayer);
    if (!lp || rdv<uint32_t>(lp) != 4) return false;
    const uintptr_t slot = rd(lp + 0x90);
    if (!slot) return false;
    const uintptr_t ch = rd(slot);
    if (!ch || rd(ch) != g_vt_char) return false;
    if (rd(ch + kCharSeat)) return false; // seated: the angles are seat-relative
    const double yaw = rdv<float>(ch + kCharYaw), pitch = rdv<float>(ch + kCharPitch);
    if (!(yaw == yaw) || !(pitch == pitch)) return false;
    view.dir[0] = std::cos(pitch) * std::sin(yaw);
    view.dir[1] = -std::sin(pitch);
    view.dir[2] = std::cos(pitch) * std::cos(yaw);
    double eye[3] = {0, 0, 0};
    g_eye(reinterpret_cast<void*>(ch), eye, rdv<uint8_t>(ch + kCharEyeFlag), 1);
    const double* pos = reinterpret_cast<const double*>(ch + kCharPos);
    const double dx = eye[0] - pos[0], dy = eye[1] - pos[1], dz = eye[2] - pos[2];
    if (!(dx * dx + dy * dy + dz * dz < 9.0)) { // not within 3 m of the character: don't trust it
        eye[0] = pos[0], eye[1] = pos[1] + 0.6, eye[2] = pos[2];
    }
    memcpy(view.eye, eye, sizeof eye);
    return true;
}

// The game's closest-hit world ray (terrain, tile statics, vehicles). Read-only, from the host tick like the game's own
// host handler (0x8b9e40 -> 0x1abd80 on app+0x185c8). Back faces are filtered: start rays above the surface you want.
// user: the hit object (a vehicle body has its link at +0xc0, see aim_vehicle).
bool world_ray(uintptr_t app, const double a[3], const double b[3], double hit[3], void** user_out = nullptr) {
    if (!g_ray_ok) return false;
    __try {
        const uintptr_t phys = app + kAppPhys;
        const uintptr_t w = rd(phys + kPhysWorld);
        if (!w) return false;
        const uintptr_t vt = rd(w);
        if (vt != game_base() + kSoftWorldVtRva && vt != game_base() + kDiscreteWorldVtRva) return false;
        double seg[6] = {a[0], a[1], a[2], b[0], b[1], b[2]};
        double h[3] = {0, 0, 0};
        void* user = nullptr;
        if (!g_ray(reinterpret_cast<void*>(phys), seg, h, &user, 0x7f, 0xff)) return false;
        if (!(h[0] == h[0] && h[1] == h[1] && h[2] == h[2])) return false;
        hit[0] = h[0], hit[1] = h[1], hit[2] = h[2];
        if (user_out) *user_out = user;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// The vehicle under the crosshair within reach: the game's own chain after its crosshair ray (0x7f4376..0x7f441d):
// link = [user+0xc0], vid = [link+4]; its live entry must be in state 5 and not despawning. Returns the vehicle id, 0
// when you aren't looking at a vehicle.
uint32_t vehicle_of_user(uintptr_t scene, void* user) {
    __try {
        if (!user) return 0;
        const uintptr_t link = rd(reinterpret_cast<uintptr_t>(user) + kUserLink);
        if (!link) return 0;
        const uint32_t vid = rdv<uint32_t>(link + 4);
        const uintptr_t e = find_entry(scene, vid);
        if (!e || rdv<uint32_t>(e + 0x10) != 5 || rdv<uint8_t>(e) || !rd(e + 8)) return 0;
        return vid;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
// A world ray from the eye. It starts inside your own character, and the game's ray can hit that on the way out
// (seen 2026-12-20: hits at 0.0-0.1 m on an object that isn't a vehicle): such a hit within 1 m is skipped and the ray
// goes on from just past it, a few times at most.
bool ray_from_eye(uintptr_t app, const double eye[3], const double to[3], double hit[3], void** user_out = nullptr) {
    double from[3] = {eye[0], eye[1], eye[2]}, dir[3] = {to[0] - eye[0], to[1] - eye[1], to[2] - eye[2]};
    const double len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (len < 1e-6) return false;
    for (int k = 0; k < 3; ++k) dir[k] /= len;
    // Only your own character is skipped: a hit that isn't a vehicle within 0.2 m of the eye (a wall you press
    // against is further: about a capsule radius), and from then on hits on that same object only.
    void* self = nullptr;
    static const double kStep[4] = {0.05, 0.1, 0.2, 0.4};
    double along = 0; // how far along the ray `from` is
    for (int tries = 0; tries <= 4; ++tries) {
        void* user = nullptr;
        if (!world_ray(app, from, to, hit, &user)) return false;
        const double ex = hit[0] - eye[0], ey = hit[1] - eye[1], ez = hit[2] - eye[2];
        const double d = std::sqrt(ex * ex + ey * ey + ez * ez);
        const bool is_self = user && (self ? user == self : d <= 0.2 && !vehicle_of_user(app + kAppScene, user));
        if (!is_self) {
            if (user_out) *user_out = user;
            return true;
        }
        self = user;
        if (tries == 4) break;
        along = std::max(along, d) + kStep[tries];
        if (along >= len) return false;
        for (int k = 0; k < 3; ++k) from[k] = eye[k] + dir[k] * along;
    }
    return false; // still inside your character: no hit
}
uint32_t aim_vehicle(uintptr_t app, const View& view, bool log = false) {
    if (!g_pull_ok) {
        if (log) swlog("insert: editing placed vehicles is off (game code differs), build mode on");
        return 0;
    }
    const double to[3] = {view.eye[0] + view.dir[0] * g_reach, view.eye[1] + view.dir[1] * g_reach,
                          view.eye[2] + view.dir[2] * g_reach};
    double h[3] = {0, 0, 0};
    void* user = nullptr;
    if (!ray_from_eye(app, view.eye, to, h, &user)) {
        if (log) swlog("insert: the ray hit nothing within %.0f m", g_reach);
        return 0;
    }
    const uint32_t vid = vehicle_of_user(app + kAppScene, user);
    if (log) {
        const double dx = h[0] - view.eye[0], dy = h[1] - view.eye[1], dz = h[2] - view.eye[2];
        uintptr_t link = 0;
        uint32_t raw_vid = 0, state = 0;
        uint8_t despawn = 0;
        __try {
            link = user ? rd(reinterpret_cast<uintptr_t>(user) + kUserLink) : 0;
            raw_vid = link ? rdv<uint32_t>(link + 4) : 0;
            const uintptr_t e = raw_vid ? find_entry(app + kAppScene, raw_vid) : 0;
            if (e) state = rdv<uint32_t>(e + 0x10), despawn = rdv<uint8_t>(e);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        swlog("insert: ray hit at %.1f m, object %p, link %p, vehicle id %u, entry state %u%s -> %s", std::sqrt(dx * dx + dy * dy + dz * dz),
              user, reinterpret_cast<void*>(link), raw_vid, state, despawn ? " (despawning)" : "",
              vid ? "a vehicle" : "not a vehicle");
    }
    return vid;
}

// The first part of a build: its lowest cell at y = 0 and its nearest cell at z = 0, so all of it lies ahead of the
// anchor (+z = where you look) and nothing reaches back toward you.
void first_cand(const parts::PartDef* def, const int R[9], uint8_t t, Cand& c) {
    make_cand(kEmptyModel, def, R, t, Vox{0, 0, 0}, 1, 1, c);
    int minz = 1 << 30;
    for (int i = 0; i < c.n; ++i)
        if (!parts::ghost_cell(def, i)) minz = c.cells[i].z < minz ? c.cells[i].z : minz;
    c.vp.z -= minz;
    for (int i = 0; i < c.n; ++i) c.cells[i].z -= minz;
    c.free = true; // nothing to collide with yet
}

// The anchor a new build would get from this view, for the first part c (from first_cand): a yaw-only frame at the
// point you aim at, start_distance away at most. With the game's world ray:
// - a wall (or anything standing up from the ground) you aim at stops it, with the whole part in front of the wall;
//   too close to a wall to fit: no anchor (returns false);
// - it stays at least kMinAhead in front of you, so the part never overlaps your body;
// - the ground is sampled under every cell column of the part; when the point is within a block of the highest of
//   them, the anchor goes on it (cell y = 0 rests on the ground).
// Without the ray (byte check failed), a flat plane kEyeHeight below the eye stands in for the ground.
constexpr double kEyeHeight = 1.42; // measured 2026-12-19 (hangar floor), only used without the world ray
constexpr double kMinAhead = 0.8;   // keep the part clear of your own body
struct Ground { bool ray; bool hit; double y; };
Ground g_last_ground{};
// Highest ground under (x, z): a down ray from `from_y`, then from `high_y` if that misses (start inside rising ground).
bool ground_at(uintptr_t app, double x, double z, double from_y, double high_y, double& y) {
    double h[3];
    const double a[3] = {x, from_y, z}, b[3] = {x, from_y - 50.0, z};
    if (world_ray(app, a, b, h)) { y = h[1]; return true; }
    const double a2[3] = {x, high_y, z}, b2[3] = {x, high_y - 50.0, z};
    if (high_y > from_y && world_ray(app, a2, b2, h)) { y = h[1]; return true; }
    return false;
}
// The distinct (a, b) pairs of the part's cells (a, b = two of x y z), for one ray per row or column. A big part
// (radar arrays, rigs: up to thousands of cells) is thinned to at most kMaxProbes pairs in all, so the world rays stay
// cheap enough for every tick: up to kRimProbes spread evenly round its outline (the outermost pair of every line in
// both directions, picked by angle), the rest an even grid over the inside. A thin pole between samples can then be
// missed (gaps are about outline length / kRimProbes cells).
constexpr size_t kMaxProbes = 48, kRimProbes = 32;
struct Probe { int a, b, lo, hi; }; // lo/hi: the third coordinate's range over that row/column
std::vector<Probe> probes(const Cand& c, int ka, int kb) {
    const int kc = 3 - ka - kb;
    std::unordered_map<uint64_t, size_t> at;
    std::vector<Probe> out;
    auto key = [](int a, int b) { return (uint64_t(uint32_t(a)) << 32) | uint32_t(b); };
    for (int i = 0; i < c.n; ++i) {
        if (c.def && parts::ghost_cell(c.def, i)) continue;
        const Vox& v = c.cells[i];
        const int a = vax(v, ka), b = vax(v, kb), z = vax(v, kc);
        const auto it = at.find(key(a, b));
        if (it == at.end()) at.emplace(key(a, b), out.size()), out.push_back({a, b, z, z});
        else {
            Probe& p = out[it->second];
            p.lo = z < p.lo ? z : p.lo, p.hi = z > p.hi ? z : p.hi;
        }
    }
    if (out.size() <= kMaxProbes) return out;
    // Outline: per a the lowest and highest b, per b the lowest and highest a.
    std::unordered_map<int, std::pair<int, int>> by_a, by_b; // a -> (bmin, bmax), b -> (amin, amax)
    for (const Probe& p : out) {
        auto ia = by_a.try_emplace(p.a, p.b, p.b).first;
        ia->second.first = p.b < ia->second.first ? p.b : ia->second.first;
        ia->second.second = p.b > ia->second.second ? p.b : ia->second.second;
        auto ib = by_b.try_emplace(p.b, p.a, p.a).first;
        ib->second.first = p.a < ib->second.first ? p.a : ib->second.first;
        ib->second.second = p.a > ib->second.second ? p.a : ib->second.second;
    }
    std::vector<size_t> rim, inside;
    double ca = 0, cb = 0;
    for (size_t i = 0; i < out.size(); ++i) {
        const Probe& p = out[i];
        const auto& ra = by_a[p.a];
        const auto& rb = by_b[p.b];
        (p.b == ra.first || p.b == ra.second || p.a == rb.first || p.a == rb.second ? rim : inside).push_back(i);
        ca += p.a, cb += p.b;
    }
    ca /= double(out.size()), cb /= double(out.size());
    std::vector<Probe> thin;
    std::sort(rim.begin(), rim.end(), [&](size_t x, size_t y) {
        return std::atan2(out[x].b - cb, out[x].a - ca) < std::atan2(out[y].b - cb, out[y].a - ca);
    });
    const size_t nrim = rim.size() < kRimProbes ? rim.size() : kRimProbes;
    for (size_t k = 0; k < nrim; ++k) thin.push_back(out[rim[k * rim.size() / nrim]]);
    // Inside: every s-th a and b, s grown until it fits, then evenly thinned if still over.
    const size_t room = kMaxProbes - thin.size();
    std::vector<size_t> grid;
    for (int st = 2; st < 4096; st *= 2) {
        grid.clear();
        for (size_t i : inside)
            if (((out[i].a % st) + st) % st == 0 && ((out[i].b % st) + st) % st == 0) grid.push_back(i);
        if (grid.size() <= room * 2) break;
    }
    const size_t ngrid = grid.size() < room ? grid.size() : room;
    for (size_t k = 0; k < ngrid; ++k) thin.push_back(out[grid[k * grid.size() / ngrid]]);
    return thin;
}
bool start_anchor(uintptr_t app, const View& view, const Cand& c, double m[16]) {
    const double hx = view.dir[0], hz = view.dir[2];
    const double hlen = std::sqrt(hx * hx + hz * hz);
    const double fx = hlen > 1e-6 ? hx / hlen : 0, fz = hlen > 1e-6 ? hz / hlen : 1;
    int maxz = 0;
    for (int i = 0; i < c.n; ++i)
        if (!parts::ghost_cell(c.def, i)) maxz = c.cells[i].z > maxz ? c.cells[i].z : maxz;
    const double depth = (maxz + 0.5) * kVoxel; // from the anchor cell centre to the part's far face
    double d = g_start_distance;
    double limit = 1e300; // furthest the anchor may be ahead of you (horizontally), set by a wall
    const bool ray = g_ray_ok;
    if (ray) {
        const double to[3] = {view.eye[0] + view.dir[0] * d, view.eye[1] + view.dir[1] * d, view.eye[2] + view.dir[2] * d};
        double h[3];
        if (ray_from_eye(app, view.eye, to, h)) { // from the eye, past your own character
            const double dx = h[0] - view.eye[0], dy = h[1] - view.eye[1], dz = h[2] - view.eye[2];
            d = std::sqrt(dx * dx + dy * dy + dz * dz);
            // Ground or wall? Probe down just in front of the hit: a wall has ground well below the hit point.
            const double hit_ahead = dx * fx + dz * fz;
            double gy;
            // Looking up, a hit can't be a floor (an upward ray can't hit an upward face).
            const bool wall = view.dir[1] > 0 || (hlen > 0.2 && (!ground_at(app, h[0] - fx * 0.05, h[2] - fz * 0.05, h[1] + 0.25, h[1] + 0.25, gy) ||
                                             h[1] - gy > 0.5 * kVoxel));
            if (wall) {
                limit = hit_ahead - depth - 0.1 * kVoxel;
                if (limit < kMinAhead) return false; // too close to the wall for this part
            }
        }
    }
    double p[3] = {view.eye[0] + view.dir[0] * d, view.eye[1] + view.dir[1] * d, view.eye[2] + view.dir[2] * d};
    double ahead = (p[0] - view.eye[0]) * fx + (p[2] - view.eye[2]) * fz;
    if (ahead > limit) { // pull back toward you to the wall limit (keeps the height on the view ray)
        const double k = hlen > 1e-6 ? (ahead - limit) / hlen : 0;
        for (int i = 0; i < 3; ++i) p[i] -= view.dir[i] * k;
        ahead = limit;
    }
    if (ahead < kMinAhead) p[0] += fx * (kMinAhead - ahead), p[2] += fz * (kMinAhead - ahead);
    // local +z = where you look (flat), +y = up, +x = (fz, 0, -fx)
    const double t[16] = {fz, 0, -fx, 0, 0, 1, 0, 0, fx, 0, fz, 0, p[0], p[1], p[2], 1};
    memcpy(m, t, sizeof t);
    const double aim_y = p[1];
    const std::vector<Probe> cols = probes(c, 0, 2), rows = probes(c, 0, 1); // (x, z) columns, (x, y) rows
    // Ground under every bottom cell column; on it when the aim point is within a block of the highest (or below it).
    auto snap = [&]() {
        Ground gr{ray, false, -1e300};
        if (ray) {
            for (const Probe& col : cols) { // one sample per bottom cell column (x, z)
                if (col.lo != 0) continue;
                double w[3], gy;
                world_of_m(m, Vox{col.a, 0, col.b}, w);
                if (ground_at(app, w[0], w[2], aim_y + kVoxel, view.eye[1] + 0.25, gy) && gy > gr.y) gr.hit = true, gr.y = gy;
            }
        } else {
            gr.hit = true, gr.y = view.eye[1] - kEyeHeight;
        }
        m[13] = gr.hit && aim_y - 0.5 * kVoxel < gr.y + kVoxel ? gr.y + 0.5 * kVoxel : aim_y;
        g_last_ground = gr;
    };
    snap();
    if (!ray) return true;
    // Sweep: a level ray along every (x, y) cell row of the part, from 0.4 m in front of you to past the part's far
    // face. Anything in the way (a wall beside the floor point you aimed at, an angled wall, a wall past
    // start_distance, the low edge of a wall) pulls the part back toward you; if it can't fit, no anchor.
    const double z1 = depth + 0.1 * kVoxel; // a little past the far face
    // Nearest obstacle ahead of the anchor (metres along +z) over every row; three rays per row (centre and near both
    // side edges) so an angled wall can't cut into a cell corner between centre lines.
    auto sweep = [&](double& ahead_now) {
        double nearest = 1e300;
        ahead_now = (m[12] - view.eye[0]) * fx + (m[14] - view.eye[2]) * fz;
        const double z0 = -(ahead_now - 0.4); // local z (metres) of the ray start: 0.4 m in front of you
        for (const Probe& row : rows) { // one set of rays per (x, y) row
            const double ly = row.b * kVoxel;
            for (int side = -1; side <= 1; ++side) {
                const double lx = (row.a + 0.45 * side) * kVoxel;
                double ra[3], rb[3], h[3];
                for (int r = 0; r < 3; ++r) {
                    ra[r] = m[r] * lx + m[4 + r] * ly + m[8 + r] * z0 + m[12 + r];
                    rb[r] = m[r] * lx + m[4 + r] * ly + m[8 + r] * z1 + m[12 + r];
                }
                if (world_ray(app, ra, rb, h)) {
                    const double hz_local = (h[0] - m[12]) * fx + (h[2] - m[14]) * fz;
                    nearest = hz_local < nearest ? hz_local : nearest;
                }
            }
        }
        return nearest;
    };
    double ahead_now = 0;
    const double nearest = sweep(ahead_now);
    if (nearest < z1) {
        const double back = z1 - nearest;                // move the far face to just short of the obstacle
        if (ahead_now - back < kMinAhead) return false;  // no room between you and it
        m[12] -= fx * back, m[14] -= fz * back;
        const double y_before = m[13];
        snap();
        // The new height hits something: give up. Test against the far face, not z1: the wall we just pulled back
        // from sits at z1 now, and rounding (single-precision hits far from the origin) would refuse every slope.
        if (m[13] != y_before && sweep(ahead_now) < depth) return false;
    }
    // Up: a ray up each (x, z) column of the part, from its lowest cell centre to past its top: a ceiling or an
    // overhang the level rays started inside of (it reaches back over you) would otherwise go unseen.
    for (const Probe& col : cols) {
        const double lx = col.a * kVoxel, lz = col.b * kVoxel;
        const double y0 = col.lo * kVoxel, y1 = (col.hi + 0.6) * kVoxel;
        double ra[3], rb[3], h[3];
        for (int r = 0; r < 3; ++r) {
            ra[r] = m[r] * lx + m[4 + r] * y0 + m[8 + r] * lz + m[12 + r];
            rb[r] = m[r] * lx + m[4 + r] * y1 + m[8 + r] * lz + m[12 + r];
        }
        if (world_ray(app, ra, rb, h)) return false;
    }
    // Last: nothing between your eye and the part (you can't build behind a wall you're pressed against).
    {
        const double c0[3] = {m[12], m[13], m[14]};
        const double dx = c0[0] - view.eye[0], dy = c0[1] - view.eye[1], dz = c0[2] - view.eye[2];
        const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        double h[3];
        if (dist > 0.3 && ray_from_eye(app, view.eye, c0, h)) {
            const double hx2 = h[0] - view.eye[0], hy2 = h[1] - view.eye[1], hz2 = h[2] - view.eye[2];
            if (std::sqrt(hx2 * hx2 + hy2 * hy2 + hz2 * hz2) < dist - 0.6 * kVoxel) return false;
        }
    }
    return true;
}

// The part a click would place now (selected slot, current rotation) against the face of the build you look at.
// Before a build exists, use first_cand + start_anchor instead. Returns false if there is nothing to place against.
// Attach rule ([build] attach_rule): off = any free spot is fine; warn = a spot where no faces connect shows amber and
// still places (with a note); strict = such a spot is refused. The game itself doesn't need connected faces inside a
// body (only no overlap), so this is a building aid. Default warn.
enum class Attach { off, warn, strict } g_attach = Attach::warn;

// Whether the candidate connects to the build the way the editor's merge test (0x524700) connects two bodies: some
// face of a new cell and the face of an existing part in the cell beside it both carry a surface, facing each other,
// and neither is a slope face (shapes 6-8, 21-66). Shape 0 (connection only) counts. Baked as PartDef::mate_mask.
// Only faces of the body it goes in count: a face against a pivot's moving half doesn't hold a part placed on the fixed
// side.
bool cand_mates(const Model& m, const Cand& c) {
    uint32_t body = c.body;
    return geo::contact(geo::Piece{c.def, c.t, c.vp}, c.R, false, body, look_in(m)) == geo::Contact::mate;
}

bool target(const Model& m, const View& view, Cand& c) {
    const parts::PartDef* def = cur_def();
    if (!def) return false;
    Pick p;
    if (!pick(m, view.eye, view.dir, p)) return false;
    Vox at = p.cell;
    vset(at, p.axis, vax(at, p.axis) + p.out);
    make_cand(m, def, g_rot, g_flip, at, p.axis, p.out, c);
    const int j = vox_of(m, p.cell);
    c.body = j >= 0 ? body_of_cell(m.comps[p.comp], j) : m.comps[p.comp].body;
    c.from = p.cell, c.axis = p.axis, c.out = p.out;
    c.mates = c.free && cand_mates(m, c);
    return true;
}

// ---- requests: what a builder asks the host for ----
enum class Op : uint8_t { start, place, remove, undo, release, pull, join, scrap, flush, redo, spray, eyedrop, link, move, settings, set, save, load, chip }; // flush: respawn now (Esc)
// A microcontroller from a player's library, as the host keeps it. (info's views point into text: made in place, never copied.)
struct ChipDef {
    std::string text;
    chip::Info info;
    ChipDef() = default;
    ChipDef(const ChipDef&) = delete;
    ChipDef& operator=(const ChipDef&) = delete;
};
constexpr int kChipPart = 0x10000;             // Req::part: a microcontroller; `vid` is the host's number for it
constexpr size_t kMaxChipText = 1u << 20;      // one definition
// A definition from a player: exactly one element, and one the game must read the way the mod does.
bool chip_text_ok(const std::string& text, chip::Info& in, std::string& err) {
    XTag t;
    const char* why = "";
    if (text.size() > kMaxChipText) { err = "that microcontroller is too big"; return false; }
    if (!next_elem(text, 0, text.size(), t) || t.start || t.end != text.size() || t.name != "microprocessor_definition") { err = "it isn't a microcontroller"; return false; }
    bool dbl;
    if (std::string_view v; chip::attr_any(first_tag(text), "transform_index", v, dbl)) { err = "it isn't as the mod sends one"; return false; } // (comp_text writes it)
    const std::string file = "<vehicle data_version=\"3\"><bodies><body><components><c d=\"microprocessor\"><o>" + text + "<vp/></o></c></components></body></bodies></vehicle>";
    if (!strict::vehicle(file, 1, [](std::string_view) { return 1; }, err)) return false;
    if (!chip::check(text, in, why)) { err = why; return false; }
    return true;
}
void fill_chip(Comp& c, const ChipDef& d) { // its text and pins, as it stands there
    c.raw = std::make_shared<const std::string>(chips::comp_text(d.text, d.info, c.R, c.t, c.vp.x, c.vp.y, c.vp.z));
    c.nodes = own_nodes(*c.raw, "microprocessor", c.R, c.t);
}
struct Req {
    Op op;
    uint32_t session = 0;     // the build it is about (all but start and pull)
    int part = -1;            // start, place: its number on the host (parts_all.h)
    int R[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    uint8_t t = 0;            // start, place: mirror bits (0-7)
    Vox vp{0, 0, 0};          // start, place: the part's anchor cell
    Vox cell{0, 0, 0};        // place: the build's cell it was aimed at; remove: the cell to clear
    int axis = 0, out = 1;    // place: the face of `cell` it was aimed at (axis 0-2, out +1/-1)
    double anchor[16] = {};   // start: the build's frame
    uint32_t vid = 0;         // pull, scrap: the vehicle looked at
    bool force = false;       // release: even if part of the build is inside another vehicle; scrap: whatever the checks say
    bool drag = false;        // place, remove: from here to `end`
    Vox end{0, 0, 0};         // drag, place: the anchor cell it ends at; remove: the last cell aimed at
    geo::Sym sym;             // place, remove: the mirror plane
    uint32_t aim_id = 0;      // place: the part whose face was aimed at; remove: the part (0: not checked)
    // link: from `cell` on part aim_id to `end` on part vid, type `part`; force: take that wire out
    // move: `cell` blocks along gizmo::axes
    // settings: page `part` of what part aim_id is set to; set: setting `part` of it to `text`
    // load: the vehicle file `text` (over the network: transfer `vid`), standing at `anchor`
    bool has_from = false;    // load by another player: where they stand
    double from[3] = {};
    std::string text;
    std::vector<wire::Face> faces;                   // spray: what gets how much
    uint32_t rgb = 0, stroke = 0;                     // spray: the colour, and which stroke it belongs to (one undo step)
    std::shared_ptr<const ChipDef> chip;            // host: start, place of a microcontroller (coop.inc finds it)
};
struct Reply {
    bool ok = false;
    uint32_t session = 0;
    std::string msg;
    std::vector<Vox> clash; // a refused release: the cells inside another vehicle
    ULONGLONG clash_ms = 0; // how long the builder sees them outlined
    uint32_t value = 0;     // eyedrop: the colour; settings: how many bytes there are in all
    uint32_t ver = 0;       // settings: another number when they changed between two pages
    std::string blob;       // settings: see props_blob
    std::string file;       // save: the vehicle file (coop.inc sends it on)
};
Reply fail(const char* fmt, ...) {
    Reply r;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    r.msg = buf;
    return r;
}
Reply done(uint32_t session, const char* fmt, ...) {
    Reply r;
    r.ok = true, r.session = session;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    r.msg = buf;
    return r;
}
#include "props_host.inc"
// Inside what the co-op wire carries (16 bits a coordinate), with room for a part's cells around its anchor.
bool cell_sane(const Vox& v) { return v.x > -32000 && v.x < 32000 && v.y > -32000 && v.y < 32000 && v.z > -32000 && v.z < 32000; }
bool is_builder(const Session& s, uint16_t who) { return std::find(s.builders.begin(), s.builders.end(), who) != s.builders.end(); }

// A part with a moving half went: what was built on that half joins the body the part was in, unless another part's
// moving half is in the same body (it still holds the body). Notes the old bodies in `st`.
bool drop_riders(Session& s, const Comp& gone, Step& st) {
    if (!gone.def->child || !gone.write_child || gone.child_body == gone.body) return false;
    if (!gone.child_body) return false; // a pulled joint mounted the other way round, its moving half on the main body: both sides stay as they are
    for (const Comp& c : s.m.comps)
        if (c.def->child && c.write_child && (c.child_body == gone.child_body || (c.body == gone.child_body && c.child_body == gone.body)))
            return false; // (or a second joint, the other way round, between the same two bodies)
    s.dead[gone.child_body] = gone.home ? gone.home : gone.body;
    bool any = false;
    for (Comp& c : s.m.comps)
        if (c.body == gone.child_body) {
            const auto k = std::find_if(st.rode.begin(), st.rode.end(), [&](const Step::Rode& r) { return r.id == c.id; });
            if (k == st.rode.end()) st.rode.push_back({c.id, c.body, gone.body});
            else k->after = gone.body;
            if (!c.home) c.home = gone.child_body; // (the innermost half, when several go)
            c.body = gone.body, c.pending = true, any = true;
        }
    return any;
}
// Takes parts out of the session (indices, never all of them: that ends the session) and notes them in `st`.
// The text of a build's microcontrollers together, and of those a removed step holds.
size_t chip_bytes(const std::vector<Comp>& v) {
    size_t n = 0;
    for (const Comp& c : v) n += chips::is_chip(c.def) && c.raw ? c.raw->size() : 0;
    return n;
}
void remove_comps(Session& s, const std::vector<size_t>& which, Step& st) {
    s.chip_room = std::max(s.chip_room, chip_bytes(s.m.comps));
    std::vector<uint8_t> out(s.m.comps.size(), 0);
    std::vector<Comp> keep, gone;
    for (size_t i : which) out[i] = 1;
    keep.reserve(s.m.comps.size());
    for (size_t i = 0; i < s.m.comps.size(); ++i) (out[i] ? gone : keep).push_back(std::move(s.m.comps[i]));
    s.m.comps = std::move(keep);
    for (const Comp& c : gone) note_removed(s, c);
    // over and over: what rode on a part that rode on another one that went ends up on the last one still there
    // (bounded: a file could hold two moving parts that ride on each other)
    bool more = true;
    for (int pass = 0; more && pass < 64; ++pass) {
        more = false;
        for (const Comp& c : gone) more = drop_riders(s, c, st) || more;
    }
    rebuild_occ(s.m);
    for (Comp& c : gone) st.removed.push_back(std::move(c));
}
constexpr size_t kMaxSteps = 200; // undo steps kept per builder
void add_step(std::vector<Step>& v, Step st) {
    v.push_back(std::move(st));
    if (v.size() > kMaxSteps) v.erase(v.begin());
    // Removed microcontrollers can be big: the oldest steps go when all of them hold too much text. Never the newest.
    size_t held = chip_bytes(v.back().removed);
    for (size_t i = v.size() - 1; i-- > 0;)
        if (const size_t n = chip_bytes(v[i].removed); (held += n) > 2 * kMaxBuildChips && n) { v.erase(v.begin(), v.begin() + ptrdiff_t(i) + 1); break; }
}
void push_step(Session& s, uint16_t who, Step st) { // a new edit: nothing left to redo
    add_step(s.steps[who], std::move(st));
    s.undone.erase(who);
}
// Takes one step back: the parts it placed go (those still there), the ones it took out come back (where there is still
// room). False: nothing of it is left to undo. all: it would leave no part at all (nothing done).
// A removed part's cells are free, and it isn't back already. Two parts that came with the vehicle may share cells (one
// built into a microcontroller by an older version, say): neither keeps the other from coming back.
bool fits_back(const Session& s, const Comp& c) {
    const Model& m = s.m;
    std::vector<Vox> rel;
    part_cells(c.def, c.R, c.t, rel);
    const int n = c.write_child ? c.def->nvox : c.def->nvox_parent;
    for (int k = 0; k < n; ++k)
        if (const int o = owner_of(m, {c.vp.x + rel[size_t(k)].x, c.vp.y + rel[size_t(k)].y, c.vp.z + rel[size_t(k)].z});
            o >= 0 && (c.id > s.pulled_max_id || m.comps[size_t(o)].id > s.pulled_max_id)) return false;
    return std::none_of(m.comps.begin(), m.comps.end(), [&](const Comp& o) { return o.id == c.id; });
}
// Takes a coat out of the middle: where other paint has gone over it since, the coat that did so now goes back to what was
// there before this one. Without that, two players who spray the same spot and both undo would leave a stain.
bool relink(Session& s, const Step::Coat& p, const paint::Look& cur) {
    bool hit = false;
    auto slot = [&](auto get, auto put) {
        const uint32_t x = get(p.before), y = get(p.after);
        if (x == y || get(cur) == y) return;
        Step::Coat* next = nullptr;
        for (auto& [who, steps] : s.steps)
            for (Step& t : steps)
                for (Step::Coat& k : t.painted)
                    if (k.id == p.id && k.half == p.half && k.seq > p.seq && get(k.before) == y && get(k.after) != y && (!next || k.seq < next->seq)) next = &k;
        if (next) put(next->before, x), hit = true;
    };
    for (size_t i = 0; i < cur.sc.size(); ++i)
        slot([i](const paint::Look& l) { return i < l.sc.size() ? l.sc[i] : paint::bc_of(l); },
             [i](paint::Look& l, uint32_t v) { if (i < l.sc.size()) l.sc[i] = v, l.bare = false; });
    slot([](const paint::Look& l) { return paint::bc2_of(l); }, [](paint::Look& l, uint32_t v) { l.bc2 = v; });
    slot([](const paint::Look& l) { return paint::bc3_of(l); }, [](paint::Look& l, uint32_t v) { l.bc3 = v; });
    slot([](const paint::Look& l) { return paint::bc_of(l); }, [](paint::Look& l, uint32_t v) {
        const uint32_t b = paint::bc2_of(l), c = paint::bc3_of(l); // (absent ones follow bc: they keep what they show)
        l.bc = v, l.bc2 = b == v ? paint::kNone : b, l.bc3 = c == v ? paint::kNone : c, l.bare = false;
    });
    return hit;
}
// back_step: what takes this back again (redo of an undo, undo of a redo). any: `added` parts go whoever placed them (a
// redone removal may take out a part a pulled vehicle came with).
bool undo_step(Session& s, uint16_t who, const Step& st, bool any, Step& back_step, bool& all) {
    all = false;
    std::unordered_set<uint32_t> ids(st.added.begin(), st.added.end());
    std::vector<size_t> which;
    for (size_t i = 0; i < s.m.comps.size(); ++i)
        if (ids.count(s.m.comps[i].id) && (any || s.m.comps[i].by == who)) which.push_back(i); // (a pulled part put back by someone else keeps its id)
    if (!which.empty() && which.size() == s.m.comps.size() && st.removed.empty()) { all = true; return true; }
    if (!which.empty() && which.size() == s.m.comps.size()) return false; // (a step never does both)
    back_step = Step{};
    if (!which.empty()) remove_comps(s, which, back_step);
    std::vector<Comp> back;
    for (const Comp& c : st.removed)
        if (fits_back(s, c)) back.push_back(c);
    for (Comp& c : back) {
        // Still in a copy: just cancel its removal. For a pulled part only this very one: one that looks the same but was
        // placed since lacks its settings and links (note_placed would take that one's).
        c.pending = true, c.in = 0;
        for (size_t i = 0; i < s.removed.size(); ++i)
            if (const Comp& r = s.removed[i]; same_comp(r, c) && (r.id == c.id || (r.id > s.pulled_max_id && c.id > s.pulled_max_id && r.child_body == c.child_body))) {
                c.pending = s.removed[i].pending, c.in = s.removed[i].in;
                // The copy is out of date if it was already, or shows other settings: another part's, or some set since.
                c.reset = r.reset;
                for (const bool half : {false, true}) {
                    if (half && !(c.def->child && c.write_child)) continue;
                    std::string is, was;
                    half ? child_xml(is, c) : part_xml(is, c);
                    half ? child_xml(was, r) : part_xml(was, r);
                    c.reset = c.reset || is != was;
                }
                c.reset = c.reset && c.in;
                spray_adopt(s, Comp(s.removed[i]), c);
                s.removed.erase(s.removed.begin() + ptrdiff_t(i));
                break;
            }
        s.m.comps.push_back(c);
        if (c.def->child && c.write_child) s.dead.erase(c.child_body);
        back_step.added.push_back(c.id);
    }
    if (!back.empty()) {
        std::unordered_map<uint32_t, Step::Rode> was;
        for (const Step::Rode& r : st.rode) was.emplace(r.id, r);
        // Builders undo in any order. A part goes back to its old body unless it is on another moving half by now, and one
        // that came back before the half it sat on joins it here.
        for (Comp& c : s.m.comps) {
            uint32_t want = c.body;
            if (const auto k = was.find(c.id); k != was.end() && (c.body == k->second.after || !c.body)) want = k->second.before;
            if (c.home) want = c.home;
            const uint32_t to = s.live(want); // (the half it sat on may still be gone: the next one down, until it returns)
            c.home = to == want ? 0 : want;
            if (to != c.body) c.body = to, c.pending = true;
        }
        rebuild_occ(s.m);
    }
    for (auto q = st.painted.rbegin(); q != st.painted.rend(); ++q) // last coat first: every place that still has this step's colour gets its old one back
        for (Comp& c : s.m.comps) {
            const Step::Coat& p = *q;
            if (c.id != p.id) continue;
            paint::Look now;
            if (!look_of(c, p.half, now)) break;
            const paint::Look was = now;
            if (!any) relink(s, p, was), back_step.buried = true; // (counts only if nothing at all came back)
            paint::undo_merge(now, p.before, p.after);
            if (same_look(was, now)) break;
            spray_note(s, c);
            if (set_look(c, p.half, now)) back_step.painted.push_back({c.id, p.half, was, now, ++g_coat_seq});
            spray_update(s, c);
            break;
        }
    undo_wires(s, st, back_step);
    undo_props(s, st, back_step);
    back_step.rewired = (!st.wired.empty() || !st.unwired.empty()) && st.added.empty() && st.removed.empty() && back_step.wired.empty() && back_step.unwired.empty();
    return !back_step.set.empty() || !which.empty() || !back.empty() || !back_step.painted.empty() || !back_step.wired.empty() || !back_step.unwired.empty();
}
uint32_t cells_clash(uintptr_t scene, const double m[16], const std::vector<Vox>& cells, const std::vector<uint32_t>& skip, std::vector<Vox>* clash);
// The pieces a click (end == start) or a drag places, from `start` toward `end`, and their mirrored ones; cells inside
// other vehicles are left out (clash: those cells). The host and the player's ghost both use this.
void plan_place(uintptr_t scene, const Model& m, const double anchor[16], const parts::PartDef* def, const int R[9], uint8_t t, const Vox& start,
                const Vox& end, const geo::Sym& sym, uint32_t body, const std::vector<uint32_t>& skip, geo::Plan& out, std::vector<Vox>& clash,
                uint32_t& vid) {
    std::vector<geo::Piece> want;
    geo::drag_list(def, R, t, start, end, want);
    std::unordered_set<uint64_t> blocked;
    clash.clear(), vid = 0;
    for (int i = 0; i < 8; ++i) {
        geo::plan(want, R, sym, body, g_attach != Attach::strict, look_in(m), blocked, out);
        std::vector<Vox> cells, hit;
        for (const geo::Placed& q : out.put)
            for (int k = 0; k < q.p.def->nvox; ++k)
                if (q.p.def->aim[k]) cells.push_back(geo::part_cell(q.p.def, R, q.p.t, q.p.vp, k));
        const uint32_t v = cells_clash(scene, anchor, cells, skip, &hit);
        if (!v || hit.empty()) return;
        vid = v;
        for (const Vox& c : hit) blocked.insert(cell_key(c)), clash.push_back(c);
    }
    out.put.clear(); // deep inside another vehicle
}
// The parts a click on a cell or a drag from it takes out: every part in the rectangle, and whatever part is in the cell
// opposite each one's anchor (the workbench mirrors a removal the same way).
std::vector<size_t> victims(const Model& m, const Vox& from, const Vox& to, const geo::Sym& sym) {
    std::vector<size_t> v;
    std::vector<uint8_t> in(m.comps.size(), 0);
    auto add = [&](const Vox& c) {
        const int o = owner_of(m, c);
        if (o >= 0 && parts::ghost_cell(m.comps[size_t(o)].def, vox_of(m, c))) return; // (a cell it only keeps free)
        if (o >= 0 && !in[size_t(o)]) in[size_t(o)] = 1, v.push_back(size_t(o));
    };
    for (int x = std::min(from.x, to.x); x <= std::max(from.x, to.x); ++x)
        for (int y = std::min(from.y, to.y); y <= std::max(from.y, to.y); ++y)
            for (int z = std::min(from.z, to.z); z <= std::max(from.z, to.z); ++z) add({x, y, z});
    if (sym.mode)
        for (size_t i = 0, n = v.size(); i < n; ++i) {
            const Vox a = m.comps[v[i]].vp, b = geo::mirror_cell(sym, a);
            if (!(a == b)) add(b);
        }
    return v;
}

// Build copies that will release as dynamic vehicles, by where they sit (copies made since 0.14.1 say so themselves, see
// make_xml; this list is for older ones and for a design that had to be read from the live vehicle). A build left open when the world is saved
// stays in the save as its static copy; pulling that copy again later must not read it as a static vehicle. Kept in
// own_dir() ("x y z" per line, the copy's anchor), across game runs.
std::vector<std::array<double, 3>> g_dyn_copies;
bool g_dyn_loaded = false;
std::wstring dyn_file() { // servers that share this mod folder have a user folder, and a list, of their own
    return own_dir() + (g_dedicated ? L"copies_" + std::to_wstring(std::hash<std::wstring>{}(appdata_dir())) + L".txt" : L"copies.txt");
}
void load_dyn() {
    if (g_dyn_loaded) return;
    g_dyn_loaded = true;
    FILE* f = nullptr;
    // (up to 0.30.3 it was in the game's user folder: read there until there is a new one)
    const std::wstring old = appdata_dir() + (g_dedicated ? L"build_mode_copies_server.txt" : L"build_mode_copies.txt");
    if ((_wfopen_s(&f, dyn_file().c_str(), L"r") || !f) && (_wfopen_s(&f, old.c_str(), L"r") || !f)) return;
    double x, y, z;
    while (fscanf_s(f, "%lf %lf %lf", &x, &y, &z) == 3 && g_dyn_copies.size() < 4096) g_dyn_copies.push_back({x, y, z});
    fclose(f);
}
void save_dyn() {
    FILE* f = nullptr;
    if (_wfopen_s(&f, dyn_file().c_str(), L"w") || !f) return;
    for (const auto& p : g_dyn_copies) fprintf(f, "%.4f %.4f %.4f\n", p[0], p[1], p[2]);
    fclose(f);
}
int find_dyn(const double p[3]) {
    for (size_t i = 0; i < g_dyn_copies.size(); ++i) {
        const double dx = g_dyn_copies[i][0] - p[0], dy = g_dyn_copies[i][1] - p[1], dz = g_dyn_copies[i][2] - p[2];
        if (dx * dx + dy * dy + dz * dz < 1e-4) return int(i);
    }
    return -1;
}
void note_dynamic_copy(const double p[3], bool on) { // a session that releases dynamic has (on) or no longer has a copy here
    load_dyn();
    const int i = find_dyn(p);
    if (on && i < 0 && g_dyn_copies.size() < 4096) g_dyn_copies.push_back({p[0], p[1], p[2]}), save_dyn();
    else if (!on && i >= 0) g_dyn_copies.erase(g_dyn_copies.begin() + i), save_dyn();
}

// ---- pulling a placed vehicle into a session (Insert on it) ----
// The game's own calls, as the workbench grab 0x7e71c0 makes them.
using GroupPathFn = void*(__fastcall*)(GStr*, uint32_t);              // 0x52b450: "working/vehicle_groups/<gid>.xml"
using StrInitFn = void(__fastcall*)(GStr*);                           // 0x1837c0: empty string (cap 0x20)
using ReadFileFn = bool(__fastcall*)(void*, const GStr*, GStr*);      // 0x252990: reads <path>.bin, else <path>
using SerVehicleFn = void(__fastcall*)(void*, void*, void*, GStr*);   // 0x52a550: one live vehicle as XML
using OccupiedFn = bool(__fastcall*)(void*);                          // 0x52ab00: someone or something is attached
using BodyClearFn = void(__fastcall*)(void*);                         // 0x50cff0: per body, before a despawn
using DetachFn = void(__fastcall*)(void*, void*, void*, uint32_t);    // 0x584ea0: ropes and hoses let go of the vid
using DespawnCbFn = void(__fastcall*)(void*, const uint32_t*, const uint16_t*); // 0x637450: addon onVehicleDespawn
using ReleaseCharsFn = void(__fastcall*)(void*, uint32_t);            // 0x7cc9c0: characters tied to the vid let go
GroupPathFn g_group_path = nullptr;
StrInitFn g_str_init = nullptr;
ReadFileFn g_read_file = nullptr;
SerVehicleFn g_ser_vehicle = nullptr;
OccupiedFn g_occupied = nullptr;
BodyClearFn g_body_clear = nullptr;
DetachFn g_detach = nullptr;
DespawnCbFn g_despawn_cb = nullptr;
ReleaseCharsFn g_release_chars = nullptr;
using FreeFn = void(__fastcall*)(void*);
FreeFn g_free = nullptr;

constexpr int kMaxPullVids = 256;
enum class Gate { ok, gone, not_live, not_editable, mission, occupied, too_many, fault };
const char* gate_text(Gate g) {
    switch (g) {
    case Gate::ok: return "ok";
    case Gate::gone: return "it is gone";
    case Gate::not_live: return "it isn't fully loaded yet";
    case Gate::not_editable: return "the game marks it as not editable";
    case Gate::mission: return "it is a mission vehicle";
    case Gate::occupied: return "someone is in a seat or on a ladder of it";
    case Gate::too_many: return "it has too many bodies";
    case Gate::fault: return "the check faulted";
    }
    return "?";
}
// The workbench grab's checks for every vehicle of the group, before anything changes.
Gate pull_gates(uintptr_t scene, uint32_t gid, uint32_t* vids, int& nvid, bool& is_static) {
    nvid = 0;
    __try {
        const uintptr_t g = find_group(scene, gid);
        if (!g) return Gate::gone;
        is_static = rdv<uint8_t>(g + kGroupStatic) != 0;
        const auto* ids = reinterpret_cast<const U32Ring*>(g);
        if (!ids->data || !ids->cap || !ids->count) return Gate::gone;
        if (ids->count > uint32_t(kMaxPullVids)) return Gate::too_many;
        for (uint32_t i = 0; i < ids->count; ++i) vids[nvid++] = ids->data[(ids->head + i) % ids->cap];
        bool locked = false;
        for (int i = 0; i < nvid; ++i) {
            const uintptr_t e = find_entry(scene, vids[i]);
            if (!e) { // not streamed in (one of the group's may be far away)
                const uintptr_t rec = find_vehicle(scene, vids[i]);
                return rec && !rdv<uint8_t>(rec) ? Gate::not_live : Gate::gone;
            }
            if (rdv<uint32_t>(e + 0x10) != 5 || rdv<uint8_t>(e) || !rd(e + 8) || !reinterpret_cast<const Ring*>(rd(e + 8))->count)
                return Gate::not_live;
            locked = locked || !rdv<uint8_t>(e + 0x47);
            const uintptr_t rec = find_vehicle(scene, vids[i]);
            if (!rec || rdv<uint8_t>(rec)) return Gate::not_live;
            if (rdv<uint8_t>(rec + kRecMission)) return Gate::mission;
        }
        for (int i = 0; i < nvid; ++i)
            if (g_occupied(reinterpret_cast<void*>(rd(find_entry(scene, vids[i]) + 8)))) return Gate::occupied;
        return locked ? Gate::not_editable : Gate::ok; // last: see group_gates
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return Gate::fault;
    }
}
// The group's design as the game keeps it (working(_server)/vehicle_groups/<gid>.xml.bin), else, for a one-vehicle
// group, the live vehicle serialized. A malloc'd copy (free it), nullptr on failure.
char* read_design(const Host& h, uint32_t gid, uintptr_t v_single, size_t& len, bool& from_live) {
    len = 0, from_live = false;
    char* copy = nullptr;
    __try {
        GStr p{}, buf{};
        g_group_path(&p, gid);
        g_str_init(&buf);
        const bool ok = g_read_file(static_cast<uint8_t*>(h.a) + 8, &p, &buf);
        if (ok && buf.buf && buf.len) {
            copy = static_cast<char*>(malloc(buf.len + 1));
            if (copy) memcpy(copy, buf.buf, buf.len), copy[buf.len] = 0, len = buf.len;
        }
        g_free(p.buf);
        g_free(buf.buf);
        if (!copy && v_single) {
            const uintptr_t scene = h.app + kAppScene;
            GStr out{};
            g_ser_vehicle(reinterpret_cast<void*>(v_single), reinterpret_cast<void*>(scene + kScenePhys),
                          reinterpret_cast<void*>(scene + g_addr.scene_defs), &out);
            if (out.buf && out.len) {
                copy = static_cast<char*>(malloc(out.len + 1));
                if (copy) memcpy(copy, out.buf, out.len), copy[out.len] = 0, len = out.len, from_live = true;
            }
            g_free(out.buf);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        free(copy);
        return nullptr;
    }
    return copy;
}
// What a group's design says about being a copy of a build (Mark::set empty: it isn't one).
Mark design_mark(const Host& h, uint32_t gid, std::string* xml = nullptr) {
    size_t len = 0;
    bool live = false;
    char* text = read_design(h, gid, 0, len, live);
    if (!text) return {};
    std::string all(text, len);
    free(text);
    XTag root;
    const std::string_view x(all);
    size_t p = 0;
    while (next_elem(x, p, x.size(), root) && root.name != "vehicle") p = root.end;
    if (root.name != "vehicle") return {};
    Mark m = read_mark(x.substr(root.start, root.open_end - root.start));
    if (xml) *xml = std::move(all);
    return m;
}
// pull_gates, but a build's own static copy (left open when the world was saved) may be marked not editable: the mod
// marks them so itself where building costs money (money::mark_copy).
Gate group_gates(const Host& h, uint32_t gid, uint32_t* vids, int& nvid, bool& is_static) {
    const Gate g = pull_gates(h.app + kAppScene, gid, vids, nvid, is_static);
    return g == Gate::not_editable && is_static && !design_mark(h, gid).set.empty() ? Gate::ok : g;
}
// The voxel (0,0,0) frame of a vehicle: M_phys(body 0) * L(body 0) (M: 16 doubles at [body+0x6c0]+0x18, L: the body's
// local_transform, 16 floats at body+0x270; both column-major), straightened to an exact rotation.
bool vehicle_frame(uintptr_t scene, uint32_t vid, double out[16]) {
    __try {
        const uintptr_t e = find_entry(scene, vid);
        const uintptr_t v = e ? rd(e + 8) : 0;
        const uintptr_t b0 = v ? ring_at(v, 0) : 0;
        const uintptr_t ph = b0 ? rd(b0 + kBodyPhys) : 0;
        if (!ph) return false;
        const double* M = reinterpret_cast<const double*>(ph + kPhysMatrix);
        const float* L = reinterpret_cast<const float*>(b0 + kBodyLocal);
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i) {
                double sum = 0;
                for (int k = 0; k < 4; ++k) sum += M[4 * k + i] * double(L[4 * j + k]);
                out[4 * j + i] = sum;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    for (int k = 0; k < 16; ++k)
        if (!(out[k] == out[k]) || std::fabs(out[k]) > 1e9) return false;
    // Gram-Schmidt on the columns (x, then y, then z = x cross y).
    double* x = out;
    double* y = out + 4;
    double* z = out + 8;
    auto norm = [](double* c) {
        const double l = std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
        if (!(l > 1e-6)) return false;
        c[0] /= l, c[1] /= l, c[2] /= l;
        return true;
    };
    if (!norm(x)) return false;
    const double d = x[0] * y[0] + x[1] * y[1] + x[2] * y[2];
    for (int i = 0; i < 3; ++i) y[i] -= d * x[i];
    if (!norm(y)) return false;
    z[0] = x[1] * y[2] - x[2] * y[1], z[1] = x[2] * y[0] - x[0] * y[2], z[2] = x[0] * y[1] - x[1] * y[0];
    out[3] = out[7] = out[11] = 0, out[15] = 1;
    return true;
}
#include "removals.inc"
// The vanilla despawn of a vehicle the mod didn't spawn, per vid, in the workbench grab's order (0x7e7a1e..0x7e7ace):
// every body cleared, ropes and hoses detached, the record's despawn byte (the addons hear of it in the next tick:
// removals.inc), the refund, characters let go. box: the workbench it goes back to for the game's own refund (parts and
// unused ammo to the balance, fuel to that base's stock); null: none.
// Only the game's refund of these vehicles: they stay for now (leaving.inc).
bool refund_foreign(const Host& h, const uint32_t* vids, int nvid, money::RefundBox* box) {
    const uintptr_t scene = h.app + kAppScene;
    __try {
        const uintptr_t slot = rd(h.app + g_addr.app_ctx) + 0x38;
        if (rd(slot) != scene) return true; // (as below: nothing is paid)
        for (int i = 0; i < nvid; ++i) {
            const uintptr_t e = find_entry(scene, vids[i]), v = e ? rd(e + 8) : 0;
            if (v) money::g_refund(reinterpret_cast<void**>(slot), reinterpret_cast<void*>(v), box);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}
bool despawn_foreign(const Host& h, const uint32_t* vids, int nvid, money::RefundBox* box = nullptr) {
    const uintptr_t scene = h.app + kAppScene;
    __try {
        const uintptr_t slot = rd(h.app + g_addr.app_ctx) + 0x38; // the game slot holding scene, as vanilla passes it
        const bool slot_ok = rd(slot) == scene;
        for (int i = 0; i < nvid; ++i) {
            const uint32_t vid = vids[i];
            const uintptr_t e = find_entry(scene, vid);
            const uintptr_t v = e ? rd(e + 8) : 0;
            if (v) {
                const uint32_t nb = reinterpret_cast<const Ring*>(v)->count;
                for (uint32_t b = 0; b < nb; ++b)
                    if (const uintptr_t body = ring_at(v, b)) g_body_clear(reinterpret_cast<void*>(body));
            }
            g_detach(reinterpret_cast<void*>(scene + kSceneFiles), reinterpret_cast<void*>(h.app + g_addr.app_ropes),
                     reinterpret_cast<void*>(scene + kScenePhys), vid);
            removals::remove(h.app, vid);
            if (box && v && slot_ok) money::g_refund(reinterpret_cast<void**>(slot), reinterpret_cast<void*>(v), box);
            if (slot_ok) g_release_chars(reinterpret_cast<void*>(slot), vid);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}
// ---- the copies of a build in a save made while it was open ----
struct Member { uint32_t gid = 0; Mark mark; std::string xml; std::vector<uint32_t> vids; bool use = false; double at[16] = {}; }; // at: its anchor
// Which copies hold the build (`use`, the big copy first); the rest were on their way out, or not all there yet: a swap's
// new copies count once all of them are in the world, or when nothing they replace is any more.
void pick_copies(std::vector<Member>& fam) {
    const bool old_way = std::none_of(fam.begin(), fam.end(), [](const Member& m) { return m.mark.v >= 2; });
    if (old_way) { // 0.15.0: the newest big copy, the newest merged add-on after it and the add-ons after that
        uint32_t base = 0, merge = 0;
        for (const Member& m : fam)
            if (m.mark.kind == "big") base = std::max(base, m.mark.n);
        for (const Member& m : fam)
            if (m.mark.kind == "merge" && m.mark.n > base) merge = std::max(merge, m.mark.n);
        for (Member& m : fam)
            m.use = m.mark.kind == "big" ? m.mark.n == base : m.mark.kind == "merge" ? m.mark.n == merge : m.mark.n > std::max(base, merge);
    } else {
        for (Member& m : fam) m.use = true;
        std::map<uint32_t, uint32_t> swaps; // number -> how many of its copies are here
        for (const Member& m : fam)
            if (m.mark.swap) ++swaps[m.mark.swap];
        for (const auto& [id, here] : swaps) {
            const auto one = std::find_if(fam.begin(), fam.end(), [id = id](const Member& m) { return m.mark.swap == id; });
            const std::vector<uint32_t> old = one->mark.old;
            const bool all = here >= one->mark.of;
            auto replaced = [&](const Member& m) { return m.use && std::find(old.begin(), old.end(), m.mark.n) != old.end(); };
            if (std::none_of(fam.begin(), fam.end(), replaced)) continue;
            for (Member& m : fam)
                if (all ? replaced(m) : m.mark.swap == id) m.use = false;
        }
    }
    std::stable_sort(fam.begin(), fam.end(), [](const Member& a, const Member& b) {
        if (a.use != b.use) return a.use;
        if ((a.mark.kind == "big") != (b.mark.kind == "big")) return a.mark.kind == "big";
        return a.mark.n < b.mark.n;
    });
}
bool in_place(const double a[3], const double b[3]) { return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]) < 0.05; }
// Whether a build at `a` can have been moved to p (or from there) while it was open.
bool in_move_range(const double a[16], const double p[3]) {
    double ax[3][3];
    gizmo::axes(a, ax);
    const double d[3] = {p[0] - a[12], p[1] - a[13], p[2] - a[14]};
    for (const auto& x : ax)
        if (!(std::fabs(gizmo::dot(x, d)) < 2 * gizmo::kMoveMax * kVoxel + 1e-2)) return false;
    return true;
}
// Every other group in the world that is a copy of the same build as `first` (same bm_set, turned the same way, no
// further off than a move goes: a save made during a move has copies at both places), and which of them hold it
// (pick_copies; the build is where fam[0] is then). A gate other than ok: one of them can't be touched now.
Gate find_family(const Host& h, const double anchor[16], std::vector<Member>& fam) {
    const std::string set = fam[0].mark.set;
    memcpy(fam[0].at, anchor, sizeof fam[0].at);
    if (set.empty()) { fam[0].use = true; return Gate::ok; }
    const uintptr_t scene = h.app + kAppScene;
    const auto* r = reinterpret_cast<const Ring*>(scene + kSceneGroups);
    std::vector<uint32_t> gids;
    for (uint32_t i = 0; i < r->count; ++i)
        if (const uintptr_t g = ring_at(scene + kSceneGroups, i))
            if (rdv<uint8_t>(g + kGroupStatic) && rdv<uint32_t>(g + kGroupId) != fam[0].gid) gids.push_back(rdv<uint32_t>(g + kGroupId));
    for (uint32_t gid : gids) {
        if (session_of_group(gid) || leaving::is(gid)) continue;
        uint32_t one = 0;
        for_group_vehicles(scene, gid, [&](uintptr_t rec) { if (!one) one = rdv<uint32_t>(rec + kRecId); });
        double f[16];
        if (one && vehicle_frame(scene, one, f)) {
            bool same = true;
            for (int k = 0; k < 12; ++k) same = same && std::fabs(f[k] - anchor[k]) < 1e-2;
            if (!same || !in_move_range(anchor, f + 12)) continue;
        } else { // not loaded: by the place it was spawned at
            const uintptr_t g = one ? find_group(scene, gid) : 0;
            if (!g || !in_move_range(anchor, reinterpret_cast<const double*>(g + kGroupPos))) continue;
            memcpy(f, anchor, sizeof f);
            memcpy(f + 12, reinterpret_cast<const double*>(g + kGroupPos), 3 * sizeof(double));
        }
        Member m;
        memcpy(m.at, f, sizeof m.at);
        m.gid = gid, m.mark = design_mark(h, gid, &m.xml);
        if (m.mark.set != set) continue;
        uint32_t vids[kMaxPullVids];
        int nv = 0;
        bool st = false;
        const Gate gate = pull_gates(scene, gid, vids, nv, st);
        if (gate != Gate::ok && gate != Gate::not_editable) return gate;
        m.vids.assign(vids, vids + nv);
        fam.push_back(std::move(m));
    }
    pick_copies(fam);
    for (const Member& m : fam)
        swlog("build copy in the world: group %u, copy %u (%s): %s", m.gid, m.mark.n, m.mark.kind.c_str(), m.use ? "used" : "out of date");
    return Gate::ok;
}
// Adds an add-on's parts to the design read from the big copy.
void join_design(Session& s, Session& add) {
    int over = 0;
    std::vector<Vox> rel;
    for (size_t i = 0; i < add.m.comps.size(); ++i) {
        Comp c = add.m.comps[i];
        part_cells(c.def, c.R, c.t, rel);
        bool room = true;
        for (const Vox& v : rel) room = room && owner_of(s.m, {c.vp.x + v.x, c.vp.y + v.y, c.vp.z + v.z}) < 0;
        if (!room) { ++over; continue; }
        c.id = s.next_id++;
        c.body = 0;
        s.m.comps.push_back(std::move(c));
    }
    if (over) swlog("%d part(s) of an add-on copy were in the build already", over);
    rebuild_occ(s.m);
    s.pulled_max_id = s.next_id - 1;
    bind_links(s);
}
// Takes a vehicle out of the world and pays for it as returning it to a workbench would: its parts and its unused ammo;
// with a workbench link the game does it (fuel too), else (nowhere for the fuel to go) it is worked out here. paid: what
// came in. False: the despawn faulted, and no money has moved.
struct Worth { int64_t parts = 0, ammo = 0; };
bool return_vehicle(const Host& h, const std::vector<uint32_t>& vids, const Worth& w, const Bench* bench, int64_t& paid, bool stays = false) {
    money::Purse a, b;
    money::read_purse(h.app, a);
    money::RefundBox box{};
    if (bench) box = money::refund_box(bench->pos);
    const bool ok = stays ? !bench || refund_foreign(h, vids.data(), int(vids.size()), &box)
                          : despawn_foreign(h, vids.data(), int(vids.size()), bench ? &box : nullptr);
    money::read_purse(h.app, b);
    paid = b.money - a.money;
    if (!ok) {
        if (paid) money::change(h.app, -paid);
        paid = 0;
        return false;
    }
    if (bench) money::g_dirty = true;
    else if (money::change(h.app, w.parts + w.ammo)) paid = w.parts + w.ammo;
    swlog("money: returned for %lld (parts %lld, ammo %lld%s)", static_cast<long long>(paid), static_cast<long long>(w.parts),
          static_cast<long long>(w.ammo), bench ? ", by the game" : "");
    return true;
}
Reply no_money(const money::Purse& p, int64_t cost) {
    return fail("not enough money: that costs %s, there is %s", money::amount(cost).c_str(), money::amount(p.money).c_str());
}
#include "owners.inc"
#include "leaving.inc"
const char* const kReplacing = "that vehicle is just being replaced: try again in a moment";
Reply pull_vehicle(const Host& h, uint16_t who, uint32_t vid) {
    if (!g_pull_ok) return fail("can't edit placed vehicles with this game build");
    const uintptr_t scene = h.app + kAppScene;
    const uintptr_t e = find_entry(scene, vid);
    if (!e) return fail("that vehicle is gone");
    const uint32_t gid = rdv<uint32_t>(e + 0x40);
    if (session_of_group(gid)) return fail("that is a build already");
    if (leaving::is(gid)) return fail("%s", kReplacing);
    uint32_t vids[kMaxPullVids];
    int nvid = 0;
    bool is_static = false;
    switch (group_gates(h, gid, vids, nvid, is_static)) {
    case Gate::ok: break;
    case Gate::gone: return fail("that vehicle is gone");
    case Gate::not_live: return fail("that vehicle isn't fully loaded yet: try again in a moment");
    case Gate::not_editable: return fail("that vehicle can't be edited (the game marks it so)");
    case Gate::mission: return fail("mission vehicles can't be edited");
    case Gate::occupied: return fail("someone is in a seat or on a ladder of that vehicle: clear it first");
    case Gate::too_many: return fail("that vehicle has too many bodies to edit here (over %d)", kMaxPullVids);
    case Gate::fault: return fail("couldn't check that vehicle (see build_mode.log)");
    }
    size_t len = 0;
    bool from_live = false;
    const uintptr_t v0 = rd(find_entry(scene, vids[0]) + 8);
    char* text = read_design(h, gid, nvid == 1 ? v0 : 0, len, from_live);
    if (!text) return fail("couldn't read that vehicle's design (see build_mode.log)");
    std::vector<Member> fam(1);
    fam[0].gid = gid, fam[0].xml.assign(text, len), fam[0].vids.assign(vids, vids + nvid);
    free(text);
    auto s = std::make_unique<Session>();
    s->id = g_next_session++;
    std::string err;
    auto bad = [&](const Member& m) {
        swlog("pull: group %u's design (%zu bytes%s) not understood: %s; it starts \"%.60s\"", m.gid, m.xml.size(),
              from_live ? ", from the live vehicle" : "", err.c_str(), m.xml.c_str());
        return fail("couldn't understand that vehicle's design (see build_mode.log)");
    };
    if (!parse_design(fam[0].xml, *s, err)) return bad(fam[0]);
    double anchor[16];
    if (!vehicle_frame(scene, vids[0], anchor)) return fail("couldn't find where that vehicle sits (see build_mode.log)");
    fam[0].mark = s->mark;
    if (is_static && !s->mark.set.empty()) { // a copy of a build left open when the world was saved: with its add-ons
        const Gate g = find_family(h, anchor, fam);
        if (g != Gate::ok) return fail("can't edit that build yet: %s", gate_text(g));
        if (fam[0].gid != gid || (fam.size() > 1 && fam[1].use)) {
            const uint32_t id = s->id;
            s = std::make_unique<Session>();
            s->id = id;
            if (!parse_design(fam[0].xml, *s, err)) return bad(fam[0]);
            for (size_t i = 1; i < fam.size() && fam[i].use; ++i) {
                Session add;
                if (!parse_design(fam[i].xml, add, err)) return bad(fam[i]);
                join_design(*s, add);
            }
        }
        memcpy(anchor, fam[0].at, sizeof anchor);
    }
    memcpy(s->m.anchor, anchor, sizeof anchor);
    for (int i = 1; i < nvid && i < 8; ++i) { // every body's frame should give the same voxel origin (logged to check)
        double f[16];
        if (vehicle_frame(scene, vids[i], f))
            swlog("pull: vehicle %u frame origin (%.3f, %.3f, %.3f) vs %u's (%.3f, %.3f, %.3f)", vids[i], f[12], f[13], f[14],
                  vids[0], s->m.anchor[12], s->m.anchor[13], s->m.anchor[14]);
    }
    // A static copy of a build that releases dynamic (left open when the world was saved) is not a static vehicle.
    load_dyn();
    const bool was_dyn_copy = is_static && (s->mark.dynamic || find_dyn(s->m.anchor + 12) >= 0);
    s->release_static = is_static && !was_dyn_copy;
    Bench bench;
    if (read_bench(scene, gid, bench)) {
        s->bench.assign(bench.name, bench.len);
        memcpy(s->bench_pos, bench.pos, sizeof s->bench_pos);
        memcpy(s->bench_m, bench.m, sizeof s->bench_m);
    }
    s->builders.push_back(who);
    s->owner = owners::of(gid); // (opening it doesn't make it yours)
    // Where building costs money: the vehicle goes back for what it is worth and is bought again as designed, so what
    // it had lost costs its price. A build that was left open is paid for already.
    money::Purse purse;
    money::read_purse(h.app, purse);
    const bool sell = purse.charge && s->mark.set.empty() && !was_dyn_copy;
    Worth worth;
    const int64_t price = sell ? money::cost_of(s->m.comps) : 0;
    if (sell) {
        if (!money::live_value(scene, vids, nvid, worth.parts, worth.ammo)) return fail("couldn't work out what that vehicle is worth (see build_mode.log)");
        swlog("pull: its parts are worth %lld, as designed %lld, ammo %lld, balance %lld", static_cast<long long>(worth.parts),
              static_cast<long long>(price), static_cast<long long>(worth.ammo), static_cast<long long>(purse.money));
        if (purse.money + worth.parts < price)
            return fail("that vehicle lost parts worth %s and there is only %s to replace them", money::amount(price - worth.parts).c_str(),
                        money::amount(purse.money).c_str());
    }
    // The build's static copy first: if it can't spawn, the vehicle stays as it was.
    if (!respawn(h, *s)) return fail("couldn't spawn the vehicle as a build (see build_mode.log)");
    std::vector<uint32_t> old_vids;
    for (const Member& m : fam) old_vids.insert(old_vids.end(), m.vids.begin(), m.vids.end());
    int64_t paid = 0;
    // It is paid for now, but stays under whoever stands on it until everyone has the copy (not one that was a build's copies).
    const bool may_stay = leaving::g_ok && s->mark.set.empty() && !was_dyn_copy;
    bool stays = may_stay, gone_ok = !sell || return_vehicle(h, old_vids, worth, bench.len ? &bench : nullptr, paid, may_stay);
    if (gone_ok && stays) stays = leaving::let_through(h, old_vids, true);
    if (gone_ok && !stays && (may_stay || !sell) && !despawn_foreign(h, old_vids.data(), int(old_vids.size()))) {
        gone_ok = false;
        if (paid) money::change(h.app, -paid);
    }
    if (!gone_ok) {
        swlog("pull: the despawn of group %u faulted part way: removing the build copy again", gid);
        despawn_copies(scene, *s);
        if (!was_dyn_copy && !s->release_static) note_dynamic_copy(s->m.anchor + 12, false); // the original stays as it was
        return fail("couldn't remove the original vehicle (see build_mode.log): it may still be there");
    }
    for (const Member& m : fam) // copies that were at another place (saved during a move)
        if (m.at[15] == 1 && !in_place(m.at + 12, s->m.anchor + 12)) note_dynamic_copy(m.at + 12, false);
    if (stays) {
        for (uint32_t v : old_vids) { // no workbench takes it, or gets it returned, and pays again
            if (const uintptr_t oe = find_entry(scene, v)) *reinterpret_cast<uint8_t*>(oe + 0x47) = 0;
            if (const uintptr_t rec = find_vehicle(scene, v)) *reinterpret_cast<uint8_t*>(rec + money::kRecEditable) = 0;
        }
        leaving::open(gid, old_vids, *s);
    }
    if (sell) money::charge(h.app, price);
    swlog("pull: group %u (%d vehicle(s), %s, design %zu bytes%s) is session %u, copy group %u%s%s", gid, nvid,
          is_static ? "static" : "dynamic", len, from_live ? " from the live vehicle" : "", s->id, s->big.gid,
          s->bench.empty() ? "" : ", workbench ", s->bench.c_str());
    const uint32_t id = s->id;
    const size_t nparts = s->m.comps.size();
    g_sessions.push_back(std::move(s));
    if (sell) return done(id, "editing that vehicle: %zu parts (as built; its ammo is sold and End buys it again)%s", nparts, money::change_text(purse, paid - price).c_str());
    return done(id, "editing that vehicle: %zu parts (as built: damage, fuel, charge and stored items are reset)", nparts);
}

// ---- overlap with other vehicles: a build released inside another vehicle clips into it and both take damage ----
// Read-only walk of each other vehicle body's Bullet compound shape (static RE 2026-12-20):
// body+0x6c0 = mm_physics_scene_object_compound_shape (vt 0xc28b88), its +0x160 = btCompoundShape (vt 0xba8ad8):
// child count int +0x24, capacity +0x28, children +0x30 (stride 0xa0: btTransform rows +0/+0x20/+0x40, origin +0x60,
// shape +0x80, type int +0x88), local AABB doubles +0x40 / +0x60. Box children (type 0, vt 0xba85d0): the game's merged
// voxel boxes, half extents = doubles shape+0x40.. + margin shape+0x60. Convex hulls (type 4, vt 0xc53690 or 0xba8ca8):
// cached local AABB +0x80 / +0xa0 when byte +0xc0 is set (a conservative box). The body's frame: its btRigidBody
// [user+0xb8] (vt 0xba9af8, back-pointer +0x1f8 == user) world transform rows +0x10/+0x30/+0x50, origin +0x70; before
// the rigid body exists, user+0x18 (16 doubles, column-major).
bool g_overlap_ok = false;
const Check kOverlapChecks[] = {
    {0x1023f6, 22, {0x48, 0x8d, 0x05, 0xdb, 0x66, 0xaa, 0x00, 0x48, 0x89, 0x01, 0xc6, 0x41, 0x38, 0x01, 0x48, 0x89, 0x69, 0x30, 0x48, 0x89, 0x69, 0x24}},
    {0x102d61, 4, {0x83, 0x79, 0x24, 0x00}},
    {0x102d73, 6, {0xf2, 0x44, 0x0f, 0x10, 0x61, 0x40}},
    {0x102d8b, 6, {0xf2, 0x44, 0x0f, 0x10, 0x41, 0x60}},
    {0x102706, 11, {0x4c, 0x89, 0x7d, 0xc0, 0x41, 0x8b, 0x47, 0x08, 0x89, 0x45, 0xc8}},
    {0x102862, 8, {0x48, 0x8d, 0x0c, 0x80, 0x48, 0xc1, 0xe1, 0x05}},
    {0x1ad9d0, 7, {0x48, 0x89, 0x9e, 0x60, 0x01, 0x00, 0x00}},
    {0x1a308b, 14, {0x4c, 0x89, 0xbf, 0xb8, 0x00, 0x00, 0x00, 0x49, 0x89, 0xbf, 0xf8, 0x01, 0x00, 0x00}},
    {0x1a30b3, 7, {0x0f, 0x10, 0x00, 0x0f, 0x11, 0x43, 0x10}},
    {0x1002f8, 4, {0x48, 0x89, 0x43, 0x60}},
    {0x100306, 17, {0x48, 0x89, 0x4b, 0x70, 0x48, 0x8d, 0x05, 0xbf, 0x82, 0xaa, 0x00, 0x48, 0x89, 0x03, 0x89, 0x4b, 0x08}},
    {0x10b1d8, 7, {0x48, 0x89, 0x91, 0x80, 0x00, 0x00, 0x00}},
    {0x10b1fe, 7, {0x48, 0x89, 0x81, 0xa0, 0x00, 0x00, 0x00}},
    {0x10b21a, 7, {0x44, 0x88, 0x81, 0xc0, 0x00, 0x00, 0x00}},
    {0x50de3f, 7, {0x49, 0x89, 0x86, 0xc0, 0x06, 0x00, 0x00}},
    {0x50e0cf, 7, {0x48, 0x8b, 0xbf, 0x60, 0x01, 0x00, 0x00}},
    {0x10b1b2, 14, {0x48, 0xb8, 0x7b, 0x14, 0xae, 0x47, 0xe1, 0x7a, 0xa4, 0x3f, 0x48, 0x89, 0x41, 0x60}}, // hull margin at +0x60
};
// Separating-axis test: a cube (half h, axes = columns of B, centre t) against a box (half e) at the origin, axis aligned.
bool cube_hits_box(const double t[3], const double B[3][3], double h, const double e[3]) {
    double A[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) A[i][j] = std::fabs(B[i][j]) + 1e-9;
    for (int i = 0; i < 3; ++i)
        if (std::fabs(t[i]) > e[i] + h * (A[i][0] + A[i][1] + A[i][2])) return false;
    for (int j = 0; j < 3; ++j)
        if (std::fabs(t[0] * B[0][j] + t[1] * B[1][j] + t[2] * B[2][j]) > e[0] * A[0][j] + e[1] * A[1][j] + e[2] * A[2][j] + h) return false;
    for (int i = 0; i < 3; ++i) {
        const int i1 = (i + 1) % 3, i2 = (i + 2) % 3;
        for (int j = 0; j < 3; ++j) {
            const int j1 = (j + 1) % 3, j2 = (j + 2) % 3;
            const double ra = e[i1] * A[i2][j] + e[i2] * A[i1][j], rb = h * (A[i][j2] + A[i][j1]);
            if (std::fabs(t[i2] * B[i1][j] - t[i1] * B[i2][j]) > ra + rb) return false;
        }
    }
    return true;
}
// A body's frame: R[r][c] (rotation) and o (origin), world = R * local + o.
bool body_frame(uintptr_t user, double R[3][3], double o[3]) {
    const uintptr_t rb = rd(user + 0xb8);
    if (rb && rd(rb) == game_base() + g_addr.vt_bt_rigid && rd(rb + 0x1f8) == user) {
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) R[r][c] = rdv<double>(rb + 0x10 + r * 0x20 + c * 8);
            o[r] = rdv<double>(rb + 0x70 + r * 8);
        }
    } else {
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) R[r][c] = rdv<double>(user + 0x18 + (c * 4 + r) * 8);
            o[r] = rdv<double>(user + 0x18 + (12 + r) * 8);
        }
    }
    for (int r = 0; r < 3; ++r)
        if (!(o[r] == o[r]) || std::fabs(o[r]) > 1e8) return false;
    return true;
}
constexpr double kClashHalf = 0.5 * kVoxel - 0.01; // a part only touching another vehicle's face flush is no clash
// The first vehicle (other than those of the groups in skip) one of these cells (in the build frame m) is inside; 0
// none. hit (or null: stop at the first): set for every cell found inside.
// (No objects with destructors in here: it holds the __try. cells_clash below owns the buffers.)
uint32_t clash_walk(uintptr_t scene, const double m[16], size_t ncells, const std::array<double, 3>* wc,
                    std::array<double, 3>* lc, const uint32_t* skip, size_t nskip, uint8_t* hit) {
    const double rc = kClashHalf * 1.7320508; // a cell's bounding radius
    uint32_t found = 0;
    __try {
        const auto* ring = reinterpret_cast<const Ring*>(scene + kSceneEntries);
        for (uint32_t ei = 0; ei < ring->count; ++ei) {
            const uintptr_t e = ring_at(scene + kSceneEntries, ei);
            if (!e || rdv<uint32_t>(e + 0x10) != 5 || rdv<uint8_t>(e)) continue;
            const uintptr_t v = rd(e + 8);
            if (!v) continue;
            const uint32_t gid = rdv<uint32_t>(e + 0x40), vid = rdv<uint32_t>(e + 4);
            if (std::find(skip, skip + nskip, gid) != skip + nskip) continue;
            const uintptr_t rec = find_vehicle(scene, vid);
            if (rec && rdv<uint8_t>(rec)) continue; // on its way out (our old copies, once despawn_group marked them)
            const auto* bodies = reinterpret_cast<const Ring*>(v);
            for (uint32_t bi = 0; bi < bodies->count && bi < 4096; ++bi) {
                const uintptr_t body = ring_at(v, bi);
                const uintptr_t user = body ? rd(body + kBodyPhys) : 0;
                if (!user || rd(user) != game_base() + g_addr.vt_scene_compound) continue;
                const uintptr_t cs = rd(user + 0x160);
                if (!cs || rd(cs) != game_base() + g_addr.vt_bt_compound) continue;
                const int n = rdv<int>(cs + 0x24), cap = rdv<int>(cs + 0x28);
                const uintptr_t arr = rd(cs + 0x30);
                if (n <= 0 || n > cap || n > 1000000 || !arr) continue;
                double R[3][3], o[3];
                if (!body_frame(user, R, o)) continue;
                // The cells in the compound's frame (local = R^T (world - o)), and their box there.
                double llo[3] = {1e300, 1e300, 1e300}, lhi[3] = {-1e300, -1e300, -1e300};
                for (size_t i = 0; i < ncells; ++i) {
                    const double d[3] = {wc[i][0] - o[0], wc[i][1] - o[1], wc[i][2] - o[2]};
                    for (int k = 0; k < 3; ++k) {
                        lc[i][k] = R[0][k] * d[0] + R[1][k] * d[1] + R[2][k] * d[2];
                        llo[k] = std::min(llo[k], lc[i][k] - rc), lhi[k] = std::max(lhi[k], lc[i][k] + rc);
                    }
                }
                bool apart = false;
                for (int k = 0; k < 3; ++k) {
                    const double amin = rdv<double>(cs + 0x40 + k * 8), amax = rdv<double>(cs + 0x60 + k * 8);
                    if (!(amin <= amax) || lhi[k] < amin || llo[k] > amax) apart = true;
                }
                if (apart) continue;
                // The build's axes in the compound frame: R^T * (anchor axes).
                double Ab[3][3];
                for (int k = 0; k < 3; ++k)
                    for (int j = 0; j < 3; ++j) Ab[k][j] = R[0][k] * m[4 * j] + R[1][k] * m[4 * j + 1] + R[2][k] * m[4 * j + 2];
                for (int ci = 0; ci < n; ++ci) {
                    const uintptr_t ch = arr + uintptr_t(ci) * 0xa0;
                    const uintptr_t shape = rd(ch + 0x80);
                    const int type = rdv<int>(ch + 0x88);
                    if (!shape) continue;
                    double ctr[3] = {0, 0, 0}, ext[3];
                    const uintptr_t svt = rd(shape);
                    if (type == 0 && svt == game_base() + g_addr.vt_bt_box) {
                        const double mg = rdv<double>(shape + 0x60);
                        for (int k = 0; k < 3; ++k) ext[k] = rdv<double>(shape + 0x40 + k * 8) + mg;
                    } else if (type == 4 && (svt == game_base() + g_addr.vt_hull_game || svt == game_base() + g_addr.vt_hull_bt) && rdv<uint8_t>(shape + 0xc0)) {
                        // The cached box includes the hull's collision margin (0.04, ctor 0x10b160): take it off, so a
                        // part flush against the hull's face is no clash.
                        const double mg = rdv<double>(shape + 0x60);
                        for (int k = 0; k < 3; ++k) {
                            const double a = rdv<double>(shape + 0x80 + k * 8), b = rdv<double>(shape + 0xa0 + k * 8);
                            ctr[k] = 0.5 * (a + b), ext[k] = 0.5 * (b - a);
                            if (mg >= 0 && mg < 0.1) ext[k] = std::max(0.0, ext[k] - mg);
                        }
                    } else {
                        continue; // other shapes: not checked
                    }
                    bool bad = false;
                    for (int k = 0; k < 3; ++k) bad = bad || !(ext[k] >= 0 && ext[k] < 1e4);
                    if (bad) continue;
                    double Rc[3][3], oc[3];
                    for (int r = 0; r < 3; ++r) {
                        for (int c = 0; c < 3; ++c) Rc[r][c] = rdv<double>(ch + r * 0x20 + c * 8);
                        oc[r] = rdv<double>(ch + 0x60 + r * 8);
                    }
                    // The box's centre and reach in the compound frame, to skip it cheaply.
                    double bc[3], br[3];
                    for (int r = 0; r < 3; ++r) {
                        bc[r] = oc[r] + Rc[r][0] * ctr[0] + Rc[r][1] * ctr[1] + Rc[r][2] * ctr[2];
                        br[r] = std::fabs(Rc[r][0]) * ext[0] + std::fabs(Rc[r][1]) * ext[1] + std::fabs(Rc[r][2]) * ext[2];
                    }
                    if (bc[0] + br[0] < llo[0] || bc[0] - br[0] > lhi[0] || bc[1] + br[1] < llo[1] || bc[1] - br[1] > lhi[1] ||
                        bc[2] + br[2] < llo[2] || bc[2] - br[2] > lhi[2])
                        continue;
                    double B[3][3]; // build axes in the box frame: Rc^T * Ab
                    for (int i = 0; i < 3; ++i)
                        for (int j = 0; j < 3; ++j) B[i][j] = Rc[0][i] * Ab[0][j] + Rc[1][i] * Ab[1][j] + Rc[2][i] * Ab[2][j];
                    for (size_t i = 0; i < ncells; ++i) {
                        if (hit && hit[i]) continue;
                        const double* p = lc[i].data();
                        if (std::fabs(p[0] - bc[0]) > br[0] + rc || std::fabs(p[1] - bc[1]) > br[1] + rc || std::fabs(p[2] - bc[2]) > br[2] + rc)
                            continue;
                        const double d[3] = {p[0] - oc[0], p[1] - oc[1], p[2] - oc[2]};
                        double t[3];
                        for (int k = 0; k < 3; ++k) t[k] = Rc[0][k] * d[0] + Rc[1][k] * d[1] + Rc[2][k] * d[2] - ctr[k];
                        if (!cube_hits_box(t, B, kClashHalf, ext)) continue;
                        if (!found) found = vid;
                        if (!hit) return found;
                        hit[i] = 1;
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return found;
    }
    return found;
}
uint32_t cells_clash(uintptr_t scene, const double m[16], const std::vector<Vox>& cells, const std::vector<uint32_t>& skip,
                     std::vector<Vox>* clash) {
    if (!g_overlap_ok || cells.empty()) return 0;
    std::vector<uint32_t> not_these = skip; // and what is about to go
    leaving::add_groups(not_these);
    std::vector<std::array<double, 3>> wc(cells.size()), lc(cells.size());
    for (size_t i = 0; i < cells.size(); ++i) world_of_m(m, cells[i], wc[i].data());
    std::vector<uint8_t> hit(clash ? cells.size() : 0);
    const uint32_t vid = clash_walk(scene, m, cells.size(), wc.data(), lc.data(), not_these.data(), not_these.size(), clash ? hit.data() : nullptr);
    for (size_t i = 0; i < hit.size(); ++i)
        if (hit[i]) clash->push_back(cells[i]);
    return vid;
}
// The solid cells of a build (moving halves included where they are written): not the room a part only keeps
// clear (PartDef::aim 0, no collision there), for the clash test.
std::vector<Vox> solid_cells(const Model& md) {
    std::vector<Vox> out, rel;
    out.reserve(md.occ.size());
    for (const Comp& c : md.comps) {
        part_cells(c.def, c.R, c.t, rel);
        const int n = c.write_child ? c.def->nvox : c.def->nvox_parent;
        for (int k = 0; k < n; ++k)
            if (c.def->aim[k]) out.push_back({c.vp.x + rel[k].x, c.vp.y + rel[k].y, c.vp.z + rel[k].z});
    }
    return out;
}
std::vector<Vox> solid_cells(const Cand& c) {
    std::vector<Vox> out;
    for (int k = 0; k < c.n; ++k)
        if (c.def->aim[k]) out.push_back(c.cells[k]);
    return out;
}

// Remove a placed vehicle (the map's Cleanup only works for vehicles that name a workbench, and the game records no
// owner, so a fresh build has no other way out but "clean up all"). The same checks as editing it, then the
// workbench grab's despawn. Only whole groups; a build in progress is not removed this way.
// Forced: no checks but who asks and that it isn't a build in progress; the game's own clean-up of the whole group. Pays
// nothing, like that one.
bool may_force(uint16_t who, uint32_t gid, bool special); // coop.inc
constexpr uint32_t kCanForce = 1; // Reply::value of a refused scrap: this player may force it
bool special_group(uintptr_t scene, uint32_t gid) { // a mission's, or marked as not editable
    bool special = false;
    for_group_vehicles(scene, gid, [&](uintptr_t rec) {
        const uintptr_t e = find_entry(scene, rdv<uint32_t>(rec + kRecId));
        special = special || rdv<uint8_t>(rec + kRecMission) || !rdv<uint8_t>(e ? e + 0x47 : rec + money::kRecEditable);
    });
    return special;
}
Reply scrap_vehicle(const Host& h, uint16_t who, uint32_t vid);
Reply force_scrap(const Host& h, uint16_t who, uint32_t vid) {
    if (Reply r = scrap_vehicle(h, who, vid); r.ok) return r; // it can go the normal way by now, which pays for it
    const uintptr_t scene = h.app + kAppScene;
    const uintptr_t rec = find_vehicle(scene, vid);
    if (!rec) return fail("that vehicle is gone");
    const uint32_t gid = rdv<uint32_t>(rec + kRecGroup);
    if (session_of_group(gid)) return fail("that is a build in progress: Insert goes back into it, End releases it");
    if (leaving::is(gid)) return fail("%s", kReplacing);
    const std::vector<uint32_t> vids = removals::vids_of(scene, gid);
    if (std::find(vids.begin(), vids.end(), vid) == vids.end()) return fail("couldn't find all of that vehicle");
    const bool special = special_group(scene, gid);
    if (!may_force(who, gid, special)) return fail("only an admin%s can force that", special ? "" : " or its owner");
    const uintptr_t g = find_group(scene, gid);
    double at[3];
    memcpy(at, reinterpret_cast<const double*>(g + kGroupPos), sizeof at);
    const bool is_static = rdv<uint8_t>(g + kGroupStatic) != 0;
    const Load l = group_load(scene, gid);
    for (uint32_t v : vids) removals::remove(h.app, v);
    removals::g_watch.push_back({gid, GetTickCount64()});
    if (is_static) {
        load_dyn();
        if (find_dyn(at) >= 0) note_dynamic_copy(at, false);
    }
    swlog("scrap: group %u removed by force for builder %u (%zu vehicle(s)%s)", gid, who, vids.size(), l == Load::loading ? ", still loading" : "");
    return done(0, l == Load::loading ? "that vehicle goes as soon as it has finished loading" : "vehicle removed by force");
}
Reply scrap_vehicle(const Host& h, uint16_t who, uint32_t vid) {
    if (!g_pull_ok) return fail("can't remove vehicles with this game build");
    const uintptr_t scene = h.app + kAppScene;
    const uintptr_t e = find_entry(scene, vid);
    if (!e) return fail("that vehicle is gone");
    const uint32_t gid = rdv<uint32_t>(e + 0x40);
    if (session_of_group(gid)) return fail("that is a build in progress: Insert goes back into it, End releases it");
    if (leaving::is(gid)) return fail("%s", kReplacing);
    uint32_t vids[kMaxPullVids];
    int nvid = 0;
    bool is_static = false;
    const Gate gate = group_gates(h, gid, vids, nvid, is_static);
    if (gate != Gate::ok) {
        Reply r = fail("can't remove that vehicle: %s", gate_text(gate));
        if (gate != Gate::gone && may_force(who, gid, special_group(scene, gid))) r.value = kCanForce;
        return r;
    }
    double f[16];
    const bool framed = is_static && vehicle_frame(scene, vids[0], f); // a build's static copy left in the save?
    std::vector<uint32_t> all(vids, vids + nvid);
    money::Purse purse;
    money::read_purse(h.app, purse);
    Worth worth;
    std::vector<std::array<double, 3>> spots; // where its copies were
    bool left_open = false; // copies of a build: they pay once, for what the build holds
    if (framed) { // with the other copies of that build, if it has any
        std::vector<Member> fam(1);
        fam[0].gid = gid, fam[0].vids = all;
        fam[0].mark = design_mark(h, gid, &fam[0].xml);
        left_open = !fam[0].mark.set.empty();
        const Gate g = find_family(h, f, fam);
        if (g != Gate::ok) return fail("can't remove that build yet: %s", gate_text(g));
        all.clear();
        for (const Member& m : fam) all.insert(all.end(), m.vids.begin(), m.vids.end()), spots.push_back({m.at[12], m.at[13], m.at[14]});
        for (const Member& m : fam)
            if (purse.charge && left_open && m.use) {
                Session tmp;
                std::string err;
                if (!parse_design(m.xml, tmp, err)) {
                    Reply r = fail("can't remove that vehicle: couldn't work out what it is worth (%s)", err.c_str());
                    if (may_force(who, gid, special_group(scene, gid))) r.value = kCanForce;
                    return r;
                }
                worth.parts += money::cost_of(tmp.m.comps);
            }
    }
    if (purse.charge && !left_open && !money::live_value(scene, vids, nvid, worth.parts, worth.ammo))
        return fail("couldn't work out what that vehicle is worth (see build_mode.log)");
    Bench bench;
    const bool linked = purse.charge && !left_open && read_bench(scene, gid, bench);
    int64_t paid = 0;
    if (!(purse.charge ? return_vehicle(h, all, worth, linked ? &bench : nullptr, paid) : despawn_foreign(h, all.data(), int(all.size())))) return fail("removing that vehicle faulted part way (see build_mode.log)");
    if (framed) {
        load_dyn();
        for (const auto& p : spots)
            if (find_dyn(p.data()) >= 0) note_dynamic_copy(p.data(), false);
    }
    swlog("scrap: group %u removed (%d vehicle(s), %s)", gid, nvid, is_static ? "static" : "dynamic");
    return done(0, "vehicle removed%s", money::change_text(purse, paid).c_str());
}

// The host's answer to one request. Everything a builder could get wrong (or a client could fake) is checked here,
// against the host's own model.
// A build's anchor: a rotation (unit, perpendicular columns, not mirrored) plus a translation, as start_anchor makes.
bool anchor_ok(const double m[16]) {
    for (int k = 0; k < 16; ++k)
        if (!std::isfinite(m[k]) || std::fabs(m[k]) > 1e7) return false;
    if (m[3] != 0 || m[7] != 0 || m[11] != 0 || m[15] != 1) return false;
    auto dot = [m](int a, int b) { return m[a] * m[b] + m[a + 1] * m[b + 1] + m[a + 2] * m[b + 2]; };
    for (int a = 0; a <= 8; a += 4)
        if (std::fabs(dot(a, a) - 1) > 1e-3) return false;
    if (std::fabs(dot(0, 4)) > 1e-3 || std::fabs(dot(0, 8)) > 1e-3 || std::fabs(dot(4, 8)) > 1e-3) return false;
    const double det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);
    return det > 0;
}
constexpr size_t kMaxSessions = 64;
constexpr size_t kMaxBuildParts = 50000; // Build Mode adds nothing to a bigger build
// At the limit: the oldest build nobody works on any more stops being one. Its static copy stays in the world, and
// (unlike in end_session) so does its note_dynamic_copy entry, so Insert on it edits it again and End lets it fall.
// Lost: its undo lists and a workbench link, so builds without a link go first. False: there is none to give up.
bool park_abandoned(const Host& h) {
    if (!g_pull_ok) return false; // it couldn't be opened again
    bool asked = false;
    for (const bool linked : {false, true})
        for (size_t i = 0; i < g_sessions.size(); ++i) {
            Session& s = *g_sessions[i];
            if (!s.builders.empty() || s.bench.empty() == linked) continue;
            if (!s.big.gid && !s.swap.on() && !s.load_fails && s.strays.empty() && s.adds.empty()) { // cleaned up in the game: gone for good
                end_session(h, s.id, true);
                return true;
            }
            if (respawn_need(s) != Need::none || (!s.big.live && group_load(h.app + kAppScene, s.big.gid) != Load::away) || !s.adds.empty() || !s.strays.empty() || s.swap.on()) {
                // Its big copy isn't all of it yet: make it so, for the next try. One at a time.
                if (!asked && !s.swap.on() && s.load_fails < 3) {
                    asked = true;
                    s.no_split = true;
                    s.redo = s.dirty = s.flush_now = true;
                    s.retry_at = 0, s.spawn_fails = 0;
                }
                continue;
            }
            owners::note(s.big.gid, s.owner);
            swlog("session %u: nobody works on it and %zu builds are open: its copy (group %u) stays as a vehicle", s.id,
                  g_sessions.size(), s.big.gid);
            g_sessions.erase(g_sessions.begin() + ptrdiff_t(i));
            return true;
        }
    return false;
}
void refresh_catalog(uintptr_t app);
#include "move_host.inc"
#include "files_host.inc"
Reply host_request(const Host& h, uint16_t who, const Req& q) {
    // One build per player at a time (the player side keeps to it; the host makes sure), and a limit on open builds.
    if (q.op == Op::start || q.op == Op::pull || q.op == Op::join || q.op == Op::load) {
        for (const auto& o : g_sessions)
            if ((q.op != Op::join || o->id != q.session) && is_builder(*o, who))
                return fail("you still work on another build (session %u): Insert on it, then End releases it", o->id);
        if (q.op != Op::join && g_sessions.size() >= kMaxSessions && !park_abandoned(h)) return fail("this host has %zu builds open: release some first", g_sessions.size());
    }
    money::Purse purse;
    money::read_purse(h.app, purse);
    if (q.op != Op::spray && q.op != Op::eyedrop && q.op != Op::link && q.op != Op::move && q.op != Op::settings && q.op != Op::set && q.op != Op::join && q.op != Op::release && q.op != Op::flush && q.op != Op::save && !money::usable(h.app, purse))
        return fail("no building in this save: it uses money, and Build Mode can't handle it with this game build (see build_mode.log)");
    if (q.op == Op::pull || q.op == Op::load) refresh_catalog(h.app); // (its mod parts are looked up by name)
    if (q.op == Op::pull) return pull_vehicle(h, who, q.vid);
    if (q.op == Op::scrap) return q.force ? force_scrap(h, who, q.vid) : scrap_vehicle(h, who, q.vid);
    if (q.op == Op::load) return load_vehicle(h, who, q);
    if (q.op == Op::start) {
        if (!q.chip && !parts::valid(q.part)) return fail("unknown part");
        const parts::PartDef* def = q.chip ? chips::def(q.chip->info.w, q.chip->info.l) : &parts::at(q.part);
        if (!def) return fail("unknown part");
        if (!part_allowed(def)) return fail("%s %s", def->name, in_table(def) || chips::is_chip(def) ? "isn't unlocked yet" : "can't be placed here (not unlocked, or its mod is off)");
        const int cost = purse.charge ? money::part_cost(def) : 0;
        if (cost < 0) return fail("the game has no price for %s", def->name);
        if (cost > purse.money && purse.charge) return no_money(purse, cost);
        if (!valid_rotation(q.R) || q.t > 7 || !cell_sane(q.vp)) return fail("bad part placement");
        if (!anchor_ok(q.anchor)) return fail("bad build position");
        auto s = std::make_unique<Session>();
        s->id = g_next_session++;
        memcpy(s->m.anchor, q.anchor, sizeof s->m.anchor);
        Comp c{def, {}, q.t, q.vp};
        memcpy(c.R, q.R, sizeof c.R);
        c.id = s->next_id++, c.by = who;
        if (q.chip) fill_chip(c, *q.chip);
        if (def->child) c.child_body = s->next_body++;
        s->m.comps.push_back(c);
        s->steps[who].push_back({{c.id}, {}, {}});
        s->builders.push_back(who);
        s->owner = owner_id(who);
        rebuild_occ(s->m);
        if (const uint32_t v = cells_clash(h.app + kAppScene, s->m.anchor, solid_cells(s->m), {}, nullptr))
            return fail("that spot is inside another vehicle (%u)", v);
        if (!respawn(h, *s)) return fail("couldn't spawn the build (see build_mode.log)");
        const uint32_t id = s->id;
        g_sessions.push_back(std::move(s));
        money::charge(h.app, cost);
        return done(id, "build started with %s%s (LMB adds, RMB removes, Delete undoes, End releases)", def->name, money::change_text(purse, -cost).c_str());
    }
    Session* sp = find_session(q.session);
    if (!sp) return fail("that build is gone");
    Session& s = *sp;
    if (q.op == Op::join) {
        if (!is_builder(s, who)) s.builders.push_back(who);
        return done(s.id, "working on this build: %zu parts", s.m.comps.size());
    }
    if (!is_builder(s, who)) return fail("you aren't working on that build (Insert on it joins)");
    switch (q.op) {
    case Op::place: {
        if (!q.chip && !parts::valid(q.part)) return fail("unknown part");
        const parts::PartDef* def = q.chip ? chips::def(q.chip->info.w, q.chip->info.l) : &parts::at(q.part);
        if (!def) return fail("unknown part");
        if (!part_allowed(def)) return fail("%s %s", def->name, in_table(def) || chips::is_chip(def) ? "isn't unlocked yet" : "can't be placed here (not unlocked, or its mod is off)");
        if (!valid_rotation(q.R) || q.t > 7 || !cell_sane(q.vp)) return fail("bad part placement");
        const int owner = owner_of(s.m, q.cell);
        if (owner < 0) return fail("that part of the build is gone: aim again");
        if (q.aim_id && s.m.comps[size_t(owner)].id != q.aim_id) return fail("that part changed: aim again");
        if (q.axis < 0 || q.axis > 2 || (q.out != 1 && q.out != -1)) return fail("bad part placement");
        // The spot the builder's aim gives, worked out again here (the same rule as target()).
        Vox at = q.cell;
        vset(at, q.axis, vax(at, q.axis) + q.out);
        if (owner_of(s.m, at) >= 0) return fail("that face is covered: aim again");
        Cand c;
        make_cand(s.m, def, q.R, q.t, at, q.axis, q.out, c);
        if (c.vp.x != q.vp.x || c.vp.y != q.vp.y || c.vp.z != q.vp.z) return fail("that part isn't against the build: aim again");
        if (!c.free) return fail("%s", taken_by(s.m, c).c_str());
        c.body = body_of_cell(s.m.comps[size_t(owner)], vox_of(s.m, q.cell));
        c.mates = cand_mates(s.m, c);
        if (!c.mates && g_attach == Attach::strict)
            return fail("no faces connect there (a slope or an open side): aim at a flat face, or turn the part");
        if (q.sym.mode < 0 || q.sym.mode > 3 || std::abs(q.sym.c2) > 60000) return fail("bad mirror plane");
        if (q.drag && (!cell_sane(q.end) || !(geo::clamp_end(def, q.R, q.vp, q.end) == q.end))) return fail("that drag is too long");
        geo::Plan pl;
        std::vector<Vox> clash;
        uint32_t v = 0;
        plan_place(h.app + kAppScene, s.m, s.m.anchor, def, q.R, q.t, q.vp, q.drag ? q.end : q.vp, q.sym, c.body, all_groups(s), pl, clash, v);
        for (const geo::Placed& p : pl.put)
            if (!cells_in_space(p.p.def, q.R, p.p.t, p.p.vp)) return fail("too far from the build's first part (the game holds 64 m each way)");
        if (pl.put.empty()) return v ? fail("that spot is inside another vehicle (%u)", v) : fail("nothing fits there");
        if (s.m.comps.size() + pl.put.size() > kMaxBuildParts) return fail("this build is too big to add that (%zu parts)", s.m.comps.size());
        for (const geo::Placed& p : pl.put) // (an opposite pyramid may be locked when the held one isn't)
            if (!part_allowed(p.p.def)) return fail("%s isn't unlocked yet", p.p.def->name);
        if (q.chip) { // (every respawn writes and sends all of them)
            if (chip_bytes(s.m.comps) + q.chip->text.size() * pl.put.size() > kMaxBuildChips) return fail("this build has too much in its microcontrollers to add that one");
        }
        int64_t cost = 0;
        for (const geo::Placed& p : pl.put)
            if (purse.charge) {
                const int one = money::part_cost(p.p.def);
                if (one < 0) return fail("the game has no price for %s", p.p.def->name);
                cost += one;
            }
        if (purse.charge && cost > purse.money) return no_money(purse, cost);
        Step st;
        size_t loose = 0, twins = 0;
        for (const geo::Placed& p : pl.put) {
            Comp nc{p.p.def, {}, p.p.t, p.p.vp, true};
            memcpy(nc.R, q.R, sizeof q.R);
            nc.id = s.next_id++, nc.body = p.body, nc.by = who;
            if (nc.def->child) nc.child_body = s.next_body++;
            if (q.chip) fill_chip(nc, *q.chip);
            note_placed(s, nc);
            s.m.comps.push_back(nc);
            if (nc.def->child && nc.write_child && nc.child_body && s.dead.erase(nc.child_body)) // the same moving part put back (note_placed): what sat on it is on it again
                for (Comp& on : s.m.comps) {
                    if (!on.home) continue;
                    const uint32_t to = s.live(on.home);
                    if (to == on.home) on.home = 0;
                    if (to != on.body) on.body = to, on.pending = true;
                }
            st.added.push_back(nc.id);
            loose += !p.mates, twins += p.twin;
        }
        push_step(s, who, std::move(st));
        rebuild_occ(s.m);
        money::charge(h.app, cost);
        const std::string spent = money::change_text(purse, -cost);
        mark_dirty(h, s);
        const size_t n = pl.put.size(), left = pl.left.size() + pl.left_twins.size();
        if (n > 1 || left) {
            char more[96] = "";
            if (left && !q.drag) snprintf(more, sizeof more, "; no room for the mirrored one");
            else if (left) snprintf(more, sizeof more, "; %zu didn't fit", left);
            return done(s.id, "%zu parts (+%zu%s%s)%s", s.m.comps.size(), n, twins ? ", mirrored" : "", more, spent.c_str());
        }
        if (loose && g_attach == Attach::warn) return done(s.id, "%zu parts (that one's faces don't connect: it only touches)%s", s.m.comps.size(), spent.c_str());
        return done(s.id, "%zu parts%s", s.m.comps.size(), spent.c_str());
    }
    case Op::remove: {
        const int owner = owner_of(s.m, q.cell);
        if (owner < 0) return fail("look at a part of the build to remove it");
        if (q.aim_id && s.m.comps[size_t(owner)].id != q.aim_id) return fail("that part changed: aim again");
        if (q.sym.mode < 0 || q.sym.mode > 3 || std::abs(q.sym.c2) > 60000) return fail("bad mirror plane");
        const Vox end = q.drag ? q.end : q.cell;
        if (!cell_sane(q.cell) || !cell_sane(end)) return fail("bad drag");
        int wide = 0;
        for (int k = 0; k < 3; ++k) {
            const int d = std::abs(vax(end, k) - vax(q.cell, k));
            if (d > geo::kMaxDrag) return fail("that drag is too long");
            wide += d > 0;
        }
        if (wide > 2) return fail("bad drag"); // a rectangle, never a box
        const std::vector<size_t> which = victims(s.m, q.cell, end, q.sym);
        if (which.size() >= s.m.comps.size()) {
            if (q.drag) return fail("that would remove the whole build: End releases it, or take the last parts out one by one");
            const int64_t back = purse.charge ? money::cost_of(s.m.comps) : 0;
            end_session(h, s.id, true);
            money::charge(h.app, -back);
            return done(0, "build removed%s", money::change_text(purse, back).c_str());
        }
        Step st;
        remove_comps(s, which, st);
        const int64_t back = purse.charge ? money::cost_of(st.removed) : 0;
        money::charge(h.app, -back);
        push_step(s, who, std::move(st));
        mark_dirty(h, s);
        const std::string got = money::change_text(purse, back);
        if (which.size() > 1) return done(s.id, "%zu parts (-%zu)%s", s.m.comps.size(), which.size(), got.c_str());
        return done(s.id, "%zu parts%s", s.m.comps.size(), got.c_str());
    }
    case Op::undo: case Op::redo: {
        const bool redo = q.op == Op::redo;
        auto &mine = redo ? s.undone[who] : s.steps[who], &other = redo ? s.steps[who] : s.undone[who];
        while (!mine.empty()) {
            Step st = std::move(mine.back());
            mine.pop_back();
            if (st.moved[0] || st.moved[1] || st.moved[2]) {
                Step back;
                bool any = false;
                for (int k = 0; k < 3; ++k) { // others may have moved it on since: as far back as it may go
                    back.moved[k] = std::clamp(s.moved[k] - st.moved[k], -gizmo::kMoveMax, gizmo::kMoveMax) - s.moved[k];
                    any = any || back.moved[k];
                }
                if (!any) return done(s.id, "%s: the build was moved on since, it stays where it is", redo ? "redo" : "undo");
                if (const std::string why = move_build(h, s, back.moved); !why.empty()) {
                    mine.push_back(std::move(st));
                    return fail("can't move the build %s: %s", redo ? "again" : "back", why.c_str());
                }
                add_step(other, std::move(back));
                return done(s.id, "%s: the build moves %s", redo ? "redo" : "undo", redo ? "again" : "back");
            }
            bool all = false;
            const size_t before = s.m.comps.size();
            const int64_t had = purse.charge ? money::cost_of(s.m.comps) : 0;
            // What a redo places again is checked like a click: the size limit, and other vehicles there by now. (Undoing a
            // removal isn't: the part was there before, and a pulled vehicle may touch others or be over the limit.)
            if (redo && !st.removed.empty()) {
                Model again;
                for (const Comp& c : st.removed)
                    if (fits_back(s, c)) again.comps.push_back(c);
                const size_t n = again.comps.size();
                const uint32_t v = n ? cells_clash(h.app + kAppScene, s.m.anchor, solid_cells(again), all_groups(s), nullptr) : 0;
                const bool big = n && s.m.comps.size() + n > kMaxBuildParts;
                if (v || big) {
                    mine.push_back(std::move(st));
                    return v ? fail("that spot is inside another vehicle (%u)", v)
                             : fail("this build is too big to add that (%zu parts)", s.m.comps.size());
                }
            }
            size_t chip_in = 0;
            for (const Comp& c : st.removed)
                if (chips::is_chip(c.def) && c.raw && fits_back(s, c)) chip_in += c.raw->size();
            if (chip_in && chip_bytes(s.m.comps) + chip_in > s.chip_room) {
                mine.push_back(std::move(st));
                return fail("this build has too much in its microcontrollers to bring that back");
            }
            // Taking a removal back costs the price of the parts that still fit. (A step either placed parts or took some out.)
            int64_t need = 0;
            if (purse.charge)
                for (const Comp& c : st.removed) need += fits_back(s, c) ? money::comp_cost(c) : 0;
            if (need > 0 && need > purse.money) {
                mine.push_back(std::move(st));
                return no_money(purse, need);
            }
            Step back;
            if (!undo_step(s, who, st, redo, back, all)) {
                if (back.reset_since) return done(s.id, "%s: that setting was changed again since", redo ? "redo" : "undo");
                if (back.buried) return done(s.id, "undo: that paint was painted over"); // (never on to the step before it: that may take parts out)
                if (back.rewired) return done(s.id, "%s: that connection was changed again since", redo ? "redo" : "undo");
                continue;
            }
            if (all && redo) {
                mine.push_back(std::move(st));
                return fail("doing that again would remove the whole build");
            }
            if (all) {
                end_session(h, s.id, true);
                money::charge(h.app, -had);
                return done(0, "build removed%s", money::change_text(purse, had).c_str());
            }
            std::unordered_set<uint32_t> painted;
            for (const Step::Coat& p : back.painted) painted.insert(p.id);
            const size_t coats = painted.size();
            const size_t wires = back.wired.size(), unwired = back.unwired.size();
            const std::vector<uint32_t> on = live_ids(s);
            const bool shown = std::any_of(back.wired.begin(), back.wired.end(), [&](const Link& l) { return std::binary_search(on.begin(), on.end(), l.id); });
            const bool swap = unwired && std::any_of(st.wired.begin(), st.wired.end(), [&](const Link& l) { return l.id == back.unwired.front().id; });
            const size_t sets = back.set.size();
            const std::string set_name = sets ? props::kDefs[back.set.front().key].label : "";
            const bool soft = (coats || wires || unwired || sets) && back.added.empty() && back.removed.empty();
            add_step(other, std::move(back));
            if (soft) {
                mark_dirty(h, s, true);
                if (wires && !shown) return done(s.id, "%s: %sthe wire returns with its part", redo ? "redo" : "undo", swap ? "wire removed, " : "");
                if (wires && swap) return done(s.id, "%s: the wire that was there is back", redo ? "redo" : "undo");
                if (sets) return done(s.id, "%s: %s", redo ? "redo" : "undo", set_name.c_str());
                if (wires || unwired) return done(s.id, "%s: wire %s", redo ? "redo" : "undo", wires ? "back" : "removed");
                return done(s.id, "%s: paint on %zu part%s", redo ? "redo" : "undo", coats, coats == 1 ? "" : "s");
            }
            const int64_t cost = purse.charge ? money::cost_of(s.m.comps) - had : 0;
            money::charge(h.app, cost);
            mark_dirty(h, s);
            const size_t now = s.m.comps.size();
            return done(s.id, "%zu parts (%s: %s%zu)%s", now, redo ? "redo" : "undo", now < before ? "-" : "+", now < before ? before - now : now - before,
                        money::change_text(purse, -cost).c_str());
        }
        return fail(redo ? "nothing to redo" : "nothing of yours is left to undo");
    }
    case Op::release: {
        if (!s.release_static && !q.force) { // a dynamic build inside another vehicle would clip into it
            std::vector<Vox> clash;
            const std::vector<Vox> cells = solid_cells(s.m);
            const uint32_t v = cells_clash(h.app + kAppScene, s.m.anchor, cells, all_groups(s), &clash);
            if (!v) clash = builds_clash(s, s.m.anchor, cells);
            if (v || !clash.empty()) {
                s.clash.assign(clash.begin(), clash.begin() + ptrdiff_t(std::min<size_t>(clash.size(), 64))), s.clash_until = GetTickCount64() + 8000;
                swlog("release refused: %zu cell(s) inside vehicle %u", clash.size(), v);
                Reply rr = fail("%zu cell%s of the build %s inside another vehicle (outlined red): it would clip into it and both "
                            "would break. Remove those parts, or press End again within 3 s to release anyway",
                            clash.size(), clash.size() == 1 ? "" : "s", clash.size() == 1 ? "is" : "are");
                rr.clash = std::move(clash), rr.clash_ms = 8000;
                return rr;
            }
        }
        // The released vehicle must not touch the static copies: they let it through until everyone has it, or go in this same
        // tick (leaving.inc). A dynamic one drops
        // from 2 cm up, so a part resting exactly on the ground doesn't start inside it.
        const uint32_t gid = spawn_xml(h, s, Kind::release, s.next_copy, make_xml(s, Kind::release, s.release_static, s.next_copy, nullptr),
                                       s.m.comps.size(), s.release_static ? 0 : 0.02);
        if (!gid) return fail("couldn't release the build (see build_mode.log)");
        finish_release(h.app + kAppScene, gid, s);
        owners::note(gid, s.owner);
        const size_t n = s.m.comps.size();
        const bool st = s.release_static;
        if (leaving::release(h, s, gid)) {
            leaving::keep(take_session(s.id), gid);
        } else {
            despawn_copies(h.app + kAppScene, s);
            end_session(h, s.id, false);
        }
        return done(0, st ? "released: %zu parts are a static vehicle again" : "released: %zu parts are a vehicle now", n);
    }
    case Op::spray: {
        if (q.rgb > 0xffffff) return fail("bad colour");
        std::unordered_map<uint32_t, std::vector<wire::Face>> by;
        for (const wire::Face& f : q.faces) by[f.part].push_back(f);
        std::vector<Step>& mine = s.steps[who];
        const bool more = q.stroke && !mine.empty() && mine.back().stroke == q.stroke;
        Step fresh;
        fresh.stroke = q.stroke;
        Step& st = more ? mine.back() : fresh;
        const char* why = nullptr;
        bool any = false;
        for (Comp& c : s.m.comps)
            if (const auto k = by.find(c.id); k != by.end()) any = paint_part(s, c, k->second, q.rgb, st, why) || any;
        if (!any) return why ? fail("%s", why) : Reply{true, s.id}; // (it has that colour already, or the part is gone)
        if (more) s.undone.erase(who);
        else push_step(s, who, std::move(fresh));
        mark_dirty(h, s, true);
        return Reply{true, s.id};
    }
    case Op::eyedrop: {
        const int owner = owner_of(s.m, q.cell);
        paint::Look look;
        const uint16_t what = uint16_t(q.part), k = uint16_t(what & ~wire::kHalf);
        if (owner < 0 || !look_of(s.m.comps[size_t(owner)], (what & wire::kHalf) != 0, look)) return fail("no colour to take there");
        Reply r{true, s.id};
        r.value = k < look.sc.size() ? look.sc[k] : paint::bc_of(look);
        return r;
    }
    case Op::link: {
        const int type = q.part;
        const Comp *a = nullptr, *b = nullptr;
        for (const Comp& c : s.m.comps) {
            if (c.id == q.aim_id) a = &c;
            if (c.id == q.vid) b = &c;
        }
        if (!a || !b || !q.aim_id || !q.vid) return fail("that part changed: aim again");
        if (!wire_type(type)) return fail("Build Mode can't wire that kind of node");
        struct End { bool out = false, in = false; const char* name[2] = {"", ""}; bool other = false; };
        auto ends = [&](const Comp& c, const Vox& v) {
            End e;
            for_nodes(c, [&](const Vox& at, int t, bool out, const char* label) {
                if (!(at == v)) return;
                if (t == type) (out ? e.out : e.in) = true, e.name[!out] = label;
                else e.other = true;
            });
            return e;
        };
        const End ea = ends(*a, q.cell), eb = ends(*b, q.end);
        if ((!ea.out && !ea.in) || (!eb.out && !eb.in)) return fail(ea.other || eb.other ? "those two don't fit: they need the same type" : "that part changed: aim again");
        Vox from = q.cell, to = q.end;
        const char *na = ea.name[ea.out ? 0 : 1], *nb = eb.name[eb.in ? 1 : 0];
        const int ra = type == 8 ? rope_kind(*a, from) : -1, rb = type == 8 ? rope_kind(*b, to) : -1;
        const bool one = type == 8 && !ropes::many(ra, rb);
        if (type == 8 && !q.force) {
            if (a == b) return fail("a rope goes from one part to another");
            if (!ropes::fits(ra, rb)) return fail("those two don't fit: %s and %s", ropes::name(ra), ropes::name(rb));
        }
        if (no_direction(type)) {
            if (from == to) return fail("that is the same node");
        } else if (!(ea.out && eb.in)) {
            if (!(ea.in && eb.out)) return fail("connect an output to an input");
            std::swap(from, to), std::swap(a, b);
            na = eb.name[0], nb = ea.name[1];
        }
        Step st;
        const std::vector<uint32_t> live = live_links(s);
        const bool there = std::any_of(live.begin(), live.end(), [&](uint32_t i) { return same_ends(s.links[i], uint8_t(type), from, to); });
        auto take = [&](auto which) {
            for (size_t i = 0; i < s.links.size();) {
                if (!which(s.links[i])) { ++i; continue; }
                st.unwired.push_back(std::move(s.links[i])), s.links.erase(s.links.begin() + ptrdiff_t(i));
            }
        };
        bool swapped = false;
        if (q.force) {
            if (!there) return fail("that wire is gone already");
            take([&](const Link& l) { return same_ends(l, uint8_t(type), from, to); });
        } else {
            if (there) return fail("those two are wired already");
            const auto rival = [&](const Link& l) { return same_input(l, uint8_t(type), to) || (one && same_rope_node(l, from, to)); };
            swapped = std::any_of(live.begin(), live.end(), [&](uint32_t i) { return rival(s.links[i]); });
            if (live.size() >= kMaxWires) return fail("this build has too many wires");
            take([&](const Link& l) { return same_ends(l, uint8_t(type), from, to) || rival(l); }); // an input has one wire
            Link l;
            l.a = from, l.b = to, l.type = uint8_t(type), l.pa = a->id, l.pb = b->id, l.id = s.next_link++, l.one = one;
            st.wired.push_back(l);
            s.links.push_back(std::move(l));
        }
        ++s.link_ver;
        push_step(s, who, std::move(st));
        prune_links(s);
        mark_dirty(h, s, true);
        if (type == 8) return done(s.id, q.force ? "taken off: %s to %s" : swapped ? "joined: %s to %s (instead of what was on it)" : "joined: %s to %s", wire_part_name(*a).c_str(), wire_part_name(*b).c_str());
        return done(s.id, q.force ? "wire removed: %s to %s" : swapped ? "wired: %s to %s (instead of the wire it had)" : "wired: %s to %s", na[0] ? na : "node", nb[0] ? nb : "node");
    }
    case Op::move: {
        const int d[3] = {q.cell.x, q.cell.y, q.cell.z};
        if ((d[0] != 0) + (d[1] != 0) + (d[2] != 0) != 1) return fail("a build moves one way at a time");
        if (const std::string why = move_build(h, s, d); !why.empty()) return fail("can't move it there: %s", why.c_str());
        Step st;
        memcpy(st.moved, d, sizeof st.moved);
        push_step(s, who, std::move(st));
        const int n = d[0] + d[1] + d[2];
        return done(s.id, "moved the build %s%d block%s", d[1] > 0 ? "up " : d[1] < 0 ? "down " : "", std::abs(n), std::abs(n) == 1 ? "" : "s");
    }
    case Op::settings: return props_read(s, q);
    case Op::save: {
        if (const char* no = save_refused(s, who)) return fail("%s", no);
        Reply r{true, s.id};
        std::string why;
        r.file = saved_xml(s, why);
        if (r.file.empty() || !add_mod_files(h, s, r.file, why)) return fail("not saved: %s", why.c_str());
        return r;
    }
    case Op::set: {
        Step st;
        std::string why, name;
        if (q.part < 0 || q.part >= int(props::kDefCount)) return fail("unknown setting");
        if (!prop_change(s, q.aim_id, uint16_t(q.part), q.text, st, why, name)) return fail("%s", why.c_str());
        if (st.set.empty()) return Reply{true, s.id};
        push_step(s, who, std::move(st));
        mark_dirty(h, s, true);
        return done(s.id, "%s set", name.c_str());
    }
    case Op::flush: // respawn now (the builder left build mode and may walk on it next), within the co-op floor
        if (s.dirty) s.flush_now = true;
        return Reply{true, s.id};
    default: return fail("unknown request");
    }
}

void apply_host_locks(const std::vector<uint8_t>& unlocked); // a remote player's parts panel follows the host's career
void build_ended_by_other(); // this player's build ended, and not by their own request
void mods_from_host(std::unordered_map<std::string, int> list); // mods.inc
#include "coop.inc"

// ---- the player side (this machine's player): reads replicas, sends requests (coop.inc carries both) ----
using coop::Replica;
using coop::g_my_session;
const Replica* my_session() { return coop::my_rep(); }
bool is_host_role() { return coop::g_cl.host_role; }
// Sends a request; its answer comes later (coop::finish_pending). false: not sent (one is still on its way, or the host
// hasn't welcomed this player yet).
bool send(const Req& q, uint32_t aim_id = 0) {
    if (coop::busy()) return false;
    return coop::send_req(q, aim_id);
}
int part_index(const parts::PartDef* d) { return parts::index_of(d); }
bool part_of(const parts::PartDef* def, Req& q); // chips_hand.inc

void player_start(const Host& h, const View& view) {
    const parts::PartDef* def = cur_def();
    if (!def) { say("the part on this key isn't in this world"); return; }
    if (!part_allowed(def)) { say("%s %s", def->name, in_table(def) ? "isn't unlocked yet" : "can't be placed here"); return; }
    Cand c;
    first_cand(def, g_rot, g_flip, c);
    Req q{Op::start};
    if (!start_anchor(h.app, view, c, q.anchor)) { say("no room for that part there: step back or aim elsewhere"); return; }
    if (!part_of(def, q)) return;
    q.vp = c.vp, q.t = c.t;
    memcpy(q.R, c.R, sizeof q.R);
    if (send(q)) {
        const uintptr_t ch = rd(rd(rd(h.app + kAppLocalPlayer) + 0x90));
        swlog("first part at y %.2f, eye y %.2f, character y %.2f, ground %s %.2f", q.anchor[13], view.eye[1],
              ch ? rdv<double>(ch + kCharPos + 8) : 0.0,
              !g_last_ground.ray ? "(no ray, plane)" : g_last_ground.hit ? "(ray hit)" : "(ray: none below)", g_last_ground.y);
    }
}
// The mirror plane, per build: which (0 off, 1-3 across x, y, z), and where along each axis, in half cells. It starts at
// the build's cell 0, like the workbench's.
struct { uint32_t epoch = 0, session = 0; int mode = 0; int c2[3] = {0, 0, 0}; } g_mirror; // epoch: session ids start over in every world
geo::Sym cur_sym(const Replica* s) {
    if (!s || g_mirror.session != s->id || g_mirror.epoch != coop::g_cl.epoch) g_mirror = {coop::g_cl.epoch, s ? s->id : 0}, g_hud_mirror.store(0);
    geo::Sym y;
    y.mode = g_mirror.mode;
    if (y.mode) y.c2 = g_mirror.c2[y.mode - 1];
    return y;
}
void place_at(const Replica& s, const Cand& c, const parts::PartDef* def, const Vox* end, const geo::Sym& sym) {
    const int owner = owner_of(s.m, c.from);
    Req q{Op::place};
    if (!part_of(def, q)) return;
    q.session = s.id, q.vp = c.vp, q.t = c.t, q.cell = c.from, q.axis = c.axis, q.out = c.out;
    memcpy(q.R, c.R, sizeof q.R);
    q.sym = sym;
    if (end && !(*end == c.vp)) q.drag = true, q.end = *end;
    send(q, owner >= 0 ? s.m.comps[size_t(owner)].id : 0);
}
void remove_at(const Replica& s, const Vox& from, const Vox* end, const geo::Sym& sym) {
    Req q{Op::remove};
    q.session = s.id, q.cell = from, q.sym = sym;
    if (end && !(*end == from)) q.drag = true, q.end = *end;
    const int owner = owner_of(s.m, from);
    send(q, owner >= 0 ? s.m.comps[size_t(owner)].id : 0);
}
// The spot a click would place at; false (with the reason on screen) when it can't.
bool place_spot(const Replica& s, const View& view, Cand& c) {
    if (!cur_def()) { say("the part on this key isn't in this world"); return false; }
    if (!target(s.m, view, c)) { say("look at a part of your build to add to it"); return false; }
    if (!part_allowed(c.def)) { say("%s %s", c.def->name, in_table(c.def) ? "isn't unlocked yet" : "can't be placed here"); return false; }
    if (!c.free) { say("%s", taken_by(s.m, c).c_str()); return false; }
    if (!c.mates && g_attach == Attach::strict) {
        say("no faces connect there (a slope or an open side): aim at a flat face, or turn the part");
        return false;
    }
    return true;
}
void player_place(const Replica& s, const View& view) {
    Cand c;
    if (place_spot(s, view, c)) place_at(s, c, c.def, nullptr, cur_sym(&s));
}

// ---- a mouse button held on the build: drag placing (left) and drag removing (right), as in the workbench ----
// Pressed on a part of the build; the end follows the aim until the button is let go, which sends one request. A short
// click is the plain single part. Esc, the other button or losing the aim (a menu, sitting down) drops it.
struct Hold {
    int btn = -1;        // the mouse button: 0 left, 1 right, -1 none
    bool erase = false;  // removing (the right button, or the left one with the eraser on)
    uint32_t session = 0;
    ULONGLONG at = 0, up = 0; // when the button went down and was let go (0: still held)
    Cand c;              // placing: the first piece (its anchor is where the drag starts)
    Vox from{0, 0, 0};   // the cell pressed on
    Vox end{0, 0, 0};    // placing: anchor of the end; removing: the cell aimed at
    geo::Sym sym;        // the mirror when it was let go
    Vox start() const { return erase ? from : c.vp; }
    bool dragging() const { return btn >= 0 && (up ? up : GetTickCount64()) - at >= 150 && !(end == start()); }
} g_hold;
void drop_hold() { g_hold = Hold{}; g_hud_size.store(0); }
void hold_follow(const Replica& s, const View& view) {
    Hold& q = g_hold;
    Pick p;
    const bool hit = pick(s.m, view.eye, view.dir, p);
    if (hit) {
        int d[3] = {p.cell.x - q.from.x, p.cell.y - q.from.y, p.cell.z - q.from.z};
        if (!d[0] && !d[1] && !d[2]) { q.end = q.start(); return; }
        if (q.erase) {
            geo::flat(d);
            for (int k = 0; k < 3; ++k) d[k] = std::clamp(d[k], -geo::kMaxDrag, geo::kMaxDrag);
            q.end = {q.from.x + d[0], q.from.y + d[1], q.from.z + d[2]};
            return;
        }
        // from the empty cell beside the pressed face to the one beside the face aimed at now
        const int flat_axis = geo::flat(d);
        Vox e = q.c.vp;
        for (int k = 0; k < 3; ++k) {
            const int a = vax(q.from, k) + (k == q.c.axis ? q.c.out : 0), b = vax(p.cell, k) + (k == p.axis ? p.out : 0);
            if (k != flat_axis) vset(e, k, vax(q.c.vp, k) + b - a);
        }
        q.end = geo::clamp_end(q.c.def, q.c.R, q.c.vp, e);
        return;
    }
    if (q.erase) return; // removing: only over the build
    // the plane through the first piece
    const double* a = s.m.anchor;
    double o[3], v[3];
    for (int k = 0; k < 3; ++k) {
        o[k] = 0, v[k] = 0;
        for (int i = 0; i < 3; ++i) o[k] += (view.eye[i] - a[12 + i]) * a[4 * k + i] / kVoxel, v[k] += view.dir[i] * a[4 * k + i];
    }
    const int n = geo::free_plane(v, (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
    if (std::fabs(v[n]) < 1e-3) return;
    const double t = (vax(q.c.vp, n) - o[n]) / v[n]; // in cells
    if (!(t > 0) || t > (g_reach + 16) / kVoxel) return;
    Vox e = q.c.vp;
    for (int k = 0; k < 3; ++k)
        if (k != n) vset(e, k, int(std::floor(o[k] + t * v[k] + 0.5)));
    q.end = geo::clamp_end(q.c.def, q.c.R, q.c.vp, e);
}
void hold_press(const Replica& s, const View& view, int btn) {
    drop_hold();
    const bool erase = btn == 1 || g_eraser;
    if (!erase) {
        Cand c;
        if (!place_spot(s, view, c)) return;
        if (!parts::ex(c.def).drag) { place_at(s, c, c.def, nullptr, cur_sym(&s)); return; } // doesn't drag: placed on the press
        g_hold.c = c, g_hold.from = c.from, g_hold.end = c.vp;
    } else {
        Pick p;
        if (!pick(s.m, view.eye, view.dir, p)) { say("look at a part of your build to remove it"); return; }
        g_hold.from = g_hold.end = p.cell;
    }
    g_hold.btn = btn, g_hold.erase = erase, g_hold.session = s.id, g_hold.at = GetTickCount64();
}
void hold_release(const Replica& s) {
    const Hold q = g_hold;
    const Vox* end = q.dragging() ? &q.end : nullptr;
    drop_hold();
    if (q.btn < 0) return;
    if (!q.erase) place_at(s, q.c, q.c.def, end, q.sym);
    else remove_at(s, q.from, end, q.sym);
}
// Middle click: the part looked at comes in hand (on its hotbar slot, if it has one).
bool g_pick_rotation = false; // setting pick_rotation: turned and mirrored as it is there
void pick_part(const View& view) {
    const Replica* s = my_session();
    Pick p;
    if (!s || !pick(s->m, view.eye, view.dir, p)) { say("look at a part of your build to take another one in hand"); return; }
    const Comp& c = s->m.comps[size_t(p.comp)];
    if (chips::is_chip(c.def)) { say("microcontrollers can't be copied off a build: yours are in the parts panel"); return; }
    if (!known(c.def)) { say("Build Mode doesn't know that part, so it can't place another one"); return; }
    if (!part_allowed(c.def)) { say("%s %s", c.def->name, in_table(c.def) ? "isn't unlocked yet" : "can't be placed here"); return; }
    int slot = g_hotbar[g_slot - 1] == c.def ? g_slot : 0;
    for (int i = 1; i <= kSlots && !slot; ++i)
        if (g_hotbar[i - 1] == c.def) slot = i;
    if (slot) select_slot(slot);
    else g_held = parts::index_of(c.def), g_held_chip = nullptr, g_hud_held.store(g_held), g_eraser = false;
    memcpy(g_rot, g_pick_rotation ? c.R : kIdentity, sizeof g_rot);
    g_flip = g_pick_rotation ? c.t : 0;
}
// Insert outside build mode. Looking at a vehicle within reach: a build (yours: back into build mode; another
// player's: join it) or a placed vehicle (Insert again within 3 s pulls it in as a build: it comes back as built).
// Looking at anything else: build mode on.
struct { uint32_t vid = 0; ULONGLONG at = 0; } g_pull_ask; // the vehicle a first Insert asked about, and when
constexpr ULONGLONG kPullConfirmMinMs = 400, kPullConfirmMaxMs = 3000; // a double tap is not a confirmation
// The host's own player runs the full checks before asking; a remote player can't (the vehicle records are the
// host's), so it asks about any vehicle and the host's answer says why one can't be edited.
Gate local_gates(const Host& h, uint32_t gid, int& nvid, bool& is_static) {
    if (is_host_role()) {
        uint32_t vids[kMaxPullVids];
        return group_gates(h, gid, vids, nvid, is_static);
    }
    nvid = 1, is_static = false;
    return gid ? Gate::ok : Gate::gone;
}
bool insert_outside(const Host& h, const View& view) { // true: build mode should go on now
    const uint32_t vid = aim_vehicle(h.app, view, true);
    const ULONGLONG now = GetTickCount64();
    const bool asked = vid && g_pull_ask.vid == vid && now - g_pull_ask.at <= kPullConfirmMaxMs;
    if (!asked || now - g_pull_ask.at >= kPullConfirmMinMs) g_pull_ask.vid = 0; // any other Insert drops the question
    if (!vid) return true;
    const uintptr_t scene = h.app + kAppScene;
    const uintptr_t e = find_entry(scene, vid);
    const uint32_t gid = e ? rdv<uint32_t>(e + 0x40) : 0;
    const Replica* mine = my_session();
    if (const uint32_t sid = coop::session_of_gid(gid)) {
        const bool yours = mine && mine->id == sid;
        swlog("insert: vehicle %u is build session %u%s", vid, sid, yours ? " (yours)" : mine ? " (you have your own)" : "");
        if (yours && !coop::is_mine(*mine)) { // your build, but the host dropped you from it (away too long): join again
            Req q{Op::join};
            q.session = sid;
            send(q); // build mode goes on with the answer
            return false;
        }
        if (yours || mine || g_my_session) return true; // your own build (or you have one: back to it)
        Req q{Op::join};
        q.session = sid;
        send(q); // build mode goes on with the answer
        return false;
    }
    if (mine || g_my_session) { // back into your build (End releases it before another vehicle can be edited)
        swlog("insert: vehicle %u, but session %u is still open: back into it", vid, g_my_session);
        say("back to your build (End releases it; then Insert on a vehicle edits it)");
        return true;
    }
    // Only vehicles that can be edited ask; any other goes straight into build mode, as before.
    int nvid = 0;
    bool is_static = false;
    const Gate gate = local_gates(h, gid, nvid, is_static);
    swlog("insert: vehicle %u, group %u (%d vehicle(s), %s): %s", vid, gid, nvid, is_static ? "static" : "dynamic", gate_text(gate));
    if (gate != Gate::ok) { // build mode on, with the reason (as a new build: look away from the vehicle)
        say("can't edit that vehicle: %s. Build mode on (a new build).", gate_text(gate));
        return true;
    }
    if (asked && now - g_pull_ask.at < kPullConfirmMinMs) return false; // the second tap of a double tap: still asking
    if (!asked) {
        g_pull_ask.vid = vid, g_pull_ask.at = now;
        say("Insert again to edit this vehicle (it comes back as built: damage, fuel and charge reset). Look away for a new build.");
        return false;
    }
    Req q{Op::pull};
    q.vid = vid;
    send(q); // build mode goes on with the answer
    return false;
}

// Outside build mode, Delete on a vehicle removes it, except your own open build (there it still takes back a part).
bool aims_at_other_vehicle(const Host& h, const View& view, const Replica* me) {
    const uint32_t vid = aim_vehicle(h.app, view);
    if (!vid) return false;
    const uintptr_t e = find_entry(h.app + kAppScene, vid);
    return !(me && e && coop::session_of_gid(rdv<uint32_t>(e + 0x40)) == me->id);
}
// Delete outside build mode, on a vehicle: asks first (Delete again within 3 s, not a double tap), then removes it.
struct { uint32_t vid = 0; ULONGLONG at = 0; } g_scrap_ask;
// It was refused, but this player may force it: holding Delete on the same vehicle for 2 s does, for the next 15 s.
struct { uint32_t vid = 0; ULONGLONG at = 0, down = 0, on = 0; } g_force_ask; // on: last seen under the crosshair
constexpr ULONGLONG kForceOfferMs = 15000, kForceHoldMs = 2000, kForceMissMs = 300;
void offer_force(uint32_t vid, const char* why) {
    g_force_ask.vid = vid, g_force_ask.at = GetTickCount64(), g_force_ask.down = 0;
    say("%s. Hold Delete for 2 s to remove it anyway (no undo, no money back)", why);
}
// Every tick: the vehicle once the hold is long enough, until the request is on its way (g_force_ask = {}). `held`: Delete is down, `fresh`: since this tick.
uint32_t force_held(uintptr_t app, const View* view, bool held, bool fresh) {
    if (!g_force_ask.vid) return 0;
    const ULONGLONG now = GetTickCount64();
    if (!g_force_ask.down && now - g_force_ask.at > kForceOfferMs) { g_force_ask.vid = 0; return 0; }
    if (!held) { g_force_ask.down = 0; return 0; }
    if (fresh) g_force_ask.down = g_force_ask.on = now; // (a press from before the offer doesn't count)
    if (!g_force_ask.down) return 0;
    if (view && aim_vehicle(app, *view) == g_force_ask.vid) g_force_ask.on = now;
    else if (!view || now - g_force_ask.on > kForceMissMs) {
        g_force_ask.down = 0;
        say("not removed: keep looking at the vehicle and hold Delete again");
        return 0;
    }
    return now - g_force_ask.down >= kForceHoldMs && g_force_ask.on == now ? g_force_ask.vid : 0;
}
void delete_outside(const Host& h, const View& view) {
    const uint32_t vid = aim_vehicle(h.app, view, true);
    const ULONGLONG now = GetTickCount64();
    const bool asked = vid && g_scrap_ask.vid == vid && now - g_scrap_ask.at <= kPullConfirmMaxMs;
    if (!asked || now - g_scrap_ask.at >= kPullConfirmMinMs) g_scrap_ask.vid = 0;
    if (!vid) return; // not looking at a vehicle: Delete stays the game's
    if (vid == g_force_ask.vid) { say("keep holding Delete to remove this vehicle anyway"); return; } // force_held does it
    const uintptr_t scene = h.app + kAppScene;
    const uintptr_t e = find_entry(scene, vid);
    const uint32_t gid = e ? rdv<uint32_t>(e + 0x40) : 0;
    if (coop::session_of_gid(gid)) { say("that is a build in progress: Insert goes back into it, End releases it"); return; }
    int nvid = 0;
    bool is_static = false;
    const Gate gate = local_gates(h, gid, nvid, is_static);
    swlog("delete: vehicle %u, group %u: %s", vid, gid, gate_text(gate));
    if (gate != Gate::ok) { // (only the host's own player learns it here; may force anything)
        char why[160];
        snprintf(why, sizeof why, "can't remove that vehicle: %s", gate_text(gate));
        if (gate == Gate::gone) say("%s", why);
        else offer_force(vid, why);
        return;
    }
    if (asked && now - g_scrap_ask.at < kPullConfirmMinMs) return; // the second tap of a double tap
    if (!asked) {
        g_scrap_ask.vid = vid, g_scrap_ask.at = now;
        say("Delete again to remove this vehicle (no undo). Look away to keep it.");
        return;
    }
    g_scrap_ask.vid = 0;
    Req q{Op::scrap};
    q.vid = vid;
    send(q);
}

// In the world (the simulation state, no state change pending), not in a menu or the workbench editor.
bool in_simulation(uintptr_t app) {
    const uintptr_t sim = rd(app + kAppCtx);
    return sim && rd(app + kAppStateCur) == sim && rdv<uint32_t>(app + kAppStateIdx) == 0 &&
           rdv<uint32_t>(app + kAppStateReq) == 0;
}

// Chat: the HUD chat box's update (c_ui_element_chat_box slot 0x1e) runs every frame; its byte +0x78 is 1 while chat
// is open (Ladder Grab measured it). Typing Delete in chat must not undo a block.
using ChatFn = void(__fastcall*)(void*, void*, uint32_t);
ChatFn g_chat_update = nullptr;
bool g_chat_hooked = false;
std::atomic<ULONGLONG> g_chat_seen{0};
void __fastcall chat_detour(void* box, void* a, uint32_t b) {
    __try {
        if (*(reinterpret_cast<const uint8_t*>(box) + kChatOpen)) g_chat_seen.store(GetTickCount64());
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    g_chat_update(box, a, b);
}
bool chat_open() { return g_chat_hooked && GetTickCount64() - g_chat_seen.load() < 250; }

// ---- Build mode input: take mouse buttons, wheel, 1-9, J/K/L and Esc away from the game while building ----
// The callbacks run on the GLFW thread inside glfwPollEvents; step() (host tick) arms them with a short deadline, so
// if the tick stops (pause, loading) they stop swallowing on their own within kCaptureMs (long, so a respawn hitch
// doesn't let clicks leak to the game; step() disarms at once when focus, the view or build mode goes). They only ever swallow
// presses and repeats; releases always reach the game. And only while the game itself has the cursor locked.
using KeyCb = void(__fastcall*)(void*, int, int, int, int);
using MouseCb = void(__fastcall*)(void*, int, int, int);
using ScrollCb = void(__fastcall*)(void*, double, double);
KeyCb g_key_cb = nullptr;
MouseCb g_mouse_cb = nullptr;
ScrollCb g_scroll_cb = nullptr;
bool g_input_ok = false, g_input_hooked = false;
constexpr ULONGLONG kCaptureMs = 1500; // watchdog only (tick stopped); focus/menus/seat disarm at once
std::atomic<int> g_in_esc{0};
std::atomic<bool> g_down[2] = {false, false};  // LMB / RMB held since a press Build Mode took
std::atomic<int> g_in_mirror{0}, g_in_mirror_at{0};
int g_glfw_mirror = 'N', g_glfw_mirror_at = 'B', g_glfw_can = 'P', g_glfw_wire = 'G', g_glfw_move = 'H', g_glfw_props = 'T', g_glfw_files = 'Y', g_glfw_help = '/'; // GLFW key codes, 0 none
std::atomic<int> g_in_flip[3] = {0, 0, 0}; // U / I / O presses
// Keys whose order with the clicks matters: 1-9, the wheel, the middle click, X, Ctrl+Z, Ctrl+Y or Ctrl+Shift+Z. A click
// can wait a while for the host's answer; each of these acts after the clicks made before it and before the later ones.
enum class Act : uint8_t { slot, wheel, pick, eraser, undo, redo, can, wire, move, props, files, help };
struct ActEv { Act what; int v; uint32_t after; }; // after: the last click before it
struct Press { int btn; uint32_t n; };             // a click on the build: 0 left, 1 right; n counts up
std::mutex g_act_mu;                 // the two queues: the GLFW thread pushes, the game thread takes from the front
std::vector<ActEv> g_acts;
std::vector<Press> g_presses;
ULONGLONG g_no_click_until = 0; // game thread: clicks before this are dropped (files.inc: the second one of a double click)
uint32_t g_press_n = 0;
void push_act(Act what, int v = 0) {
    std::lock_guard<std::mutex> lk(g_act_mu);
    if (what == Act::wheel && !g_acts.empty() && g_acts.back().what == Act::wheel && g_acts.back().after == g_press_n) g_acts.back().v += v;
    else if (g_acts.size() < 32) g_acts.push_back({what, v, g_press_n});
}
void push_press(int btn) {
    std::lock_guard<std::mutex> lk(g_act_mu);
    ++g_press_n;
    if (g_presses.size() < 32) g_presses.push_back({btn, g_press_n});
}
constexpr int kModShift = 1, kModCtrl = 2, kModAlt = 4; // GLFW modifier bits
bool ctrl_down(int mods) { return (mods & kModCtrl) && !(mods & kModAlt); } // (AltGr reports both)
std::atomic<int> g_in_rot[3] = {0, 0, 0}; // J / K / L presses: quarter turns about the build's x / y / z
constexpr int kGlfwRelease = 0, kGlfwPress = 1, kGlfwEscape = 256, kGlfwMouseLeft = 0, kGlfwMouseRight = 1, kGlfwMouseMiddle = 2;
bool g_ctrl_pick = false; // setting ctrl_pick: Ctrl + left click picks too (Ctrl is also the game's crouch key)

bool cursor_locked(const void* window) {
    __try {
        return *reinterpret_cast<const int*>(static_cast<const uint8_t*>(window) + kWinCursorMode) == kCursorDisabled;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// Parts panel input. g_panel_want: step() wants the panel open (with the watchdog deadline). g_cursor_freed: the cursor
// is free only because of it (the game itself still wants mouse look), set by cursor_mode_detour every frame.
std::atomic<bool> g_panel_want{false}; // g_cursor_freed is with the HUD globals
std::atomic<bool> g_game_look{true}; // what the game asked for last frame (false: one of its menus has the cursor)
bool g_cursor_ok = false, g_cursor_hooked = false;
int g_glfw_inv = 258;                 // the panel key as a GLFW key code (0: not one the callbacks know; see vk_to_glfw)
std::atomic<int> g_in_inv{0};
// Left button presses and releases over the panel, in order, with where they were (a click and a drag differ by where
// the release lands, and both can come within one tick). GLFW thread pushes, the game thread drains.
struct PanelEv { bool down; int x, y; };
std::mutex g_pev_mu;
std::vector<PanelEv> g_pev;
void push_pev(bool down) {
    std::lock_guard<std::mutex> lk(g_pev_mu);
    if (g_pev.size() < 64) g_pev.push_back({down, g_cur_x.load(), g_cur_y.load()});
}
bool panel_wanted() { return g_panel_want.load() && GetTickCount64() < g_capture_until.load(); }
// Swallow only in build mode, and only while the game wants mouse look (the cursor is locked, or free just for the
// panel): never while a game menu, the map or the inventory has the cursor.
bool capturing(const void* window) {
    return GetTickCount64() < g_capture_until.load() && window && (cursor_locked(window) || g_cursor_freed.load());
}
bool panel_input(const void* window) { return g_cursor_freed.load() && panel_wanted() && capturing(window); }

using CursorModeFn = void(__fastcall*)(void*, uint8_t);
using CursorPosCb = void(__fastcall*)(void*, double, double);
CursorModeFn g_cursor_mode = nullptr;
CursorPosCb g_cursor_pos_cb = nullptr;
// Called every frame by the game with locked = it wants mouse look. While the panel is open, ask for a free cursor
// instead (it comes free where it was when the game last took it).
void __fastcall cursor_mode_detour(void* p, uint8_t locked) {
    const bool free_it = locked && panel_wanted();
    g_cursor_freed.store(free_it);
    g_game_look.store(locked != 0);
    g_cursor_mode(p, free_it ? 0 : locked);
}
// Cursor moves: remember where it is (window pixels while it's free); while it is free for the panel the game still
// gets the position, but the look delta it adds is taken back out, so the camera doesn't turn.
void __fastcall cursor_pos_detour(void* w, double x, double y) {
    g_cur_x.store(int(x)), g_cur_y.store(int(y));
    if (!g_cursor_freed.load()) {
        g_cursor_pos_cb(w, x, y);
        return;
    }
    float* look = nullptr;
    float keep[2] = {0, 0};
    __try {
        uint8_t* p = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(w) + kWinUser);
        if (p) look = reinterpret_cast<float*>(p + kUserLook), keep[0] = look[0], keep[1] = look[1];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        look = nullptr;
    }
    g_cursor_pos_cb(w, x, y);
    if (look) {
        __try {
            look[0] = keep[0], look[1] = keep[1];
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
}

// Search box typing: a key press to text, through the keyboard layout (GLFW key codes name US key positions; the
// scancode with ToUnicodeEx gives the character this layout types). -1 backspace, -2 clear, -3 done, 0 nothing.
// g_type_any: a setting is typed (props_tool.inc): capitals and every sign count too, and Esc (-4) isn't Enter.
std::atomic<bool> g_type_any{false};
int search_code(int key, int scancode, int mods) {
    const bool any = g_type_any.load();
    if (any && key == kGlfwEscape) return -4;
    if (any && key == 258) return g_hud_files.load() ? -5 : -3; // tab: done, like Enter (nothing in the vehicles panel: there Enter picks or saves)
    if (key == 259) return (mods & 2) ? -2 : -1; // backspace (Ctrl: all)
    if (key == 261) return -2;                   // delete
    if (key == 257 || key == 335 || key == kGlfwEscape) return -3; // enter, keypad enter, Esc
    const bool altgr = any && (mods & 6) == 6;   // (how some keyboards type @ { [ and others)
    if ((mods & (2 | 4)) && !altgr) return 0;    // Ctrl / Alt chords type nothing
    if (key >= 320 && key <= 329) return '0' + (key - 320); // the number pad
    if (key == 330) return '.';                             // (Windows calls it Delete; numbers here take only a point)
    const HKL layout = GetKeyboardLayout(0);     // the GLFW (window) thread's layout
    const UINT vk = MapVirtualKeyExW(UINT(scancode & 0xff) | ((scancode & 0x100) ? 0xe000u : 0u), MAPVK_VSC_TO_VK_EX, layout);
    if (vk) {
        BYTE state[256] = {};
        if (mods & 1) state[VK_SHIFT] = 0x80;
        if (altgr) state[VK_CONTROL] = state[VK_MENU] = 0x80;
        if (any && (GetKeyState(VK_CAPITAL) & 1)) state[VK_CAPITAL] = 1;
        wchar_t out[4] = {};
        // Flag 4: leave the keyboard's dead-key state alone (Windows 10 1607+), so the game's own text input is unaffected.
        const int n = ToUnicodeEx(vk, UINT(scancode), state, out, 4, 4, layout);
        if (n == 1) {
            wchar_t ch = out[0];
            if (any) return ch >= 0x20 && ch <= 0x7e ? int(ch) : 0;
            if (ch >= L'A' && ch <= L'Z') ch = wchar_t(ch + 32);
            if ((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') || ch == L' ' || ch == L'-' || ch == L'.' ||
                ch == L'/' || ch == L'(' || ch == L')')
                return int(ch);
            return 0; // other characters: part names don't use them
        }
        if (n != 0) return 0; // a dead key or several characters
    }
    // No layout answer: the US name of the key.
    if (key >= 'A' && key <= 'Z') return key + ('a' - 'A');
    if ((key >= '0' && key <= '9') || key == ' ' || key == '-' || key == '.' || key == '/') return key;
    return 0;
}
std::vector<int> g_skeys; // search box keys, GLFW thread pushes (under g_pev_mu), the game thread drains
void __fastcall key_detour(void* w, int key, int scancode, int action, int mods) {
    static bool files_held = false;
    if (key == g_glfw_files && action != 2) files_held = false; // (2: a repeat)
    if (action != 0 && g_search_focus.load() && panel_input(w) && !(key == g_glfw_inv && key == 258 && !g_type_any.load())) { // (Tab closes the parts panel) typing: every press is ours, none reaches the game
        if (files_held && key == g_glfw_files) return; // the press that opened the panel, still down
        if (const int c = search_code(key, scancode, mods); c && (c != -3 || action == kGlfwPress)) { // (Enter held down is one Enter)
            std::lock_guard<std::mutex> lk(g_pev_mu);
            if (g_skeys.size() < 64) g_skeys.push_back(c);
        }
        return;
    }
    if (action != 0 && capturing(w)) {
        const UINT vk = MapVirtualKeyExW(UINT(scancode & 0xff) | ((scancode & 0x100) ? 0xe000u : 0u), MAPVK_VSC_TO_VK_EX, GetKeyboardLayout(0));
        if (ctrl_down(mods)) { // by the letter on the key: Z and Y trade places on some layouts
            const int letter = vk ? int(vk) : key;
            if (letter == 'Z' || letter == 'Y') {
                if (action == kGlfwPress) push_act(letter == 'Y' || (mods & kModShift) ? Act::redo : Act::undo);
                return;
            }
        }
        if (g_cursor_hooked && g_glfw_inv && key == g_glfw_inv) {
            if (action == kGlfwPress) g_in_inv.fetch_add(1);
            return;
        }
        if (key >= '1' && key <= '9') {
            if (action == kGlfwPress) push_act(Act::slot, key - '0');
            return;
        }
        if (key == kGlfwEscape) {
            if (action == kGlfwPress) g_in_esc.fetch_add(1);
            return;
        }
        if (key >= 'J' && key <= 'L') { // GLFW letter keys are their upper-case ASCII codes
            if (action == kGlfwPress) g_in_rot[key - 'J'].fetch_add(1);
            return;
        }
        if (key == 'U' || key == 'I' || key == 'O') {
            if (action == kGlfwPress) g_in_flip[key == 'U' ? 0 : key == 'I' ? 1 : 2].fetch_add(1);
            return;
        }
        if (key == 'X') {
            if (action == kGlfwPress) push_act(Act::eraser);
            return;
        }
        if (vk && (vk == g_vk_place || vk == g_vk_undo || vk == g_vk_release)) return; // (step() reads these itself)
        if (key > 0 && key == g_glfw_can) {
            if (action == kGlfwPress) push_act(Act::can);
            return;
        }
        if (key > 0 && key == g_glfw_wire) {
            if (action == kGlfwPress) push_act(Act::wire);
            return;
        }
        if (key > 0 && key == g_glfw_props) {
            if (action == kGlfwPress) push_act(Act::props);
            return;
        }
        if (key > 0 && key == g_glfw_files) {
            if (action == kGlfwPress) push_act(Act::files), files_held = true;
            return;
        }
        if (key > 0 && key == g_glfw_help) {
            if (action == kGlfwPress) push_act(Act::help);
            return;
        }
        if (key > 0 && key == g_glfw_move) {
            if (action == kGlfwPress) push_act(Act::move);
            return;
        }
        if (key > 0 && (key == g_glfw_mirror || key == g_glfw_mirror_at)) {
            if (action == kGlfwPress) (key == g_glfw_mirror ? g_in_mirror : g_in_mirror_at).fetch_add(1);
            return;
        }
    }
    g_key_cb(w, key, scancode, action, mods);
}
void __fastcall mouse_detour(void* w, int button, int action, int mods) {
    if (action == kGlfwRelease && (button == kGlfwMouseLeft || button == kGlfwMouseRight)) g_down[button].store(false);
    if (action == kGlfwRelease && button == kGlfwMouseLeft && panel_input(w)) push_pev(false); // ends a click or drag
    if (action == kGlfwPress && (button == kGlfwMouseLeft || button == kGlfwMouseRight || button == kGlfwMouseMiddle) && capturing(w)) {
        if (panel_input(w)) { // on the panel: where the cursor is now (the other buttons do nothing there)
            if (button == kGlfwMouseLeft) push_pev(true);
        } else if (button == kGlfwMouseMiddle || (g_ctrl_pick && button == kGlfwMouseLeft && ctrl_down(mods))) { // takes the part looked at in hand; its release does nothing
            push_act(Act::pick);
        } else {
            g_down[button].store(true);
            push_press(button == kGlfwMouseLeft ? 0 : 1);
        }
        return;
    }
    g_mouse_cb(w, button, action, mods);
}
double g_wheel_rest = 0; // GLFW thread only: fractions of a notch (touchpads)
void __fastcall scroll_detour(void* w, double x, double y) {
    if (capturing(w)) {
        g_wheel_rest += y;
        const int notches = int(g_wheel_rest); // toward zero
        g_wheel_rest -= notches;
        if (notches) push_act(Act::wheel, notches);
        return;
    }
    g_wheel_rest = 0;
    g_scroll_cb(w, x, y);
}

// ---- Ghost: wire boxes drawn in the world on the render thread from a snapshot the host tick publishes ----
struct GLine {
    double a[3], b[3]; // world
    uint32_t abgr;
};
constexpr int kMaxLines = 6000; // enough to outline a few hundred parts not respawned yet
struct Ghost {
    bool on = false;
    ULONGLONG until = 0;  // drawn only before this (the host tick refreshes it)
    uint32_t mode_id = 0; // changes each time build mode is entered (the render side logs its camera check once per id)
    double eye[3] = {0, 0, 0};
    int n = 0;
    std::vector<GLine> line; // n entries (heap: copies cost only what is used)
};
std::mutex g_ghost_mu;
Ghost g_ghost;          // guarded by g_ghost_mu
Ghost g_ghost_draw;     // render thread only
bool g_draw_ok = false, g_draw_hooked = false, g_markers = false;
uint32_t g_mode_id = 0;
constexpr uint32_t kGreen = 0xff40ff40, kRed = 0xff4040ff, kWhite = 0xffd0d0d0, kYellow = 0xff00e0ff;
constexpr uint32_t kAmber = 0xff20b0ff;   // free spot, but no faces connect
constexpr uint32_t kPending = 0xffffc070; // light blue: placed, not respawned yet
constexpr uint32_t kRemoved = 0xff8060ff; // pink-red: removed, still in the spawned copy until the respawn

using LineFn = void(__fastcall*)(void*, const void*, const double*, const double*, const uint32_t*);
using RenderFn = void(__fastcall*)(void*, void*, void*, void*, void*, void*, void*, void*);
using TimerFn = uint64_t(__fastcall*)();
LineFn g_line = nullptr;
RenderFn g_render = nullptr;
TimerFn g_timer = nullptr;
uintptr_t g_timer_ret = 0;
thread_local void* tl_sim = nullptr;
thread_local uintptr_t tl_frame = 0; // the frame being drawn (0x813340's fourth argument)
thread_local void* tl_renderer = nullptr;

void publish_ghost(const Ghost& g) {
    std::lock_guard<std::mutex> lk(g_ghost_mu);
    g_ghost = g;
}

// The camera position in the matrix's own coordinates: the point where clip x, y and w are all 0.
bool camera_point(const float* vp, double out[3]) {
    double a[3][3], b[3];
    const int rows[3] = {0, 1, 3};
    for (int i = 0; i < 3; ++i) {
        for (int c = 0; c < 3; ++c) a[i][c] = vp[c * 4 + rows[i]];
        b[i] = -double(vp[12 + rows[i]]);
    }
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                       a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (!(std::fabs(det) > 1e-12)) return false;
    for (int k = 0; k < 3; ++k) { // Cramer: replace column k with b
        double m[3][3];
        memcpy(m, a, sizeof m);
        for (int i = 0; i < 3; ++i) m[i][k] = b[i];
        out[k] = (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                  m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0])) / det;
    }
    return true;
}

uint32_t g_logged_mode_id = 0;
double g_shift[3] = {0, 0, 0}; // render thread: subtracted from every point (0 if the matrix takes world coordinates)
void draw_boxes(void* renderer, void* sim, const Ghost& g) {
    __try {
        const uint8_t* cam = static_cast<const uint8_t*>(sim) + kSimCamera;
        double cp[3];
        if (camera_point(reinterpret_cast<const float*>(cam + kCamMatrix), cp)) {
            // World coordinates if the camera sits near the eye; else assume a render origin and shift by it.
            const double d[3] = {g.eye[0] - cp[0], g.eye[1] - cp[1], g.eye[2] - cp[2]};
            const bool world = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 100.0 * 100.0;
            // Latch the shift: recompute only when it moves by more than 1 m (a new render origin), so the tick-time
            // eye vs this frame's camera difference doesn't make the ghost jitter.
            const double j[3] = {d[0] - g_shift[0], d[1] - g_shift[1], d[2] - g_shift[2]};
            if (world) g_shift[0] = g_shift[1] = g_shift[2] = 0;
            else if (g.mode_id != g_logged_mode_id || j[0] * j[0] + j[1] * j[1] + j[2] * j[2] > 1.0)
                for (int k = 0; k < 3; ++k) g_shift[k] = d[k];
            if (g.mode_id != g_logged_mode_id) {
                g_logged_mode_id = g.mode_id;
                swlog("ghost camera check: camera in matrix space (%.2f, %.2f, %.2f), eye (%.2f, %.2f, %.2f): %s", cp[0], cp[1],
                      cp[2], g.eye[0], g.eye[1], g.eye[2], world ? "world coordinates" : "render origin, shifting");
            }
            memcpy(g_cam.m, cam + kCamMatrix, sizeof g_cam.m);
            for (int k = 0; k < 3; ++k) g_cam.shift[k] = g_shift[k], g_cam.eye[k] = cp[k] + g_shift[k];
            g_cam.at = GetTickCount64();
            const uintptr_t fr = tl_frame; // +0xed0 when its tick was, +0x89c how far from the tick before to that one (0..1)
            g_cam.blend = fr ? rdv<float>(fr + 0x89c) : 1.f, g_cam.tick = fr ? rdv<uint64_t>(fr + 0xed0) : 0;
        }
        for (int i = 0; i < g.n; ++i) {
            const GLine& l = g.line[i];
            const double pa[3] = {l.a[0] - g_shift[0], l.a[1] - g_shift[1], l.a[2] - g_shift[2]};
            const double pb[3] = {l.b[0] - g_shift[0], l.b[1] - g_shift[1], l.b[2] - g_shift[2]};
            g_line(renderer, cam, pa, pb, &l.abgr);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void draw_ghost() {
    {
        std::unique_lock<std::mutex> lk(g_ghost_mu, std::try_to_lock);
        if (lk.owns_lock()) g_ghost_draw = g_ghost; // else draw last frame's copy
    }
    if (g_ghost_draw.on && GetTickCount64() < g_ghost_draw.until) draw_boxes(tl_renderer, tl_sim, g_ghost_draw);
}
void __fastcall render_detour(void* sim, void* renderer, void* r8, void* r9, void* s5, void* s6, void* s7, void* s8) {
    void* const prev_sim = tl_sim;
    void* const prev_renderer = tl_renderer;
    const uintptr_t prev_frame = tl_frame;
    tl_sim = sim, tl_renderer = renderer, tl_frame = reinterpret_cast<uintptr_t>(r9);
    lit::frame_begins();
    g_render(sim, renderer, r8, r9, s5, s6, s7, s8);
    lit::frame_ends();
    tl_sim = prev_sim, tl_renderer = prev_renderer, tl_frame = prev_frame;
}
#include "lit_glue.inc"
uint64_t __fastcall timer_detour() {
    const uint64_t r = g_timer();
    if (reinterpret_cast<uintptr_t>(_ReturnAddress()) == g_timer_ret && tl_sim && tl_renderer) draw_ghost();
    return r;
}

bool g_prev[3] = {false, false, false};
bool pressed(int i, uint32_t vk, bool focused) {
    const bool down = focused && vk && (GetAsyncKeyState(int(vk)) & 0x8000) != 0;
    const bool edge = down && !g_prev[i];
    g_prev[i] = down;
    return edge;
}

void files_reset(); // files.inc: another world
void chips_reset(); // chips_hand.inc
void catalog_reset(); // the game's part definitions
void clear_host_locks(); // a remote player's parts panel stops following the host's career
uintptr_t g_join_told = 0; // the player join_hint has told how to start
void forget_build(const char* why) {
    g_join_told = 0;
    if (!g_sessions.empty() || !coop::g_reps.empty()) swlog("forgetting %zu build(s), %zu replica(s): %s", g_sessions.size(), coop::g_reps.size(), why);
    g_sessions.clear();
    leaving::g_old.clear();
    g_mod_left = {};
    events::g_waiting.clear();
    removals::clear();
    g_spawn_faults = 0;
    g_force_ask = {};
    owners::g_of.clear();
    coop::host_reset();
    coop::client_reset();
    files_reset();
    chips_reset();
    catalog_reset();
    clear_host_locks();
}

// ---- build mode (game thread) ----
bool g_mode = false; // build mode on: ghost shown, mouse/wheel/1-9/Esc taken while the gate passes

void set_panel(bool on);
void drop_load(); // files.inc
void end_stroke();
extern bool g_can, g_wire, g_move, g_wired_here;
void read_chips(); // chips_hand.inc
namespace shop { void list(); void tick(); } // workshop.inc
bool g_help = false, g_help_tool = false; // the card with all keys is open; a tool was in hand when it opened
bool load_on(); // files.inc
bool g_help_first = false;                // setting show_keys: it opens by itself with build mode, once
void show_help(bool on) {
    if (on == g_help) return;
    g_help = on, g_help_tool = g_can || g_wire || g_move || load_on();
    g_hud_help.store(on);
    if (on || !g_help_first) return;
    g_help_first = false; // seen
    if (swml4::set("show_keys", swml_json::Value(0)) != SWML_OK) swlog("show_keys not saved (kept for this session)");
}
// Once in every world, a few seconds after it starts: how to get into build mode. Not where this player can't build.
bool g_join_hint = true; // setting join_message
void join_hint(uintptr_t app, uintptr_t player, bool in_world) {
    static uintptr_t seen = 0;
    static ULONGLONG since = 0;
    uintptr_t& told = g_join_told;
    if (!g_join_hint || !g_vk_place || told == player) return;
    if (g_mode) { told = player; return; }
    View on_foot;
    if (!in_world || !read_view(app, on_foot) || !coop::g_cl.synced || !(coop::g_cl.host_role || coop::g_cl.bits & wire::kCanBuild)) { seen = 0; return; }
    if (seen != player) seen = player, since = GetTickCount64();
    if (GetTickCount64() - since < 6000) return;
    {
        std::lock_guard<std::mutex> lk(g_msg_mu);
        if (GetTickCount64() <= g_msg_until) return; // after the message on screen (it may be a question)
    }
    told = player;
    say("press Insert to build here, or look at a vehicle and press it twice to edit that");
    std::lock_guard<std::mutex> lk(g_msg_mu);
    g_msg_until = GetTickCount64() + 8000;
}
void set_mode(bool on, bool quiet = false) { // quiet: a message that says more is on screen already
    if (on == g_mode) return;
    if (!on) set_panel(false), drop_load(), show_help(false);
    g_mode = on, g_eraser = false, g_can = false, g_wire = g_move = g_wired_here = false;
    end_stroke();
    g_hud_can.store(false), g_hud_wire.store(false), g_hud_move.store(false);
    g_hud_on.store(on);
    if (on) {
        // back into your build: a release or flush still waiting (End / Esc while out of step) is called off
        if (coop::g_cl.defer_release == g_my_session) coop::g_cl.defer_release = 0;
        if (coop::g_cl.defer_flush == g_my_session) coop::g_cl.defer_flush = 0;
        ++g_mode_id;
        if (quiet) {}
        else if (!g_input_hooked) say("build mode on (mouse not available: Insert places, Delete undoes)");
        else if (g_tool_key[kToolHelp].empty()) say("build mode on (Esc leaves)");
        else say("build mode on: the \"%s\" key shows all keys, Esc leaves", g_tool_key[kToolHelp].c_str());
        if (g_help_first && g_input_hooked) show_help(true);
        if (g_held_chip) read_chips(); // it may have been changed in the workbench meanwhile
    } else {
        g_capture_until.store(0);
        drop_hold();
        publish_ghost(Ghost{});
    }
}

void add_line(Ghost& g, const double a[3], const double b[3], uint32_t abgr) {
    if (g.n >= kMaxLines) return;
    g.line.emplace_back();
    ++g.n;
    GLine& l = g.line.back();
    memcpy(l.a, a, sizeof l.a);
    memcpy(l.b, b, sizeof l.b);
    l.abgr = abgr;
}
// A wire box: 12 lines, axes = columns of local x, y, z (unit), half = half edge in metres.
void add_box(Ghost& g, const double axes[9], const double c[3], double half, uint32_t abgr) {
    static const int kEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7},
                                      {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    double p[8][3];
    for (int v = 0; v < 8; ++v) {
        const double sx = (v & 1) ? half : -half, sy = (v & 2) ? half : -half, sz = (v & 4) ? half : -half;
        for (int r = 0; r < 3; ++r) p[v][r] = c[r] + axes[r] * sx + axes[3 + r] * sy + axes[6 + r] * sz;
    }
    for (const auto& e : kEdges) add_line(g, p[e[0]], p[e[1]], abgr);
}
// The part's own outline (its geometry's feature edges, from parts_table.h), turned by R, at anchor cell vp, in the
// frame m. A point of the part p (local voxel units) is at vp + R * Mir(t) * p in the build grid, like its cells.
void add_part_outline(Ghost& g, const double m[16], const parts::PartDef* def, const int R[9], uint8_t t, const Vox& vp,
                      uint32_t abgr) {
    for (int e = 0; e < def->nedge; ++e) {
        double w[2][3];
        for (int k = 0; k < 2; ++k) {
            const int16_t* e3 = def->edge[e] + 3 * k;
            const double q[3] = {((t & 1) ? -e3[0] : e3[0]) / double(parts::kEdgeScale), ((t & 2) ? -e3[1] : e3[1]) / double(parts::kEdgeScale),
                                 ((t & 4) ? -e3[2] : e3[2]) / double(parts::kEdgeScale)};
            double v[3];
            for (int i = 0; i < 3; ++i) v[i] = vax(vp, i) + R[i] * q[0] + R[3 + i] * q[1] + R[6 + i] * q[2];
            for (int r = 0; r < 3; ++r)
                w[k][r] = (m[r] * v[0] + m[4 + r] * v[1] + m[8 + r] * v[2]) * kVoxel + m[12 + r];
        }
        add_line(g, w[0], w[1], abgr);
    }
}

// The pins of the microcontroller in hand: a box on its top at each, in its type's colour (an input large, an output small).
void add_chip_pins(Ghost& g, const double m[16], const parts::PartDef* def, const int R[9], uint8_t t, const Vox& vp) {
    if (!g_held_chip || !chips::is_chip(def)) return;
    const double axes[9] = {m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]};
    for (const chip::Pin& p : g_held_chip->info.pins) {
        if (g.n >= kMaxLines * 3 / 4) break;
        const double q[3] = {double((t & 1) ? -p.x : p.x), (t & 2) ? -0.4 : 0.4, double((t & 4) ? -p.z : p.z)};
        double v[3], w[3];
        for (int i = 0; i < 3; ++i) v[i] = vax(vp, i) + R[i] * q[0] + R[3 + i] * q[1] + R[6 + i] * q[2];
        for (int r = 0; r < 3; ++r) w[r] = (m[r] * v[0] + m[4 + r] * v[1] + m[8 + r] * v[2]) * kVoxel + m[12 + r];
        const uint32_t c = wire_rgb(p.type);
        add_box(g, axes, w, (p.out ? 0.14 : 0.28) * kVoxel, 0xff000000u | (c & 0xff) << 16 | (c & 0xff00) | c >> 16);
    }
}

// A line between two points of the build grid (cell units), and the box around the cells lo..hi.
void add_grid_line(Ghost& g, const double m[16], const double a[3], const double b[3], uint32_t abgr) {
    double w[2][3];
    for (int r = 0; r < 3; ++r) {
        w[0][r] = (m[r] * a[0] + m[4 + r] * a[1] + m[8 + r] * a[2]) * kVoxel + m[12 + r];
        w[1][r] = (m[r] * b[0] + m[4 + r] * b[1] + m[8 + r] * b[2]) * kVoxel + m[12 + r];
    }
    add_line(g, w[0], w[1], abgr);
}
void add_cells_box(Ghost& g, const double m[16], const Vox& lo, const Vox& hi, uint32_t abgr) {
    for (int k = 0; k < 3; ++k)
        for (int c = 0; c < 4; ++c) {
            const int u = (k + 1) % 3, v = (k + 2) % 3;
            double a[3], b[3];
            a[k] = vax(lo, k) - 0.5, b[k] = vax(hi, k) + 0.5;
            a[u] = b[u] = (c & 1) ? vax(hi, u) + 0.5 : vax(lo, u) - 0.5;
            a[v] = b[v] = (c & 2) ? vax(hi, v) + 0.5 : vax(lo, v) - 0.5;
            add_grid_line(g, m, a, b, abgr);
        }
}
// The mirror plane: a grid every 10 cells (2.5 m) over the build, in the workbench's colours.
void add_mirror_plane(Ghost& g, const Replica& s, const geo::Sym& sym) {
    static uint32_t k_epoch = 0, k_id = 0, k_rev = 0; // the build's extent, worked out again when it changes
    static Vox lo, hi;
    if (k_epoch != coop::g_cl.epoch || k_id != s.id || k_rev != s.img.rev) {
        k_epoch = coop::g_cl.epoch, k_id = s.id, k_rev = s.img.rev;
        lo = {1 << 20, 1 << 20, 1 << 20}, hi = {-(1 << 20), -(1 << 20), -(1 << 20)};
        for (const Comp& c : s.m.comps)
            for (int k = 0; k < 3; ++k) vset(lo, k, std::min(vax(lo, k), vax(c.vp, k))), vset(hi, k, std::max(vax(hi, k), vax(c.vp, k)));
    }
    if (hi.x < lo.x) return;
    static const uint32_t kColor[3] = {0xff2121b2, 0xff21b221, 0xffb26221};
    const int a = sym.mode - 1, u = (a + 1) % 3, v = (a + 2) % 3;
    const double at = sym.c2 / 2.0;
    double r[2][2]; // the grid's extent, on whole steps of 10 cells
    const int ax[2] = {u, v};
    for (int i = 0; i < 2; ++i) {
        r[i][0] = std::floor((vax(lo, ax[i]) - 4) / 10.0) * 10;
        r[i][1] = std::ceil((vax(hi, ax[i]) + 4) / 10.0) * 10;
    }
    for (int i = 0; i < 2; ++i) {
        double step = 10;
        while ((r[i][1] - r[i][0]) / step > 60) step *= 2;
        for (double x = r[i][0]; x <= r[i][1] + 0.01; x += step) {
            double p[3], q[3];
            p[a] = q[a] = at, p[ax[i]] = q[ax[i]] = x, p[ax[1 - i]] = r[1 - i][0], q[ax[1 - i]] = r[1 - i][1];
            add_grid_line(g, s.m.anchor, p, q, kColor[a]);
        }
    }
}
// What the ghost shows once a build exists: the part a click would place, or every piece of the drag going on, with the
// mirrored ones; or the parts a removal takes out. The pieces are worked out again when anything they depend on changes
// (at most 4 times a second for other vehicles in the way).
void ghost_plan(uintptr_t app, const Replica& s, const View& view, Ghost& g) {
    const double* m = s.m.anchor;
    const double axes[9] = {m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]};
    const double half = 0.5 * kVoxel + 0.01;
    const geo::Sym plane = cur_sym(&s), sym = g_hold.btn >= 0 && g_hold.up ? g_hold.sym : plane;
    if (plane.mode) add_mirror_plane(g, s, plane);
    g_hud_size.store(0);
    auto show_size = [](const Vox& a, const Vox& b, size_t n) {
        g_hud_size.store(uint32_t(std::abs(b.x - a.x) + 1) | uint32_t(std::abs(b.y - a.y) + 1) << 7 | uint32_t(std::abs(b.z - a.z) + 1) << 14 |
                         uint32_t(std::min<size_t>(n, 2047)) << 21);
    };
    const Hold& h = g_hold;
    if (h.btn >= 0 ? h.erase : g_eraser) {
        g_hud_cost.store(-1);
        Vox from = h.from;
        if (h.btn < 0) { // the eraser, nothing pressed: what a click would take out
            Pick p;
            if (!pick(s.m, view.eye, view.dir, p)) return;
            from = p.cell;
        }
        const Vox end = h.dragging() ? h.end : from;
        const std::vector<size_t> v = victims(s.m, from, end, sym);
        for (size_t i : v) {
            const Comp& c = s.m.comps[i];
            if (g.n + c.def->nedge <= kMaxLines / 2) add_part_outline(g, m, c.def, c.R, c.t, c.vp, kRed);
        }
        if (h.dragging()) {
            const Vox lo{std::min(h.from.x, end.x), std::min(h.from.y, end.y), std::min(h.from.z, end.z)},
                hi{std::max(h.from.x, end.x), std::max(h.from.y, end.y), std::max(h.from.z, end.z)};
            add_cells_box(g, m, lo, hi, kRed);
            show_size(h.from, end, v.size());
        }
        return;
    }
    Cand c;
    if (h.btn == 0) c = h.c;
    else if (!target(s.m, view, c)) return;
    const bool drag = h.btn == 0 && h.dragging();
    const Vox end = drag ? h.end : c.vp;
    if (!c.free) { // the part's real shape in red, and a red box on each cell that is already taken
        add_part_outline(g, m, c.def, c.R, c.t, c.vp, kRed);
        for (int i = 0; i < c.n; ++i)
            if (owner_of(s.m, c.cells[size_t(i)]) >= 0) {
                double w[3];
                world_of_m(m, c.cells[size_t(i)], w);
                add_box(g, axes, w, half, kRed);
            }
        return;
    }
    static geo::Plan pl;
    static std::vector<Vox> clash;
    static struct Key { uint32_t id = 0, rev = 0; const parts::PartDef* def = nullptr; int R[9] = {}; uint8_t t = 0; Vox a{0, 0, 0}, b{0, 0, 0}; int mode = 0, c2 = 0; uint32_t body = 0; } key;
    static ULONGLONG at = 0;
    const ULONGLONG now = GetTickCount64();
    const bool same = key.id == s.id && key.rev == s.img.rev && key.def == c.def && !memcmp(key.R, c.R, sizeof key.R) && key.t == c.t && key.a == c.vp && key.b == end &&
                      key.mode == sym.mode && key.c2 == sym.c2 && key.body == c.body;
    if (!same || now - at > 250) {
        key.id = s.id, key.rev = s.img.rev, key.def = c.def, key.t = c.t, key.a = c.vp, key.b = end, key.mode = sym.mode, key.c2 = sym.c2, key.body = c.body;
        memcpy(key.R, c.R, sizeof key.R);
        at = now;
        uint32_t vid = 0;
        plan_place(app + kAppScene, s.m, m, c.def, c.R, c.t, c.vp, end, sym, c.body, coop::rep_groups(&s), pl, clash, vid);
    }
    int64_t cost = 0;
    for (const geo::Placed& q : pl.put) cost += std::max(0, money::part_cost(q.p.def));
    g_hud_cost.store(int(std::min<int64_t>(cost, INT_MAX)));
    for (const Vox& v : clash) {
        if (g.n >= kMaxLines / 4) break;
        double w[3];
        world_of_m(m, v, w);
        add_box(g, axes, w, half, kRed);
    }
    // Green: faces connect. Amber: it only touches (attach_rule warn/strict). Red: no room, or nothing to hold on to.
    const int limit = kMaxLines * 3 / 4;
    bool all = true;
    for (const geo::Placed& q : pl.put) add_chip_pins(g, m, q.p.def, c.R, q.p.t, q.p.vp);
    for (const geo::Placed& q : pl.put)
        if (g.n + q.p.def->nedge <= limit) add_part_outline(g, m, q.p.def, c.R, q.p.t, q.p.vp, q.mates || g_attach == Attach::off ? kGreen : kAmber);
        else all = false;
    for (const auto* left : {&pl.left, &pl.left_twins})
        for (const geo::Piece& q : *left)
            if (g.n + q.def->nedge <= limit) add_part_outline(g, m, q.def, c.R, q.t, q.vp, kRed);
    if (drag) {
        show_size(c.vp, end, pl.put.size());
        if (!all) { // too many to outline each: the box around them too
            const Vox lo{std::min(c.vp.x, end.x), std::min(c.vp.y, end.y), std::min(c.vp.z, end.z)},
                hi{std::max(c.vp.x, end.x), std::max(c.vp.y, end.y), std::max(c.vp.z, end.z)};
            add_cells_box(g, m, lo, hi, kGreen);
        }
    }
}

bool g_panel = false; // the parts panel (or, with the can, the colours) is open
bool props_on(); // props_tool.inc
void close_props();
void close_files(); // files.inc
void load_ghost(uintptr_t app, const View& view, Ghost& g);
bool load_on();
bool load_placed();
void props_ghost(const Replica& s, Ghost& g);
#include "spray.inc"
#include "wiring.inc"
#include "move.inc"

// What the ghost shows this tick: every cell of the part a click would place (green, or red where a cell is taken).
// With debug_markers=1 also white outlines on the build's cells as this mod thinks they are (they should sit exactly on
// the real blocks; off by default because x-ray outlines over a solid build make it look like faces are missing) and
// a yellow box at the character position.
void update_ghost(uintptr_t app, const View& view) {
    Ghost g;
    g.on = true;
    g.until = GetTickCount64() + 500;
    g.mode_id = g_mode_id;
    memcpy(g.eye, view.eye, sizeof g.eye);
    static const double kWorldAxes[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const double half = 0.5 * kVoxel + 0.01;
    double m[16];
    const Replica* s = my_session();
    if (money::Purse p; money::read_purse(app, p) && p.charge && money::g_ok) g_hud_money.store(std::max<int64_t>(0, p.money));
    else g_hud_money.store(-1);
    g_hud_cost.store(cur_def() && !g_eraser ? money::part_cost(cur_def()) : -1);
    g_hud_yaw.store(float(std::atan2(view.dir[0], view.dir[2]))), g_hud_pitch.store(float(std::asin(std::clamp(-view.dir[1], -1.0, 1.0))));
    if (s) moving_ghost(*s, g);
    if (s) can_ghost(*s, view, g); // (paint the copies don't show yet, whatever is in hand)
    if (s && g_can) {
        g_hud_cost.store(-1), g_hud_size.store(0);
    } else if (s && props_on()) {
        g_hud_cost.store(-1), g_hud_size.store(0);
        props_ghost(*s, g);
    } else if (s && g_wire) {
        g_hud_cost.store(-1), g_hud_size.store(0);
        wire_ghost(*s, view, g);
    } else if (s && g_move) {
        g_hud_cost.store(-1), g_hud_size.store(0);
        move_ghost(*s, view, g);
    } else if (s) {
        ghost_plan(app, *s, view, g);
    } else if (!g_my_session && load_on()) {
        cur_sym(nullptr);
        load_ghost(app, view, g);
    } else if (!g_my_session && !g_eraser) { // (else your build's replica is being fetched again: nothing to aim at for a moment)
        cur_sym(nullptr);
        Cand c;
        const parts::PartDef* def = cur_def();
        if (def) first_cand(def, g_rot, g_flip, c);
        if (def && start_anchor(app, view, c, m)) { // (no ghost too close to a wall)
            const double axes[9] = {m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]};
            // Inside another vehicle? Worked out again when the ghost moves, else at most 4 times a second.
            static std::vector<Vox> clash;
            static const parts::PartDef* k_def = nullptr;
            static int k_R[9];
            static uint8_t k_t = 0;
            static double k_pos[3];
            static ULONGLONG k_at = 0;
            const ULONGLONG now = GetTickCount64();
            if (!(k_def == def && !memcmp(k_R, c.R, sizeof k_R) && k_t == c.t && !memcmp(k_pos, m + 12, sizeof k_pos) && now - k_at < 250)) {
                k_def = def, k_t = c.t, memcpy(k_R, c.R, sizeof k_R), memcpy(k_pos, m + 12, sizeof k_pos), k_at = now;
                clash.clear();
                cells_clash(app + kAppScene, m, solid_cells(c), {}, &clash);
            }
            for (const Vox& v : clash) {
                double w[3];
                world_of_m(m, v, w);
                add_box(g, axes, w, half, kRed);
            }
            add_part_outline(g, m, c.def, c.R, c.t, c.vp, clash.empty() ? kGreen : kRed); // red: the host refuses it too
            add_chip_pins(g, m, c.def, c.R, c.t, c.vp);
        }
    }
    if (s && !s->clash.empty() && GetTickCount64() < s->clash_until) // a refused release: the cells inside
        for (const Vox& v : s->clash) {
            if (g.n >= kMaxLines - 24) break;
            double w[3];
            world_of_m(s->m.anchor, v, w);
            const double* a = s->m.anchor;
            const double axes[9] = {a[0], a[1], a[2], a[4], a[5], a[6], a[8], a[9], a[10]};
            add_box(g, axes, w, half, kRed);
        }
    if (s) { // parts placed since the last respawn: outlined until the respawn shows them (or if it failed)
        for (const Comp& p : s->m.comps)
            if (p.pending && g.n + p.def->nedge <= kMaxLines - 12) add_part_outline(g, s->m.anchor, p.def, p.R, p.t, p.vp, kPending);
        // parts removed but still in the spawned copy (until the respawn, or for good if it failed)
        for (const Comp& p : s->removed)
            if (g.n + p.def->nedge <= kMaxLines - 12) add_part_outline(g, s->m.anchor, p.def, p.R, p.t, p.vp, kRemoved);
    }
    if (g_markers && s) // the build's parts as this mod thinks they are, newest first, as far as lines allow
        for (size_t i = s->m.comps.size(); i-- > 0 && g.n + s->m.comps[i].def->nedge <= kMaxLines - 12;)
            add_part_outline(g, s->m.anchor, s->m.comps[i].def, s->m.comps[i].R, s->m.comps[i].t, s->m.comps[i].vp, kWhite);
    if (g_markers) {
        const uintptr_t ch = rd(rd(rd(app + kAppLocalPlayer) + 0x90));
        double feet[3];
        memcpy(feet, reinterpret_cast<const double*>(ch + kCharPos), sizeof feet);
        add_box(g, kWorldAxes, feet, 0.25, kYellow);
    }
    publish_ghost(g);
}

// ---- Parts panel (game thread): I frees the cursor and shows every part above the hotbar ----
void save_hotbar() {
    std::string list;
    for (int i = 0; i < 9; ++i) {
        if (i) list += ',';
        list += g_hot_name[i];
    }
    const swml_result r = swml4::set("hotbar", swml_json::Value(list));
    swlog("hotbar %s: %s", r == SWML_OK ? "saved" : "NOT saved (kept for this session)", list.c_str());
}
// A panel drag in progress (game thread): the part (index into kParts) or hotbar slot (1..9) it started on.
int g_drag_part = -1, g_drag_slot = 0;
int g_drag_tool = -1, g_tool_hit = -1; // ... or the tool's button, and the one just clicked (step() acts on it)
void end_drag() { g_drag_part = -1, g_drag_slot = 0, g_drag_tool = -1, g_hud_drag.store(-1); }
void chips_search(const char* q);
bool take_chip(int item);
void set_panel(bool on) {
    if (on && !(g_cursor_hooked && g_mode)) return;
    if (on == g_panel) return;
    if (on) show_help(false);
    if (!on) close_props(), close_files();
    g_panel = on;
    if (on) g_eraser = false;
    if (on && g_can) end_stroke(), load_palette();
    if (on && !g_can) read_chips(), shop::list(), g_chip_price.store(money::part_cost(chips::def(1, 1)));
    g_panel_want.store(on);
    g_panel_show.store(on);
    end_drag();
    g_search_focus.store(false);
    std::lock_guard<std::mutex> lk(g_pev_mu);
    g_pev.clear(); // nothing from before it opened (or after it closed) counts
    g_skeys.clear();
}
// Parts from mods came or went, or another player's host has others: the panel's order, the search and the keys follow.
void set_search(const char* q);
void mods_changed() {
    if (g_dedicated) return;
    if (auto v = modpool::order(); v.size() != part_order()->size()) {
        std::lock_guard<std::mutex> lk(g_order_mu);
        g_order = std::make_shared<const std::vector<uint16_t>>(std::move(v));
    }
    const int scroll = g_panel_scroll.load(), pick = g_drawer_pick.load();
    std::string q;
    {
        std::lock_guard<std::mutex> lk(g_search_mu);
        q = g_search;
    }
    set_search(q.c_str());
    g_panel_scroll.store(scroll), g_drawer_pick.store(pick);
    if (g_drag_part >= parts::kPartCount && g_drag_part < parts::kAll && mod_part(parts::at(g_drag_part).stem) != &parts::at(g_drag_part)) end_drag();
    for (int i = 0; i < 9; ++i) {
        const parts::PartDef* d = parts::find(g_hot_name[i]);
        if (!d && !g_hot_name[i].empty()) d = mod_part(g_hot_name[i]);
        g_hotbar[i] = d;
        g_hud_icon[i].store(parts::index_of(d));
        g_hud_gone[i].store(!d && !g_hot_name[i].empty());
    }
    if (g_held >= parts::kPartCount) // another version of it? (Gone: it stays in hand, the list may still be coming; part_allowed refuses it.)
        if (const parts::PartDef* d = mod_part(parts::at(g_held).stem)) g_held = parts::index_of(d), g_hud_held.store(g_held);
}
// The search: every word must be in the part's name or definition name (any case). Game thread.
void set_search(const char* q) {
    {
        std::lock_guard<std::mutex> lk(g_search_mu);
        snprintf(g_search, sizeof g_search, "%s", q);
    }
    char words[sizeof g_search];
    snprintf(words, sizeof words, "%s", q);
    for (int i = 0; i < parts::count(); ++i) {
        std::string name = parts::at(i).name, stem = parts::at(i).stem;
        if (const modpool::Part* p = modpool::part(i)) { // (an md5 isn't a name) also found by its tags, its mod and "mods"
            name += " " + p->s.tags + " " + p->s.mod + " mods";
            if (modparts::is_id(stem)) stem.clear();
        }
        for (char& ch : name) ch = char(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
        bool ok = true;
        for (const char* w = words; *w && ok;) {
            while (*w == ' ') ++w;
            const char* e = w;
            while (*e && *e != ' ') ++e;
            if (e > w) {
                const std::string_view word(w, size_t(e - w));
                ok = name.find(word) != std::string::npos || stem.find(word) != std::string::npos;
            }
            w = e;
        }
        g_part_match[i].store(ok ? 1 : 0);
    }
    chips_search(q);
    g_drawer_pick.store(-1);
    g_panel_scroll.store(0);
}
void put_in_slot(int slot, int part) { // slot 1..9, part = index into kParts; selects the slot
    if (slot < 1 || slot > 9 || !parts::valid(part)) return;
    const bool same = g_hotbar[slot - 1] == &parts::at(part);
    g_hotbar[slot - 1] = &parts::at(part), g_hot_name[slot - 1] = parts::at(part).stem;
    g_hud_gone[slot - 1].store(false);
    g_hud_icon[slot - 1].store(part);
    select_slot(slot);
    if (!same) save_hotbar(); // at once (one settings write per change), so a crash or quit loses nothing
}
void swap_slots(int a, int b) { // 1..9 each; selects b (where the dragged part went)
    std::swap(g_hotbar[a - 1], g_hotbar[b - 1]), std::swap(g_hot_name[a - 1], g_hot_name[b - 1]);
    const bool gone = g_hud_gone[a - 1].load();
    g_hud_gone[a - 1].store(g_hud_gone[b - 1].load()), g_hud_gone[b - 1].store(gone);
    const int ia = g_hud_icon[a - 1].load();
    g_hud_icon[a - 1].store(g_hud_icon[b - 1].load());
    g_hud_icon[b - 1].store(ia);
    select_slot(b);
    save_hotbar();
}
// One tick of panel input: left button presses/releases (in order, with where they were), a digit key, the wheel.
//  - a part pressed and released on the same part: it goes in hand (no hotbar key) and the panel closes;
//  - a part dragged onto a hotbar slot: it goes on that key;
//  - a tool's button clicked: g_tool_hit, for step();
//  - a slot clicked: selected; a slot dragged onto another: the two swap;
//  - a drawer clicked in the list on the left: the grid scrolls to it;
//  - a digit with the cursor over a part: the part goes on that key;
//  - the wheel scrolls the grid.
// Returns true if the digit or wheel was used here (so it doesn't also change the slot the normal way).
bool panel_step(const std::vector<PanelEv>& evs, int digit, int wheel, const std::vector<int>& skeys) {
    const int w = g_win_w.load(), h = g_win_h.load();
    if (w <= 0 || h <= 0) return false;
    if (!skeys.empty()) { // search box typing
        char q[sizeof g_search];
        {
            std::lock_guard<std::mutex> lk(g_search_mu);
            memcpy(q, g_search, sizeof q);
        }
        size_t n = strlen(q);
        const size_t was = n;
        bool changed = false;
        for (const int c : skeys) {
            if (c == -3) g_search_focus.store(false);
            else if (c == -2) changed |= n > 0, n = 0;
            else if (c == -1) changed |= n > 0, n = n ? n - 1 : 0;
            else if (c > 0 && n + 1 < sizeof q) q[n++] = char(c), changed = true;
            q[n] = 0;
        }
        if (changed || n != was) set_search(q);
    }
    Layout L = layout(w, h, g_panel_scroll.load());
    bool used = false;
    if (wheel && in_card(L, float(g_cur_x.load()), float(g_cur_y.load()))) {
        g_card_scroll.store(std::clamp(g_card_scroll.load() - wheel * int(51 * L.k), 0, g_card_max.load()));
        used = true;
    } else if (wheel) { // wheel up (positive) scrolls up, two rows a notch
        const int to = L.scroll - wheel * int(2 * (L.C + L.cg));
        g_panel_scroll.store(to < 0 ? 0 : to > L.max_scroll ? L.max_scroll : to);
        L = layout(w, h, g_panel_scroll.load());
        used = true;
    }
    for (const PanelEv& e : evs) {
        const float x = float(e.x), y = float(e.y);
        const int part = part_at(L, x, y), slot = slot_at(L, x, y);
        if (e.down) {
            end_drag();
            if (in_search(L, x, y)) { // focus the box; its x clears it
                g_search_focus.store(true);
                bool has;
                {
                    std::lock_guard<std::mutex> lk(g_search_mu);
                    has = g_search[0] != 0;
                }
                if (has && x >= L.sx + L.sw - 24 * L.k) set_search(""), L = layout(w, h, 0);
                continue;
            }
            g_search_focus.store(false); // a click anywhere else ends typing
            if (const int r = drawer_at(L, x, y); r >= 0) { // jump to that drawer
                const int to = int(L.cat_top[r]);
                g_panel_scroll.store(to > L.max_scroll ? L.max_scroll : to);
                g_drawer_pick_at.store(g_panel_scroll.load()), g_drawer_pick.store(L.cat[r]);
                L = layout(w, h, g_panel_scroll.load());
                continue;
            }
            if (g_drag_tool = tool_at(L, x, y); g_drag_tool >= 0) continue;
            if (part >= 0) g_drag_part = part, g_hud_drag.store(part);
            else if (slot && g_hotbar[slot - 1]) g_drag_slot = slot, g_hud_drag.store(parts::index_of(g_hotbar[slot - 1]));
            else if (slot) g_drag_slot = slot; // an empty slot: only a click (select), nothing to carry
            g_drag_x0.store(e.x), g_drag_y0.store(e.y);
            continue;
        }
        const int from_part = g_drag_part, from_slot = g_drag_slot, from_tool = g_drag_tool;
        end_drag();
        if (from_tool >= 0) {
            if (tool_at(L, x, y) != from_tool) continue;
            g_tool_hit = from_tool;
            return true;
        }
        if (from_part >= 0) {
            const bool chip_c = from_part >= parts::kAll;
            if (slot && chip_c) say("microcontrollers can't be kept on a key yet: click one to take it in hand");
            else if (slot) put_in_slot(slot, from_part);
            else if (part == from_part && chip_c) {
                if (!take_chip(from_part)) continue;
                set_panel(false);
                return true;
            } else if (part == from_part) {
                g_held_chip = nullptr;
                g_held = from_part;
                g_hud_held.store(from_part);
                set_panel(false); // in hand: ready to place
                return true; // swallow a wheel notch or digit of the same tick: they would drop it again
            }
        } else if (from_slot) {
            if (slot == from_slot) select_slot(slot);
            else if (slot && g_hotbar[from_slot - 1]) swap_slots(from_slot, slot);
        }
    }
    if (digit) {
        const int part = part_at(L, float(g_cur_x.load()), float(g_cur_y.load()));
        if (part >= 0) {
            if (part >= parts::kAll) say("microcontrollers can't be kept on a key yet: click one to take it in hand");
            else put_in_slot(digit, part);
            return true;
        }
    }
    return used;
}
#include "props_tool.inc"
#include "workshop.inc"
#include "files.inc"
#include "chips_hand.inc"

// ---- The game's own part definitions (game thread): thumbnails and career locks, see kCatalogChecks ----
bool g_catalog_ok = false;             // kCatalogChecks passed
const uint8_t* g_part_def[parts::kAll] = {}; // each part's game definition, nullptr not found
uint64_t g_defs_sig = 0;               // of the list g_part_def was filled from (filled again when it changes), 0 none
// Another list, another number: the records' addresses and names. (Address and length of the list alone can come back in the
// next world, with other records in it.)
uint64_t defs_signature(const Ring* r, bool addresses = true) { // without them: only which parts there are
    uint64_t h = 0xcbf29ce484222325;
    const auto add = [&](uint64_t v) { h = (h ^ v) * 0x100000001b3, h ^= h >> 29; };
    add(r->count);
    for (uint32_t i = 0; i < r->count; ++i) {
        const auto* d = static_cast<const uint8_t*>(r->data[(r->head + i) % r->cap]);
        if (addresses) add(reinterpret_cast<uintptr_t>(d));
        if (!d) continue;
        const char* name = *reinterpret_cast<const char* const*>(d + kDefName);
        const uint32_t len = *reinterpret_cast<const uint32_t*>(d + kDefNameLen);
        add(len);
        if (name && len <= 80)
            for (uint32_t k = 0; k < len; ++k) add(static_cast<uint8_t>(name[k]));
    }
    return h ? h : 1;
}
namespace mods { void reset(); void own_list(); void read(const std::vector<uint64_t>& at); }
bool g_vis_from_host = false; // a remote player: which parts are unlocked comes from the host's career (PERMS)
void clear_host_locks() {
    if (!g_vis_from_host) return;
    g_vis_from_host = false;
    mods::own_list();
    for (int i = 0; i < parts::kAll; ++i) g_part_vis[i].store(i < parts::kPartCount); // until this game's own career is read again
    g_catalog_next = 0;
}
bool g_catalog_failed = false;
void catalog_reset() { // the records go with the world
    memset(g_part_def, 0, sizeof g_part_def);
    g_defs_sig = 0, g_catalog_next = 0, g_catalog_failed = false;
    money::clear_costs();
    for (auto& t : g_part_tex) t.store(0);
    mods::reset();
}
void apply_host_locks(const std::vector<uint8_t>& unlocked) {
    if (unlocked.empty()) return;
    for (int i = 0; i < parts::kPartCount; ++i)
        g_part_vis[i].store(size_t(i / 8) < unlocked.size() && (unlocked[size_t(i / 8)] >> (i % 8) & 1) ? 1 : 0);
    g_vis_from_host = true;
}
std::unordered_map<std::string_view, int> g_by_stem; // stem -> index into kParts (setup)
// Reads the definitions once (again if the game changed its list), then every second: the thumbnails' GL names
// (they appear as the game renders them) and which parts the career hides. A fault: game thumbnails and locks off
// (every part shown, text tiles) until it works again, tried every 10 s. On a dedicated server a part it doesn't know, or
// a fault, means not allowed.
uintptr_t defs_scene(uintptr_t app) {
    const uintptr_t ed = g_dedicated ? 0 : rd(app + kAppEditor);
    return g_dedicated ? app + kAppScene : ed ? rd(ed + kEdScene) : 0;
}
// The list, if it is another one than last time. 0: there is none yet; 1: as before; 2: another one, now in `at` (room for
// `most`); -1: a fault.
int fetch_defs(uintptr_t app, uint64_t* at, uint32_t most, uint32_t& n) {
    __try {
        const uintptr_t scene = defs_scene(app);
        if (!scene) return 0;
        const auto* ring = reinterpret_cast<const Ring*>(scene + g_addr.scene_defs + kDefMgrRing);
        if (!ring->data || !ring->cap || ring->count < 100 || ring->count > most || ring->count > ring->cap) return 0;
        const uint64_t sig = defs_signature(ring);
        if (sig == g_defs_sig) return 1;
        n = ring->count;
        for (uint32_t i = 0; i < n; ++i) at[i] = reinterpret_cast<uint64_t>(ring->data[(ring->head + i) % ring->cap]);
        g_defs_sig = sig;
        return 2;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
bool note_defs(const std::vector<uint64_t>& at) {
    __try {
        memset(g_part_def, 0, sizeof g_part_def);
        money::clear_costs();
        int found = 0;
        for (size_t i = 0; i < at.size(); ++i) {
            const uint8_t* d = reinterpret_cast<const uint8_t*>(at[i]);
            if (!d) continue;
            const char* name = *reinterpret_cast<const char* const*>(d + kDefName);
            const uint32_t len = *reinterpret_cast<const uint32_t*>(d + kDefNameLen);
            if (!name || len == 0 || len > 80 || name[len] != 0) continue;
            money::note_def(name, len, d);
            const auto it = g_by_stem.find(std::string_view(name, len));
            if (it != g_by_stem.end() && !g_part_def[it->second]) g_part_def[it->second] = d, ++found;
        }
        swlog("game definitions: %zu, %d of our %d parts found", at.size(), found, parts::kPartCount);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool read_states(uintptr_t app) {
    const uintptr_t base = game_base();
    __try {
        const uint8_t* settings = reinterpret_cast<SettingsFn>(base + g_addr.settings_fn)();
        const bool all_unlocked = settings && settings[kSetAllUnlocked];
        int tex = 0, hidden = 0;
        for (int i = 0, n = parts::count(); i < n; ++i) {
            const uint8_t* d = g_part_def[i];
            const bool mod = i >= parts::kPartCount;
            if (!d) {
                if (!g_vis_from_host) g_part_vis[i].store(g_dedicated || mod ? 0 : 1);
                if (mod) g_part_tex[i].store(0);
                continue;
            }
            // (the workbench always lets parts of type 0x25 through: the host's spawn check 0x7e8278)
            const bool vis = !d[kDefHidden] && (d[kDefUnlocked] || all_unlocked || *reinterpret_cast<const uint32_t*>(d + kDefType) == 0x25) &&
                             !(mod && *reinterpret_cast<const uint64_t*>(d + money::kDefFlags) & defs::kNotListed);
            if (!mod || !g_vis_from_host) money::g_cost[i].store(money::cost_from_def(d)); // (else the host says)
            if (!g_vis_from_host) g_part_vis[i].store(vis ? 1 : 0);
            if (!mod) hidden += !vis;
            if (g_dedicated) continue; // no pictures there
            uint32_t gl = 0;
            const uintptr_t t = rd(uintptr_t(d) + kDefThumb);
            if (t && rd(t) == base + kVtThumbTarget) {
                const uintptr_t r = rd(t + 8);
                if (r && rd(r) == base + kVtResTarget) gl = rdv<uint32_t>(r + kResGlName);
            }
            g_part_tex[i].store(gl);
            tex += gl != 0;
        }
        if (!g_dedicated) {
            const uintptr_t ed = rd(app + kAppEditor);
            g_pics_drawn.store(ed && rdv<uint8_t>(ed + kPicsDone) == 1);
        }
        static int last_tex = -1, last_hidden = -1;
        if (tex != last_tex || hidden != last_hidden) {
            last_tex = tex, last_hidden = hidden;
            swlog("parts: %d game thumbnails, %d hidden (career locks%s)", tex, hidden, all_unlocked ? ", all unlocked" : "");
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void refresh_catalog(uintptr_t app) {
    if (!g_catalog_ok || (GetTickCount64() < g_catalog_next && (g_catalog_failed || !money::g_def_cost.empty()))) return;
    g_catalog_next = GetTickCount64() + 1000;
    static std::vector<uint64_t> buf(20000);
    uint32_t n = 0;
    const int got = fetch_defs(app, buf.data(), uint32_t(buf.size()), n);
    if (!got) return;
    bool ok = got > 0;
    if (got == 2) {
        const std::vector<uint64_t> at(buf.begin(), buf.begin() + n);
        ok = note_defs(at);
        if (ok) mods::read(at), coop::kinds_again(); // (the prices were cleared)
    }
    if (ok && read_states(app)) {
        if (g_catalog_failed) g_catalog_failed = false, swlog("the game's part definitions can be read again");
        return;
    }
    g_catalog_next = GetTickCount64() + 10000;
    g_defs_sig = 0;
    memset(g_part_def, 0, sizeof g_part_def);
    money::clear_costs(); // (nothing can be placed where it would cost money)
    for (int i = 0; i < parts::kAll; ++i) {
        if (!g_vis_from_host) g_part_vis[i].store(g_dedicated || i >= parts::kPartCount ? 0 : 1);
        g_part_tex[i].store(0);
    }
    coop::kinds_again();
    if (!g_catalog_failed) swlog("reading the game's part definitions faulted: %s until it works again", g_dedicated ? "no part can be placed" : "game thumbnails and career locks off");
    g_catalog_failed = true;
}
#include "mods.inc"
void mods_setting(bool on) { mods::g_on = on; }
void mods_from_host(std::unordered_map<std::string, int> list) { mods::from_host(std::move(list)); }
bool part_allowed(const parts::PartDef* def) { // not hidden by the career (see refresh_catalog)
    return def && (chips::is_chip(def) || (known(def) && g_part_vis[parts::index_of(def)].load() != 0)); // (no research for a microcontroller)
}

bool all_parts_open() { // no research in this world
    __try {
        const uint8_t* s = reinterpret_cast<SettingsFn>(game_base() + g_addr.settings_fn)();
        return s && s[kSetAllUnlocked];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool def_open(const uint8_t* d) {
    __try {
        const uint8_t* s = reinterpret_cast<SettingsFn>(game_base() + g_addr.settings_fn)();
        return (s && s[kSetAllUnlocked]) || d[kDefUnlocked] || (*reinterpret_cast<const uint64_t*>(d + money::kDefFlags) & 0x880) ||
               *reinterpret_cast<const uint32_t*>(d + kDefType) == 0x25;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// Any part of the game by its name in a vehicle file, as the workbench's own lock check sees it (0x837790: a moving half,
// a part that is never charged for and type 0x25 are always open).
DefState def_state(const std::string& name) {
    const auto it = money::g_def_at.find(name.empty() ? "01_block" : name);
    if (it == money::g_def_at.end()) return money::g_def_at.empty() ? DefState::locked : DefState::none;
    return def_open(it->second) ? DefState::open : DefState::locked;
}

// The host's builds, every tick.
void host_builds(const Host& host) {
    retry_mod_left();
    removals::watch(host.app + kAppScene);
    for (auto& s : g_sessions) {
        watch_copies(host, *s);
        flush_respawn(host, *s);
    }
    leaving::tick(host);
}

// One game tick: `host_role` from the host tick (single player, listen host: the sessions and the network host run
// here too), else from the client pump (a remote player: only its player side and its network client).
void step(uintptr_t app, void* a, void* net, bool host_role) {
    // A different world (another save, a reload, back from the menu, host <-> client): our ids mean nothing there.
    const uintptr_t lp = rd(app + kAppLocalPlayer);
    if (g_world_app && (app != g_world_app || lp != g_world_lp || host_role != coop::g_cl.host_role)) {
        forget_build("the world changed");
        set_mode(false);
    }
    if (host_role != coop::g_cl.host_role || !g_world_app)
        swlog("role: %s", host_role ? "host (single player or listen host)" : "remote player");
    g_world_app = app, g_world_lp = lp;
    coop::g_cl.host_role = host_role;
    if (host_role) clear_host_locks();
    const Host host{app, a, net};
    if (host_role) host_builds(host);
    if (host_role) {
        coop::host_tick(host); // requests in (they change sessions), changes and replies out
    }
    coop::client_tick(uintptr_t(net)); // this player's replicas and answers
    send_late_wire();
    watch_move();
    save_tick();
    // game thumbnails and career locks, once a second (the host also needs the locks for other players' requests)
    if (g_mode || !g_sessions.empty() || coop::remotes_present() || coop::kinds_missing()) refresh_catalog(app);

    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    // Keys only in the world: not in the editor (Delete etc. are editor keys there) or while a state change is pending.
    bool focused = pid == GetCurrentProcessId() && !chat_open() && in_simulation(app);
    if (focused) {
        const uintptr_t base = rd(app + kAppCtx);
        if (!base || rdv<uint8_t>(base + 0x38 + kCtxUiBlock)) focused = false; // a game menu has the input
    }
    bool p = pressed(0, g_vk_place, focused), u = pressed(1, g_vk_undo, focused), r = pressed(2, g_vk_release, focused);
    // One of them set to Z or Y: with Ctrl it is the undo / redo key (see key_detour), not that one.
    if (g_mode && g_input_hooked && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && !(GetAsyncKeyState(VK_MENU) & 0x8000)) {
        auto zy = [](uint32_t k) { return k == 'Z' || k == 'Y'; };
        p = p && !zy(g_vk_place), u = u && !zy(g_vk_undo), r = r && !zy(g_vk_release);
    }
    // Typing in the panel's search box: these keys are text or its editing keys (Delete clears), not build actions.
    // They are still polled above, so a key held when typing ends doesn't fire late.
    if (g_panel && g_search_focus.load()) p = u = r = false;
    // What the input callbacks took since the last tick (always drained, so nothing old fires later).
    // Clicks: one per tick (the aim is read again for the next); everything is dropped when build mode isn't taking input.
    const bool taking = g_mode && focused;
    // While a request is on its way a click waits for its answer (at most one of each button kept).
    const bool waiting = coop::busy() || coop::unsent();
    if (g_can && u) push_act(Act::undo), u = false; // (in order with the strokes)
    if (g_can && p) p = false, say("put the spray can away to place parts");
    if (g_wire && u) push_act(Act::undo), u = false; // (in order with the clicks)
    if (g_wire && p) p = false, say("put the wiring tool away to place parts");
    if (g_move && u) push_act(Act::undo), u = false;
    if (props_on() && u) push_act(Act::undo), u = false;
    if (g_move && p) p = false, say("put the move arrows away to place parts");
    int queued[2] = {0, 0}, front = -1; // clicks not taken yet, and the button of the first
    // The next key to act, if every click made before it has been taken: later clicks wait for it.
    ActEv act{};
    bool first = false;
    {
        std::lock_guard<std::mutex> lk(g_act_mu);
        if (!taking) g_presses.clear(), g_acts.clear();
        for (size_t i = 0; i < g_presses.size();) {
            if (waiting && queued[g_presses[i].btn]) g_presses.erase(g_presses.begin() + ptrdiff_t(i));
            else ++queued[g_presses[i++].btn];
        }
        if (!g_presses.empty()) front = g_presses.front().btn;
        if (!g_acts.empty()) act = g_acts.front(), first = g_presses.empty() || int32_t(g_presses.front().n - act.after) > 0;
    }
    // The button of a press being followed (g_hold): still down, or done (let go, maybe pressed again since). Its press is
    // finished before the next click is taken.
    const bool held = g_hold.btn >= 0 && !g_hold.up && g_down[g_hold.btn].load() && !queued[g_hold.btn];
    const bool done = g_hold.btn >= 0 && !held;
    bool lmb = false, rmb = false, y = false, pick_it = false, act_props = false, act_files = false;
    int slot = 0, wheel = 0, era = 0;
    // Undo and redo go one at a time, after the last answer and a finished drag; on a drag still held they cancel it.
    const bool step_back = act.what == Act::undo || act.what == Act::redo || ((g_can || g_wire || g_move) && act.what == Act::pick);
    // (The can waits for a finished drag too, or putting it in hand would drop that part.)
    if (first && step_back) end_stroke();
    if (first && !((act.what == Act::can || act.what == Act::wire || act.what == Act::move || act.what == Act::props || act.what == Act::files) && done) && (!step_back || (!p && !u && !r && (held || (!waiting && !done))))) {
        {
            std::lock_guard<std::mutex> lk(g_act_mu);
            act = g_acts.front(), g_acts.erase(g_acts.begin());
        }
        switch (act.what) {
        case Act::slot: slot = act.v; break;
        case Act::wheel: wheel = act.v; break;
        case Act::pick: pick_it = true; break;
        case Act::eraser: era = 1; break;
        case Act::undo: u = true; break;
        case Act::redo: y = true; break;
        case Act::can: if (props_on()) set_panel(false);
            set_wire(false), set_move(false), set_can(!g_can); break;
        case Act::wire: set_move(false), set_wire(!g_wire); break;
        case Act::move: set_move(!g_move); break;
        case Act::props: act_props = true; break;
        case Act::files: act_files = true; break;
        case Act::help: {
            const bool to = !g_help;
            set_panel(false), show_help(to);
            break;
        }
        }
    }
    if (taking && !done && !first) {
        // A press that is followed starts at once, where it was aimed, also while a request is on its way (it is sent when
        // let go, after that one's answer). Parts that don't drag are sent on the press, so that waits.
        const parts::PartDef* d = cur_def();
        const bool follow = my_session() != nullptr;
        lmb = (!waiting || held || (follow && (g_eraser || (d && parts::ex(d).drag)))) && front == 0;
        rmb = (!waiting || held || follow) && front == 1;
        if (g_can) lmb = front == 0 && !(coop::busy() && coop::g_cl.pend.op == Op::eyedrop), rmb = !waiting && front == 1; // (a colour being taken comes first)
        if (g_move) lmb = !waiting && front == 0, rmb = front == 1;
        if (g_wire) lmb = front == 0 && !coop::g_cl.late, rmb = front == 1; // (aimed now, sent when it can be: connect)
        if (lmb || rmb) {
            std::lock_guard<std::mutex> lk(g_act_mu);
            g_presses.erase(g_presses.begin());
        }
        if (GetTickCount64() < g_no_click_until) lmb = rmb = false;
    }
    int esc = g_in_esc.exchange(0);
    if (g_hud_help.load() && taking) { // what comes first closes the card, a click, Esc or the place key does no more than that
        const bool tool = g_can || g_wire || g_move || act_props || act_files || pick_it || g_panel || load_on();
        if (lmb || rmb || p || esc || r || g_in_inv.load() || (tool && !g_help_tool)) {
            show_help(false);
            lmb = rmb = p = false, esc = 0;
        }
    }
    const int rot[3] = {g_in_rot[0].exchange(0), g_in_rot[1].exchange(0), g_in_rot[2].exchange(0)};
    const int inv = g_in_inv.exchange(0), mir_at = g_in_mirror_at.exchange(0);
    int flip = 0, mir = g_in_mirror.exchange(0);
    for (int k = 0; k < 3; ++k) flip ^= (g_in_flip[k].exchange(0) & 1) << k;
    std::vector<PanelEv> pev;
    std::vector<int> skeys;
    {
        std::lock_guard<std::mutex> lk(g_pev_mu);
        // An undo goes before what is done in the settings panel after it, or it would take that back.
        if (!(props_on() && ((first && step_back) || u || y))) pev.swap(g_pev), skeys.swap(g_skeys);
    }

    View view;
    const bool have_view = (g_mode || p || u || r || (g_force_ask.vid && g_prev[1])) && focused && read_view(app, view);
    g_hud_help.store(g_help && have_view); // (its keys go to the game while you sit: hidden until you are on foot again)
    // Arm (or disarm) the input callbacks: only in build mode, with the game focused, on foot.
    g_capture_until.store(g_mode && have_view && g_input_hooked ? GetTickCount64() + kCaptureMs : 0);
    // The panel only lives while build mode takes input (on foot, focused, input armed) and the game wants mouse look
    // (not one of its menus): otherwise the cursor relocks and its key / Esc / clicks go to the game, so close it at once.
    if (g_panel && !(g_mode && have_view && g_input_hooked && g_game_look.load())) set_panel(false);
    if (taking) g_hud_until.store(GetTickCount64() + 500);
    // A button held on the build: the end follows the aim. Dropped when the input or the build goes, or another action comes.
    if (g_hold.btn >= 0) {
        const Replica* ms = my_session();
        const bool gone = !taking || !have_view || g_panel || !ms || ms->id != g_hold.session;
        if (done && !g_hold.up) g_hold.up = GetTickCount64(), g_hold.sym = ms ? cur_sym(ms) : geo::Sym{};
        if (gone || r || (held && (p || u || y || esc || lmb || rmb))) {
            drop_hold();
            if (!gone && !r) { // that key or button only cancelled the drag
                if (have_view) update_ghost(app, view);
                return;
            }
        } else if (held) {
            hold_follow(*ms, view);
        } else if (!waiting) { // let go: one request for all of it
            hold_release(*ms);
        }
    }
    if (g_can) { // a stroke: from the press until the button is let go
        const Replica* ms = my_session();
        if (!ms) set_can(false);
        else if (!taking || !have_view || g_panel || r || esc) end_stroke();
        else {
            if (lmb) start_stroke(*ms);
            if (g_stroke.on && g_stroke.session != ms->id) end_stroke();
            if (g_stroke.on) spray_tick(*ms, view);
            if (!g_down[0].load()) end_stroke();
            if (rmb || pick_it) take_color(view);
        }
        lmb = rmb = pick_it = false;
        g_hud_spraying.store(g_stroke.on);
    }
    if (g_wire) {
        const Replica* ms = my_session();
        if (!ms && !g_my_session) set_wire(false);
        else if (!ms || !taking || !have_view || g_panel) drop_wire_pick();
        else {
            wire_input(*ms, view, lmb, rmb, pick_it && g_ctrl_pick, wheel);
            if (era) next_kind();
            if (slot) set_wire(false); // back to placing, with that part
            if (inv % 2) set_wire(false); // (the panel opens below)
        }
        lmb = rmb = pick_it = false, era = 0, wheel = 0, flip = 0;
    }
    if (g_move) {
        const Replica* ms = my_session();
        const bool dragging = g_mv.axis >= 0;
        if (!ms && !g_my_session) set_move(false);
        else if (!ms || !taking || !have_view || g_panel) g_mv.axis = -1, g_mv.steps = 0;
        else {
            move_input(*ms, view, lmb, rmb && !dragging, dragging && (rmb || esc || u || y || r || slot || inv % 2));
            if (slot || inv % 2) set_move(false); // back to placing (the panel opens below)
        }
        lmb = rmb = pick_it = false, era = 0, wheel = 0, flip = 0;
        if (dragging) u = y = false;
        if (dragging && esc && taking) { // it only stopped the drag
            if (have_view) update_ghost(app, view);
            return;
        }
    }
    if (load_on()) { // a loaded vehicle in hand: aim, turn, click
        if (my_session() || g_my_session) drop_load(); // (a build opened meanwhile: this load, or one the host still had)
        else if (taking && have_view && !g_panel) {
            if (rmb || esc) {
                if (load_placed()) say("the host is placing it already");
                else drop_load(), say("the vehicle was put away");
                esc = 0;
            } else if (lmb || p) {
                place_load(host, view);
            } else {
                for (int k = 0; k < 3; ++k) g_load.turn = (g_load.turn + rot[k]) & 3;
                if (wheel) g_load.lift = std::clamp(g_load.lift + wheel, -40, 200);
                if (slot || inv % 2) drop_load(); // back to placing parts (the panel opens below)
            }
        }
        lmb = rmb = pick_it = p = u = y = false, era = 0, wheel = 0, flip = 0;
    }
    if (g_mode) {
        chip_tick();
        shop::tick();
        if (have_view) update_ghost(app, view);
        else publish_ghost(Ghost{});
    }
    g_hud_eraser.store(g_eraser);
    g_hud_build.store(my_session() != nullptr);

    if (g_mode && focused) {
        if (act_props) {
            if (props_on()) set_panel(false);
            else if (have_view && taking) open_props(view);
        }
        if (act_files) {
            if (files_on()) set_panel(false);
            else if (have_view && taking) open_files();
        }
        if (inv % 2) set_panel(!g_panel);
        if (g_panel && esc) { // Esc closes the panel first
            set_panel(false);
            if (!u && !y) return;
            esc = 0;
        }
        if (g_wire && g_wsel.on && esc) { drop_wire_pick(); return; } // ... and lets go of the picked node
        if (esc) {
            if (const Replica* ms = my_session(); ms && (coop::busy() || coop::unsent() || !coop::g_cl.synced)) {
                coop::defer_flush(ms->id); // after the answer on its way (the host ignores it if nothing is pending)
            } else if (ms) { // respawn now: you may walk on it next
                bool stale = !ms->removed.empty() || !ms->img.sprayed.empty() || g_wired_here;
                for (const Comp& c : ms->m.comps) stale = stale || c.pending;
                if (stale) {
                    Req q{Op::flush};
                    q.session = ms->id;
                    send(q);
                }
            }
            set_mode(false);
            say("build mode off (Insert to go back in; End still releases)");
            return;
        }
        if (props_on()) {
            props_step(pev, wheel, skeys, u || y);
            wheel = 0;
        }
        if (files_on()) {
            files_step(pev, wheel, skeys);
            wheel = 0, slot = 0, u = y = false;
        }
        const bool used = g_panel && !props_on() && !files_on() && (g_can ? color_step(pev, slot, skeys) : panel_step(pev, slot, wheel, skeys));
        if (const int tool = std::exchange(g_tool_hit, -1); tool >= 0) {
            set_wire(false), set_move(false);
            switch (tool) {
            case kToolCan: set_can(true); break;
            case kToolWire: set_wire(true); break;
            case kToolMove: set_move(true); break;
            case kToolMirror: mir = 1, set_panel(!my_session()); break;
            case kToolFiles: open_files(); break;
            case kToolHelp: set_panel(false), show_help(true); break;
            }
            if (!g_panel) g_no_click_until = GetTickCount64() + 400; // the second click of a double click isn't one on the build
        }
        if (g_can) {
            if ((slot || wheel) && !used) light_color(slot ? slot : ((g_can_slot - 1 - wheel) % 9 + 9) % 9 + 1);
            if (era && !g_panel) g_can_width = (g_can_width + 1) % 4, g_hud_width.store(g_can_width);
            if ((rot[0] & 1) && !g_panel) set_soft(!g_can_soft);
            era = 0, flip = 0;
        } else if ((slot || wheel) && !used) // wheel up = previous slot; from a part in hand, the wheel starts at the lit slot
            select_slot(slot ? slot : g_held >= 0 || g_held_chip ? g_slot : ((g_slot - 1 - wheel) % kSlots + kSlots) % kSlots + 1);
        const bool still = g_hold.btn < 0 || g_hold.up; // no button held on the build
        // Middle click: another of the part you look at, unturned (as the workbench's Ctrl + left click; pick_rotation=1 keeps
        // its turn).
        if (pick_it && still && have_view) pick_part(view);
        if (era && still && !g_panel) {
            if (g_eraser || g_my_session) g_eraser = !g_eraser;
            else say("the eraser needs a build: place the first part");
        }
        // U / I / O: the next part mirrored along its own x / y / z
        if (still) g_flip ^= uint8_t(flip);
        // J / K / L: a quarter turn of the next part about the build's x (right) / y (up) / z (forward) axis, the way the
        // workbench turns it
        static constexpr int kTurn[3][9] = {{1, 0, 0, 0, 0, -1, 0, 1, 0}, {0, 0, 1, 0, 1, 0, -1, 0, 0}, {0, -1, 0, 1, 0, 0, 0, 0, 1}};
        for (int k = 0; k < 3 && !g_can && !g_wire && !g_move; ++k)
            for (int i = 0; !load_on() && i < (rot[k] & 3) && (g_hold.btn < 0 || g_hold.up); ++i) rot_mul(kTurn[k], g_rot, g_rot);
        if (mir || mir_at) {
            static const char* const kWhat[] = {"mirror off", "mirror left / right (red plane)", "mirror up / down (green plane)", "mirror front / back (blue plane)"};
            const Replica* ms = my_session();
            Pick pk;
            if (!ms) {
                say("the mirror needs a build: place the first part");
            } else if (mir) {
                cur_sym(ms); // (starts over for another build)
                g_mirror.mode = (g_mirror.mode + mir) % 4;
                g_hud_mirror.store(g_mirror.mode);
                say(g_mirror.mode ? "%s: the key again for the next one, the other key puts it through the part you look at" : "%s", kWhat[g_mirror.mode]);
            } else if (!cur_sym(ms).mode) {
                say("turn the mirror on first");
            } else if (have_view && pick(ms->m, view.eye, view.dir, pk)) {
                g_mirror.c2[g_mirror.mode - 1] = 2 * vax(pk.cell, g_mirror.mode - 1);
                say("mirror plane moved to the block you look at");
            } else {
                say("look at a block of your build to put the mirror plane there");
            }
        }
    }
    join_hint(app, lp, focused && g_game_look.load());
    if (g_mode) g_force_ask = {};
    else if (const uint32_t vid = force_held(app, have_view ? &view : nullptr, g_prev[1], u); vid && !coop::busy() && !coop::unsent()) {
        Req q{Op::scrap};
        q.vid = vid, q.force = true;
        if (send(q)) g_force_ask = {};
        return;
    }
    if (!p && !u && !y && !r && !(g_mode && focused && (lmb || rmb))) return;
    const Replica* me = my_session();
    if (r && !me && !g_my_session) { // (a pull / join is sent from outside build mode)
        if (coop::busy() && (coop::g_cl.pend.op == Op::start || coop::g_cl.pend.op == Op::pull || coop::g_cl.pend.op == Op::join || coop::g_cl.pend.op == Op::load))
            coop::g_cl.release_after_open = true; // the build that is opening is released as soon as it does
        if (g_mode || coop::g_cl.release_after_open) {
            set_mode(false);
            say(coop::g_cl.release_after_open ? "releasing once the host answers" : "build mode off");
        }
        return;
    }
    if (r && !me && g_my_session) { // your build's replica is being fetched again: release it once in step
        coop::defer_release(g_my_session, false);
        set_mode(false);
        say("releasing once the host answers");
        return;
    }
    if (!have_view) { say("only on foot"); return; }
    // One request at a time: the last one's answer is on its way. (A press only starts to be followed: see `follow` above.)
    if ((coop::busy() || coop::unsent()) && !r && !(g_mode && me && !p && !u && (lmb || rmb))) return;
    if (p && !g_mode) {
        const uint32_t says = g_says;
        if (insert_outside(host, view)) set_mode(true, g_says != says);
    } else if (p || (g_mode && lmb)) {
        if (me && p) g_eraser = false, player_place(*me, view);
        else if (me) hold_press(*me, view, 0);
        else if (coop::syncing()) say("waiting for the host (Build Mode co-op)");
        else if (g_eraser && !p) say("nothing left to erase: X goes back to placing");
        else g_eraser = false, player_start(host, view);
    } else if (g_mode && rmb) {
        if (me) hold_press(*me, view, 1);
    } else if (u && !g_mode && aims_at_other_vehicle(host, view, me)) {
        delete_outside(host, view); // outside build mode, on a vehicle that isn't your build: remove it (asks first)
    } else if (u && me) {
        Req q{Op::undo};
        q.session = me->id;
        if (send(q)) g_wired_here = true; // (it may be a wire: Esc then has the copies follow)
    } else if (y && me) {
        Req q{Op::redo};
        q.session = me->id;
        if (send(q)) g_wired_here = true;
    } else if (r && (me || g_mode)) {
        if (me) {
            // A refused release (inside another vehicle) keeps build mode on to show the cells: End again within 3 s
            // forces it. The answer decides (coop::finish_pending).
            const ULONGLONG now = GetTickCount64();
            Req q{Op::release};
            q.session = me->id;
            q.force = coop::g_release_refused && now - coop::g_release_refused <= 3000;
            coop::g_release_refused = 0;
            if (coop::busy() || coop::unsent() || !coop::g_cl.synced) { // after the answer on its way (or once in step again)
                coop::defer_release(me->id, q.force);
                say("releasing once the host answers");
            } else if (send(q)) {
                return;
            }
        }
        set_mode(false); // End always leaves build mode (the only way out if Esc can't be taken from the game)
    }
}

void build_ended_by_other() {
    set_mode(false); // else the next click would start a new build
    {
        std::lock_guard<std::mutex> lk(g_act_mu);
        g_presses.clear(), g_acts.clear();
    }
    say("your build has ended on the host");
}

// The answer to this player's request (r null: none came, or the host is gone).
void coop::finish_pending(bool answered, const wire::WReply* r) {
    const Pending p = g_cl.pend;
    g_cl.pend.active = false;
    if (p.op == Op::set && (!answered || !r || !r->ok)) { // the panel shows what the host has again
        if (answered && r && g_my_session == p.session)
            if (const Replica* me = my_rep(); me && !is_mine(*me)) { g_cl.sets.push_front(std::move(g_cl.sent_set)); return; } // (dropped while away: again after joining it)
    }
    if (p.op == Op::set || p.op == Op::settings || p.op == Op::undo || p.op == Op::redo) props_done(p.op == Op::settings, p.session, answered ? r : nullptr);
    if (p.op == Op::save) save_answer(answered ? r : nullptr);
    if (p.op == Op::load) load_answer(answered ? r : nullptr);
    if (p.op == Op::chip) { chip_answer(answered ? r : nullptr); return; }
    if ((p.op == Op::start || p.op == Op::place) && answered && r && !r->ok && r->value == 1) chip_forgotten(p.vid);
    if (p.op == Op::spray && answered && r && !r->ok && g_my_session == p.session)
        if (const Replica* me = my_rep(); me && !is_mine(*me)) { // dropped from the build while away: again after joining it
            g_cl.coats.push_front(std::move(g_cl.sent_coat)), g_cl.sent_coat = {}, ++g_cl.paint_rev;
            if (g_cl.late) ++g_cl.late_coats;
            return;
        }
    if (p.op == Op::spray) g_cl.sent_coat = {}, ++g_cl.paint_rev; // (what the host painted came before its answer)
    struct ClearFlag { ~ClearFlag() { coop::g_cl.release_after_open = false; } } clear_flag; // only for this answer
    if (!answered || !r) {
        if (p.op == Op::release) set_mode(false);
        if (g_cl.release_after_open && (p.op == Op::start || p.op == Op::pull || p.op == Op::join || p.op == Op::load))
            g_cl.release_on_adopt = GetTickCount64() + 30000; // the host may have opened it: release it if it turns up
        return;
    }
    if (p.quiet) { // the mod's own request (re-joining your build after being away)
        // refused (except "can't see your character yet", which passes): it isn't your build any more
        if (p.op == Op::join && !r->ok && g_my_session == p.session && r->msg.find("can't see your character") == std::string::npos) {
            swlog("net: re-joining session %u refused: %s", g_my_session, r->msg.c_str());
            g_my_session = 0;
            if (g_cl.defer_release == p.session) g_cl.defer_release = 0;
            say("you were away too long: Insert on your build to work on it again");
        }
        return;
    }
    if (p.op == Op::scrap && !p.force && !r->ok && r->value == kCanForce && p.vid) offer_force(p.vid, r->msg.c_str());
    else if (!r->msg.empty()) say("%s", r->msg.c_str());
    // Is that build gone here? In step, and no copy of it here or on its way (the host sends a build before the answer).
    auto gone = [](uint32_t id) { return id && g_cl.synced && !g_reps.count(id) && !g_snaps.count(id); };
    if (!r->ok && g_my_session == p.session && gone(p.session)) g_my_session = 0; // never stuck on a dead build
    switch (p.op) {
    case Op::eyedrop:
        if (r->ok && g_can && p.slot && r->value <= 0xffffff) set_color(p.slot, r->value);
        break;
    case Op::remove: case Op::undo: case Op::redo:
        // Someone else ended the build while this was on its way (see END: it took that end as this player's own).
        if (!r->ok && gone(p.session)) build_ended_by_other();
        break;
    case Op::start: case Op::pull: case Op::join: case Op::load:
        if (!r->ok) break;
        if (gone(r->session)) { // an old answer sent again, and the build has ended since
            swlog("net: session %u opened and ended before its answer came", r->session);
            build_ended_by_other();
            break;
        }
        g_my_session = r->session;
        if (g_cl.release_after_open) { // End came while it was opening
            defer_release(r->session, false);
            say("releasing once the host answers");
        } else if (p.op != Op::start) {
            set_mode(true);
        }
        break;
    case Op::release:
        if (!r->ok && !p.force && !r->clash.empty()) { // stay in build mode to see the cells inside
            if (Replica* me = my_rep_mut()) {
                me->clash.clear();
                for (const auto& v : r->clash) me->clash.push_back({v[0], v[1], v[2]});
                me->clash_until = GetTickCount64() + r->clash_ms;
            }
            g_release_refused = GetTickCount64();
            return;
        }
        set_mode(false);
        break;
    default: break;
    }
}

bool safe_step(uintptr_t app, void* a, void* net, bool host_role) {
    __try {
        step(app, a, net, host_role);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void turn_off_after_fault() {
    events::give_back();
    g_ready = false;
    g_capture_until.store(0);
    g_hud_on.store(false);
    publish_ghost(Ghost{});
    if (g_world_app && !leaving::g_old.empty() && !leaving::safe_remove_all(g_world_app)) swlog("swap: an old vehicle may still be there");
    swlog("a game memory access faulted: Build Mode turns itself off");
    coop::tell_off();
    mod_status("Off: a game memory access faulted (see build_mode.log)");
}
bool authority() { return rdv<uint8_t>(game_base() + coop::kAuthorityRva) != 0; }
void load_host_settings();
#include "server_host.inc"
#include "can_hand.inc"
// The host pump (single player and listen host).
void __fastcall tick_detour(void* app, void* a, void* b, void* net, void* s5, void* s6, void* s7, void* s8) {
    {
        const money::TickScope t(app, net);
        const canhand::Around hand(app, authority());
        g_tick(app, a, b, net, s5, s6, s7, s8);
    }
    if (!g_ready || !app) return;
    if (!authority()) return; // a remote player: the client pump runs it
    if (!safe_step(reinterpret_cast<uintptr_t>(app), a, net, true)) turn_off_after_fault();
}
// The client pump (a remote player in a host's world): see kClientChecks.
TickFn g_client_pump = nullptr;
bool g_client_ok = false, g_client_hooked = false, g_client_in = false;
bool net_state(void* net, uint32_t& state) {
    __try { state = rdv<uint32_t>(reinterpret_cast<uintptr_t>(net) + coop::kNetState); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}
void __fastcall client_pump_detour(void* app, void* a, void* b, void* net, void* s5, void* s6, void* s7, void* s8) {
    {
        const canhand::Around hand(app, net && !authority() && g_client_in);
        g_client_pump(app, a, b, net, s5, s6, s7, s8);
    }
    if (!g_ready || !app || !net || authority()) return;
    uint32_t state = 0;
    if (!net_state(net, state)) return;
    if (state != 2) { // not in the world (yet, or any more): nothing of the last one stays
        if (g_client_in) {
            g_client_in = false;
            forget_build("left the host's world");
            set_mode(false);
        }
        return;
    }
    g_client_in = true;
    if (!safe_step(reinterpret_cast<uintptr_t>(app), a, net, false)) turn_off_after_fault();
}

bool install_tick_hook() {
    if (g_dedicated) return srv::install();
    if (!g_ready) return true;
    if (!hook_address(game_base() + kTickRva, reinterpret_cast<void*>(&tick_detour), reinterpret_cast<void**>(&g_tick))) {
        g_ready = false;
        mod_status("Off: couldn't hook the game tick (see build_mode.log)");
        swlog("hook on the tick at rva %llx failed", static_cast<unsigned long long>(kTickRva));
        return false;
    }
    money::install();
    owners::install();
    present_add_callback(&on_present);
    if (g_client_ok)
        g_client_hooked = hook_address(game_base() + kClientPumpRva, reinterpret_cast<void*>(&client_pump_detour),
                                       reinterpret_cast<void**>(&g_client_pump));
    swlog("co-op: client pump hook %s, transport %s", g_client_hooked ? "on" : "off", coop::g_sdk_ok ? "on" : "off");
    const uintptr_t vt = game_base() + kChatBoxVt, fn = game_base() + kChatUpdateRva;
    if (rd(vt + 0x1e * 8) == fn &&
        hook_address(fn, reinterpret_cast<void*>(&chat_detour), reinterpret_cast<void**>(&g_chat_update)))
        g_chat_hooked = true;
    else
        swlog("chat box hook failed: the keys also work while typing in chat");

    const uintptr_t base = game_base();
    if (g_input_ok) {
        const bool k = hook_address(base + kKeyCbRva, reinterpret_cast<void*>(&key_detour), reinterpret_cast<void**>(&g_key_cb));
        const bool m =
            hook_address(base + kMouseCbRva, reinterpret_cast<void*>(&mouse_detour), reinterpret_cast<void**>(&g_mouse_cb));
        const bool s =
            hook_address(base + kScrollCbRva, reinterpret_cast<void*>(&scroll_detour), reinterpret_cast<void**>(&g_scroll_cb));
        g_input_hooked = k && m && s;
        g_hud_mouse.store(g_input_hooked);
        if (!g_input_hooked) swlog("input hooks: key %d, mouse %d, scroll %d (build mode mouse input incomplete)", k, m, s);
        if (g_input_hooked && g_cursor_ok) {
            g_cursor_hooked =
                hook_address(base + kCursorPosCbRva, reinterpret_cast<void*>(&cursor_pos_detour),
                             reinterpret_cast<void**>(&g_cursor_pos_cb)) &&
                hook_address(base + kCursorModeRva, reinterpret_cast<void*>(&cursor_mode_detour),
                             reinterpret_cast<void**>(&g_cursor_mode));
            if (!g_cursor_hooked) swlog("cursor hooks failed: no parts panel");
        }
    }
    g_hud_panel.store(g_cursor_hooked);
    canhand::install();
    if (g_draw_ok) {
        g_line = reinterpret_cast<LineFn>(base + kLineRva);
        g_timer_ret = base + kTimerRetRva;
        if (hook_address(base + kRenderRva, reinterpret_cast<void*>(&render_detour), reinterpret_cast<void**>(&g_render)) &&
            hook_address(base + kTimerRva, reinterpret_cast<void*>(&timer_detour), reinterpret_cast<void**>(&g_timer)))
            g_draw_hooked = true;
        else
            swlog("ghost hooks failed: no ghost");
    }
    swlog("build mode: input %s, parts panel %s, ghost %s, world ray %s", g_input_hooked ? "on" : "off",
          g_cursor_hooked ? "on" : "off", g_draw_hooked ? "on" : "off", g_ray_ok ? "on" : "off (flat ground guess)");
    return true;
}
HookRegistrar g_reg{{"build mode tick", false, &install_tick_hook}};

// A Windows virtual key as the GLFW key code the game's key callback gets (0 = not mapped here).
int vk_to_glfw(uint32_t vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return int(vk);
    if (vk >= VK_F1 && vk <= VK_F24) return 290 + int(vk - VK_F1);
    switch (vk) {
    case VK_SPACE: return 32;
    case VK_TAB: return 258;
    case VK_BACK: return 259;
    case VK_INSERT: return 260;
    case VK_DELETE: return 261;
    case VK_PRIOR: return 266;
    case VK_NEXT: return 267;
    case VK_HOME: return 268;
    case VK_END: return 269;
    case VK_CAPITAL: return 280;
    case VK_LSHIFT: case VK_SHIFT: return 340;
    case VK_LCONTROL: case VK_CONTROL: return 341;
    case VK_LMENU: case VK_MENU: return 342;
    case VK_RSHIFT: return 344;
    case VK_RCONTROL: return 345;
    case VK_RMENU: return 346;
    }
    if (vk >= 0xba && vk <= 0xe2) // signs: which key has one depends on the layout, GLFW goes by the key's place
        switch (MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, GetKeyboardLayout(0))) {
        case 0x0c: return 45; // - =
        case 0x0d: return 61;
        case 0x1a: return 91; // [ ]
        case 0x1b: return 93;
        case 0x27: return 59; // ; '
        case 0x28: return 39;
        case 0x29: return 96; // `
        case 0x2b: return 92; // backslash
        case 0x33: return 44; // , . /
        case 0x34: return 46;
        case 0x35: return 47;
        }
    return 0;
}
std::string shown_key(uint32_t vk) { // the key's name for the hints: "Tab", "N", "F2"
    if (vk >= 0xba && vk <= 0xe2) // a sign: as the keyboard has it
        if (const UINT c = MapVirtualKeyExW(vk, MAPVK_VK_TO_CHAR, GetKeyboardLayout(0)) & 0xffff; c > 0x20 && c < 0x7f) return std::string(1, char(c));
    std::string s = vk ? swml_input::format({vk, 0}) : std::string("no key");
    if (s.empty()) s = "?";
    if (s[0] >= 'a' && s[0] <= 'z') s[0] = char(s[0] - 32);
    return s;
}
// Place, undo and release: a key build mode already uses, or one that two of them have, can't be. Then that one (of two
// alike the one left at its default, else the later one) gets its default, or the first free one of these.
template <class Fixed>
void settle_keys(const Fixed& fixed) {
    uint32_t* const own[3] = {&g_vk_place, &g_vk_undo, &g_vk_release};
    static const char* const kWhat[3] = {"place", "undo", "release"};
    static constexpr uint32_t kDef[3] = {VK_INSERT, VK_DELETE, VK_END};
    const auto move = [&](int i) {
        const uint32_t was = *own[i];
        for (uint32_t to : {kDef[i], uint32_t(VK_INSERT), uint32_t(VK_DELETE), uint32_t(VK_END), uint32_t(VK_HOME), uint32_t(VK_PRIOR)})
            if (to != g_vk_place && to != g_vk_undo && to != g_vk_release) { *own[i] = to; break; }
        swlog("%s key %02x can't be used (build mode already uses it): using %02x", kWhat[i], was, *own[i]);
    };
    for (int i = 0; i < 3; ++i)
        if (fixed(*own[i])) move(i);
    for (int i = 0; i < 3; ++i)
        for (int j = i + 1; j < 3; ++j)
            if (*own[i] && *own[i] == *own[j]) move(*own[i] == kDef[i] ? i : j);
}
uint32_t key_setting(const wchar_t* name, uint32_t def) {
    std::wstring v;
    if (swml2::setting(L"keys", name, v) != SWML_OK || v.empty()) return def;
    std::string k;
    for (const wchar_t wc : v) k.push_back(static_cast<char>(wc));
    if (k == "none" || k == "off") return 0; // no key
    if (auto bnd = swml_input::parse(k); bnd && !bnd->modifiers) return bnd->key;
    swlog("key '%s' not understood; using the default", k.c_str());
    return def;
}
double num_setting(const wchar_t* name, double def, double lo, double hi) {
    std::wstring v;
    if (swml2::setting(L"build", name, v) != SWML_OK || v.empty()) return def;
    const double d = _wtof(v.c_str());
    return d >= lo && d <= hi ? d : def;
}
double coop_setting(const wchar_t* name, double def, double lo, double hi) {
    std::wstring v;
    if (swml2::setting(L"coop", name, v) != SWML_OK || v.empty()) return def;
    const double d = _wtof(v.c_str());
    return d >= lo && d <= hi ? d : def;
}

// The settings the host half uses, and the network (on a player's machine and on a dedicated server).
void load_host_settings() {
    g_unknown_def = *parts::find("01_block");
    g_unknown_def.stem = g_unknown_def.name = "unknown part";
    g_unknown_def.xml_d = nullptr;
    {
        std::wstring ar;
        if (swml2::setting(L"build", L"attach_rule", ar) == SWML_OK) {
            std::wstring v;
            for (wchar_t ch : ar)
                if (ch != L' ' && ch != L'"' && ch != L'\'') v.push_back(ch >= L'A' && ch <= L'Z' ? wchar_t(ch + 32) : ch);
            if (v == L"off") g_attach = Attach::off;
            else if (v == L"strict") g_attach = Attach::strict;
            else if (v == L"warn" || v.empty()) g_attach = Attach::warn;
            else swlog("attach_rule '%ls' unknown (off, warn, strict): using warn", v.c_str());
        }
        swlog("attach rule: %s", g_attach == Attach::off ? "off" : g_attach == Attach::strict ? "strict" : "warn");
    }
    g_reach = num_setting(L"reach", 12, 2, 50);
    g_respawn_delay = ULONGLONG(num_setting(L"respawn_delay_ms", 300, 0, 2000));
    mods_setting(num_setting(L"mod_parts", 1, 0, 1) != 0);
    g_split_hulls = num_setting(L"split_hulls", 0, 0, 1) != 0;
    g_help_first = num_setting(L"show_keys", 1, 0, 1) != 0, g_join_hint = num_setting(L"join_message", 1, 0, 1) != 0;
    g_pick_rotation = num_setting(L"pick_rotation", 0, 0, 1) != 0;
    g_ctrl_pick = num_setting(L"ctrl_pick", 0, 0, 1) != 0;
    g_respawn_per_part = ULONGLONG(num_setting(L"respawn_ms_per_part", 1, 0, 10));
    g_respawn_max = ULONGLONG(num_setting(L"respawn_delay_max_ms", 4000, 300, 15000));
    g_file_tag = GetTickCount() & 0xffffff;
    {
        std::wstring v, rule;
        if (swml2::setting(L"coop", L"build", v) == SWML_OK)
            for (wchar_t ch : v)
                if (ch != L' ' && ch != L'"' && ch != L'\'') rule.push_back(ch >= L'A' && ch <= L'Z' ? wchar_t(ch + 32) : ch);
        if (rule == L"everyone") coop::g_build_rule = coop::Build::everyone;
        else if (rule == L"admins") coop::g_build_rule = coop::Build::admins;
        else if (rule == L"off") coop::g_build_rule = coop::Build::off;
        else if (!rule.empty() && rule != L"spawners") swlog("coop build '%ls' unknown (spawners, everyone, admins, off): using spawners", rule.c_str());
        rule.clear(), v.clear();
        if (swml2::setting(L"coop", L"save", v) == SWML_OK)
            for (wchar_t ch : v)
                if (ch != L' ' && ch != L'"' && ch != L'\'') rule.push_back(ch >= L'A' && ch <= L'Z' ? wchar_t(ch + 32) : ch);
        if (rule == L"everyone") coop::g_save_rule = coop::Save::everyone;
        else if (rule == L"admins") coop::g_save_rule = coop::Save::admins;
        else if (rule == L"off") coop::g_save_rule = coop::Save::off;
        else if (!rule.empty() && rule != L"owner") swlog("coop save '%ls' unknown (owner, everyone, admins, off): using owner", rule.c_str());
        coop::g_respawn_min_ms = ULONGLONG(coop_setting(L"respawn_min_ms", 1000, 0, 5000));
        coop::g_sim_delay_ms = int(coop_setting(L"net_sim_delay_ms", 0, 0, 3000));
        coop::g_sim_drop_n = int(coop_setting(L"net_sim_drop_1_in_n", 0, 0, 10000));
        coop::g_sim_regen_s = int(coop_setting(L"net_sim_regen_s", 0, 0, 3600));
        coop::g_selftest = coop_setting(L"net_selftest", 0, 0, 1) != 0;
        coop::g_epoch = (GetTickCount() * 2654435761u) | 1u;
        coop::setup_net();
        swlog("co-op %s: build rule %s, respawn floor %llu ms; test aids: delay %d ms, drop 1 in %d, reconnect every %d s, selftest %d",
              BM_VERSION, coop::build_rule_name(), coop::g_respawn_min_ms, coop::g_sim_delay_ms, coop::g_sim_drop_n,
              coop::g_sim_regen_s, int(coop::g_selftest));
    }
}

bool setup() {
    g_dedicated = dedicated_server();
    if (g_dedicated) return srv::setup();
    if (game_build() != kBuild) {
        swlog("game build %08x, made for %08x: off", game_build(), kBuild);
        mod_status("Off: made for game build %08x only", kBuild);
        return true;
    }
    const uintptr_t base = game_base();
    for (const Check& c : kChecks)
        if (memcmp(reinterpret_cast<const void*>(base + c.rva), c.b, c.len) != 0) {
            swlog("code at rva %llx doesn't match: off", static_cast<unsigned long long>(c.rva));
            mod_status("Off: the game code it needs looks different");
            return true;
        }
    auto checks_ok = [base](const Check* c, size_t n, const char* what) {
        for (size_t i = 0; i < n; ++i)
            if (memcmp(reinterpret_cast<const void*>(base + c[i].rva), c[i].b, c[i].len) != 0) {
                swlog("%s: code at rva %llx doesn't match: %s off", what, static_cast<unsigned long long>(c[i].rva), what);
                return false;
            }
        return true;
    };
    g_input_ok = checks_ok(kInputChecks, sizeof kInputChecks / sizeof *kInputChecks, "mouse input");
    g_draw_ok = checks_ok(kDrawChecks, sizeof kDrawChecks / sizeof *kDrawChecks, "ghost");
    g_ray_ok = checks_ok(kRayChecks, sizeof kRayChecks / sizeof *kRayChecks, "world ray");
    g_cursor_ok = g_input_ok && checks_ok(kCursorChecks, sizeof kCursorChecks / sizeof *kCursorChecks, "parts panel");
    g_catalog_ok = checks_ok(kCatalogChecks, sizeof kCatalogChecks / sizeof *kCatalogChecks, "game thumbnails and career locks");
    for (int i = 0; i < parts::kPartCount; ++i)
        g_part_vis[i].store(1), g_part_match[i].store(1), g_by_stem.emplace(parts::kParts[i].stem, i);
    if (g_ray_ok) g_ray = reinterpret_cast<RayFn>(base + kRayRva);
    g_pull_ok = g_ray_ok && checks_ok(kPullChecks, sizeof kPullChecks / sizeof *kPullChecks, "editing placed vehicles");
    g_overlap_ok = checks_ok(kOverlapChecks, sizeof kOverlapChecks / sizeof *kOverlapChecks, "overlap check with other vehicles");
    g_map_ok = checks_ok(kMapChecks, sizeof kMapChecks / sizeof *kMapChecks, "builds on the map");
    g_client_ok = checks_ok(kClientChecks, sizeof kClientChecks / sizeof *kClientChecks, "co-op as a remote player");
    g_peer_ok = checks_ok(kPeerChecks, sizeof kPeerChecks / sizeof *kPeerChecks, "co-op: remote players on this host");
    coop::g_ready_ok = checks_ok(kReadyChecks, sizeof kReadyChecks / sizeof *kReadyChecks, "which players have loaded a copy");
    g_fast_ok = checks_ok(kFastChecks, sizeof kFastChecks / sizeof *kFastChecks, "faster loading of copies");
    leaving::setup(g_overlap_ok && coop::g_ready_ok);
    money::setup();
    events::setup();
    g_hull_ok = money::checks_ok("hull");
    g_group_path = reinterpret_cast<GroupPathFn>(base + kGroupPathRva);
    g_str_init = reinterpret_cast<StrInitFn>(base + kStrInitRva);
    g_read_file = reinterpret_cast<ReadFileFn>(base + kReadFileRva);
    g_ser_vehicle = reinterpret_cast<SerVehicleFn>(base + kSerVehicleRva);
    g_occupied = reinterpret_cast<OccupiedFn>(base + kOccupiedRva);
    g_body_clear = reinterpret_cast<BodyClearFn>(base + kBodyClearRva);
    g_detach = reinterpret_cast<DetachFn>(base + kDetachRva);
    g_despawn_cb = reinterpret_cast<DespawnCbFn>(base + kDespawnCbRva);
    g_release_chars = reinterpret_cast<ReleaseCharsFn>(base + kReleaseCharsRva);
    g_markers = num_setting(L"debug_markers", 0, 0, 1) != 0;
    // Hotbar: [build] hotbar = up to 9 part names (definition file names), comma separated.
    std::wstring hb;
    std::string list;
    if (swml2::setting(L"build", L"hotbar", hb) == SWML_OK)
        for (const wchar_t wc : hb) list.push_back(static_cast<char>(wc));
    for (int i = 0; i < 9; ++i) g_hot_name[i] = parts::kDefaultHotbar[i];
    {
        int i = 0;
        size_t pos = 0;
        while (!list.empty() && pos <= list.size() && i < 9) {
            size_t end = list.find(',', pos);
            if (end == std::string::npos) end = list.size();
            std::string stem = list.substr(pos, end - pos);
            while (!stem.empty() && (stem.front() == ' ' || stem.front() == '"')) stem.erase(stem.begin());
            while (!stem.empty() && (stem.back() == ' ' || stem.back() == '"')) stem.pop_back();
            if (!stem.empty()) {
                g_hot_name[i] = stem;
                if (!parts::find(stem)) swlog("hotbar slot %d: '%s' isn't one of the game's own parts: from a mod?", i + 1, stem.c_str());
            }
            ++i;
            pos = end + 1;
        }
    }
    mods_changed(); // (the keys, the panel's order)
    {
        std::wstring v; // [build] paint_colors = nine colours, RRGGBB
        int n = 0;
        if (swml2::setting(L"build", L"paint_colors", v) == SWML_OK)
            for (size_t i = 0; i < v.size() && n < 9;) {
                size_t e = i;
                while (e < v.size() && iswxdigit(v[e])) ++e;
                if (e - i == 6) g_can_color[n++] = uint32_t(wcstoul(v.substr(i, 6).c_str(), nullptr, 16));
                i = std::max(e, i + 1);
            }
        for (int i = 0; i < 9; ++i) g_hud_color[i].store(g_can_color[i]);
    }
    g_can_soft = num_setting(L"soft_spray", 1, 0, 1) != 0, g_hud_soft.store(g_can_soft);
    g_lit_on = num_setting(L"lit_paint", 1, 0, 1) != 0;
    if (num_setting(L"can_in_hand", 1, 0, 1) != 0) {
        std::wstring v; // [build] can_hold = where the hand is: right, up, forward in metres
        double d[3];
        if (swml2::setting(L"build", L"can_hold", v) == SWML_OK && swscanf_s(v.c_str(), L" %lf , %lf , %lf", &d[0], &d[1], &d[2]) == 3 &&
            std::fabs(d[0]) <= 0.4 && std::fabs(d[1]) <= 0.4 && d[2] >= 0.15 && d[2] <= 0.6)
            memcpy(canhand::g_hold, d, sizeof d);
        canhand::g_ok = checks_ok(canhand::kChecks, sizeof canhand::kChecks / sizeof *canhand::kChecks, "can in hand");
        if (canhand::g_ok && !canhand::checked()) canhand::off("the rope end's pose looks different");
    }
    g_vt_char = native_find_vtable("c_scene_object_character");
    if (!g_vt_char) {
        swlog("classes: character not found");
        mod_status("Off: game classes not found");
        return true;
    }
    g_spawn = reinterpret_cast<SpawnFn>(base + kSpawnRva);
    g_reserve = reinterpret_cast<ReserveFn>(base + kReserveRva);
    g_ring_free = reinterpret_cast<RingFreeFn>(base + kRingFreeRva);
    g_eye = reinterpret_cast<EyeFn>(base + kEyeRva);
    g_free = reinterpret_cast<FreeFn>(base + kFreeRva);
    g_vk_place = key_setting(L"place", VK_INSERT);
    g_vk_undo = key_setting(L"undo", VK_DELETE);
    g_vk_release = key_setting(L"release", VK_END);
    std::string status_keys;
    {
        // Fixed keys (the workbench's): 1-9, J K L, U I O, X, Esc; and the ones above.
        auto fixed = [](uint32_t vk) {
            return (vk >= '1' && vk <= '9') || (vk >= 'J' && vk <= 'L') || vk == 'U' || vk == 'I' || vk == 'O' || vk == 'X' || vk == VK_ESCAPE;
        };
        settle_keys(fixed);
        auto taken = [&](uint32_t vk) {
            return fixed(vk) || vk == g_vk_place || vk == g_vk_undo || vk == g_vk_release;
        };
        const uint32_t set = key_setting(L"inventory", VK_TAB);
        uint32_t inv_vk = set;
        for (uint32_t to : {set, uint32_t(VK_TAB), uint32_t('P'), uint32_t(VK_F2), uint32_t(VK_F3), uint32_t(VK_F4), uint32_t(VK_F6)})
            if (inv_vk = to; vk_to_glfw(to) && !taken(to)) break;
        g_glfw_inv = vk_to_glfw(inv_vk);
        if (inv_vk != set) swlog("inventory key %02x can't be used for the parts panel (%s): using %02x", set,
                                 taken(set) ? "build mode already uses it" : "use a letter, f-key or a name like tab", inv_vk);
        const std::string name = shown_key(inv_vk);
        // The mirror keys: any other key the game's callback knows; none turns one off. One that is taken (U and O were the
        // defaults before 0.17.0) goes back to the default.
        auto mirror_key = [&](const wchar_t* setting, int def, int other, std::string& shown) {
            const uint32_t mk = key_setting(setting, uint32_t(def));
            if (!mk) return 0;
            const int g = vk_to_glfw(mk);
            if (g && !taken(mk) && g != g_glfw_inv && g != other) {
                shown = shown_key(mk);
                return g;
            }
            const bool def_ok = !taken(uint32_t(def)) && def != g_glfw_inv && def != other;
            swlog("%ls key %02x can't be used (%s): %s", setting, mk, g ? "build mode already uses it" : "use a letter, f-key or a name like tab",
                  def_ok ? "using the default" : "no key");
            shown = shown_key(uint32_t(def));
            return def_ok ? def : 0;
        };
        std::string n1, n2;
        g_glfw_mirror = mirror_key(L"mirror", 'N', 0, n1);
        g_glfw_mirror_at = mirror_key(L"mirror_here", 'B', g_glfw_mirror, n2);
        g_glfw_can = 0;
        std::string n3;
        if (const uint32_t ck = key_setting(L"paint", 'P')) {
            auto fits = [&](uint32_t vk) { const int g = vk_to_glfw(vk); return g && !taken(vk) && g != g_glfw_inv && g != g_glfw_mirror && g != g_glfw_mirror_at; };
            for (uint32_t to : {ck, uint32_t('P'), uint32_t(VK_F6), uint32_t(VK_F7)})
                if (fits(to)) { g_glfw_can = vk_to_glfw(to), n3 = shown_key(to); break; }
            if (vk_to_glfw(ck) != g_glfw_can) swlog("paint key %02x can't be used: %s", ck, g_glfw_can ? n3.c_str() : "no key");
        }
        snprintf(g_hint_can, sizeof g_hint_can, "LMB hold: spray   RMB: take this colour   1-9 / wheel: colour   X: width\nJ: soft / solid   %s: colours%s   Ctrl+Z undo   %s: put the can away",
                 name.c_str(), g_glfw_mirror ? ("   " + n1 + ": mirror").c_str() : "", n3.c_str());
        g_glfw_wire = 0;
        std::string n4;
        if (const uint32_t ck = key_setting(L"wire", 'G')) {
            auto fits = [&](uint32_t vk) { const int g = vk_to_glfw(vk); return g && !taken(vk) && g != g_glfw_inv && g != g_glfw_mirror && g != g_glfw_mirror_at && g != g_glfw_can; };
            for (uint32_t to : {ck, uint32_t('G'), uint32_t(VK_F7), uint32_t(VK_F8)})
                if (fits(to)) { g_glfw_wire = vk_to_glfw(to), n4 = shown_key(to); break; }
            if (vk_to_glfw(ck) != g_glfw_wire) swlog("wire key %02x can't be used: %s", ck, g_glfw_wire ? n4.c_str() : "no key");
        }
        snprintf(g_hint_wire, sizeof g_hint_wire, "LMB: pick a node, then the one to wire it to (again: remove)   Shift: keep the first\nRMB: let go   X: type   wheel: next node here   Ctrl+Z undo   %s: put away", n4.c_str());
        g_glfw_move = g_glfw_props = 0;
        std::string n5, n6;
        if (const uint32_t ck = key_setting(L"move", 'H')) {
            auto fits = [&](uint32_t vk) { const int g = vk_to_glfw(vk); return g && !taken(vk) && g != g_glfw_inv && g != g_glfw_mirror && g != g_glfw_mirror_at && g != g_glfw_can && g != g_glfw_wire; };
            for (uint32_t to : {ck, uint32_t('H'), uint32_t(VK_F8), uint32_t(VK_F9)})
                if (fits(to)) { g_glfw_move = vk_to_glfw(to), n5 = shown_key(to); break; }
            if (vk_to_glfw(ck) != g_glfw_move) swlog("move key %02x can't be used: %s", ck, g_glfw_move ? n5.c_str() : "no key");
        }
        if (const uint32_t ck = key_setting(L"settings", 'T')) {
            auto fits = [&](uint32_t vk) { const int g = vk_to_glfw(vk); return g && !taken(vk) && g != g_glfw_inv && g != g_glfw_mirror && g != g_glfw_mirror_at && g != g_glfw_can && g != g_glfw_wire && g != g_glfw_move; };
            for (uint32_t to : {ck, uint32_t('T'), uint32_t(VK_F9), uint32_t(VK_F6)})
                if (fits(to)) { g_glfw_props = vk_to_glfw(to), n6 = shown_key(to); break; }
            if (vk_to_glfw(ck) != g_glfw_props) swlog("settings key %02x can't be used: %s", ck, g_glfw_props ? n6.c_str() : "no key");
        }
        g_glfw_files = 0;
        std::string n7;
        if (const uint32_t ck = key_setting(L"vehicles", 'Y')) {
            auto fits = [&](uint32_t vk) { const int g = vk_to_glfw(vk); return g && !taken(vk) && g != g_glfw_inv && g != g_glfw_mirror && g != g_glfw_mirror_at && g != g_glfw_can && g != g_glfw_wire && g != g_glfw_move && g != g_glfw_props; };
            for (uint32_t to : {ck, uint32_t('Y'), uint32_t(VK_F6), uint32_t(VK_F9)})
                if (fits(to)) { g_glfw_files = vk_to_glfw(to), n7 = shown_key(to); break; }
            if (vk_to_glfw(ck) != g_glfw_files) swlog("vehicles key %02x can't be used: %s", ck, g_glfw_files ? n7.c_str() : "no key");
        }
        snprintf(g_hint_files_save, sizeof g_hint_files_save, "type a name, or click one to save over it   Enter: save   wheel: scroll   Esc close");
        snprintf(g_hint_files_load, sizeof g_hint_files_load, "type to search   click a vehicle, or Enter for the first   My vehicles / Workshop: the two lists   wheel: scroll   Esc close");
        snprintf(g_hint_load, sizeof g_hint_load, "LMB place it   J / K / L turn   wheel up / down: raise, lower\nRMB / Esc put it away   %s other vehicle", n7.c_str());
        snprintf(g_hint_props, sizeof g_hint_props, "click or drag to change   click a number or a text to type it   wheel: scroll   Ctrl+Z undo   %s / Esc close", n6.c_str());
        snprintf(g_hint_move, sizeof g_hint_move, "hold LMB on an arrow and drag: move the whole build (at most %d blocks each way)\nRMB: arrows to where you look   Ctrl+Z undo   %s: put away", gizmo::kMoveMax, n5.c_str());
        snprintf(g_hint_keys, sizeof g_hint_keys, "%s place   %s undo   %s release", shown_key(g_vk_place).c_str(), shown_key(g_vk_undo).c_str(),
                 shown_key(g_vk_release).c_str());
        g_glfw_help = 0;
        std::string n8;
        if (const uint32_t ck = key_setting(L"help", VK_OEM_2)) {
            auto fits = [&](uint32_t vk) {
                const int g = vk_to_glfw(vk);
                return g && !taken(vk) && g != g_glfw_inv && g != g_glfw_mirror && g != g_glfw_mirror_at && g != g_glfw_can && g != g_glfw_wire && g != g_glfw_move && g != g_glfw_props && g != g_glfw_files;
            };
            for (uint32_t to : {ck, uint32_t(VK_OEM_2), uint32_t(VK_OEM_5), uint32_t(VK_F9)})
                if (fits(to)) { g_glfw_help = vk_to_glfw(to), n8 = shown_key(to); break; }
            if (vk_to_glfw(ck) != g_glfw_help) swlog("help key %02x can't be used: %s", ck, g_glfw_help ? n8.c_str() : "no key");
        }
        g_tool_key[kToolCan] = n3, g_tool_key[kToolWire] = n4, g_tool_key[kToolMove] = n5, g_tool_key[kToolMirror] = g_glfw_mirror ? n1 : "";
        g_tool_key[kToolFiles] = n7, g_tool_key[kToolHelp] = n8;
        // (g_cursor_hooked is set after setup: g_cursor_ok says whether the panel can open)
        const std::string pk = shown_key(g_vk_place), uk = shown_key(g_vk_undo), rk = shown_key(g_vk_release);
        const auto put = [](std::vector<KeyHint>& to, bool on, std::vector<std::string> caps, const char* what) {
            if (on) to.push_back({std::move(caps), what});
        };
        for (auto* l : {&g_line_build, &g_line_new, &g_line_erase}) {
            const bool erase = l == &g_line_erase, fresh = l == &g_line_new;
            put(*l, true, {"Left click"}, erase ? "remove" : "place");
            put(*l, erase, {"X"}, "back to placing");
            put(*l, l == &g_line_build, {"Right click"}, "remove");
            put(*l, !erase, {"J", "K", "L"}, "turn");
            put(*l, g_cursor_ok, {name}, "parts");
            put(*l, fresh && g_glfw_files, {n7}, "load a vehicle");
            put(*l, !fresh && g_vk_release, {rk}, "finish");
            put(*l, g_glfw_help, {n8}, "all keys");
        }
        std::vector<KeyHint> b, t, o, v, d;
        put(b, true, {"Left click"}, "place; hold and drag for a row or a wall");
        put(b, true, {"Right click"}, "remove; hold and drag for more");
        put(b, true, {"Middle click"}, "take the part you look at");
        put(b, true, {"1", "-", "9"}, "the parts in the hotbar (or the wheel)");
        put(b, true, {"X"}, "eraser on / off");
        put(b, true, {"Ctrl", "Z"}, g_vk_undo ? ("undo (also " + uk + ")").c_str() : "undo");
        put(b, true, {"Ctrl", "Y"}, "redo");
        put(t, true, {"J", "K", "L"}, "turn the part");
        put(t, true, {"U", "I", "O"}, "flip the part");
        put(t, g_glfw_mirror, {n1}, "mirror: build both sides at once");
        put(t, g_glfw_mirror && g_glfw_mirror_at, {n2}, "put the mirror through the block you look at");
        put(o, g_cursor_ok, {name}, "all parts, and buttons for most tools");
        put(o, g_glfw_can, {n3}, "spray can");
        put(o, g_glfw_wire, {n4}, "wiring");
        put(o, g_glfw_move, {n5}, "move the whole build");
        put(o, g_glfw_props, {n6}, "settings of the part you look at");
        put(o, g_glfw_files, {n7}, "save the build, or load a vehicle");
        put(d, g_vk_release, {rk}, "finish: it becomes a normal vehicle");
        put(d, true, {"Esc"}, "leave build mode, the build stays open");
        put(v, g_vk_place, {pk}, "build mode on, back to your build");
        put(v, g_vk_place, {pk, pk}, "looking at a vehicle: edit it");
        put(v, g_vk_undo, {uk, uk}, "looking at a vehicle: remove it");
        g_help_card[0] = {{"BUILD", b}, {"TURN AND MIRROR", t}};
        g_help_card[1] = {{"TOOLS", o}, {"WHEN DONE", d}, {"OUTSIDE BUILD MODE", v}};
        snprintf(g_help_close, sizeof g_help_close, "%s%sclick or Esc: close   Every tool shows its own keys under the hotbar", n8.c_str(), n8.empty() ? "" : ", ");
        snprintf(g_hint_panel, sizeof g_hint_panel,
                 "click a part: hold it   drag it onto a slot: keep it there   wheel: scroll   1-9 over a part: that key   %s / Esc close",
                 name.c_str());
        status_keys = "1-9 part, " + name + " parts panel, MMB copy part, J/K/L turn, U/I/O flip, X eraser, " +
                      (g_glfw_mirror ? n1 + " mirror, " : std::string()) + (g_glfw_can ? n3 + " spray can, " : std::string()) +
                      (g_glfw_wire ? n4 + " wiring, " : std::string()) + (g_glfw_move ? n5 + " move the build, " : std::string()) + (g_glfw_props ? n6 + " part settings, " : std::string()) + (g_glfw_files ? n7 + " save or load a vehicle, " : std::string()) + (g_glfw_help ? n8 + " all keys, " : std::string()) + "Ctrl+Z undo, Esc leave";
    }
    g_start_distance = num_setting(L"start_distance", 4, 1, 20);
    load_host_settings();
    g_ready = true;
    swlog("ready: place %02x undo %02x release %02x, start %.0f m, reach %.0f m, respawn delay %llu ms", g_vk_place, g_vk_undo,
          g_vk_release, g_start_distance, g_reach, g_respawn_delay);
    mod_status("OK - %s = build mode (LMB place, hold to drag, RMB remove, %s), %s / %s on a vehicle = edit / remove it%s%s%s; co-op %s",
               shown_key(g_vk_place).c_str(), status_keys.c_str(), shown_key(g_vk_place).c_str(), shown_key(g_vk_undo).c_str(), g_pull_ok ? "" : " (off: game code differs)", g_map_ok ? "" : ", builds not on the map (game code differs)",
               money::g_ok ? "" : ", no building where it costs money (game code differs)",
               !coop::g_sdk_ok ? "off (no SWML network)" : !g_client_ok || !g_peer_ok ? "partly off (game code differs)" : "on");
    return true;
}
ModSetup registration{setup};
} // namespace
