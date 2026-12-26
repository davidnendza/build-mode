// ---- the player's workshop items (game thread): subscribed vehicles and microcontrollers on this computer ----
// Included by build_mode.cpp before files.inc. Steam says which items are subscribed and where they lie (without an
// answer: the workshop folder of the game's own Steam library). An item is <folder>/vehicle.xml or microcontroller.xml
// and workshop_preview.png. A vehicle's file has no title, only its author: titles are asked from Steam, 50 at a time.
// Only reads: nothing is subscribed, downloaded or changed.
#include "steam_host.h"
#include <objbase.h>
#include <wincodec.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "windowscodecs.lib")
std::wstring widen(const std::string& s);
std::string utf8(const std::wstring& w);
std::string lower(std::string s);
bool read_all(const std::wstring& path, std::string& out);
ChipRef read_chip(const std::wstring& path, const std::string& file);
void shop_chips(ChipList v); // chips_hand.inc

namespace shop {
enum class Kind { unknown, vehicle, chip, other };
struct Item {
    uint64_t id = 0;
    std::wstring dir;          // with its last backslash
    Kind kind = Kind::unknown;
    std::string title, author; // vehicles ("": not known)
    std::string why;           // it was tried and can't be loaded
    uint64_t size = 0, time = 0; // of its file
    bool asked = false;        // its title was asked for
    ChipRef chip;
};
std::vector<Item> g_items;
std::vector<size_t> g_todo;       // those still to look at, last first
uint32_t g_ver = 0;               // counts up when there is news for the lists
bool g_from_steam = false, g_news = false;
ULONGLONG g_listed = 0, g_told = 0;

// The parts of ISteamUGC (v017) and ISteamUtils (v010) used here: flat functions of the game's own steam_api64.dll.
struct Steam {
    void *ugc = nullptr, *utils = nullptr;
    uint32_t(__cdecl* count)(void*) = nullptr;
    uint32_t(__cdecl* list)(void*, uint64_t*, uint32_t) = nullptr;
    bool(__cdecl* where)(void*, uint64_t, uint64_t*, char*, uint32_t, uint32_t*) = nullptr;
    uint64_t(__cdecl* ask)(void*, uint64_t*, uint32_t) = nullptr;
    uint64_t(__cdecl* send)(void*, uint64_t) = nullptr;
    bool(__cdecl* result)(void*, uint64_t, uint32_t, void*) = nullptr;
    bool(__cdecl* release)(void*, uint64_t) = nullptr;
    bool(__cdecl* done)(void*, uint64_t, bool*) = nullptr;
    bool(__cdecl* answer)(void*, uint64_t, void*, int, int, bool*) = nullptr;
};
bool steam(Steam& s) {
    const HMODULE api = GetModuleHandleW(L"steam_api64.dll");
    if (g_dedicated || !steam_context_ready(api)) return false;
    const auto fn = [&](auto& f, const char* n) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(GetProcAddress(api, n)); return f != nullptr; };
    if (!fn(s.count, "SteamAPI_ISteamUGC_GetNumSubscribedItems") || !fn(s.list, "SteamAPI_ISteamUGC_GetSubscribedItems") || !fn(s.where, "SteamAPI_ISteamUGC_GetItemInstallInfo") ||
        !fn(s.ask, "SteamAPI_ISteamUGC_CreateQueryUGCDetailsRequest") || !fn(s.send, "SteamAPI_ISteamUGC_SendQueryUGCRequest") || !fn(s.result, "SteamAPI_ISteamUGC_GetQueryUGCResult") ||
        !fn(s.release, "SteamAPI_ISteamUGC_ReleaseQueryUGCRequest") || !fn(s.done, "SteamAPI_ISteamUtils_IsAPICallCompleted") || !fn(s.answer, "SteamAPI_ISteamUtils_GetAPICallResult"))
        return false;
    s.ugc = steam_host_detail::call_accessor(api, "SteamAPI_SteamUGC_v017"); // (another version of the dll has another name here: no Steam then)
    s.utils = steam_host_detail::call_accessor(api, "SteamAPI_SteamUtils_v010");
    return s.ugc && s.utils;
}

