// Draws the money box with the real drawing library in a hidden window and saves it as preview.bmp.
#include "gl_ui.h"
#include <windows.h>
#include <GL/gl.h>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
void swlog(const char* f, ...) { puts(f); }
std::string hud_dollars(int64_t v) {
    std::string d = std::to_string(v);
    for (int i = int(d.size()) - 3; i > 0; i -= 3) d.insert(size_t(i), ",");
    return "$" + d;
}
#include "../../src/money_box.inc"
int main() {
    const int W = 760, H = 330;
    HWND w = CreateWindowA("STATIC", "p", WS_POPUP, 0, 0, W, H, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    HDC dc = GetDC(w);
    PIXELFORMATDESCRIPTOR p{sizeof p, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    p.cAlphaBits = 8;
    SetPixelFormat(dc, ChoosePixelFormat(dc, &p), &p);
    wglMakeCurrent(dc, wglCreateContext(dc));
    ShowWindow(w, SW_SHOWNOACTIVATE);
    glViewport(0, 0, W, H);
    glClearColor(0.52f, 0.81f, 0.81f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!glui::begin(W, H)) { puts("glui failed"); return 1; }
    money_box(20, 50, 1, 100392, 15), money_box(270, 50, 1, 100392, -1), money_box(510, 50, 1, 12, 250);
    money_box(20, 170, 1, 2147483647, 1234567), money_box(270, 170, 1, 0, 0);
    money_box(510, 250, 1.333f, 100392, 15);
    glui::end();
    std::vector<unsigned char> px(size_t(W) * H * 4);
    glFinish();
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, W, H, 0x80E1, GL_UNSIGNED_BYTE, px.data()); // BGRA, bottom up like a BMP
    BITMAPFILEHEADER f{0x4d42, DWORD(54 + px.size()), 0, 0, 54};
    BITMAPINFOHEADER b{40, W, H, 1, 32};
    FILE* o = fopen("preview.bmp", "wb");
    fwrite(&f, 14, 1, o), fwrite(&b, 40, 1, o), fwrite(px.data(), 1, px.size(), o), fclose(o);
    puts("ok");
}
