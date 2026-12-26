// ---- saved vehicles (game thread): the panel that saves the build or picks a vehicle, and the vehicle in hand ----
// Included by build_mode.cpp after props_tool.inc. The files are the game's own (data/vehicles/<name>.xml on this
// player's computer), so the workbench lists them too. The build itself is the host's: a save asks the host for it, a
// load sends the file there (coop.inc: vehicle files).

struct {
    bool save = false, shop = false; // shop: the list is the workshop's (kept while the game runs)
    std::vector<FilesView::Row> all; // newest first
    uint32_t ver = 0;                // shop::g_ver when the workshop's was made
} g_files;
bool g_files_on = false;
bool files_on() { return g_files_on; }
struct {
    std::string name;     // the save going on ("" none): the file it goes to
    uint32_t session = 0;
    bool asked = false;   // the host was asked
} g_saving;

std::wstring widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(std::max(n, 0)), 0);
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}
std::string utf8(const std::wstring& w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(std::max(n, 0)), 0);
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
char low(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }
std::string lower(std::string s) { for (char& c : s) c = low(c); return s; }

// The vehicles in the folder, newest first, as the workbench lists them (that folder only, "xml" in small letters).
std::string day_text(uint64_t time) {
    const FILETIME f{DWORD(time), DWORD(time >> 32)};
    SYSTEMTIME ut, t{};
    if (FileTimeToSystemTime(&f, &ut)) SystemTimeToTzSpecificLocalTime(nullptr, &ut, &t);
    char b[32];
    snprintf(b, sizeof b, "%04d-%02d-%02d", t.wYear, t.wMonth, t.wDay);
    return b;
}
void read_files() {
    g_files.all.clear();
    if (g_files.shop) { // as far as they have been looked at; more come with shop::g_ver
        g_files.ver = shop::g_ver;
        std::vector<const shop::Item*> v;
        for (const shop::Item& it : shop::g_items)
            if (it.kind == shop::Kind::vehicle) v.push_back(&it);
        std::stable_sort(v.begin(), v.end(), [](const shop::Item* a, const shop::Item* b) { return a->time > b->time; });
        for (const shop::Item* it : v) {
            char size[48];
            snprintf(size, sizeof size, it->size >= 1000000 ? "   %.1f MB" : "   %.0f kB", double(it->size) / (it->size >= 1000000 ? 1e6 : 1e3));
            g_files.all.push_back({it->title.empty() ? "Workshop vehicle " + std::to_string(it->id) : it->title, it->author, it->id, day_text(it->time) + size, it->why});
        }
        return;
    }
    const std::wstring dir = vehicles_dir();
    if (dir.empty()) return;
    struct One { uint64_t at; FilesView::Row row; };
    std::vector<One> v;
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileW((dir + L"*.xml").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring n = fd.cFileName;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || n.size() < 5 || n.compare(n.size() - 4, 4, L".xml") || n.compare(0, 3, L"bm_") == 0) continue; // (bm_: a copy on its way into the world)
        const uint64_t size = uint64_t(fd.nFileSizeHigh) << 32 | fd.nFileSizeLow;
        SYSTEMTIME ut, t{};
        if (FileTimeToSystemTime(&fd.ftLastWriteTime, &ut)) SystemTimeToTzSpecificLocalTime(nullptr, &ut, &t);
        char info[64];
        snprintf(info, sizeof info, "%04d-%02d-%02d %02d:%02d   %llu kB", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, static_cast<unsigned long long>((size + 1023) / 1024));
        v.push_back({uint64_t(fd.ftLastWriteTime.dwHighDateTime) << 32 | fd.ftLastWriteTime.dwLowDateTime, {utf8(n.substr(0, n.size() - 4)), info}});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::stable_sort(v.begin(), v.end(), [](const One& a, const One& b) { return a.at > b.at; });
    for (One& o : v) g_files.all.push_back(std::move(o.row));
}
void files_filter() { // under g_files_mu
    g_fv.rows.clear();
    g_fv.all = g_files.all.size();
    g_fv.shop = g_files.shop;
    g_fv.none = !g_files.shop ? "" : shop::g_todo.empty() ? "no workshop vehicles: subscribe to some in the Steam workshop" : "looking at the workshop's vehicles...";
    const std::string q = lower(g_fv.typed);
    for (const FilesView::Row& r : g_files.all) {
        const std::string n = lower(r.id ? r.name + " " + r.info : r.name);
        bool ok = true;
        for (size_t i = 0; i < q.size() && ok;) { // every word
            while (i < q.size() && q[i] == ' ') ++i;
            const size_t e = std::min(q.find(' ', i), q.size());
            ok = e == i || n.find(q.substr(i, e - i)) != std::string::npos;
            i = e;
        }
        if (ok) g_fv.rows.push_back(r);
    }
}
void close_files() { // (set_panel calls it)
    if (!g_files_on) return;
    g_files_on = false;
    g_hud_files.store(false);
    g_type_any.store(false);
    std::lock_guard<std::mutex> lk(g_files_mu);
    g_fv = FilesView{};
}
std::string g_last_name; // the name the build in hand was loaded from or saved as last
uint32_t g_last_session = 0;
bool load_placed();
void open_files() {
    const Replica* s = my_session();
    if (!s && g_my_session) { say("waiting for the host (Build Mode co-op)"); return; }
    if (load_placed()) { say("the host is placing a vehicle for you: one moment"); return; }
    set_can(false), set_wire(false), set_move(false);
    drop_load();
    set_panel(false);
    set_panel(true);
    if (!g_panel) return;
    g_files_on = true;
    g_files.save = s != nullptr;
    if (g_files.save) g_files.shop = false;
    else shop::list();
    read_files();
    {
        std::lock_guard<std::mutex> lk(g_files_mu);
        g_fv = FilesView{};
        g_fv.save = g_files.save;
        files_filter();
        if (s && g_last_session == s->id) g_fv.typed = g_last_name;
        if (s && !g_saving.name.empty()) g_fv.typed = g_saving.name, g_fv.busy = "Saving..."; // (closed and opened again)
    }
    g_files_save.store(g_files.save);
    g_type_any.store(true), g_search_focus.store(true);
    g_hud_files.store(true);
}

