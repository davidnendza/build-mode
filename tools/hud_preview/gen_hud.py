# cuts the HUD drawing out of build_mode.cpp for hud_preview.cpp
import re
t=open('../../src/build_mode.cpp',encoding='utf-8').read()
i=t.index('std::atomic<bool> g_hud_on{false};'); j=t.index('\n}\n',t.index('void draw_hud(int w, int h, int slot'))+3
s=t[i:j]
s=re.sub(r'#include "(\w+\.inc)"',r'#include "../../src/\1"',s)
open('hud_cut.inc','w',encoding='utf-8').write(s)
