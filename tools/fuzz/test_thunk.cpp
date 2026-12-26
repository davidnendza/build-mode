// The spray can's hook (index_detour in can_hand.inc) through the SDK's preserving thunk: it must know who called, and leave
// every register alone. The detour is cut from the source by build_thunk.bat (cut_detour.inc).
#include <windows.h>
#include <intrin.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include "preserving_thunk.h"

extern "C" uint32_t call_kept(void* fn, void* inv, uint8_t raw, uintptr_t* ret);
uintptr_t g_base = 0;
uintptr_t game_base() { return g_base; }
bool g_mine = true;
bool mine(uintptr_t) { return g_mine; }
int g_k = 7;
using IndexFn = uint32_t(__fastcall*)(uintptr_t, uint8_t);
uint32_t __fastcall original(uintptr_t inv, uint8_t raw) { return *reinterpret_cast<uint32_t*>(inv) + raw; }
IndexFn g_index = &original;
#include "cut_detour.inc"

int main() {
    int bad = 0;
    const auto is = [&](const char* what, uint32_t got, uint32_t want) { if (got != want) ++bad, printf("%s: %u, not %u\n", what, got, want); };
    void* const t = preserving_thunk::build(reinterpret_cast<const void*>(&index_detour));
    if (!t) { printf("no thunk\n"); return 1; }
    uint32_t inv = 40;
    uintptr_t ret = 0;
    g_base = 0;
    is("another caller", call_kept(t, &inv, 2, &ret), 42);
    for (const uintptr_t r : {0x722534, 0x7227b9, 0x723ee3}) {
        g_base = ret - r; // now the call above is one of the three
        g_mine = true;
        is("our character", call_kept(t, &inv, 2, &ret), 7);
        g_mine = false;
        is("someone else's", call_kept(t, &inv, 2, &ret), 42);
        g_base += 1, g_mine = true;
        is("one byte off", call_kept(t, &inv, 2, &ret), 42);
    }
    // the test itself: a plain C++ function does change them
    volatile double x = 2;
    static const IndexFn plain = [](uintptr_t p, uint8_t raw) -> uint32_t { __m128i z = _mm_setzero_si128(); _mm_storeu_si128(reinterpret_cast<__m128i*>(p + 16), z); return raw; };
    alignas(16) uint8_t room[64] = {};
    is("without the thunk", call_kept(reinterpret_cast<void*>(plain), room, 2, &ret), 0xdead);
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f), QueryPerformanceCounter(&a);
    for (int i = 0; i < 1000000; ++i) call_kept(t, &inv, 2, &ret);
    QueryPerformanceCounter(&b);
    printf("%.1f ns a call\nthunk: %s\n", 1e9 * double(b.QuadPart - a.QuadPart) / double(f.QuadPart) / 1e6, bad ? "WRONG" : "OK");
    return bad != 0;
    (void)x;
}