// ---- saving ----
// The workbench's own rule for names: letters, digits, spaces and _.
bool name_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_'; }
constexpr size_t kMaxName = 60;
// "" when a build can be saved under this name, else why not.
const char* name_trouble(const std::string& n) {
    if (n.empty()) return "type a name first";
    if (n.size() > kMaxName) return "that name is too long";
    for (const char c : n)
        if (!name_char(c)) return "a name takes letters, digits, spaces and _ (as in the workbench)";
    const std::string l = lower(n);
    static const char* const taken[] = {"tmp", "con", "prn", "aux", "nul"}; // tmp: the game's autosave folder; the rest: Windows
    for (const char* t : taken)
        if (l == t) return "that name can't be used";
    if (l.size() == 4 && (l.compare(0, 3, "com") == 0 || l.compare(0, 3, "lpt") == 0) && l[3] >= '0' && l[3] <= '9') return "that name can't be used";
    if (l.compare(0, 3, "bm_") == 0) return "names starting with bm_ are Build Mode's own";
    return "";
}
bool file_there(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
void save_pressed() { // under g_files_mu
    std::string n = g_fv.typed;
    while (!n.empty() && n.back() == ' ') n.pop_back();
    while (!n.empty() && n.front() == ' ') n.erase(0, 1);
    if (!g_saving.name.empty()) return;
    if (const char* why = name_trouble(n); why[0]) { say("%s", why); return; }
    static ULONGLONG asked = 0; // (a double click isn't an answer)
    if (g_fv.replace == n && GetTickCount64() - asked < 500) return;
    if (g_fv.replace != n && file_there(vehicles_dir() + widen(n) + L".xml")) {
        g_fv.replace = n, asked = GetTickCount64();
        say("\"%s\" is there already: Replace it (or Enter again) saves over it, or type another name", n.c_str());
        return;
    }
    g_saving = {n, g_my_session, false};
    g_fv.busy = "Saving...", g_fv.replace.clear();
}
void save_over(const char* why) { // it won't happen
    if (g_saving.name.empty()) return;
    g_saving = {};
    if (why) say("not saved: %s", why);
    std::lock_guard<std::mutex> lk(g_files_mu);
    g_fv.busy.clear();
}
// Asks the host for the build, once nothing else is on its way (so the last click, paint and setting are in it).
void save_tick() {
    if (g_saving.name.empty() || g_saving.asked) return;
    if (g_my_session != g_saving.session) { save_over("that build is gone"); return; }
    const Replica* s = my_session();
    if (!s || !coop::is_mine(*s) || coop::busy() || coop::unsent() || !coop::g_cl.synced) return;
    Req q{Op::save};
    q.session = s->id;
    if (send(q)) g_saving.asked = true;
}
void save_answer(const wire::WReply* r) { // to Op::save (coop::finish_pending); its message is on screen
    if (!r) { save_over("the host didn't answer"); return; }
    if (!r->ok || r->blob.size() != 8 || !r->value || r->value > wire::kMaxPacked) { save_over(r->ok ? "the host's answer makes no sense" : nullptr); return; }
    uint32_t v[2] = {};
    for (int i = 0; i < 8; ++i) v[i / 4] |= uint32_t(uint8_t(r->blob[size_t(i)])) << 8 * (i % 4);
    if (!v[0] || v[0] > wire::kMaxVehicle) { save_over("the host's answer makes no sense"); return; }
    coop::g_cl.down = {r->ver, r->value, v[0], v[1], 0, {}, GetTickCount64(), 0};
}
// At most this much stays in the backup folder, the newest: SWML copies the mod's data folder at each update, up to 1 GB.
void trim_backups(const std::wstring& back, size_t max_files = 1000, uint64_t max_bytes = 300u << 20) {
    struct Old { uint64_t made, size; std::wstring path; };
    std::vector<Old> v;
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileW((back + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    uint64_t bytes = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        v.push_back({uint64_t(fd.ftCreationTime.dwHighDateTime) << 32 | fd.ftCreationTime.dwLowDateTime, uint64_t(fd.nFileSizeHigh) << 32 | fd.nFileSizeLow, back + fd.cFileName});
        bytes += v.back().size;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(v.begin(), v.end(), [](const Old& a, const Old& b) { return a.made < b.made; });
    for (size_t i = 0; i + 2 < v.size() && (v.size() - i > max_files || bytes > max_bytes); ++i) // (never the last one and its picture)
        if (DeleteFileW(v[i].path.c_str())) bytes -= v[i].size;
}
// Writes the file beside its place first, then swaps it in: a crash or a full disk never costs the old one. What was
// there goes to own_dir()/backup (its picture too: the picture stays with the new file, or the list would show none).
bool write_vehicle(const std::string& name, const std::string& xml, std::string& why) {
    const std::wstring dir = vehicles_dir(), w = widen(name);
    if (dir.empty()) { why = "the vehicle folder wasn't found"; return false; }
    const std::wstring to = dir + w + L".xml", part = dir + w + L".bm_part";
    CreateDirectoryW((appdata_dir() + L"data").c_str(), nullptr);
    CreateDirectoryW(dir.substr(0, dir.size() - 1).c_str(), nullptr);
    const HANDLE f = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) { why = "couldn't write into the vehicle folder"; swlog("save: create failed (%lu)", GetLastError()); return false; }
    DWORD n = 0;
    bool ok = WriteFile(f, xml.data(), DWORD(xml.size()), &n, nullptr) && n == xml.size() && FlushFileBuffers(f);
    CloseHandle(f);
    if (ok && file_there(to)) {
        const std::wstring back = own_dir() + L"backup\\";
        CreateDirectoryW(back.substr(0, back.size() - 1).c_str(), nullptr);
        // The newest five of each name: "name.1" is the last one replaced, "name.5" the oldest.
        for (int i = 4; i >= 1; --i)
            for (const wchar_t* e : {L".xml", L".png"})
                MoveFileExW((back + w + L"." + std::to_wstring(i) + e).c_str(), (back + w + L"." + std::to_wstring(i + 1) + e).c_str(), MOVEFILE_REPLACE_EXISTING);
        if (!CopyFileW(to.c_str(), (back + w + L".1.xml").c_str(), FALSE)) {
            swlog("save: the backup of the old file failed (%lu)", GetLastError());
            DeleteFileW(part.c_str());
            why = "couldn't keep a backup of the old file";
            return false;
        }
        CopyFileW((dir + w + L".png").c_str(), (back + w + L".1.png").c_str(), FALSE);
        trim_backups(back);
    }
    ok = ok && MoveFileExW(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) {
        swlog("save: writing failed (%lu)", GetLastError());
        DeleteFileW(part.c_str());
        why = "couldn't write the file (is the disk full?)";
    }
    return ok;
}
bool read_all(const std::wstring& path, std::string& out) {
    const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER n{};
    DWORD got = 0;
    bool ok = GetFileSizeEx(f, &n) && n.QuadPart > 0 && n.QuadPart <= int64_t(wire::kMaxVehicle);
    if (ok) out.resize(size_t(n.QuadPart)), ok = ReadFile(f, out.data(), DWORD(out.size()), &got, nullptr) && got == out.size();
    CloseHandle(f);
    return ok;
}
// The files of its mod parts go into the folder of its name, before the vehicle itself. (Their names are their content's md5:
// one that is there stays, so a backup of the old vehicle still finds its own.)
bool write_mod_files(const std::string& name, const modparts::Files& files, std::string& why) {
    if (files.empty()) return true;
    const std::wstring dir = vehicles_dir(), to = dir + widen(name);
    if (dir.empty()) { why = "the vehicle folder wasn't found"; return false; }
    CreateDirectoryW((appdata_dir() + L"data").c_str(), nullptr);
    CreateDirectoryW(dir.substr(0, dir.size() - 1).c_str(), nullptr);
    CreateDirectoryW(to.c_str(), nullptr);
    for (const auto& [id, f] : files) {
        const std::wstring p = to + L"\\" + wide_id(id) + L".bin";
        std::string old;
        if (read_all(p, old) && old == f && modparts::own_name(std::string_view(f).substr(4)).empty()) continue; // (else the newest counts)
        DeleteFileW(p.c_str()); // (broken or empty: its name says what must be in it)
        if (!write_new(p, f, true)) { swlog("save: a mod part's file failed (%lu)", GetLastError()); why = "couldn't write the files of its parts from mods"; return false; }
    }
    return true;
}
void coop::file_came(std::string xml) {
    if (g_saving.name.empty()) return;
    modparts::Files mods;
    const std::string name = g_saving.name;
    const uint32_t session = g_saving.session;
    std::string why;
    if (!modparts::unbundle(xml, mods)) { save_over("the files of its parts from mods arrived broken"); return; }
    if (!write_mod_files(name, mods, why) || !write_vehicle(name, xml, why)) { save_over(why.c_str()); return; }
    g_saving = {};
    g_last_name = name, g_last_session = session;
    swlog("save: session %u written as \"%s\" (%zu bytes, %zu mod part file(s))", session, name.c_str(), xml.size(), mods.size());
    if (g_files_on) set_panel(false);
    say("saved as \"%s\": the workbench's load window lists it too", name.c_str());
}
void coop::file_lost(const char* why) { save_over(why); }

// ---- loading: the vehicle in hand ----
// Its outline stands where you aim, near side first; a click sends the request. The file goes to the host as soon as it
// is picked.
struct {
    bool on = false, shop = false; // shop: a workshop item
    std::string name;
    std::vector<outline::Seg> lines;
    std::vector<Vox> probe;            // some of its cells, for the clash test
    int lo[3] = {}, hi[3] = {};        // its cells' range
    size_t parts = 0;
    int64_t cost = 0;
    int turn = 0, lift = 0;            // quarter turns from facing away; blocks up
    bool placed = false;               // the request is on its way
    std::string xml;                   // kept to send again
    uint32_t epoch = 0;                // the world it was sent to
} g_load;
void drop_load() {
    if (!g_load.on || g_load.placed) return; // (placed: its answer is on the way)
    g_load = {};
    coop::g_cl.up = {};
    g_hud_load.store(false);
}
bool load_on() { return g_load.on; }
bool load_placed() { return g_load.on && g_load.placed; }
bool may_build() { // the host said so (else it takes no file and never answers)
    if (!coop::g_cl.synced || coop::g_cl.host_role || coop::g_cl.bits & wire::kCanBuild) return true;
    say("this host doesn't let you build");
    return false;
}
// Several of one name (its mod was updated between two saves): the newest.
modparts::Files read_own_named(const std::wstring& dir) {
    modparts::Files o;
    std::unordered_map<std::string, std::pair<std::string, FILETIME>> by; // name -> md5, when it was written
    WIN32_FIND_DATAW e;
    const HANDLE h = FindFirstFileW((dir + L"*.bin").c_str(), &e);
    if (h == INVALID_HANDLE_VALUE) return o;
    int n = 0;
    do {
        std::string f;
        if (e.nFileSizeHigh || e.nFileSizeLow < 16 || e.nFileSizeLow > modparts::kMaxFile || !read_all(dir + e.cFileName, f)) continue;
        if (modparts::own_name(std::string_view(f).substr(4)).empty()) continue;
        const std::string id = modparts::md5(std::string_view(f).substr(4));
        if (!modparts::good(f, id)) continue;
        const auto [k, fresh] = by.try_emplace(std::string(modparts::own_name(std::string_view(f).substr(4))), id, e.ftLastWriteTime);
        if (!fresh) {
            if (CompareFileTime(&e.ftLastWriteTime, &k->second.second) <= 0) continue;
            o.erase(k->second.first);
            k->second = {id, e.ftLastWriteTime};
        }
        o.emplace(id, std::move(f));
    } while (++n < 256 && FindNextFileW(h, &e));
    FindClose(h);
    return o;
}
// The files of the vehicle's mod parts: beside it, else from the game (its mod is on). One that isn't found is left out: the
// host may know the part, or says so.
modparts::Files read_mod_files(const std::string& name, const Session& s, const std::wstring& beside) {
    modparts::Files o;
    const std::wstring& dir = beside; // the folder with the vehicle's name, next to it
    modparts::Files own; // the ones with a name of their own in there: only their content tells it
    bool looked = false;
    for (const std::string& d : odd_names(s.m.comps)) {
        std::string id = d, f;
        if (modparts::is_id(d)) {
            if ((read_all(dir + wide_id(d) + L".bin", f) && modparts::good(f, d)) || mod_file(g_world_app, d, id, f)) o.emplace(id, std::move(f));
            else swlog("load: no file for the mod part %s of \"%s\"", d.c_str(), name.c_str());
            continue;
        }
        if (!looked) looked = true, own = read_own_named(dir);
        if (const auto k = modparts::find(own, d); k != own.end()) o.insert(*k);
        else if (mod_file(g_world_app, d, id, f)) o.emplace(id, std::move(f));
    }
    return o;
}
void pick_file(const std::string& name, uint64_t item = 0) { // item: a workshop one
    if (!may_build()) return;
    shop::Item* const it = shop::find(item);
    if (item && !it) { say("\"%s\" isn't in your workshop items any more", name.c_str()); return; }
    if (it && !it->why.empty()) { say("can't load \"%s\": %s", name.c_str(), it->why.c_str()); return; }
    std::string xml, err;
    if (!read_all(it ? it->dir + L"vehicle.xml" : vehicles_dir() + widen(name) + L".xml", xml)) { say("couldn't read \"%s\"", name.c_str()); return; }
    Session s;
    if (!read_player_file(xml, s, err) || !loadable(s, err)) {
        say("can't load \"%s\": %s", name.c_str(), err.c_str());
        if (it) it->why = err.empty() ? "it is broken" : err, ++shop::g_ver; // greyed out from now on
        return;
    }
    drop_doubled(s); // (as the host does: the price and the count)
    s.mods = read_mod_files(name, s, it ? it->dir + L"vehicle\\" : vehicles_dir() + widen(name) + L"\\");
    size_t mod_bytes = 0;
    for (const auto& [id, f] : s.mods) mod_bytes += f.size();
    if (mod_bytes > modparts::kMaxAll || s.mods.size() > modparts::kMaxKinds) { say("\"%s\" has too many kinds of parts from mods", name.c_str()); return; }
    xml = modparts::bundle(std::move(xml), s.mods);
    std::string z = xml.size() > wire::kMaxVehicle ? std::string() : pack::squeeze(xml);
    if (z.empty() || z.size() > wire::kMaxPacked) { say("\"%s\" is too big to send to the host", name.c_str()); return; }
    std::vector<Vox> cells = solid_cells(s.m);
    if (cells.empty())
        for (const Comp& c : s.m.comps) cells.push_back(c.vp);
    set_panel(false);
    g_no_click_until = GetTickCount64() + 400; // a double click on the name doesn't place it
    g_load = {};
    g_load.on = true, g_load.shop = it != nullptr, g_load.name = name, g_load.parts = s.m.comps.size(), g_load.cost = money::cost_of(s.m.comps) + new_mod_cost(s);
    std::vector<std::array<int, 3>> v;
    v.reserve(cells.size());
    for (int k = 0; k < 3; ++k) g_load.lo[k] = INT_MAX, g_load.hi[k] = INT_MIN;
    for (const Vox& c : cells) {
        v.push_back({c.x, c.y, c.z});
        for (int k = 0; k < 3; ++k) g_load.lo[k] = std::min(g_load.lo[k], vax(c, k)), g_load.hi[k] = std::max(g_load.hi[k], vax(c, k));
    }
    g_load.lines = outline::edges(v, 2500);
    const size_t every = cells.size() / 3000 + 1;
    for (size_t i = 0; i < cells.size(); i += every) g_load.probe.push_back(cells[i]);
    g_load.xml = std::move(xml), g_load.epoch = coop::g_cl.epoch;
    coop::send_file(g_load.xml, std::move(z));
    g_eraser = false;
    g_hud_load.store(true);
    std::string locked;
    for (const Comp& c : s.m.comps)
        if (in_table(c.def) && !part_allowed(c.def)) { locked = c.def->name; break; }
    if (!locked.empty()) say("\"%s\" has parts that aren't unlocked yet (%s): it can't be placed", name.c_str(), locked.c_str());
    else say("\"%s\": %zu parts. Aim and click to place it", name.c_str(), g_load.parts);
}
// Where it stands: turned so that it faces away from you, its near side at the point you aim at (at most kLoadNear away),
// its lowest block on the highest ground under it, or on the sea. blocked: a wall or a slope goes through it.
bool load_pose(uintptr_t app, const View& view, double m[16], bool& blocked) {
    constexpr double kLoadNear = 30, kNearest = 1.5;
    const double hl = std::hypot(view.dir[0], view.dir[2]);
    const double fx = hl > 1e-6 ? view.dir[0] / hl : 0, fz = hl > 1e-6 ? view.dir[2] / hl : 1;
    double X[3] = {fz, 0, -fx}, Z[3] = {fx, 0, fz};
    for (int i = 0; i < (g_load.turn & 3); ++i)
        for (int k = 0; k < 3; ++k) { const double x = X[k]; X[k] = Z[k], Z[k] = -x; }
    double half[3], mid[3]; // metres
    for (int k = 0; k < 3; ++k) half[k] = (g_load.hi[k] - g_load.lo[k] + 1) * 0.5 * kVoxel, mid[k] = (g_load.hi[k] + g_load.lo[k]) * 0.5 * kVoxel;
    const bool side = g_load.turn & 1; // (turned across: its width lies along the view)
    const double depth = side ? half[0] : half[2], wide = side ? half[2] : half[0];
    double near_ = kLoadNear, h[3];
    const double to[3] = {view.eye[0] + view.dir[0] * kLoadNear, view.eye[1] + view.dir[1] * kLoadNear, view.eye[2] + view.dir[2] * kLoadNear};
    if (g_ray_ok && ray_from_eye(app, view.eye, to, h)) near_ = (h[0] - view.eye[0]) * fx + (h[2] - view.eye[2]) * fz;
    else near_ = std::fabs((to[0] - view.eye[0]) * fx + (to[2] - view.eye[2]) * fz);
    if (view.eye[1] > 0 && view.dir[1] < -1e-3) near_ = std::min(near_, view.eye[1] / -view.dir[1] * hl); // the sea
    near_ = std::max(near_, kNearest);
    const double c[2] = {view.eye[0] + fx * (near_ + depth), view.eye[2] + fz * (near_ + depth)};
    double ground = view.eye[1] > 0 ? 0 : -1e300; // the sea's surface is y 0
    bool any = false;
    if (g_ray_ok)
        for (int i = 0; i < 7; ++i)
            for (int j = 0; j < 7; ++j) {
                const double a = (i / 3.0 - 1) * (wide - 0.05), b = (j / 3.0 - 1) * (depth - 0.05);
                double y;
                if (ground_at(app, c[0] + fz * a + fx * b, c[1] - fx * a + fz * b, view.eye[1] + 0.25, view.eye[1] + 25, y)) any = true, ground = std::max(ground, y);
            }
    if (!any && ground < -1e299) ground = view.eye[1] - kEyeHeight;
    const double low_ = ground + g_load.lift * kVoxel + 0.01; // its underside
    const double t[16] = {X[0], 0, X[2], 0, 0, 1, 0, 0, Z[0], 0, Z[2], 0,
                          c[0] - X[0] * mid[0] - Z[0] * mid[2], low_ + half[1] - mid[1], c[1] - X[2] * mid[0] - Z[2] * mid[2], 1};
    memcpy(m, t, sizeof t);
    blocked = false;
    if (g_ray_ok)
        for (int i = 0; i < 5 && !blocked; ++i)
            for (int j = 0; j < 4 && !blocked; ++j) { // level rays through it, from its near side to the far one
                const double a = (i / 2.0 - 1) * (wide - 0.05), y = low_ + 0.15 + (2 * half[1] - 0.3) * j / 3.0;
                const double p[3] = {c[0] + fz * a - fx * depth, y, c[1] - fx * a - fz * depth}, q[3] = {p[0] + fx * 2 * depth, y, p[2] + fz * 2 * depth};
                blocked = world_ray(app, p, q, h);
            }
    return true;
}
void load_ghost(uintptr_t app, const View& view, Ghost& g) {
    double m[16];
    bool blocked = false;
    if (g_load.placed || !load_pose(app, view, m, blocked)) return;
    // Inside another vehicle? Worked out at most 4 times a second (the host looks again, at every cell).
    static ULONGLONG at = 0;
    static bool clash = false;
    if (const ULONGLONG now = GetTickCount64(); now - at > 250) at = now, clash = cells_clash(app + kAppScene, m, g_load.probe, {}, nullptr) != 0;
    const uint32_t col = clash ? kRed : blocked ? kAmber : kGreen;
    for (const outline::Seg& e : g_load.lines) {
        double a[3], b[3];
        for (int r = 0; r < 3; ++r) {
            a[r] = m[12 + r], b[r] = m[12 + r];
            for (int k = 0; k < 3; ++k) a[r] += m[4 * k + r] * e.a[k] * kVoxel, b[r] += m[4 * k + r] * e.b[k] * kVoxel;
        }
        add_line(g, a, b, col);
    }
    g_hud_cost.store(int(std::min<int64_t>(g_load.cost, INT_MAX)));
}
void place_load(const Host& h, const View& view) {
    if (g_load.placed || coop::busy()) return;
    if (!coop::g_cl.synced) { say("waiting for the host (Build Mode co-op)"); return; }
    if (!may_build()) return;
    if (g_load.epoch != coop::g_cl.epoch || !coop::g_cl.up.id) { // another world, or it has to go again
        g_load.epoch = coop::g_cl.epoch;
        coop::send_file(g_load.xml);
    }
    if (!coop::up_done()) {
        const auto& u = coop::g_cl.up;
        say("sending the vehicle to the host: %d %%, click again in a moment", int(uint64_t(u.have) * 100 / std::max<size_t>(1, u.z.size())));
        return;
    }
    Req q{Op::load};
    bool blocked = false;
    if (!load_pose(h.app, view, q.anchor, blocked)) return;
    q.vid = coop::g_cl.up.id;
    if (send(q)) g_load.placed = true;
}
void load_answer(const wire::WReply* r) { // to Op::load (coop::finish_pending)
    if (r && r->ok) {
        g_last_name = g_load.name, g_last_session = r->session;
        if (g_load.shop) { // its title as a name the workbench takes, to start from when it is saved
            std::string n;
            for (const char c : g_last_name)
                if (name_char(c) && n.size() < kMaxName && !(c == ' ' && (n.empty() || n.back() == ' '))) n += c;
            while (!n.empty() && n.back() == ' ') n.pop_back();
            g_last_name = n;
        }
        for (const char c : g_last_name)
            if (!name_char(c)) { g_last_name.clear(); break; } // (it couldn't be typed)
        g_load.placed = false;
        drop_load();
        { // clicks made while waiting don't put parts on it
            std::lock_guard<std::mutex> lk(g_act_mu);
            g_presses.clear();
        }
        g_no_click_until = GetTickCount64() + 400;
        return;
    }
    if (!g_load.on) return;
    g_load.placed = false;
    if (!g_mode) { drop_load(); return; }
    if (r && r->value == 1) coop::send_file(g_load.xml); // the host doesn't have it (any more)
}

void files_reset() {
    g_saving = {};
    g_load.placed = false;
    drop_load();
    g_last_session = 0;
}

// The card beside the list: the row the cursor rests on (at first the top one), and its picture.
void files_card(const Layout& L, int w) {
    static std::string over; // the row under the cursor
    static ULONGLONG since = 0;
    FilesView::Row want;
    {
        std::lock_guard<std::mutex> lk(g_files_mu);
        const FilesLayout P = files_layout(L, w, false, g_fv.rows.size());
        if (P.cw <= 0 || g_fv.rows.empty()) { g_fv.carded = false; return; }
        int r = -1;
        const bool on = files_at(P, g_fv, float(g_cur_x.load()), float(g_cur_y.load()), r) == FilesHit::row;
        if (!on && g_fv.carded) { over.clear(); return; }
        want = g_fv.rows[on ? size_t(r) : 0];
        const std::string key = want.key();
        if (key != over) over = key, since = GetTickCount64();
        if (g_fv.carded && (g_fv.card.key() == key || GetTickCount64() - since < 120)) return;
    }
    std::wstring p;
    if (const shop::Item* it = shop::find(want.id)) p = it->dir + L"workshop_preview.png";
    else if (!want.id) p = vehicles_dir() + widen(want.name) + L".png";
    auto pic = p.empty() ? nullptr : read_picture(p, want.key());
    std::lock_guard<std::mutex> lk(g_files_mu);
    g_fv.card = std::move(want), g_fv.carded = true, g_fv.pic = std::move(pic);
}
// ---- one tick of the panel ----
void files_step(const std::vector<PanelEv>& evs, int wheel, const std::vector<int>& skeys) {
    const int w = g_win_w.load(), h = g_win_h.load();
    if ((my_session() != nullptr) != g_files.save && g_saving.name.empty()) { set_panel(false); return; } // the build opened or ended
    if (w <= 0 || h <= 0) return;
    const Layout L = layout(w, h, 0);
    FilesView::Row pick;
    bool close = false, picked = false;
    {
        std::lock_guard<std::mutex> lk(g_files_mu);
        FilesView& v = g_fv;
        const auto changed = [&] { v.replace.clear(), v.scroll = 0, v.carded = false, files_filter(); };
        for (const int c : skeys) {
            if (c == -4) close = true;
            else if (c == -3) {
                if (v.save) save_pressed();
                else if (!v.rows.empty()) pick = v.rows[0], picked = true;
            } else if (!g_saving.name.empty()) continue;
            else if (c == -2) v.typed.clear(), changed();
            else if (c == -1) {
                if (!v.typed.empty()) v.typed.pop_back(), changed();
            } else if (c > 0 && v.typed.size() < kMaxName) {
                if (v.save && !name_char(char(c))) say("a name takes letters, digits, spaces and _ (as in the workbench)");
                else v.typed += char(c), changed();
            }
        }
        const FilesLayout P = files_layout(L, w, v.save, v.rows.size());
        v.scroll = std::clamp(v.scroll - float(wheel) * 3 * P.row, 0.f, P.max_scroll);
        for (const PanelEv& e : evs) {
            if (!e.down) continue;
            int r = -1;
            const FilesHit hit = files_at(P, v, float(e.x), float(e.y), r);
            if (hit == FilesHit::button) save_pressed();
            else if (hit == FilesHit::tab) {
                if ((r == 1) == g_files.shop) continue;
                g_files.shop = r == 1;
                read_files(), changed();
                break; // (clicks after it were meant for the other list)
            } else if (hit == FilesHit::row && !v.save) pick = v.rows[size_t(r)], picked = true;
            else if (hit == FilesHit::row && g_saving.name.empty()) {
                const std::string n = v.rows[size_t(r)].name;
                if (const char* why = name_trouble(n); why[0]) say("%s", why);
                else { v.typed = n, v.replace.clear(); break; } // (the list stays as it is: it was clicked in)
            }
        }
    }
    if (g_files.shop && g_files.ver != shop::g_ver) { // more of them are known (after the clicks: those meant the rows on screen)
        read_files();
        std::lock_guard<std::mutex> lk(g_files_mu);
        files_filter();
        if (g_fv.carded)
            for (const FilesView::Row& r : g_files.all)
                if (r.id == g_fv.card.id) { g_fv.card = r; break; }
    }
    if (close) set_panel(false);
    else if (picked) pick_file(pick.name, pick.id);
    if (g_files_on && !g_files.save) files_card(L, w);
}
