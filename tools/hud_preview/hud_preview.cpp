// Draws the real HUD (cut by gen_hud.py) with the spray can in hand, in a hidden window: hud_<name>.bmp.
#include <windows.h>
#include <GL/gl.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "gl_ui.h"
#include "gl_text.h"
#include "../../src/parts_table.h"
#include "../../src/can.h"
void swlog(const char* f, ...) { puts(f); }
#include "stubs_hud.inc"
#include "hud_cut.inc"
void g_test_panel(bool on) { g_panel_show.store(on), g_cursor_freed.store(on), g_cur_x.store(1000), g_cur_y.store(700); }
static void shot(const char* name, int W, int H, void (*draw)(int, int)) {
    HWND w = CreateWindowA("STATIC", "p", WS_POPUP, 0, 0, W, H, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    HDC dc = GetDC(w);
    PIXELFORMATDESCRIPTOR p{sizeof p, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    p.cAlphaBits = 8;
    SetPixelFormat(dc, ChoosePixelFormat(dc, &p), &p);
    wglMakeCurrent(dc, wglCreateContext(dc));
    ShowWindow(w, SW_SHOWNOACTIVATE);
    glViewport(0, 0, W, H), glClearColor(0.52f, 0.71f, 0.81f, 1), glClear(GL_COLOR_BUFFER_BIT);
    if (!glui::begin(W, H)) { puts("glui failed"); return; }
    draw(W, H);
    glui::end();
    std::vector<unsigned char> px(size_t(W) * H * 4);
    glFinish(), glReadBuffer(GL_BACK), glReadPixels(0, 0, W, H, 0x80E1, GL_UNSIGNED_BYTE, px.data());
    BITMAPFILEHEADER f{0x4d42, DWORD(54 + px.size()), 0, 0, 54};
    BITMAPINFOHEADER b{40, W, H, 1, 32};
    FILE* o = fopen((std::string("hud_") + name + ".bmp").c_str(), "wb");
    fwrite(&f, 14, 1, o), fwrite(&b, 40, 1, o), fwrite(px.data(), 1, px.size(), o), fclose(o);
}
int main(int ac, char** av) {
    const uint32_t col[9] = {0xffffff, 0x202020, 0xd32f2f, 0xf57c00, 0xfbc02d, 0x388e3c, 0x1976d2, 0x7b1fa2, 0x795548};
    for (int i = 0; i < 9; ++i) g_hud_color[i].store(col[i]);
    for (int i = 0; i < 48; ++i) g_pal[i].store(uint32_t(i * 0x05070b * 11) & 0xffffff);
    for (int i = 48; i < 60; ++i) g_pal[i].store(0xd32f2f - (i - 48) * 0x080402);
    g_pal_n.store(60);
    g_hud_can.store(true), g_hud_mouse.store(true), g_hud_panel.store(true), g_hud_cslot.store(3), g_hud_width.store(1), g_hud_mirror.store(1);
    strcpy(g_hint_can, "LMB hold: spray   RMB: take this colour   1-9 / wheel: colour   X: width   Tab: colours   N: mirror   Ctrl+Z undo   P: put the can away");
    const bool open = ac > 1 && atoi(av[1]);
    g_test_panel(open);
    const int W = ac > 2 ? atoi(av[2]) : 1920, H = ac > 3 ? atoi(av[3]) : 1080;
    shot(open ? "panel" : "bar", W, H, [](int w, int h) { draw_hud(w, h, 1, true, ""); });
}
