// Fresh paint, lit by the game. The game first draws the world's normals, colours and depth into textures, then lights
// them in one full-screen pass (rom/graphics/shaders/light.glslf). This draws the paint the copies don't show yet into
// the colour texture right before that pass, so sun, shadows, lamps, fog and tone come out as on real paint, and
// whatever stands in front covers it by itself.
//
// How it gets there: glUseProgram is hooked (render thread). The sun pass is known by its shader text. When it ends, its
// textures are still bound: their ids are noted, and the camera is checked against the pass's own matrix. When it begins
// in the next frame, the paint goes into those textures. Anything that doesn't add up: no lit paint in that frame, and
// the caller draws it flat over the picture instead (can_hud.inc).
//
// Nothing here knows the game's memory.
#pragma once
#include <windows.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace lit {
using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLboolean = unsigned char;
using GLfloat = float;
using GLchar = char;

struct Vert {
    float p[3];
    float plane[4]; // the face's normal, and normal . point: the same for all its corners
    uint32_t rgba;  // bytes r, g, b, a; a: how much of it covers what is there
};
// What the caller supplies. camera: the matrix (column-major, float[16]) and the camera's place in the same coordinates,
// of the frame being drawn. paint: the triangles in those coordinates, null when there are none; rev changes with them.
struct Host {
    bool (*camera)(float vp[16], float eye[3]) = nullptr;
    const std::vector<Vert>* (*paint)(const float eye[3], uint64_t& rev) = nullptr;
    void (*say)(const char* text) = nullptr; // for the log
};

#define LIT_GL(X)                                                                                                         \
    X(void, glUseProgram, (GLuint))                                                                                       \
    X(void, glDeleteProgram, (GLuint))                                                                                    \
    X(void, glGetIntegerv, (GLenum, GLint*))                                                                              \
    X(void, glGetBooleanv, (GLenum, GLboolean*))                                                                          \
    X(GLboolean, glIsEnabled, (GLenum))                                                                                   \
    X(void, glEnable, (GLenum))                                                                                           \
    X(void, glDisable, (GLenum))                                                                                          \
    X(void, glViewport, (GLint, GLint, GLsizei, GLsizei))                                                                 \
    X(void, glColorMask, (GLboolean, GLboolean, GLboolean, GLboolean))                                                    \
    X(void, glDrawArrays, (GLenum, GLint, GLsizei))                                                                       \
    X(void, glBindTexture, (GLenum, GLuint))                                                                              \
    X(GLboolean, glIsTexture, (GLuint))                                                                                   \
    X(void, glGetTexLevelParameteriv, (GLenum, GLint, GLenum, GLint*))                                                    \
    X(void, glActiveTexture, (GLenum))                                                                                    \
    X(void, glBindSampler, (GLuint, GLuint))                                                                              \
    X(void, glGenFramebuffers, (GLsizei, GLuint*))                                                                        \
    X(void, glBindFramebuffer, (GLenum, GLuint))                                                                          \
    X(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))                                              \
    X(void, glCopyTexImage2D, (GLenum, GLint, GLenum, GLint, GLint, GLsizei, GLsizei, GLint))                              \
    X(void, glCopyTexSubImage2D, (GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei))                            \
    X(void, glTexParameteri, (GLenum, GLenum, GLint))                                                                     \
    X(void, glGenTextures, (GLsizei, GLuint*))                                                                            \
    X(GLenum, glCheckFramebufferStatus, (GLenum))                                                                         \
    X(void, glGenVertexArrays, (GLsizei, GLuint*))                                                                        \
    X(void, glBindVertexArray, (GLuint))                                                                                  \
    X(void, glGenBuffers, (GLsizei, GLuint*))                                                                             \
    X(void, glBindBuffer, (GLenum, GLuint))                                                                               \
    X(void, glBufferData, (GLenum, intptr_t, const void*, GLenum))                                                        \
    X(void, glEnableVertexAttribArray, (GLuint))                                                                          \
    X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*))                              \
    X(GLuint, glCreateShader, (GLenum))                                                                                   \
    X(void, glShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*))                                        \
    X(void, glCompileShader, (GLuint))                                                                                    \
    X(void, glDeleteShader, (GLuint))                                                                                     \
    X(void, glGetShaderiv, (GLuint, GLenum, GLint*))                                                                      \
    X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                                                     \
    X(void, glGetShaderSource, (GLuint, GLsizei, GLsizei*, GLchar*))                                                      \
    X(GLuint, glCreateProgram, ())                                                                                        \
    X(void, glAttachShader, (GLuint, GLuint))                                                                             \
    X(void, glBindAttribLocation, (GLuint, GLuint, const GLchar*))                                                        \
    X(void, glLinkProgram, (GLuint))                                                                                      \
    X(void, glGetProgramiv, (GLuint, GLenum, GLint*))                                                                     \
    X(void, glGetAttachedShaders, (GLuint, GLsizei, GLsizei*, GLuint*))                                                   \
    X(GLint, glGetUniformLocation, (GLuint, const GLchar*))                                                               \
    X(void, glGetUniformfv, (GLuint, GLint, GLfloat*))                                                                    \
    X(void, glGetUniformiv, (GLuint, GLint, GLint*))                                                                      \
    X(void, glUniform1i, (GLint, GLint))                                                                                  \
    X(void, glUniform2f, (GLint, GLfloat, GLfloat))                                                                       \
    X(void, glUniform3f, (GLint, GLfloat, GLfloat, GLfloat))                                                              \
    X(void, glUniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat*))
