// ---- the vehicles panel: a name to type and the files in the game's vehicle folder (save or load), or the workshop's
// (load), and its drawing ----
// Included by build_mode.cpp before draw_hud. files.inc (game thread) fills it in.
std::atomic<bool> g_hud_files{false}; // the panel that is open is this one
std::atomic<bool> g_files_save{false}; // ... and saves (else loads)
std::atomic<bool> g_hud_load{false};  // a loaded vehicle's outline is in hand
char g_hint_files_save[192] = "", g_hint_files_load[192] = "", g_hint_load[256] = "";
struct CardPic { // the picture on the card
    static constexpr int kSize = 256;
    std::string key; // the row's
    std::vector<uint8_t> px;
};
struct FilesView {
    bool shop = false;        // load: the workshop's vehicles, not the player's own
    bool save = false;        // save the build; else: load a vehicle
    std::string typed;        // the name (save) or the search (load)
    struct Row {
        std::string name, info; // info: at the right (own: when it was saved and its size; workshop: who made it)
        uint64_t id = 0;        // the workshop item, 0: one's own
        std::string more, why;  // on the card; why: it can't be loaded
        std::string key() const { return id ? "#" + std::to_string(id) : name; }
    };
    std::vector<Row> rows;    // the files that match
    size_t all = 0;           // how many there are in all
    std::string replace;      // save: this file is there already, asked once (as typed)
    std::string busy;         // what is going on, instead of the button
    float scroll = 0;
    bool carded = false;      // load: the card beside the list shows this one
    Row card;
    std::shared_ptr<const CardPic> pic; // its picture, once read
    const char* none = "";    // no rows at all: why
};
std::mutex g_files_mu; // the game thread writes, the render thread reads
FilesView g_fv;

