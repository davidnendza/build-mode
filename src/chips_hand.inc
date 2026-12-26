// ---- the player's microcontrollers (game thread): reading them, the one in hand, and getting it to the host ----
// Included by build_mode.cpp after files.inc. The files are the game's (data/microprocessors/<name>.xml on this player's
// computer). The host has to be sent the one in hand before it can place it (Op::chip); it keeps the last few of each
// player and names them by a number, which start and place requests carry.
ChipList g_chips_all, g_chips_shop; // the player's own, and subscribed ones (workshop.inc); sorted by name
std::string g_chip_query;
constexpr size_t kMaxChipFiles = 4096;
void chips_filter() {
    auto v = std::make_shared<ChipList>();
    const auto add = [&](const ChipRef& c, size_t most) {
        bool ok = true;
        for (size_t i = 0; i < g_chip_query.size() && ok;) { // every word
            while (i < g_chip_query.size() && g_chip_query[i] == ' ') ++i;
            const size_t e = std::min(g_chip_query.find(' ', i), g_chip_query.size());
            ok = e == i || c->find.find(g_chip_query.substr(i, e - i)) != std::string::npos;
            i = e;
        }
        if (ok && v->size() < most) v->push_back(c);
    };
    for (const ChipRef& c : g_chips_all) add(c, size_t(kMaxChipRows) / 2);
    const int own = int(v->size());
    for (const ChipRef& c : g_chips_shop) add(c, size_t(own) + size_t(kMaxChipRows) / 2);
    std::lock_guard<std::mutex> lk(g_chip_mu);
    g_chip_own.store(own), g_chip_n.store(int(v->size()));
    g_chip_shown = std::move(v);
}
void shop_chips(ChipList v) {
    std::sort(v.begin(), v.end(), [](const ChipRef& a, const ChipRef& b) { const std::string x = lower(a->file), y = lower(b->file); return x != y ? x < y : a->shop < b->shop; });
    if (v == g_chips_shop) return;
    g_chips_shop = std::move(v);
    if (g_drag_part >= parts::kAll) end_drag(); // (its number means another one now)
    chips_filter();
}
void chips_search(const char* q) { g_chip_query = lower(q), chips_filter(); }
std::string plain_text(std::string_view v, size_t most) { // for the screen: entities read, no line breaks
    std::string s;
    for (size_t i = 0; i < v.size() && s.size() < most; ++i) {
        if (v[i] == '&') {
            static const struct { const char* in; char out; } k[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}, {"&#10;", ' '}, {"&#13;", ' '}, {"&#xA;", ' '}};
            bool done = false;
            for (const auto& e : k)
                if (v.substr(i, strlen(e.in)) == e.in) { s += e.out, i += strlen(e.in) - 1, done = true; break; }
            if (done) continue;
        }
        s += static_cast<unsigned char>(v[i]) < 0x20 ? ' ' : v[i];
    }
    size_t lead = s.size(); // a letter cut in two goes
    while (lead > 0 && s.size() - lead < 4 && (static_cast<unsigned char>(s[lead - 1]) & 0xc0) == 0x80) --lead;
    if (lead > 0) {
        const unsigned char c = static_cast<unsigned char>(s[lead - 1]);
        if (const size_t whole = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1; s.size() - (lead - 1) < whole) s.resize(lead - 1);
    }
    return s;
}
ChipRef read_chip(const std::wstring& path, const std::string& file) {
    auto c = std::make_shared<ChipRow>();
    c->file = file;
    std::string x, def;
    const char* why = "";
    chip::Info in;
    if (!read_all(path, x)) c->why = "the file can't be read right now", c->unread = true;
    else if (!chips::from_library(x, def, in, why)) c->why = why;
    else if (def.size() > kMaxChipText) c->why = "it is too big";
    else {
        auto t = std::make_shared<const std::string>(std::move(def));
        std::string err;
        if (!chip_text_ok(*t, c->info, err)) c->why = err;
        else {
            c->text = std::move(t);
            c->name = plain_text(c->info.name, 80), c->desc = plain_text(c->info.desc, 300);
            for (const chip::Pin& p : c->info.pins) ++(p.out ? c->out : c->in), c->labels.push_back(plain_text(p.label, 40));
            const std::string_view tag = first_tag(*c->text);
            for (int k = 0; k < 16; ++k) {
                char n[8];
                snprintf(n, sizeof n, "sym%d", k);
                c->icon[size_t(k)] = uint16_t(xint(tag, n, 0));
            }
        }
    }
    if (!c->text) swlog("microcontroller \"%s\": %s", file.empty() ? utf8(path).c_str() : file.c_str(), c->why.c_str());
    c->find = lower(c->file + " " + c->name + " microcontroller microprocessor");
    return c;
}
void read_chips() { // the panel opens: files that are new or changed
    const std::wstring base = appdata_dir();
    if (base.empty()) return;
    const std::wstring dir = base + L"data\\microprocessors\\";
    ChipList v;
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileW((dir + L"*.xml").c_str(), &fd);
    const bool none = h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND; // the folder is there, and empty
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring n = fd.cFileName;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || n.size() < 5 || n.compare(n.size() - 4, 4, L".xml") || fd.nFileSizeHigh || fd.nFileSizeLow > 8u << 20) continue;
            const std::string file = utf8(n.substr(0, n.size() - 4));
            const uint64_t size = fd.nFileSizeLow, time = uint64_t(fd.ftLastWriteTime.dwHighDateTime) << 32 | fd.ftLastWriteTime.dwLowDateTime;
            const auto was = std::find_if(g_chips_all.begin(), g_chips_all.end(), [&](const ChipRef& c) { return c->file == file && c->size == size && c->time == time; });
            if (was != g_chips_all.end()) { v.push_back(*was); continue; }
            auto c = std::const_pointer_cast<ChipRow>(read_chip(dir + n, file));
            if (!c->unread) c->size = size, c->time = time;
            v.push_back(std::move(c));
        } while (v.size() < kMaxChipFiles && FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(v.begin(), v.end(), [](const ChipRef& a, const ChipRef& b) { return lower(a->file) < lower(b->file); });
    if (v.size() > size_t(kMaxChipRows) / 2 && v.size() != g_chips_all.size()) swlog("microcontrollers: %zu files, the panel shows %d at a time (the search looks in all of them)", v.size(), kMaxChipRows / 2);
    const bool whole = none || (h != INVALID_HANDLE_VALUE && v.size() < kMaxChipFiles);
    g_chips_all = std::move(v);
    chips_filter();
    if (!g_held_chip || g_held_chip->shop) return;
    // The one in hand may have been changed in the workbench since.
    const auto now = std::find_if(g_chips_all.begin(), g_chips_all.end(), [](const ChipRef& c) { return c->file == g_held_chip->file; });
    if (now != g_chips_all.end() && *now == g_held_chip) return;
    if (now != g_chips_all.end() ? (*now)->unread : !whole) return; // (not known: the old one stays)
    if (now == g_chips_all.end() || !(*now)->text) {
        say("\"%s\" %s: put away", g_held_chip->file.c_str(), now == g_chips_all.end() ? "isn't in your microcontrollers any more" : "can't be used any more");
        select_slot(g_slot);
        return;
    }
    if (*(*now)->text != *g_held_chip->text) say("\"%s\" was changed: the new version is in hand", g_held_chip->file.c_str());
    g_held_chip = *now;
    std::lock_guard<std::mutex> lk(g_chip_mu);
    g_chip_hud = *now;
}
bool take_chip(int item) { // a click on it in the panel: in hand. false: it can't be used (said why)
    const ChipRef c = chip_item(chip_snap(), item);
    if (!c) return false;
    if (!c->text) { say("\"%s\" can't be used: %s", c->file.c_str(), c->why.c_str()); return false; }
    g_held = -1, g_held_chip = c, g_eraser = false;
    {
        std::lock_guard<std::mutex> lk(g_chip_mu);
        g_chip_hud = c;
    }
    g_hud_held.store(kHeldChip);
    return true;
}

