// Where the mod keeps its own files (own_dir): the vehicles a save replaced and the list of open copies. Cut from the source
// by build_own_files.bat (cut_own.inc). Works in a folder of its own, given as argument.
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <vector>
std::wstring g_root;
bool g_dedicated = false;
std::wstring g_mod;
const wchar_t* mod_dir() { return g_mod.c_str(); }
std::wstring appdata_dir() { return g_root + L"\\game\\"; }
std::wstring vehicles_dir() { return appdata_dir() + L"data\\vehicles\\"; }
std::wstring widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }
template <class... A> void swlog(const char* f, A... a) { printf(f, a...), printf("\n"); }
bool file_there(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
#include "cut_own.inc"

std::string text(const std::wstring& p) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"rb") || !f) return "(none)";
    char b[4096];
    const size_t n = fread(b, 1, sizeof b, f);
    fclose(f);
    return std::string(b, n);
}
void put(const std::wstring& p, const char* s) {
    FILE* f = nullptr;
    if (!_wfopen_s(&f, p.c_str(), L"wb") && f) fputs(s, f), fclose(f);
}
int main(int, char** v) {
    int bad = 0;
    const auto is = [&](const char* what, const std::string& got, const std::string& want) { if (got != want) ++bad, printf("%s: \"%s\", not \"%s\"\n", what, got.c_str(), want.c_str()); };
    g_root = widen(v[1]), g_mod = g_root + L"\\mod";
    for (const wchar_t* d : {L"", L"\\mod", L"\\game", L"\\game\\data"}) CreateDirectoryW((g_root + d).c_str(), nullptr);
    std::string why;
    const std::wstring back = g_mod + L"\\data\\backup\\", car = vehicles_dir() + L"car";
    for (int i = 1; i <= 8; ++i) {
        if (!write_vehicle("car", "version " + std::to_string(i), why)) ++bad, printf("save %d: %s\n", i, why.c_str());
        if (i == 1) put(car + L".png", "picture");
    }
    is("the vehicle", text(car + L".xml"), "version 8");
    for (int i = 1; i <= 5; ++i) is("a backup", text(back + L"car." + std::to_wstring(i) + L".xml"), "version " + std::to_string(8 - i));
    is("a sixth backup", text(back + L"car.6.xml"), "(none)");
    is("the picture", text(back + L"car.1.png"), "picture");
    is("the vehicle's own picture", text(car + L".png"), "picture");
    is("a leftover", text(car + L".bm_part"), "(none)");
    is("the old backup folder", file_there(appdata_dir() + L"data\\build_mode_backup") ? "there" : "not there", "not there");
    // the list: an old one is taken over once, and never comes back
    const std::wstring old = appdata_dir() + L"build_mode_copies.txt", now = g_mod + L"\\data\\copies.txt";
    put(old, "1.0000 2.0000 3.0000\n4.0000 5.0000 6.0000\n");
    const auto restart = [] { g_dyn_loaded = false, g_dyn_copies.clear(); };
    const double a[3] = {1, 2, 3}, b[3] = {4, 5, 6}, c[3] = {7, 8, 9};
    note_dynamic_copy(c, true);
    is("with the old list", text(now), "1.0000 2.0000 3.0000\r\n4.0000 5.0000 6.0000\r\n7.0000 8.0000 9.0000\r\n");
    restart();
    note_dynamic_copy(a, false), note_dynamic_copy(b, false), note_dynamic_copy(c, false);
    restart();
    load_dyn();
    is("all gone, after a restart", std::to_string(g_dyn_copies.size()), "0");
    is("the old list", text(old).substr(0, 6), "1.0000");
    // two servers with one mod folder: a list each, and each takes over its own old one
    g_dedicated = true;
    const std::wstring root = g_root;
    for (const wchar_t* d : {L"\\one", L"\\one\\game", L"\\two", L"\\two\\game"}) CreateDirectoryW((root + d).c_str(), nullptr);
    put(root + L"\\one\\game\\build_mode_copies_server.txt", "1 1 1\n");
    put(root + L"\\two\\game\\build_mode_copies_server.txt", "2 2 2\n");
    g_root = root + L"\\one", restart(), note_dynamic_copy(a, true);
    g_root = root + L"\\two", restart(), note_dynamic_copy(b, true);
    const double one[3] = {1, 1, 1}, two[3] = {2, 2, 2};
    is("server two", std::to_string(find_dyn(two) >= 0 && find_dyn(b) >= 0 && g_dyn_copies.size() == 2), "1");
    g_root = root + L"\\one", restart(), load_dyn();
    is("server one", std::to_string(find_dyn(one) >= 0 && find_dyn(a) >= 0 && g_dyn_copies.size() == 2), "1");
    g_root = root, g_dedicated = false;
    // the backup folder is kept small, the oldest go first
    const std::wstring many = g_mod + L"\\data\\many\\";
    CreateDirectoryW(many.c_str(), nullptr);
    for (int i = 0; i < 30; ++i) put(many + std::to_wstring(i) + L".xml", "0123456789"), Sleep(2);
    trim_backups(many, 20);
    is("by number", std::to_string(!file_there(many + L"9.xml") && file_there(many + L"10.xml") && file_there(many + L"29.xml")), "1");
    trim_backups(many, 20, 55);
    is("by size", std::to_string(!file_there(many + L"24.xml") && file_there(many + L"25.xml")), "1");
    trim_backups(many, 20, 1);
    is("never the last", std::to_string(!file_there(many + L"27.xml") && file_there(many + L"28.xml") && file_there(many + L"29.xml")), "1");
    // no folder to write a backup in: the vehicle must stay as it is
    g_mod = g_root + L"\\not there";
    is("without a backup folder", write_vehicle("car", "version 9", why) ? "saved" : why, "couldn't keep a backup of the old file");
    is("the vehicle", text(car + L".xml"), "version 8");
    printf("own files: %s\n", bad ? "WRONG" : "OK");
    return bad != 0;
}
