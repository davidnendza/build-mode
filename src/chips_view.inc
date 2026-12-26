// ---- the player's microcontrollers, own and workshop, in the parts panel (both threads) ----
// Included by build_mode.cpp before layout(). chips_hand.inc (game thread) reads the files and fills this in; the render
// thread draws it. A panel item number from parts::kAll on is one of the microcontrollers shown.
struct ChipRow {
    std::string file;       // its file's name without .xml: what the list shows and the search looks in
    std::string name, desc; // as the file says
    std::string find;       // all of that in small letters
    std::shared_ptr<const std::string> text; // the definition as a vehicle holds it; null: not usable, see why
    std::string why;
    bool unread = false;    // it couldn't be opened just now: tried again next time
    chip::Info info;        // (its views point into *text)
    int in = 0, out = 0;    // pins
    std::array<uint16_t, 16> icon{}; // 16 x 16 dots: row 0 at the bottom, bit 0 at the left
    uint64_t size = 0, time = 0;     // of the file, to see whether it changed
    std::vector<std::string> labels; // of its pins, as in info.pins
    uint64_t shop = 0;               // the workshop item it is, 0: one of the player's own
};
using ChipRef = std::shared_ptr<const ChipRow>;
using ChipList = std::vector<ChipRef>;
constexpr int kMaxChipRows = 1024;    // both kinds together, half of it each
constexpr int kChipDrawer = parts::kCategoryCount, kShopDrawer = kChipDrawer + 1, kDrawers = kShopDrawer + 1; // the panel's last drawers
constexpr int kHeldChip = -2;                      // g_hud_held: a microcontroller is in hand
std::mutex g_chip_mu;
std::shared_ptr<const ChipList> g_chip_shown = std::make_shared<const ChipList>(); // those that match the search
ChipRef g_chip_hud;                                                               // the one in hand
std::atomic<int> g_chip_n{0}, g_chip_own{0};                                      // how many are shown; the player's own come first
struct ChipSnap { std::shared_ptr<const ChipList> list; ChipRef held; };
ChipSnap chip_snap() {
    std::lock_guard<std::mutex> lk(g_chip_mu);
    return {g_chip_shown, g_chip_hud};
}
ChipRef chip_item(const ChipSnap& s, int item) { // item: a panel item number, or kHeldChip
    if (item == kHeldChip) return s.held;
    const int i = item - parts::kAll;
    return i >= 0 && size_t(i) < s.list->size() ? (*s.list)[size_t(i)] : nullptr;
}
const char* drawer_name(int c) { return c == kChipDrawer ? "Microcontrollers" : c == kShopDrawer ? "Workshop Microcontrollers" : parts::kCategoryName[c]; }

// Its icon as a picture, made the first time it is drawn (render thread; a few a frame). 0: none, or not yet.
int g_chip_uploads = 0; // this frame's
uint32_t chip_tex(const std::array<uint16_t, 16>& icon) {
    static std::map<std::array<uint16_t, 16>, uint32_t> made;
    if (const auto k = made.find(icon); k != made.end()) return k->second;
    if (g_chip_uploads >= 4 || made.size() >= 1024) return 0;
    bool any = false;
    for (const uint16_t r : icon) any = any || r;
    if (!any) return 0;
    ++g_chip_uploads;
    constexpr int kDot = 4, kSize = 16 * kDot;
    std::vector<uint8_t> px(size_t(kSize) * kSize * 4);
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            uint8_t* p = &px[size_t(y * kSize + x) * 4];
            p[0] = p[1] = p[2] = 255, p[3] = icon[size_t(15 - y / kDot)] >> (x / kDot) & 1 ? 255 : 0;
        }
    return made[icon] = glui::upload_image(kSize, kSize, px.data());
}
// Every text on screen is a picture of its own to the drawing library, which keeps each for 600 frames, has room for 512
// and draws no new text at all while it is full. So the lists and cards count theirs here (render thread) and hold new
// ones back in time.
struct {
    std::unordered_map<std::string, uint32_t> seen; // text -> the frame it was drawn last
    uint32_t frame = 0;
    int fresh = 0; // new names this frame
    bool rest = true; // the list isn't being scrolled
} g_texts;
void texts_frame(float scroll) { // once a frame
    static float last = 0;
    static ULONGLONG at = 0;
    if (scroll != last) last = scroll, at = GetTickCount64();
    g_texts.rest = GetTickCount64() - at > 200;
    g_texts.fresh = 0;
    if (++g_texts.frame % 30 == 0) std::erase_if(g_texts.seen, [](const auto& e) { return g_texts.frame - e.second > 600; });
}
void text_kept(const std::string& s) { g_texts.seen[s] = g_texts.frame; } // drawn in any case
bool text_room(const std::string& s) { // a list's text: may it be drawn now?
    if (const auto k = g_texts.seen.find(s); k != g_texts.seen.end()) { k->second = g_texts.frame; return true; }
    if (g_texts.seen.size() >= (g_texts.rest ? 380u : 250u) || g_texts.fresh >= 10) return false; // (each new one costs time, too)
    ++g_texts.fresh, text_kept(s);
    return true;
}
// tile: in the list, with its name under the picture (most have the game's own picture, all the same).
void chip_icon(const ChipRow& c, float x, float y, float size, float alpha, bool tile) {
    using namespace glui;
    const float pic = tile ? std::floor(size * 0.7f) : size, px = x + std::floor((size - pic) * 0.5f);
    if (const uint32_t tex = c.text ? chip_tex(c.icon) : 0) {
        const float in = std::floor(pic * 0.12f);
        image(tex, px + in, y + in, pic - 2 * in, pic - 2 * in, {}, rgb(0xf0e6dc, alpha));
    } else {
        char t[4] = {};
        int n = 0;
        for (const char ch : c.file)
            if (n < 3 && ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || (n == 0 && ch >= 'a' && ch <= 'z'))) t[n++] = ch;
        text(t, x + size * 0.5f, y + pic * 0.6f, std::fmax(9.f, pic * 0.32f), Weight::Semibold, rgb(c.text ? 0xd8d8d8 : 0x707070, alpha), Align::Center);
    }
    if (!tile || !text_room(c.file)) return;
    const float px_h = std::fmax(9.f, std::floor(size * 0.17f));
    char b[48];
    snprintf(b, sizeof b, "%.40s", c.file.c_str());
    size_t fits = 0, over = strlen(b) + 1; // the most bytes that fit, by halves (measuring is slow)
    if (text_width(b, px_h, Weight::Regular) <= size - 4) fits = over - 1;
    else
        while (over - fits > 1) {
            const size_t m = (fits + over) / 2;
            char t[48];
            memcpy(t, b, m), t[m] = 0;
            (text_width(t, px_h, Weight::Regular) <= size - 4 ? fits : over) = m;
        }
    while (fits > 0 && (static_cast<unsigned char>(b[fits]) & 0xc0) == 0x80) --fits; // (whole letters)
    b[fits] = 0;
    text(b, x + size * 0.5f, y + size * 0.9f, px_h, Weight::Regular, rgb(c.text ? 0xc0c0c0 : 0x707070, alpha), Align::Center);
}
