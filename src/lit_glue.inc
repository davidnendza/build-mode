// Fresh paint lit by the game (lit_paint.h): the hooks, the camera, and the paint as triangles. Render thread.
bool g_lit_on = false; // [build] lit_paint

// The game lights the scene close to zero: it moves everything by whole kilometres (0x6d39e0: 1000 * floor(0.5 - pos *
// 0.001) an axis), so that the camera is near the origin. That offset is the first thing in the frame (0x813340's fourth
// argument), and the scene function 0x737830 adds it to a copy of the camera at sim+0x1020 (its place: +0x68).
constexpr size_t kCamPos = 0x68;
double g_lit_off[3] = {0, 0, 0}; // this frame's
bool lit_read_camera(void* sim, uintptr_t frame, float vp[16], double at[3], double off[3]) {
    __try {
        const uint8_t* cam = static_cast<const uint8_t*>(sim) + kSimCamera;
        memcpy(vp, cam + kCamMatrix, 16 * sizeof(float)), memcpy(at, cam + kCamPos, 3 * sizeof(double));
        memcpy(off, reinterpret_cast<const void*>(frame), 3 * sizeof(double));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool lit_camera(float vp[16], float eye[3]) {
    double at[3], off[3], e[3], c[3];
    if (!tl_sim || !tl_frame || !lit_read_camera(tl_sim, tl_frame, vp, at, off) || !camera_point(vp, c)) return false;
    for (int k = 0; k < 3; ++k) {
        if (!(std::fabs(at[k] - c[k]) < 2 + std::fabs(at[k]) * 1e-4) || !(std::fabs(off[k]) < 1e7)) return false; // not the camera's place, or no offset
        e[k] = at[k] + off[k], eye[k] = float(e[k]);
    }
    vp[14] = float(vp[14] - (vp[2] * off[0] + vp[6] * off[1] + vp[10] * off[2]));
    for (int r : {0, 1, 3}) vp[12 + r] = float(-(vp[r] * e[0] + vp[4 + r] * e[1] + vp[8 + r] * e[2])); // (0 at the camera itself)
    memcpy(g_lit_off, off, sizeof off);
    return true;
}
const std::vector<lit::Vert>* lit_paint(const float eye[3], uint64_t& rev) {
    static std::vector<lit::Vert> verts;
    static std::shared_ptr<const Overlay> made; // (kept, so that no other one can get its address)
    static double move[3] = {}; // from world coordinates to the picture's
    static uint64_t made_rev = 0;
    const ULONGLONG now = GetTickCount64();
    std::shared_ptr<const Overlay> o;
    {
        std::lock_guard<std::mutex> lk(g_overlay_mu);
        if (now < g_overlay_until) o = g_overlay;
    }
    if (!o || !g_cam.at || now - g_cam.at > 1000) return nullptr;
    // The last frame's camera, in the world: this one is close by, or something doesn't add up.
    double d2 = 0, to[3];
    for (int k = 0; k < 3; ++k) to[k] = g_lit_off[k] - g_cam.shift[k], d2 += std::pow(eye[k] - to[k] - g_cam.eye[k], 2);
    if (!(d2 < 30.0 * 30.0)) return nullptr;
    if (o != made || memcmp(move, to, sizeof move) != 0) {
        verts.clear();
        for (const Overlay::Poly& p : o->poly) {
            if (p.pending) continue;
            lit::Vert v[8];
            double at = 0;
            for (int k = 0; k < 3; ++k) at += (p.mid[k] - 0.01 * p.n[k] + to[k]) * p.n[k];
            for (int i = 0; i < p.c; ++i) {
                for (int k = 0; k < 3; ++k) v[i].p[k] = float(p.p[i][k] - 0.01 * p.n[k] + to[k]), v[i].plane[k] = float(p.n[k]); // (it lies 1 cm off the face)
                v[i].plane[3] = float(at);
                v[i].rgba = (p.rgb >> 16 & 255) | (p.rgb & 0xff00) | (p.rgb & 255) << 16 | uint32_t(std::lround(std::clamp(p.cover, 0.f, 1.f) * 255)) << 24;
            }
            for (int i = 1; i + 1 < p.c; ++i) verts.push_back(v[0]), verts.push_back(v[i]), verts.push_back(v[i + 1]);
        }
        made = o, memcpy(move, to, sizeof move), ++made_rev;
    }
    rev = made_rev;
    return &verts;
}

using UseProgramFn = void(WINAPI*)(lit::GLuint);
UseProgramFn g_use_program = nullptr, g_delete_program = nullptr; // the way on to the driver
DWORD g_lit_thread = 0;
void WINAPI use_program_detour(lit::GLuint p) {
    if (GetCurrentThreadId() == g_lit_thread) lit::before_use(p);
    g_use_program(p);
}
void WINAPI delete_program_detour(lit::GLuint p) {
    if (GetCurrentThreadId() == g_lit_thread) lit::forget_program(p);
    g_delete_program(p);
}
// Every frame, with the game's context current. The hooks go in when build mode is used for the first time.
void lit_tick(bool building) {
    static bool tried = false, hooked = false;
    if (building && g_lit_on && g_draw_hooked && !tried) {
        tried = true;
        if (const char* missing = lit::load_gl()) {
            swlog("lit paint off: no GL function %s", missing);
        } else {
            g_lit_thread = GetCurrentThreadId();
            lit::g.host = {&lit_camera, &lit_paint, [](const char* text) { swlog("%s", text); }};
            const auto use = reinterpret_cast<uintptr_t>(lit::gl.glUseProgram), del = reinterpret_cast<uintptr_t>(lit::gl.glDeleteProgram);
            // The delete hook first: without it a program's id could come back as another program unnoticed.
            hooked = hook_address(del, reinterpret_cast<void*>(&delete_program_detour), reinterpret_cast<void**>(&g_delete_program)) &&
                     hook_address(use, reinterpret_cast<void*>(&use_program_detour), reinterpret_cast<void**>(&g_use_program));
            if (hooked) lit::gl.glUseProgram = g_use_program, lit::gl.glDeleteProgram = g_delete_program;
            swlog("lit paint: %s", hooked ? "hooks on" : "off, the driver couldn't be hooked");
        }
    }
    lit::g.on = hooked && building && GetCurrentThreadId() == g_lit_thread;
}
