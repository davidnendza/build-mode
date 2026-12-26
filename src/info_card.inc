// ---- the info card in the parts panel, laid out like the workbench's (render thread) ----
// Included by build_mode.cpp before draw_hud: name, price, tags, picture, description, mass, then the inputs and outputs.
// Longer than its place: the wheel over it scrolls.
std::atomic<int> g_card_scroll{0}, g_card_max{0}; // pixels (the game thread's wheel; the render thread's measure)

void pill(const char* s, float x, float y, float w, float h, uint32_t col) { // a type's name on its colour
    using namespace glui;
    rect(x, y, w, h, h * 0.5f, rgb(col));
    const float light = 0.3f * float(col >> 16 & 255) + 0.59f * float(col >> 8 & 255) + 0.11f * float(col & 255);
    char b[24];
    snprintf(b, sizeof b, "%s", s);
    const float sz = fit_text(b, sizeof b, h * 0.68f, w - 6, Weight::Regular);
    text(b, x + w * 0.5f, y + h * 0.5f + 0.35f * sz, sz, Weight::Regular, light > 110 ? rgb(0x1c1c1c) : rgb(0xffffff), Align::Center);
}
struct InfoCard {
    std::string title, sub, tags, desc, why; // why: it can't be used
    std::vector<std::string> notes;          // small lines under the description
    std::string mass, size;
    struct Pin { int type; bool out; std::string label; };
    std::vector<Pin> pins;
};
// What the game says about a part, from its own files (rom/data/definitions): tags and description. Read once each.
struct PartText { std::string tags, desc; };
const PartText& part_text(int i) {
    static std::map<int, PartText> known;
    const auto [k, fresh] = known.try_emplace(i);
    if (!fresh) return k->second;
    wchar_t b[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(nullptr, b, DWORD(std::size(b)));
    if (!n || n >= std::size(b)) return k->second;
    std::wstring p(b, n);
    p.resize(p.find_last_of(L"\\/") + 1);
    p += L"rom\\data\\definitions\\";
    for (const char* s = parts::kParts[i].stem; *s; ++s) p += wchar_t(static_cast<unsigned char>(*s));
    p += L".xml";
    const HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return k->second;
    std::string x(std::min<size_t>(GetFileSize(f, nullptr), 4u << 20), 0);
    DWORD got = 0;
    if (!ReadFile(f, x.data(), DWORD(x.size()), &got, nullptr)) got = 0;
    CloseHandle(f);
    x.resize(got);
    const auto attr = [&](const char* tag, const char* name) {
        std::string_view v;
        bool dbl;
        const size_t a = x.find(tag), e = a == x.npos ? a : x.find('>', a);
        return e != x.npos && chip::attr_any(std::string_view(x).substr(a, e - a + 1), name, v, dbl) ? plain_text(v, 1500) : std::string();
    };
    k->second.tags = attr("<definition ", "tags");
    k->second.desc = attr("<tooltip_properties ", "short_description");
    const std::string more = attr("<tooltip_properties ", "description");
    if (!more.empty() && more != k->second.desc) k->second.desc += (k->second.desc.empty() ? "" : " ") + more;
    // "[$[action_use_seat]]" stands for a key the player set: said in words.
    std::string& s = k->second.desc;
    for (size_t a; (a = s.find("$[")) != s.npos;) {
        const size_t e = s.find(']', a);
        if (e == s.npos) break;
        std::string key = s.substr(a + 2, e - a - 2);
        if (key.compare(0, 7, "action_") == 0) key.erase(0, 7);
        for (char& ch : key) ch = ch == '_' ? ' ' : ch;
        s.replace(a, e - a + 1, key + " key");
    }
    return k->second;
}
std::string mod_title(std::string s) { // "[name]" -> name
    if (s.size() > 2 && s.front() == '[' && s.back() == ']') s = s.substr(1, s.size() - 2);
    return s;
}
InfoCard part_card(int i) {
    const parts::PartDef& d = parts::at(i);
    const modpool::Part* mod = modpool::part(i);
    const PartText t = mod ? PartText{mod->s.tags, mod->s.desc} : part_text(i);
    InfoCard c;
    c.title = d.name, c.desc = t.desc;
    // The line of tags as the workbench has it: the drawer, the part's own, then the types of its nodes.
    const auto tag = [&](std::string s) {
        for (char& ch : s) ch = char(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
        if (!s.empty() && (", " + c.tags + ",").find(", " + s + ",") == std::string::npos) c.tags += (c.tags.empty() ? "" : ", ") + s;
    };
    tag(parts::kCategoryName[d.cat]);
    for (size_t a = 0; a < t.tags.size();) {
        const size_t e = std::min(t.tags.find(',', a), t.tags.size());
        size_t b = a, z = e;
        while (b < z && t.tags[b] == ' ') ++b;
        while (z > b && t.tags[z - 1] == ' ') --z;
        tag(t.tags.substr(b, z - b)), a = e + 1;
    }
    if (d.dlc) c.notes.push_back(parts::kDlcName[d.dlc]);
    if (d.child) c.notes.push_back("two parts: it moves");
    if (mod && !mod->s.mod.empty()) c.notes.push_back("mod: " + mod_title(mod->s.mod));
    char b[32];
    snprintf(b, sizeof b, "%g", double(d.mass));
    c.mass = b;
    def_nodes(&d, [&](int, int, int, int type, bool out, const char* label, int) { c.pins.push_back({uint8_t(type), out, label}), tag(wire_kind_text(type)); });
    return c;
}
InfoCard chip_card(const ChipRow& r) {
    InfoCard c;
    c.title = r.file, c.why = r.why;
    if (r.name != r.file) c.sub = r.name;
    if (!r.text) return c;
    c.desc = r.desc.empty() ? "No description set." : r.desc;
    c.mass = std::to_string(r.info.w * r.info.l), c.size = std::to_string(r.info.w) + " x " + std::to_string(r.info.l);
    for (size_t i = 0; i < r.info.pins.size(); ++i) c.pins.push_back({r.info.pins[i].type, r.info.pins[i].out, i < r.labels.size() ? r.labels[i] : ""});
    return c;
}
int g_card_item = INT_MIN; // the one shown (render thread); INT_MIN: none yet
ChipRef g_card_chip;
// item: a panel item number or kHeldChip; chip: its microcontroller, if it is one.
void draw_info_card(int item, const ChipRef& chip, float x, float top, float w, float bottom, float k) {
    using namespace glui;
    // Another one is shown only once the cursor has stayed on it for a moment: on the way over the list to the card this
    // one stays, and the drawing library (which keeps every text for ten seconds, 512 in all) isn't flooded.
    static InfoCard c;
    int& now = g_card_item;
    ChipRef& now_chip = g_card_chip;
    static int next = INT_MIN;
    static ChipRef next_chip;
    static ULONGLONG since = 0;
    if (item != next || chip != next_chip) next = item, next_chip = chip, since = GetTickCount64();
    if ((next != now || next_chip != now_chip) && (now == INT_MIN || GetTickCount64() - since >= (g_texts.seen.size() < 300 ? 100u : 500u)) && g_texts.seen.size() < 400) {
        now = next, now_chip = next_chip;
        c = now_chip ? chip_card(*now_chip) : parts::valid(now) ? part_card(now) : InfoCard{};
        for (char& ch : c.title) ch = char(ch >= 'a' && ch <= 'z' ? ch - 32 : ch);
        g_card_scroll.store(0);
    }
    if (c.title.empty()) { g_card_max.store(0); return; }
    const int most = g_card_max.load(), scroll = std::clamp(g_card_scroll.load(), 0, most);
    set_clip(x - 2 * k, top, w + 4 * k, bottom - top);
    float y = top + 16 * k - float(scroll);
    const float mid = x + w * 0.5f;
    char line[200];
    const auto seen = [&](float at) { return at > top - 4 * k && at < bottom + 20 * k; }; // (texts out of sight aren't made)
    const auto put = [&](const char* s, float tx, float ty, float size, uint32_t col, Align al = Align::Left) { if (seen(ty)) text_kept(s), text(s, tx, ty, size, Weight::Regular, rgb(col), al); };
    wrap_text(c.title, 17 * k, w, 3, Weight::Semibold, [&](const char* s) { if (seen(y)) text_kept(s), text(s, mid, y, 17 * k, Weight::Semibold, kUiOrange, Align::Center); y += 20 * k; });
    if (!c.sub.empty()) {
        snprintf(line, sizeof line, "%.100s", c.sub.c_str());
        put(line, mid, y - 2 * k, fit_text(line, sizeof line, 13 * k, w, Weight::Regular), 0xb0b0b0, Align::Center), y += 16 * k;
    }
    y -= 8 * k;
    rect(x, y, w, 1, 0, kUiSep), y += 9 * k;
    if (const int cost = now_chip ? g_chip_price.load() : part_price(now); c.why.empty() && cost >= 0) {
        const float h = std::floor(26 * k), in = std::floor(16 * k);
        rect(x + in, y, w - 2 * in, h, h * 0.5f, rgb(0x3ef783));
        snprintf(line, sizeof line, "%s EACH", hud_dollars(cost).c_str());
        put(line, mid, y + h * 0.5f + 0.35f * 15 * k, 15 * k, 0x1c1c1c, Align::Center);
        y += h + 8 * k;
    }
    if (!c.tags.empty()) {
        y += 9 * k;
        wrap_text("tags: " + c.tags, 12 * k, w, 2, Weight::Regular, [&](const char* s) { put(s, x, y, 12 * k, 0x808080), y += 15 * k; });
        y -= 6 * k;
    }
    if (now_chip) { // the picture: a white frame round the dots
        const float pic = std::floor(std::fmin(100 * k, (bottom - top) * 0.3f)), px = std::floor(mid - pic * 0.5f), f = std::floor(pic * 0.03f), g = std::floor(pic * 0.13f);
        rect(px, y, pic, pic, 0, rgb(0x545250));
        rect(px + f, y + f, pic - 2 * f, pic - 2 * f, 0, rgb(0xdcdada));
        rect(px + 2 * f, y + 2 * f, pic - 4 * f, pic - 4 * f, 0, rgb(0xffffff));
        rect(px + g, y + g, pic - 2 * g, pic - 2 * g, 0, rgb(0x646464));
        if (const uint32_t tex = now_chip->text ? chip_tex(now_chip->icon) : 0) { const float in = g + (pic - 2 * g) / 18; image(tex, px + in, y + in, pic - 2 * in, pic - 2 * in, {}, rgb(0xa8a8a8)); } // (18 dots across, the outer ones empty)
        y += pic + 19 * k;
    } else {
        const float pic = std::floor(std::fmin(130 * k, (bottom - top) * 0.3f));
        part_icon(now, mid - pic * 0.5f, y, pic, 1.f);
        y += pic + 16 * k;
    }
    if (!c.why.empty()) wrap_text("Can't be used: " + c.why, 14 * k, w, 8, Weight::Regular, [&](const char* s) { put(s, x, y, 14 * k, 0xff7060), y += 18 * k; });
    wrap_text(c.desc, 14 * k, w, 40, Weight::Regular, [&](const char* s) { put(s, x, y, 14 * k, 0xe0e0e0), y += 17 * k; });
    for (const std::string& s : c.notes) put(s.c_str(), x, y, 13 * k, 0xb0b0b0), y += 16 * k;
    y += 4 * k;
    const float ph = std::floor(16 * k), pw = std::floor(62 * k), col = std::floor(w * 0.5f), row = std::floor(25 * k);
    const auto entry = [&](const char* kind, uint32_t rgb_, const std::string& what, float px, float py) {
        if (!seen(py + ph)) return;
        pill(kind, px, py, pw, ph, rgb_);
        snprintf(line, sizeof line, "%.60s", what.c_str());
        const float room = col - pw - 11 * k, tx = px + pw + 7 * k, one = 13 * k, two = std::floor(11 * k), at = py + ph * 0.5f;
        if (text_width(line, one, Weight::Regular) <= room) { text_kept(line), text(line, tx, at + 0.35f * one, one, Weight::Regular, rgb(0xe0e0e0)); return; }
        std::string_view rest = line; // two smaller lines, the second one cut if need be
        float ly = at + 0.35f * two - 5.5f * k;
        char low[200];
        std::string first;
        rest = wrap_text(rest, two, room, 1, Weight::Regular, [&](const char* s) { first = s; });
        if (rest.empty()) ly = at + 0.35f * two;
        text_kept(first), text(first.c_str(), tx, ly, two, Weight::Regular, rgb(0xe0e0e0));
        if (rest.empty()) return;
        snprintf(low, sizeof low, "%.*s", int(rest.size()), rest.data());
        for (size_t n = strlen(low); n > 3 && text_width(low, two, Weight::Regular) > room;) { // cut, with dots
            n -= low[n - 1] == '.' && low[n - 2] == '.' ? 2 : 0;
            while (n > 1 && (static_cast<unsigned char>(low[n - 1]) & 0xc0) == 0x80) --n; // (whole letters)
            low[n - 1] = '.', low[n] = '.', low[++n] = 0;
        }
        text_kept(low), text(low, tx, ly + 11 * k, two, Weight::Regular, rgb(0xe0e0e0));
    };
    if (!c.mass.empty()) {
        if (seen(y)) text("properties", x, y, 12 * k, Weight::Regular, kUiOrange);
        y += 5 * k;
        entry("mass", 0x545250, c.mass, x, y);
        if (!c.size.empty()) entry("size", 0x545250, c.size, x + col, y);
        y += row + 12 * k;
    }
    for (const bool out : {false, true}) {
        int n = 0;
        for (const InfoCard::Pin& p : c.pins) {
            if (p.out != out) continue;
            if (!n) {
                if (seen(y)) text(out ? "logic outputs" : "logic inputs", x, y, 12 * k, Weight::Regular, kUiOrange);
                y += 5 * k;
            }
            entry(wire_kind_text(p.type), wire_rgb(p.type), p.label, x + float(n % 2) * col, y + float(n / 2) * row);
            ++n;
        }
        if (n) y += float((n + 1) / 2) * row + 12 * k;
    }
    clear_clip();
    const int over = int(std::fmax(0.f, y + float(scroll) - 12 * k - bottom)); // how much doesn't fit
    g_card_max.store(over);
    if (over > 0) {
        const float view = bottom - top, bh = std::fmax(20 * k, view * view / (view + float(over)));
        rect(x + w + std::floor(3 * k), top + (view - bh) * float(std::min(scroll, over)) / float(over), std::floor(3 * k), bh, 1, rgb(0x4a90b0));
    }
}