std::wstring library_folder() { // <library>/steamapps/workshop/content/573090/ beside the game's own folder
    wchar_t b[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(nullptr, b, DWORD(std::size(b)));
    if (!n || n >= std::size(b)) return L"";
    std::wstring p(b, n);
    for (int up = 0; up < 3; ++up) { // /stormworks64.exe, /Stormworks, /common
        const size_t s = p.find_last_of(L"\\/");
        if (s == std::wstring::npos) return L"";
        p.resize(s);
    }
    return p + L"\\workshop\\content\\573090\\";
}

struct { uint64_t handle = 0, call = 0; ULONGLONG at = 0; int fails = 0; } g_ask; // the question for titles that is under way
// Which items there are. Called when a list that shows them opens; the looking itself is tick()'s, a little at a time.
void list() {
    if (g_dedicated || (g_listed && GetTickCount64() - g_listed < 10000)) return;
    g_listed = GetTickCount64();
    std::vector<std::pair<uint64_t, std::wstring>> now;
    Steam s;
    g_from_steam = false;
    if (steam(s)) {
        std::vector<uint64_t> ids(std::min<uint32_t>(s.count(s.ugc), 20000));
        if (!ids.empty()) ids.resize(std::min<size_t>(ids.size(), s.list(s.ugc, ids.data(), uint32_t(ids.size()))));
        for (const uint64_t id : ids) now.push_back({id, L""}); // (where: asked in tick)
        g_from_steam = !now.empty();
    }
    if (now.empty()) {
        const std::wstring dir = library_folder();
        WIN32_FIND_DATAW fd;
        const HANDLE h = dir.empty() ? INVALID_HANDLE_VALUE : FindFirstFileW((dir + L"*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                wchar_t* end = nullptr;
                const uint64_t id = wcstoull(fd.cFileName, &end, 10);
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && id && end && !*end) now.push_back({id, dir + fd.cFileName + L"\\"});
            } while (now.size() < 20000 && FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    if (!g_ask.call) { // those that got no title may ask again
        g_ask.fails = 0;
        for (Item& it : g_items) it.asked = it.asked && !it.title.empty();
    }
    std::unordered_map<uint64_t, size_t> was;
    for (size_t i = 0; i < g_items.size(); ++i) was[g_items[i].id] = i;
    std::vector<Item> v;
    v.reserve(now.size());
    for (auto& [id, dir] : now) {
        const auto k = was.find(id);
        Item it;
        if (k != was.end()) it = std::move(g_items[k->second]), was.erase(k);
        it.id = id;
        if (!dir.empty()) it.dir = std::move(dir);
        v.push_back(std::move(it));
    }
    if (g_items.empty() || !was.empty()) g_news = true;
    g_items = std::move(v);
    g_todo.clear();
    for (size_t i = g_items.size(); i-- > 0;) g_todo.push_back(i);
}

bool file_facts(const std::wstring& p, uint64_t& size, uint64_t& time) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    size = uint64_t(a.nFileSizeHigh) << 32 | a.nFileSizeLow, time = uint64_t(a.ftLastWriteTime.dwHighDateTime) << 32 | a.ftLastWriteTime.dwLowDateTime;
    return true;
}
std::string first_author(const std::wstring& p) { // it stands near the start
    const HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return "";
    char b[4096];
    DWORD n = 0;
    if (!ReadFile(f, b, sizeof b, &n, nullptr)) n = 0;
    CloseHandle(f);
    const std::string_view t(b, n);
    const size_t a = t.find("<author "), z = a == t.npos ? t.npos : t.find('>', a);
    std::string_view name;
    bool dbl;
    if (z == t.npos || !chip::attr_any(t.substr(a, z - a + 1), "username", name, dbl)) return "";
    return plain_text(name, 60);
}
void look(Item& it, const Steam* s) {
    if (s) {
        char b[1024] = {};
        uint64_t size = 0;
        uint32_t time = 0;
        if (!s->where(s->ugc, it.id, &size, b, sizeof b - 1, &time) || !b[0]) { // subscribed, not downloaded (yet)
            if (it.kind == Kind::vehicle || it.kind == Kind::chip) g_news = true;
            it.kind = Kind::unknown, it.chip = nullptr;
            return;
        }
        it.dir = widen(b);
        if (it.dir.back() != L'\\' && it.dir.back() != L'/') it.dir += L'\\';
    }
    uint64_t size = 0, time = 0;
    const Kind kind = file_facts(it.dir + L"vehicle.xml", size, time) ? Kind::vehicle : file_facts(it.dir + L"microcontroller.xml", size, time) ? Kind::chip : Kind::other;
    if (kind == it.kind && size == it.size && time == it.time) return;
    if (it.kind == kind) it.asked = false; // updated: maybe with a new title
    const bool listed = it.kind == Kind::vehicle || it.kind == Kind::chip || kind == Kind::vehicle || kind == Kind::chip;
    it.kind = kind, it.size = size, it.time = time, it.why.clear(), it.chip = nullptr;
    if (kind == Kind::vehicle) it.author = first_author(it.dir + L"vehicle.xml");
    if (kind == Kind::chip) {
        auto c = std::const_pointer_cast<ChipRow>(read_chip(it.dir + L"microcontroller.xml", ""));
        c->shop = it.id;
        c->file = c->name.empty() ? "Workshop microcontroller " + std::to_string(it.id) : c->name;
        c->find = lower(c->file + " " + c->desc + " microcontroller microprocessor workshop");
        if (c->unread) it.kind = Kind::unknown; // tried again next time
        it.chip = std::move(c);
    }
    if (listed) g_news = true;
}

// Titles: one question at a time, polled (the game's own Steam callbacks aren't touched).
struct Completed { uint64_t handle; int result; uint32_t returned, total; bool cached; char next[256]; }; // SteamUGCQueryCompleted_t
static_assert(sizeof(Completed) == 280); // (the client's own handler for it says 280 too)
void titles(const Steam& s) {
    if (g_ask.call) {
        bool failed = false;
        const bool done = s.done(s.utils, g_ask.call, &failed), late = !done && GetTickCount64() - g_ask.at > 20000; // (build mode may have been off since)
        if (!done && !late) return;
        Completed c{};
        const bool ok = !failed && !late && s.answer(s.utils, g_ask.call, &c, sizeof c, 3401, &failed) && !failed && c.result == 1;
        int got = 0;
        if (ok) {
            // SteamUGCDetails_t: u64 id, int result, ..., char title[129] at 24, then its long description (8000) and more: room for twice that.
            alignas(8) static char d[20000];
            for (uint32_t i = 0; i < c.returned && i < 50; ++i) {
                memset(d, 0, sizeof d);
                uint64_t id;
                int res;
                if (!s.result(s.ugc, g_ask.handle, i, d)) continue;
                memcpy(&id, d, 8), memcpy(&res, d + 8, 4);
                d[24 + 128] = 0;
                if (res != 1 || !d[24]) continue;
                for (Item& it : g_items)
                    if (it.id == id) { it.title = plain_text(d + 24, 128), ++got; break; }
            }
            g_news = g_news || got > 0;
        }
        s.release(s.ugc, g_ask.handle);
        swlog("workshop: Steam gave %d title(s)%s", got, ok ? "" : late ? " (no answer in 20 s)" : " (it failed)");
        const int fails = ok ? 0 : g_ask.fails + 1;
        g_ask = {}, g_ask.fails = fails;
        return;
    }
    if (g_ask.fails >= 3) return;
    uint64_t ids[50];
    uint32_t n = 0;
    for (Item& it : g_items)
        if (it.kind == Kind::vehicle && !it.asked && n < 50) ids[n++] = it.id, it.asked = true;
    if (!n) return;
    const uint64_t h = s.ask(s.ugc, ids, n);
    if (!h || h == ~0ull) { ++g_ask.fails; return; }
    const uint64_t call = s.send(s.ugc, h);
    if (!call) { s.release(s.ugc, h), ++g_ask.fails; return; }
    g_ask.handle = h, g_ask.call = call, g_ask.at = GetTickCount64();
}
void tick() { // every tick, on a player's own game
    if (g_todo.empty() && !g_news && !g_ask.call && g_ask.fails >= 3) return;
    if (g_items.empty() && !g_news) return;
    Steam s;
    const bool on = steam(s);
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f), QueryPerformanceCounter(&a);
    const bool any = !g_todo.empty();
    while (!g_todo.empty()) {
        look(g_items[g_todo.back()], g_from_steam && on ? &s : nullptr);
        g_todo.pop_back();
        QueryPerformanceCounter(&b);
        if ((b.QuadPart - a.QuadPart) * 1000 > f.QuadPart * 3) break; // 3 ms a tick
    }
    if (on && g_todo.empty()) titles(s);
    if (any && g_todo.empty()) {
        size_t n[4] = {};
        for (const Item& it : g_items) ++n[int(it.kind)];
        ++g_ver; // (an empty list says so now)
        swlog("workshop: %zu items (%s): %zu vehicles, %zu microcontrollers, %zu not here", g_items.size(), g_from_steam ? "from Steam" : "from the folder", n[1], n[2], n[0]);
    }
    if (g_news && (g_todo.empty() || GetTickCount64() - g_told > 400)) { // the lists hear of it
        g_news = false, g_told = GetTickCount64(), ++g_ver;
        ChipList v;
        for (const Item& it : g_items)
            if (it.chip) v.push_back(it.chip);
        shop_chips(std::move(v));
    }
}
Item* find(uint64_t id) {
    for (Item& it : g_items)
        if (id && it.id == id) return &it;
    return nullptr;
}
} // namespace shop