struct FilesLayout {
    float k, x, y, w, h;     // the box
    float fx, fy, fw, fh;    // the text field
    float bx, bw;            // the button beside it (save)
    float top, row, view, max_scroll;
    float lw, cw;            // the list's width; the card's beside it (0: none)
    float tx[2], ty, tw, th; // the two lists' names (load)
};
FilesLayout files_layout(const Layout& L, int win_w, bool save, size_t rows) {
    FilesLayout P{};
    const float k = P.k = L.k, pad = std::floor(12 * k);
    P.row = std::floor(30 * k);
    P.lw = P.w = std::floor(std::fmin(620 * k, win_w - 24.f));
    P.cw = !save && win_w >= P.lw + 324 * k ? std::floor(300 * k) : 0;
    const float head = std::floor(38 * k), field = std::floor(36 * k), low = L.by - std::floor(38 * k);
    const float most = std::fmax(P.row * 2, low - 88 * k - head - field - 3 * pad);
    P.view = std::floor(std::fmin(most, P.row * 14) / P.row) * P.row; // (always as tall: it doesn't jump while you type)
    P.max_scroll = std::fmax(0.f, P.row * float(rows) - P.view);
    P.h = head + field + P.view + 3 * pad;
    P.w = P.lw + P.cw;
    P.x = std::floor((win_w - P.w) * 0.5f), P.y = std::fmax(88 * k, low - P.h);
    P.fx = P.x + pad, P.fy = P.y + pad + head - std::floor(6 * k), P.fh = field;
    P.bw = save ? std::floor(130 * k) : 0, P.bx = P.x + P.lw - pad - P.bw;
    P.fw = P.lw - 2 * pad - (save ? P.bw + pad : 0);
    P.tw = std::floor(150 * k), P.th = std::floor(28 * k), P.ty = P.y + std::floor(8 * k);
    P.tx[0] = P.fx, P.tx[1] = P.fx + P.tw + std::floor(6 * k);
    P.top = P.fy + field + pad;
    return P;
}
enum class FilesHit { none, box, field, button, row, tab }; // tab: row says which
FilesHit files_at(const FilesLayout& P, const FilesView& v, float x, float y, int& row) {
    row = -1;
    if (x < P.x || x >= P.x + P.w || y < P.y || y >= P.y + P.h) return FilesHit::none;
    if (!v.save && y >= P.ty && y < P.ty + P.th)
        for (int i = 0; i < 2; ++i)
            if (x >= P.tx[i] && x < P.tx[i] + P.tw) { row = i; return FilesHit::tab; }
    if (x >= P.x + P.lw) return FilesHit::box; // the card
    if (y >= P.fy && y < P.fy + P.fh) return x >= P.fx && x < P.fx + P.fw ? FilesHit::field : v.save && x >= P.bx && x < P.bx + P.bw ? FilesHit::button : FilesHit::box;
    if (y < P.top || y >= P.top + P.view) return FilesHit::box;
    const int r = int((y - P.top + v.scroll) / P.row);
    if (r < 0 || size_t(r) >= v.rows.size()) return FilesHit::box;
    row = r;
    return FilesHit::row;
}
uint32_t card_texture(const std::shared_ptr<const CardPic>& pic) { // render thread; one at a time
    static std::shared_ptr<const CardPic> made;
    static uint32_t tex = 0;
    if (pic == made) return tex;
    if (tex) {
        static const auto del = reinterpret_cast<void(WINAPI*)(int, const uint32_t*)>(GetProcAddress(GetModuleHandleW(L"opengl32.dll"), "glDeleteTextures"));
        if (del) del(1, &tex);
        tex = 0;
    }
    made = pic;
    if (pic) tex = glui::upload_image(CardPic::kSize, CardPic::kSize, pic->px.data());
    return tex;
}
void draw_files_card(const FilesLayout& P, const FilesView& v) {
    using namespace glui;
    const float k = P.k, pad = std::floor(12 * k), x = P.x + P.lw + pad, w = P.cw - 2 * pad, mid = x + w * 0.5f, bottom = P.y + P.h - pad;
    rect(P.x + P.lw, P.y + pad, 1, P.h - 2 * pad, 0, kUiSep);
    const uint32_t tex = card_texture(v.carded ? v.pic : nullptr);
    if (!v.carded) return;
    float y = P.y + pad + 14 * k;
    wrap_text(v.card.name, 17 * k, w, 3, Weight::Semibold, [&](const char* s) { text_kept(s), text(s, mid, y, 17 * k, Weight::Semibold, kUiOrange, Align::Center), y += 21 * k; });
    y -= 6 * k;
    rect(x, y, w, 1, 0, kUiSep), y += 10 * k;
    const float pic = std::floor(std::fmin(w, bottom - y - 90 * k));
    rect(mid - pic * 0.5f, y, pic, pic, 4, kUiCell);
    if (tex) image(tex, mid - pic * 0.5f + 2, y + 2, pic - 4, pic - 4, {}, rgb(0xffffff));
    else text("no picture", mid, y + pic * 0.5f, 14 * k, Weight::Regular, rgb(0x808080), Align::Center);
    y += pic + 20 * k;
    char t[160];
    const auto line = [&](const std::string& s, uint32_t col) { snprintf(t, sizeof t, "%.150s", s.c_str()), text_kept(t), text(t, x, y, fit_text(t, sizeof t, 14 * k, w, Weight::Regular), Weight::Regular, rgb(col)), y += 19 * k; };
    if (v.card.id && !v.card.info.empty()) line("by " + v.card.info, 0xe0e0e0);
    line(v.card.id ? v.card.more : v.card.info, 0xb0b0b0);
    if (!v.card.why.empty()) wrap_text("Can't be loaded: " + v.card.why, 14 * k, w, 3, Weight::Regular, [&](const char* s) { text(s, x, y, 14 * k, Weight::Regular, rgb(0xff7060)), y += 18 * k; });
}
void draw_files_panel(const Layout& L, int w, bool live, float mx, float my) {
    using namespace glui;
    FilesView v;
    {
        std::lock_guard<std::mutex> lk(g_files_mu);
        v = g_fv;
    }
    const FilesLayout P = files_layout(L, w, v.save, v.rows.size());
    const float k = P.k, pad = std::floor(12 * k), ts = 15 * k;
    shadow(P.x, P.y, P.w, P.h, 8, 14, rgb(0x000000, 0.45f));
    rect(P.x, P.y, P.w, P.h, 6, kUiPanel, 1, kUiSep);
    if (v.save) text("Save this build", P.x + pad, P.y + pad + 14 * k, 18 * k, Weight::Semibold, kUiOrange);
    char t[300];
    snprintf(t, sizeof t, v.shop ? "%zu of %zu" : "%zu of %zu saved", v.rows.size(), v.all);
    text(t, P.x + P.lw - pad, P.y + pad + 14 * k, 13 * k, Weight::Regular, rgb(0xb0b0b0), Align::Right);
    int at = -1;
    const FilesHit hit = live ? files_at(P, v, mx, my, at) : FilesHit::none;
    const auto mid = [&](float y, float h, float size) { return y + h * 0.5f + 0.35f * size; };
    if (!v.save)
        for (int i = 0; i < 2; ++i) {
            const bool on = v.shop == (i == 1), hov = hit == FilesHit::tab && at == i;
            rect(P.tx[i], P.ty, P.tw, P.th, 4, on || hov ? kUiCellHover : kUiCell, on ? 2.f : 1.f, on ? kUiOrange : rgb(0xffffff, hov ? 0.5f : 0.15f));
            text(i ? "Workshop" : "My vehicles", P.tx[i] + P.tw * 0.5f, mid(P.ty, P.th, 15 * k), 15 * k, Weight::Semibold, on ? kUiOrange : rgb(0xd8d8d8), Align::Center);
        }
    if (P.cw > 0) draw_files_card(P, v);
    rect(P.fx, P.fy, P.fw, P.fh, 4, kUiCellHover, 2, kUiOrange);
    const char* s = v.typed.c_str();
    while (*s && text_width(s, 17 * k, Weight::Regular) > P.fw - 28 * k) ++s;
    const bool on = (GetTickCount64() / 500) % 2 != 0;
    if (*s) snprintf(t, sizeof t, "%s%s", s, on ? "|" : ""), text(t, P.fx + 10 * k, mid(P.fy, P.fh, 17 * k), 17 * k, Weight::Regular, rgb(0xf0e6dc));
    else {
        text(v.save ? "type a name" : "type to search", P.fx + 14 * k, mid(P.fy, P.fh, 17 * k), 17 * k, Weight::Regular, rgb(0x909090));
        if (on) text("|", P.fx + 10 * k, mid(P.fy, P.fh, 17 * k), 17 * k, Weight::Regular, rgb(0xf0e6dc));
    }
    if (v.save) {
        const bool again = !v.replace.empty(), ready = !v.typed.empty() && v.busy.empty();
        rect(P.bx, P.fy, P.bw, P.fh, 4, again ? rgb(0xa03a2a) : ready ? kUiOrange : kUiCell, hit == FilesHit::button ? 2.f : 1.f, rgb(0xffffff, hit == FilesHit::button ? 0.7f : 0.2f));
        text(!v.busy.empty() ? v.busy.c_str() : again ? "Replace it" : "Save", P.bx + P.bw * 0.5f, mid(P.fy, P.fh, 16 * k), 16 * k, Weight::Semibold, ready ? rgb(0xffffff) : rgb(0x909090), Align::Center);
    }
    if (v.rows.empty()) {
        text(!v.all ? (v.none[0] ? v.none : "no saved vehicles") : v.save ? "a new name" : "nothing matches", P.x + P.lw * 0.5f, P.top + P.row, ts, Weight::Regular, rgb(0xb0b0b0), Align::Center);
        return;
    }
    set_clip(P.x, P.top, P.lw, P.view);
    for (size_t i = size_t(std::fmax(0.f, v.scroll / P.row)); i < v.rows.size(); ++i) {
        const float y = P.top + float(i) * P.row - v.scroll;
        if (y > P.top + P.view) break;
        const bool hov = hit == FilesHit::row && at == int(i), bad = !v.rows[i].why.empty();
        rect(P.x + pad, y + 1, P.lw - 2 * pad, P.row - 2, 3, hov ? kUiCellHover : kUiCell, hov ? 1.f : 0.f, rgb(0xffffff, 0.5f));
        if (!text_room(v.rows[i].name)) continue;
        float iw = 0;
        if (text_room(v.rows[i].info)) {
            snprintf(t, sizeof t, "%.80s", v.rows[i].info.c_str());
            const float is = fit_text(t, sizeof t, 13 * k, P.lw * 0.45f, Weight::Regular);
            iw = text_width(t, is, Weight::Regular);
            text(t, P.x + P.lw - pad - 12 * k, mid(y, P.row, 13 * k), is, Weight::Regular, rgb(0xb0b0b0), Align::Right);
        }
        snprintf(t, sizeof t, "%.250s", v.rows[i].name.c_str());
        const float ns = fit_text(t, sizeof t, ts, P.lw - 2 * pad - iw - 40 * k, Weight::Regular);
        text(t, P.x + pad + 10 * k, mid(y, P.row, ts), ns, Weight::Regular, bad ? rgb(0x808080) : hov ? kUiOrange : rgb(0xf0e6dc));
    }
    clear_clip();
    if (P.max_scroll > 0) {
        const float bh = std::fmax(20 * k, P.view * P.view / (P.view + P.max_scroll));
        rect(P.x + P.lw - std::floor(8 * k), P.top + (P.view - bh) * std::fmin(1.f, v.scroll / P.max_scroll), std::floor(3 * k), bh, 1, rgb(0xffffff, 0.35f));
    }
}
