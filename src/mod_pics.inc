// The pictures of parts from mods (render thread): has the game drawn one, or is it all one colour? A flat one is as good as
// none (part_icon draws a name instead). Included by build_mode.cpp.
#include <GL/gl.h>
constexpr uintptr_t kPicsDone = 0x15a3;  // the game's editor: 1 once it has gone through its list and drawn them
std::atomic<bool> g_pics_drawn{false};   // that, as of the last second (game thread)

// Is there a picture in it, or one flat colour?
int look_into(uint32_t tex) {
    GLint was = 0, pbo = 0, w = 0, h = 0, row = 0, skip_r = 0, skip_p = 0, align = 0;
    for (int i = 0; i < 20 && glGetError() != GL_NO_ERROR; ++i) {}
    glGetIntegerv(0x88ED, &pbo); // GL_PIXEL_PACK_BUFFER_BINDING: with one bound the pixels would go there
    if (pbo || !glIsTexture(tex)) return 2;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &was);
    glGetIntegerv(GL_PACK_ROW_LENGTH, &row), glGetIntegerv(GL_PACK_SKIP_ROWS, &skip_r), glGetIntegerv(GL_PACK_SKIP_PIXELS, &skip_p), glGetIntegerv(GL_PACK_ALIGNMENT, &align);
    int r = 2;
    glBindTexture(GL_TEXTURE_2D, tex);
    if (glGetError() == GL_NO_ERROR) {
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w), glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
        if (w > 0 && h > 0 && w <= 512 && h <= 512) {
            std::vector<uint32_t> px(size_t(w) * size_t(h));
            glPixelStorei(GL_PACK_ROW_LENGTH, 0), glPixelStorei(GL_PACK_SKIP_ROWS, 0), glPixelStorei(GL_PACK_SKIP_PIXELS, 0), glPixelStorei(GL_PACK_ALIGNMENT, 4);
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
            glPixelStorei(GL_PACK_ROW_LENGTH, row), glPixelStorei(GL_PACK_SKIP_ROWS, skip_r), glPixelStorei(GL_PACK_SKIP_PIXELS, skip_p), glPixelStorei(GL_PACK_ALIGNMENT, align);
            if (glGetError() == GL_NO_ERROR) r = std::all_of(px.begin(), px.end(), [&](uint32_t v) { return v == px[0]; }) ? 0 : 1;
        }
    }
    glBindTexture(GL_TEXTURE_2D, GLuint(was));
    for (int i = 0; i < 20 && glGetError() != GL_NO_ERROR; ++i) {}
    return r;
}
// A few each frame while the panel shows, each once: reading one back makes the game wait for the graphics card.
void look_at_mod_pics() {
    if (!g_pics_drawn.load()) return; // (before that a texture can hold anything)
    static uint32_t seen[parts::kMostMods];
    static int next = 0;
    const int n = parts::count() - parts::kPartCount;
    for (int looked = 0, i = 0; i < n && looked < 4; ++i) {
        next = next + 1 < n ? next + 1 : 0;
        const uint32_t tex = g_part_tex[parts::kPartCount + next].load();
        if (!tex || tex == seen[next]) continue;
        seen[next] = tex, ++looked;
        g_tex_flat[next].store(look_into(tex) == 0);
    }
}