// A picture file, made 256 x 256 (Windows' own reader). nullptr: none, or it can't be read.
std::shared_ptr<const CardPic> read_picture(const std::wstring& path, const std::string& key) {
    uint64_t size = 0, time = 0;
    if (!shop::file_facts(path, size, time) || size > 8u << 20) return nullptr;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto p = std::make_shared<CardPic>();
    p->key = key, p->px.resize(size_t(CardPic::kSize) * CardPic::kSize * 4);
    IWICImagingFactory* fac = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapScaler* scale = nullptr;
    IWICFormatConverter *conv = nullptr, *rgba = nullptr;
    UINT w = 0, h = 0;
    const bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac))) &&
                    SUCCEEDED(fac->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) && SUCCEEDED(dec->GetFrame(0, &frame)) &&
                    SUCCEEDED(frame->GetSize(&w, &h)) && w && h && w <= 4096 && h <= 4096 && SUCCEEDED(fac->CreateFormatConverter(&conv)) &&
                    SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
                    SUCCEEDED(fac->CreateBitmapScaler(&scale)) && SUCCEEDED(scale->Initialize(conv, CardPic::kSize, CardPic::kSize, WICBitmapInterpolationModeFant)) &&
                    // red first only now: the scaler gives blue first, whatever it was handed
                    SUCCEEDED(fac->CreateFormatConverter(&rgba)) &&
                    SUCCEEDED(rgba->Initialize(scale, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
                    SUCCEEDED(rgba->CopyPixels(nullptr, CardPic::kSize * 4, UINT(p->px.size()), p->px.data()));
    if (rgba) rgba->Release();
    if (scale) scale->Release();
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    if (fac) fac->Release();
    if (SUCCEEDED(com)) CoUninitialize();
    if (!ok) return nullptr;
    for (size_t i = 3; i < p->px.size(); i += 4) p->px[i] = 255; // (no see-through pictures)
    return p;
}