struct {
    uint32_t epoch = 0;
    std::vector<std::pair<std::shared_ptr<const std::string>, uint32_t>> known; // text -> the host's number for it
    std::shared_ptr<const std::string> of; // being sent
    uint32_t file = 0;                      // ... as this transfer
    bool asked = false;                     // ... and the host was told what it is
} g_chip_up;
uint32_t chip_handle() { // the host's number for the one in hand, 0 not there yet
    if (!g_held_chip || g_chip_up.epoch != coop::g_cl.epoch) return 0;
    for (const auto& [t, n] : g_chip_up.known)
        if (t == g_held_chip->text || *t == *g_held_chip->text) return n;
    return 0;
}
void chip_tick() {
    if (g_chip_up.epoch != coop::g_cl.epoch) g_chip_up = {}, g_chip_up.epoch = coop::g_cl.epoch;
    if (!g_held_chip || load_on() || !coop::g_cl.synced || !(is_host_role() || coop::g_cl.bits & wire::kCanBuild) || chip_handle()) return;
    if (g_chip_up.asked && coop::busy() && coop::g_cl.pend.op == Op::chip) return;
    if (g_chip_up.of != g_held_chip->text || !g_chip_up.file || coop::g_cl.up.id != g_chip_up.file) {
        coop::send_file(*g_held_chip->text);
        g_chip_up.of = g_held_chip->text, g_chip_up.file = coop::g_cl.up.id, g_chip_up.asked = false;
        return;
    }
    if (!coop::up_done() || g_chip_up.asked || coop::busy() || coop::unsent()) return;
    Req q{Op::chip};
    q.vid = g_chip_up.file;
    g_chip_up.asked = coop::send_req(q, 0, true);
}
void chip_answer(const wire::WReply* r) { // to Op::chip (coop::finish_pending)
    const auto text = g_chip_up.of;
    const bool ours = g_chip_up.asked && text;
    g_chip_up.of = nullptr, g_chip_up.file = 0, g_chip_up.asked = false;
    if (!ours || !r) return; // (none came: again)
    if (r->ok && r->value) {
        if (g_chip_up.known.size() >= 64) g_chip_up.known.erase(g_chip_up.known.begin());
        g_chip_up.known.push_back({text, r->value});
    } else if (r->value != 1 && g_held_chip && g_held_chip->text == text) { // (1: send it again)
        say("%s", r->msg.c_str());
        select_slot(g_slot);
    }
}
void chip_forgotten(uint32_t n) { // the host doesn't have number n any more (Reply::value 1 to a start or place)
    auto& k = g_chip_up.known;
    k.erase(std::remove_if(k.begin(), k.end(), [&](const auto& e) { return n && e.second == n; }), k.end());
}
// The part number and the rest a start or place request needs. false: nothing to send yet (said why).
bool part_of(const parts::PartDef* def, Req& q) {
    if (!chips::is_chip(def)) {
        q.part = coop::host_number(part_index(def));
        if (q.part < 0) say("the host doesn't have %s", def->name);
        return q.part >= 0;
    }
    if (!g_held_chip) return false;
    q.part = kChipPart, q.vid = chip_handle();
    if (q.vid) return true;
    if (!is_host_role() && coop::g_cl.synced && !(coop::g_cl.bits & wire::kCanBuild)) { say("this host doesn't let you build"); return false; }
    const auto& u = coop::g_cl.up;
    if (g_chip_up.file && u.id == g_chip_up.file) say("sending the microcontroller to the host: %d %%, click again in a moment", int(uint64_t(u.have) * 100 / std::max<size_t>(1, u.z.size())));
    else say("the microcontroller goes to the host first: click again in a moment");
    return false;
}
void chips_reset() { g_chip_up = {}; } // another world