struct Gl {
#define X(ret, name, args) ret(WINAPI* name) args = nullptr;
    LIT_GL(X)
#undef X
};
inline Gl gl; // glUseProgram and glDeleteProgram: the ones to call from here (after hooking: the hook's way on)

inline void* gl_proc(const char* name) {
    using Get = PROC(WINAPI*)(LPCSTR);
    static HMODULE dll = GetModuleHandleW(L"opengl32.dll");
    static auto get = dll ? reinterpret_cast<Get>(GetProcAddress(dll, "wglGetProcAddress")) : nullptr;
    void* p = get ? reinterpret_cast<void*>(get(name)) : nullptr;
    const auto v = reinterpret_cast<intptr_t>(p);
    if (v >= -1 && v <= 3) p = dll ? reinterpret_cast<void*>(GetProcAddress(dll, name)) : nullptr;
    return p;
}
// With the game's context current. Null when all are there, else the name of a missing one.
inline const char* load_gl() {
#define X(ret, name, args)                                                                                                \
    gl.name = reinterpret_cast<decltype(gl.name)>(gl_proc(#name));                                                        \
    if (!gl.name) return #name;
    LIT_GL(X)
#undef X
    return nullptr;
}

enum : GLenum {
    TEXTURE_2D = 0x0DE1, TEXTURE0 = 0x84C0, ACTIVE_TEXTURE = 0x84E0, TEXTURE_BINDING_2D = 0x8069, SAMPLER_BINDING = 0x8919,
    TEXTURE_WIDTH = 0x1000, TEXTURE_HEIGHT = 0x1001, VIEWPORT = 0x0BA2, DRAW_FRAMEBUFFER = 0x8CA9,
    DRAW_FRAMEBUFFER_BINDING = 0x8CA6, COLOR_ATTACHMENT0 = 0x8CE0, FRAMEBUFFER_COMPLETE = 0x8CD5, VERTEX_ARRAY_BINDING = 0x85B5,
    ARRAY_BUFFER = 0x8892, ARRAY_BUFFER_BINDING = 0x8894, STREAM_DRAW = 0x88E0, BLEND = 0x0BE2, DEPTH_TEST = 0x0B71,
    CULL_FACE = 0x0B44, SCISSOR_TEST = 0x0C11, STENCIL_TEST = 0x0B90, FRAMEBUFFER_SRGB = 0x8DB9, COLOR_LOGIC_OP = 0x0BF2,
    RASTERIZER_DISCARD = 0x8C89, READ_FRAMEBUFFER = 0x8CA8, READ_FRAMEBUFFER_BINDING = 0x8CAA, RGBA8 = 0x8058,
    TEXTURE_MIN_FILTER = 0x2801, TEXTURE_MAG_FILTER = 0x2800, NEAREST = 0x2600, COLOR_WRITEMASK = 0x0C23, TRIANGLES = 4, FLOAT_ = 0x1406,
    UNSIGNED_BYTE_ = 0x1401, VERTEX_SHADER = 0x8B31, FRAGMENT_SHADER = 0x8B30, SHADER_TYPE = 0x8B4F, COMPILE_STATUS = 0x8B81,
    LINK_STATUS = 0x8B82, ATTACHED_SHADERS = 0x8B85, SHADER_SOURCE_LENGTH = 0x8B88,
};

// The game's depth texture: log2(w * C + 1) / log2(far * C + 1), w = metres in front of the camera (depth_utils.glslh).
struct DepthLaw { double c = 0, far_z = 0; };
inline bool constant(const std::string& src, const char* name, double& out) {
    const size_t at = src.find(name);
    if (at == std::string::npos) return false;
    const char* p = src.c_str() + at + strlen(name);
    char* end = nullptr;
    out = strtod(p, &end);
    return end != p && std::isfinite(out) && out > 0;
}
inline bool is_sun_pass(const std::string& fs, DepthLaw& d) {
    for (const char* need : {"texture_shadow_main_light0", "sun_light_direction", "uniform sampler2D gnormal;", "uniform sampler2D gcolor;",
                             "uniform sampler2D gdepth;", "(far*C + 1.0)", "uniform mat4 mat_view_proj_inverse;"})
        if (fs.find(need) == std::string::npos) return false;
    return constant(fs, "const float C = ", d.c) && constant(fs, "const float far = ", d.far_z);
}
// Is the pass's view (its inverse matrix, its camera_position) this camera's? The directions through the picture's middle
// and corners are compared, not points: far from the world's origin a point out of a float inverse is off by metres.
inline bool same_camera(const float inv[16], const float at[3], const float vp[16], const float eye[3]) {
    double far_out = 0, moved = 0;
    for (int k = 0; k < 3; ++k) far_out += double(eye[k]) * eye[k], moved += (double(at[k]) - eye[k]) * (double(at[k]) - eye[k]);
    far_out = std::sqrt(far_out);
    if (!(moved < 1)) return false;
    const auto len = [&](int r) { return std::sqrt(double(vp[r]) * vp[r] + double(vp[4 + r]) * vp[4 + r] + double(vp[8 + r]) * vp[8 + r]); };
    const double allowed = (0.03 + far_out * 3e-6) * std::fmax(len(0), len(1)); // about 2 degrees, in picture units
    for (const auto& xy : {std::pair{0., 0.}, {-.9, -.9}, {.9, -.9}, {-.9, .9}, {.9, .9}}) {
        double a[4], d[3], c[4];
        for (int r = 0; r < 4; ++r) a[r] = inv[r] * xy.first + inv[4 + r] * xy.second + inv[12 + r];
        if (!(std::fabs(inv[11]) > 1e-9)) return false;
        const double z = -a[3] / inv[11]; // where w is 0: the point at the end of the ray
        for (int k = 0; k < 3; ++k) d[k] = a[k] + z * inv[8 + k];
        for (int r = 0; r < 4; ++r) c[r] = vp[r] * d[0] + vp[4 + r] * d[1] + vp[8 + r] * d[2];
        if (!(c[3] > 0) || !(std::fabs(c[0] / c[3] - xy.first) < allowed) || !(std::fabs(c[1] / c[3] - xy.second) < allowed)) return false;
    }
    return true;
}

struct State {
    Host host;
    bool on = false;       // build mode is on: worth looking
    bool shown = false;    // the paint is in this frame's picture (the caller clears it at the end of the frame)
    int pass = -1;         // sun passes since the frame function began; -1: outside of it
    std::vector<int8_t> kind; // by program id: 0 not looked at, 1 another one, 2 the sun pass
    DepthLaw law;
    GLuint sun = 0;        // the sun pass that is current now (the main view's), else 0
    // noted when the last one ended
    bool good = false;
    GLuint color = 0, depth = 0, normal = 0;
    int w = 0, h = 0;
    // ours
    bool broken = false;
    GLuint prog = 0, fbo = 0, vao = 0, vbo = 0;
    GLint u_vp = -1, u_eye = -1, u_law = -1;
    uint64_t rev = 0;
    GLsizei count = 0;
    bool mixed = false;    // some of it is see-through
    GLuint under = 0;      // a copy of the colours for that
    int under_w = 0, under_h = 0;
    const char* said = nullptr; // the last thing logged, so that a state that stays is told once
    uint64_t drawn = 0;
};
inline State g;
inline void say(const char* text) {
    if (g.said == text || !g.host.say) return;
    g.said = text, g.host.say(text);
}

inline std::string source_of(GLuint program, GLenum type) {
    GLint n = 0;
    gl.glGetProgramiv(program, ATTACHED_SHADERS, &n);
    if (n < 1 || n > 4) return {};
    GLuint s[4] = {};
    gl.glGetAttachedShaders(program, 4, &n, s);
    for (int i = 0; i < n; ++i) {
        GLint t = 0, len = 0;
        gl.glGetShaderiv(s[i], SHADER_TYPE, &t);
        if (GLenum(t) != type) continue;
        gl.glGetShaderiv(s[i], SHADER_SOURCE_LENGTH, &len);
        if (len < 2) return {};
        std::string src(size_t(len), '\0');
        GLsizei got = 0;
        gl.glGetShaderSource(s[i], len, &got, src.data());
        src.resize(size_t(got));
        return src;
    }
    return {};
}
inline bool is_sun(GLuint p) {
    if (p >= 1u << 20) return false;
    if (p >= g.kind.size()) g.kind.resize(size_t(p) + 256);
    if (!g.kind[p]) {
        DepthLaw d;
        const bool sun = is_sun_pass(source_of(p, FRAGMENT_SHADER), d);
        g.kind[p] = sun ? 2 : 1;
        if (sun) g.law = d;
    }
    return g.kind[p] == 2;
}
inline void forget_program(GLuint p) {
    if (p < g.kind.size()) g.kind[p] = 0;
    if (p && p == g.sun) g.sun = 0;
}

inline GLuint texture_of(GLuint program, const char* name) { // what this sampler of the current program reads
    const GLint loc = gl.glGetUniformLocation(program, name);
    if (loc < 0) return 0;
    GLint unit = -1, active = 0, tex = 0;
    gl.glGetUniformiv(program, loc, &unit);
    if (unit < 0 || unit > 191) return 0;
    gl.glGetIntegerv(ACTIVE_TEXTURE, &active);
    gl.glActiveTexture(TEXTURE0 + GLenum(unit));
    gl.glGetIntegerv(TEXTURE_BINDING_2D, &tex);
    gl.glActiveTexture(GLenum(active));
    return GLuint(tex);
}
// The sun pass has been drawn and is still current: what did it use?
inline void pass_ends(GLuint program) {
    const bool was = g.good;
    g.good = false;
    float vp[16], eye[3], inv[16], at[3];
    GLint view[4] = {};
    const GLint loc = gl.glGetUniformLocation(program, "mat_view_proj_inverse"), loc_at = gl.glGetUniformLocation(program, "camera_position");
    if (loc < 0 || loc_at < 0 || !g.host.camera(vp, eye)) return say("no lit paint: the light pass can't be read");
    gl.glGetUniformfv(program, loc, inv), gl.glGetUniformfv(program, loc_at, at);
    if (!same_camera(inv, at, vp, eye)) {
        static char text[200];
        if (g.said != text) snprintf(text, sizeof text, "no lit paint: the light pass has another camera, at %.2f %.2f %.2f, not %.2f %.2f %.2f", at[0], at[1], at[2], eye[0], eye[1], eye[2]);
        return say(text);
    }
    g.color = texture_of(program, "gcolor"), g.depth = texture_of(program, "gdepth"), g.normal = texture_of(program, "gnormal");
    gl.glGetIntegerv(VIEWPORT, view);
    if (!g.color || !g.depth || !g.normal || view[0] || view[1] || view[2] < 16 || view[3] < 16) return say("no lit paint: the light pass's textures weren't found");
    g.w = view[2], g.h = view[3], g.good = true;
    if (!was) say("lit paint: ready");
}

inline GLuint shader(GLenum type, const char* src) {
    const GLuint s = gl.glCreateShader(type);
    gl.glShaderSource(s, 1, &src, nullptr);
    gl.glCompileShader(s);
    GLint ok = 0;
    gl.glGetShaderiv(s, COMPILE_STATUS, &ok);
    if (ok) return s;
    static char log[600];
    memcpy(log, "lit paint: a shader failed: ", 29);
    gl.glGetShaderInfoLog(s, GLsizei(sizeof log - 30), nullptr, log + 28);
    say(log);
    gl.glDeleteShader(s);
    return 0;
}
inline bool make() { // once; the caller has saved the state
    if (g.prog) return true;
    if (g.broken) return false;
    g.broken = true;
    const GLuint vs = shader(VERTEX_SHADER, R"(#version 330 core
in vec3 at;
in vec4 plane;
in vec4 paint;
uniform mat4 view;
uniform vec3 eye;
flat out vec4 coat;
flat out vec3 facing;
void main() {
    facing = plane.xyz;
    coat = paint;
    // A face that looks away: all its corners go to one point outside the picture.
    gl_Position = dot(eye, plane.xyz) > plane.w ? view * vec4(at, 1.0) : vec4(2.0, 2.0, 2.0, 1.0);
})");
    const GLuint fs = vs ? shader(FRAGMENT_SHADER, R"(#version 330 core
flat in vec4 coat;
flat in vec3 facing;
uniform sampler2D scene_z;
uniform sampler2D scene_n;
uniform sampler2D under; // the colours before this
uniform vec2 law; // C, log2(far * C + 1)
out vec4 result;
void main() {
    // Only where the painted face itself is what the picture shows.
    float w = 1.0 / gl_FragCoord.w;
    float seen = (exp2(texelFetch(scene_z, ivec2(gl_FragCoord.xy), 0).r * law.y) - 1.0) / law.x;
    if (abs(seen - w) > 0.012 + 0.0008 * w) discard;
    if (dot(texelFetch(scene_n, ivec2(gl_FragCoord.xy), 0).xyz, facing) < 0.9) discard; // the face next to it
    // Half paint mixes with what is there as seen, like the host's own mixing. The game stores colours to the power of 2.2.
    vec3 old = pow(texelFetch(under, ivec2(gl_FragCoord.xy), 0).rgb, vec3(1.0 / 2.2));
    result = vec4(pow(coat.a >= 1.0 ? coat.rgb : mix(old, coat.rgb, coat.a), vec3(2.2)), 1.0);
})") : 0;
    if (!fs) return false;
    const GLuint p = gl.glCreateProgram();
    gl.glAttachShader(p, vs), gl.glAttachShader(p, fs);
    gl.glBindAttribLocation(p, 0, "at"), gl.glBindAttribLocation(p, 1, "plane"), gl.glBindAttribLocation(p, 2, "paint");
    gl.glLinkProgram(p);
    gl.glDeleteShader(vs), gl.glDeleteShader(fs);
    GLint ok = 0;
    gl.glGetProgramiv(p, LINK_STATUS, &ok);
    if (!ok) return say("lit paint: the program didn't link"), false;
    g.u_vp = gl.glGetUniformLocation(p, "view"), g.u_eye = gl.glGetUniformLocation(p, "eye"), g.u_law = gl.glGetUniformLocation(p, "law");
    gl.glUseProgram(p);
    gl.glUniform1i(gl.glGetUniformLocation(p, "scene_z"), 0), gl.glUniform1i(gl.glGetUniformLocation(p, "scene_n"), 1), gl.glUniform1i(gl.glGetUniformLocation(p, "under"), 2);
    gl.glGenFramebuffers(1, &g.fbo), gl.glGenVertexArrays(1, &g.vao), gl.glGenBuffers(1, &g.vbo), gl.glGenTextures(1, &g.under);
    gl.glBindVertexArray(g.vao), gl.glBindBuffer(ARRAY_BUFFER, g.vbo);
    gl.glVertexAttribPointer(0, 3, FLOAT_, 0, sizeof(Vert), reinterpret_cast<void*>(offsetof(Vert, p)));
    gl.glVertexAttribPointer(1, 4, FLOAT_, 0, sizeof(Vert), reinterpret_cast<void*>(offsetof(Vert, plane)));
    gl.glVertexAttribPointer(2, 4, UNSIGNED_BYTE_, 1, sizeof(Vert), reinterpret_cast<void*>(offsetof(Vert, rgba)));
    for (GLuint i = 0; i < 3; ++i) gl.glEnableVertexAttribArray(i);
    g.prog = p, g.broken = false;
    return true;
}
struct Saved {
    static constexpr GLenum kCaps[] = {BLEND, DEPTH_TEST, CULL_FACE, SCISSOR_TEST, STENCIL_TEST, FRAMEBUFFER_SRGB, COLOR_LOGIC_OP, RASTERIZER_DISCARD};
    GLint fbo = 0, read = 0, view[4] = {}, vao = 0, buffer = 0, active = 0, tex[3] = {}, sampler[3] = {};
    GLboolean cap[8] = {}, mask[4] = {};
    Saved() {
        gl.glGetIntegerv(DRAW_FRAMEBUFFER_BINDING, &fbo), gl.glGetIntegerv(READ_FRAMEBUFFER_BINDING, &read), gl.glGetIntegerv(VIEWPORT, view);
        gl.glGetIntegerv(VERTEX_ARRAY_BINDING, &vao), gl.glGetIntegerv(ARRAY_BUFFER_BINDING, &buffer);
        gl.glGetIntegerv(ACTIVE_TEXTURE, &active);
        for (GLuint i = 0; i < 3; ++i) gl.glActiveTexture(TEXTURE0 + i), gl.glGetIntegerv(TEXTURE_BINDING_2D, &tex[i]), gl.glGetIntegerv(SAMPLER_BINDING, &sampler[i]);
        gl.glGetBooleanv(COLOR_WRITEMASK, mask);
        for (int i = 0; i < 8; ++i) cap[i] = gl.glIsEnabled(kCaps[i]);
    }
    ~Saved() {
        for (GLuint i = 0; i < 3; ++i) gl.glActiveTexture(TEXTURE0 + i), gl.glBindTexture(TEXTURE_2D, GLuint(tex[i])), gl.glBindSampler(i, GLuint(sampler[i]));
        gl.glActiveTexture(GLenum(active));
        gl.glBindVertexArray(GLuint(vao)), gl.glBindBuffer(ARRAY_BUFFER, GLuint(buffer));
        gl.glBindFramebuffer(DRAW_FRAMEBUFFER, GLuint(fbo)), gl.glViewport(view[0], view[1], view[2], view[3]);
        gl.glBindFramebuffer(READ_FRAMEBUFFER, GLuint(read));
        gl.glColorMask(mask[0], mask[1], mask[2], mask[3]);
        for (int i = 0; i < 8; ++i) cap[i] ? gl.glEnable(kCaps[i]) : gl.glDisable(kCaps[i]);
    }
};
inline bool sized(GLuint unit, GLuint tex) { // still the texture noted a frame ago? It stays bound to this unit.
    if (!gl.glIsTexture(tex)) return false;
    GLint w = 0, h = 0;
    gl.glActiveTexture(TEXTURE0 + unit);
    gl.glBindTexture(TEXTURE_2D, tex);
    gl.glGetTexLevelParameteriv(TEXTURE_2D, 0, TEXTURE_WIDTH, &w), gl.glGetTexLevelParameteriv(TEXTURE_2D, 0, TEXTURE_HEIGHT, &h);
    return w == g.w && h == g.h;
}
// The sun pass is about to begin. `before`: the program that is current now.
inline void pass_begins(GLuint before) {
    float vp[16], eye[3];
    if (!g.good || g.broken || !g.host.camera(vp, eye)) return;
    uint64_t rev = 0;
    const std::vector<Vert>* v = g.host.paint(eye, rev);
    if (!v) return;
    if (v->empty()) { g.shown = true; return; }
    const Saved keep;
    if (make() && sized(0, g.color) && sized(0, g.depth) && sized(1, g.normal)) {
        gl.glBindSampler(0, 0), gl.glBindSampler(1, 0);
        gl.glBindFramebuffer(DRAW_FRAMEBUFFER, g.fbo);
        gl.glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, g.color, 0);
        if (gl.glCheckFramebufferStatus(DRAW_FRAMEBUFFER) == FRAMEBUFFER_COMPLETE) {
            for (GLenum c : Saved::kCaps) gl.glDisable(c);
            gl.glColorMask(1, 1, 1, 0); // shader mods keep the roughness in the alpha
            gl.glViewport(0, 0, g.w, g.h);
            gl.glBindVertexArray(g.vao);
            if (rev != g.rev || !g.count) {
                gl.glBindBuffer(ARRAY_BUFFER, g.vbo);
                gl.glBufferData(ARRAY_BUFFER, intptr_t(v->size() * sizeof(Vert)), v->data(), STREAM_DRAW);
                g.rev = rev, g.count = GLsizei(v->size()), g.mixed = false;
                for (const Vert& x : *v) g.mixed = g.mixed || x.rgba >> 24 != 255;
            }
            gl.glActiveTexture(TEXTURE0 + 2);
            gl.glBindTexture(TEXTURE_2D, g.under), gl.glBindSampler(2, 0);
            const bool fits = g.under_w == g.w && g.under_h == g.h;
            if (g.mixed || !fits) {
                gl.glBindFramebuffer(READ_FRAMEBUFFER, g.fbo);
                if (fits) {
                    gl.glCopyTexSubImage2D(TEXTURE_2D, 0, 0, 0, 0, 0, g.w, g.h);
                } else {
                    gl.glCopyTexImage2D(TEXTURE_2D, 0, RGBA8, 0, 0, g.w, g.h, 0);
                    gl.glTexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, NEAREST), gl.glTexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, NEAREST);
                    g.under_w = g.w, g.under_h = g.h;
                }
            }
            gl.glUseProgram(g.prog);
            gl.glUniformMatrix4fv(g.u_vp, 1, 0, vp), gl.glUniform3f(g.u_eye, eye[0], eye[1], eye[2]);
            gl.glUniform2f(g.u_law, float(g.law.c), float(std::log2(g.law.far_z * g.law.c + 1)));
            gl.glDrawArrays(TRIANGLES, 0, g.count);
            g.shown = true;
            if (!g.drawn++) say("lit paint: drawn into the game's picture");
        } else {
            g.good = false, say("no lit paint: the colour texture can't be drawn into");
        }
        // Not kept attached: the game may delete the texture, and its id may come back as another one.
        gl.glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, 0, 0);
    } else {
        g.good = false; // (another size: noted anew when this pass ends)
    }
    gl.glUseProgram(before);
}

// Called with the program the game is about to use, before it is.
inline void before_use(GLuint p) {
    if (g.sun && p != g.sun) {
        const GLuint ended = g.sun;
        g.sun = 0;
        if (g.on) pass_ends(ended);
    }
    if (!g.on || g.pass < 0 || !p || !is_sun(p) || p == g.sun) return;
    if (g.pass++) return; // a later one lights a vehicle camera's screen
    GLint before = 0;
    gl.glGetIntegerv(0x8B8D /* CURRENT_PROGRAM */, &before);
    pass_begins(GLuint(before));
    g.sun = p;
}
// Around the game's frame function.
inline void frame_begins() { g.pass = 0; }
inline void frame_ends() { g.pass = -1; }
} // namespace lit
