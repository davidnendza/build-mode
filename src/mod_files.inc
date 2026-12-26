// Workshop mods' parts (mod_parts.h) in builds: which ones a build has, their files out of the game's memory, and where the
// game needs them. Included by build_mode.cpp before spawn_xml.
// The game's spawn reads the .bin files beside the vehicle file into its list of parts (which lasts as long as the world),
// but hands them to other players and to its save only from working/vehicles/<vehicle id>/, which it doesn't fill itself.
constexpr uintptr_t kDefMgrFiles = 0xe0; // ring of: name (char*, u32 length), +0x10 the content, +0x18 its size
constexpr size_t kSetModParts = 0x12c;   // settings: component_mods

// What the parts the table doesn't have are called, each once: mod parts, and retired ones or microcontrollers.
std::vector<std::string> odd_names(const std::vector<Comp>& v) {
    std::vector<std::string> o;
    for (const Comp& c : v) {
        std::string_view d;
        if (in_table(c.def)) continue;
        if (known(c.def)) d = c.def->stem;
        else if (!c.raw || !xattr(first_tag(*c.raw), "d", d) || d.empty()) continue;
        if (std::find(o.begin(), o.end(), d) == o.end()) o.emplace_back(d);
    }
    return o;
}
// The game's own copy of the content of the part a vehicle calls d, malloc'd, and its md5; nullptr: no such mod part.
char* copy_mod_content(uintptr_t app, const char* d, size_t dn, bool by_id, uint32_t& size, char id[33]) {
    __try {
        const uintptr_t at = app + kAppScene + g_addr.scene_defs + kDefMgrFiles;
        const auto* r = reinterpret_cast<const Ring*>(at);
        if (!r->data || !r->cap || r->count > r->cap || r->count > 20000) return nullptr;
        for (uint32_t i = 0; i < r->count; ++i) {
            const uintptr_t e = ring_at(at, i);
            if (!e || rdv<uint32_t>(e + 8) != 32) continue;
            const char* p = reinterpret_cast<const char*>(rd(e + 0x10));
            size = rdv<uint32_t>(e + 0x18);
            if (!p || size < 8 || size > modparts::kMaxFile) continue;
            if (by_id ? memcmp(reinterpret_cast<const void*>(rd(e)), d, 32) != 0
                      : *reinterpret_cast<const uint32_t*>(p) != 1 || size < dn + 6 || memcmp(p + 4, d, dn) != 0 || (p[4 + dn] != '.' && p[4 + dn])) continue;
            char* o = static_cast<char*>(malloc(size));
            if (!o) return nullptr;
            memcpy(o, p, size);
            memcpy(id, reinterpret_cast<const void*>(rd(e)), 32);
            id[32] = 0;
            if (by_id || modparts::own_name({o, size}) == std::string_view(d, dn)) return o;
            free(o);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return nullptr;
}
// Its file as it would stand beside a vehicle, and the md5 that names it. (Every copy of a build needs them: those this
// world was asked for already are kept, up to a size.)
struct ModFile { std::string id, bytes; };
std::unordered_map<std::string, ModFile> g_mod_cache;
size_t g_mod_cached = 0;
void clear_mod_cache() { g_mod_cache.clear(), g_mod_cached = 0; }
bool mod_file(uintptr_t app, const std::string& d, std::string& id, std::string& out) {
    if (const auto k = g_mod_cache.find(d); k != g_mod_cache.end()) return id = k->second.id, out = k->second.bytes, true;
    uint32_t n = 0;
    char md[33] = {};
    char* p = app ? copy_mod_content(app, d.c_str(), d.size(), modparts::is_id(d), n, md) : nullptr;
    if (!p) return false;
    out.clear();
    modparts::put_u32(out, n);
    out.append(p, n);
    free(p);
    id = md;
    if (!modparts::good(out, id)) return false;
    if (g_mod_cached + out.size() <= 64u << 20) g_mod_cached += out.size(), g_mod_cache[d] = {id, out};
    return true;
}
// The world has this part researched (the game asks this list when it first reads a part, 0x4d3bb0).
bool name_unlocked(uintptr_t app, const std::string& d) {
    const char* want = d.c_str();
    const size_t n = d.size();
    __try {
        const auto* r = reinterpret_cast<const Ring*>(app + kAppScene + g_addr.scene_spawn_arg + 0xf0);
        const uint8_t* data = reinterpret_cast<const uint8_t*>(r->data); // strings of 16 bytes: text, length
        if (!data || !r->cap || r->count > r->cap) return false;
        for (uint32_t i = 0; i < r->count; ++i) {
            const uintptr_t e = reinterpret_cast<uintptr_t>(data + size_t((r->head + i) % r->cap) * 16);
            if (rdv<uint32_t>(e + 8) == n && rd(e) && _strnicmp(reinterpret_cast<const char*>(rd(e)), want, n) == 0) return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}
bool mod_parts_on() { // this world takes parts from mods
    __try {
        const uint8_t* s = reinterpret_cast<const uint8_t*(__fastcall*)()>(game_base() + g_addr.settings_fn)();
        return !s || s[kSetModParts] != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
}
bool write_new(const std::wstring& path, const std::string& bytes, bool keep = false) { // false: it is there already, or can't be written
    const HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const bool ok = WriteFile(f, bytes.data(), DWORD(bytes.size()), &n, nullptr) && n == bytes.size() && (!keep || FlushFileBuffers(f));
    CloseHandle(f);
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}
std::wstring wide_id(const std::string& id) { return std::wstring(id.begin(), id.end()); }
// Files in the world's working folder that a copy no longer needs. Only the files: the game copies that whole folder when it
// saves, on another thread, and a folder that goes away under it ends the game. One it has open just then is tried again.
struct ModLeft { std::vector<std::wstring> files; ULONGLONG until = 0, next = 0; } g_mod_left;
void drop_files(const std::vector<std::wstring>& files) {
    for (const std::wstring& f : files)
        if (!DeleteFileW(f.c_str()))
            if (const DWORD e = GetLastError(); e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) g_mod_left.files.push_back(f), g_mod_left.until = GetTickCount64() + 60000;
}
void retry_mod_left() { // every tick; not for long: another world may use the same vehicle numbers
    if (g_mod_left.files.empty() || GetTickCount64() < g_mod_left.next) return;
    const std::vector<std::wstring> v = std::move(g_mod_left.files);
    const ULONGLONG until = g_mod_left.until;
    g_mod_left.files.clear();
    g_mod_left.next = GetTickCount64() + 1000;
    if (GetTickCount64() < until) drop_files(v), g_mod_left.until = until;
}
void drop_mod_files(Session& s, uint32_t gid) {
    const auto m = s.mod_files.find(gid);
    if (m == s.mod_files.end()) return;
    drop_files(m->second);
    s.mod_files.erase(m);
}
void sweep_mod_files(uintptr_t scene, Session& s) { // of copies the game took away itself
    std::vector<uint32_t> gone;
    for (const auto& [gid, files] : s.mod_files) if (!find_group(scene, gid)) gone.push_back(gid);
    for (const uint32_t gid : gone) drop_mod_files(s, gid);
}
// The files of the mod parts in a vehicle file about to be spawned. Unknown ones are left out: the game leaves out the part.
modparts::Files files_for(const Host& h, const Session& s, const std::string& xml) {
    modparts::Files o;
    for (const std::string& d : odd_names(s.m.comps)) {
        if (xml.find("d=\"" + d + "\"") == std::string::npos) continue;
        std::string id, f;
        if (const auto k = modparts::find(s.mods, d); k != s.mods.end()) o.insert(*k);
        else if (mod_file(h.app, d, id, f)) o.emplace(id, std::move(f));
        else if (modparts::is_id(d)) swlog("the game has no file for the mod part %s", d.c_str());
    }
    return o;
}
// After the spawn: where the game looks for them when another player's game asks for the vehicle, and when the world is loaded
// again.
void keep_mod_files(const Host& h, Session& s, uint32_t gid, const modparts::Files& files) {
    std::vector<uint32_t> vids;
    for_group_vehicles(h.app + kAppScene, gid, [&](uintptr_t v) { vids.push_back(rdv<uint32_t>(v + kRecId)); });
    const std::wstring dir = appdata_dir() + (g_dedicated ? L"working_server\\vehicles\\" : L"working\\vehicles\\");
    std::vector<std::wstring>& mine = s.mod_files[gid];
    size_t missing = 0;
    for (const uint32_t vid : vids) {
        const std::wstring to = dir + std::to_wstring(vid);
        CreateDirectoryW(to.c_str(), nullptr);
        for (const auto& [id, f] : files) {
            const std::wstring p = to + L"\\" + wide_id(id) + L".bin";
            if (write_new(p, f)) mine.push_back(p);
            else if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) ++missing;
        }
    }
    swlog("mod parts: %zu kind(s), %zu file(s) for group %u%s", files.size(), mine.size(), gid, missing ? ", some couldn't be written" : "");
}
