// Offline test of src/paint_xml.h. Build and run: tools/fuzz/build_paint.bat [step] [folder]. Exit code 0 = all passed.
// Hand-made cases, random and damaged texts, then every part of real vehicle files (all of data/vehicles, every
// step-th file of the saves, the workshop folder and the folder given). Files are only read. A save keeps its vehicles
// packed (vehicle_groups/*.xml.bin, zlib after a short header): unpack some into a folder of your own to test those.
#define _CRT_SECURE_NO_WARNINGS // getenv
#include "../../src/paint_xml.h"
#include "../../src/parts_table.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <unordered_set>
using namespace paint;
namespace fs = std::filesystem;
using sv = std::string_view;
int fails = 0;
#define CHECK(x, ...) do { if (!(x)) { if (++fails < 40) { printf("FAIL line %d: %s ", __LINE__, #x); printf(__VA_ARGS__); printf("\n"); } } } while (0)
std::mt19937 g(18);
uint32_t colour() { // with many whites, blacks and repeats
    static const uint32_t c[] = {0xffffff, 0, 0x0059ff, 0xff, 0xb4b9be, 0x100000};
    return g() % 2 ? c[g() % 6] : uint32_t(g() & 0xffffff);
}
bool same(const Look& a, const Look& b) {
    return a.bc == b.bc && a.bc2 == b.bc2 && a.bc3 == b.bc3 && a.sc == b.sc && a.bare == b.bare && a.odd_sc == b.odd_sc;
}
// What the part shows: bc, bc2, bc3, then the surfaces.
std::vector<uint32_t> shown(const Look& l) {
    std::vector<uint32_t> v{bc_of(l), bc2_of(l), bc3_of(l)};
    v.insert(v.end(), l.sc.begin(), l.sc.end());
    return v;
}
// Second, separate reading of the format, to compare with: attribute by plain search, colour by length.
bool attr2(sv tag, const char* name, sv& out) {
    const std::string k = std::string(" ") + name + "=\"";
    const size_t p = tag.find(k);
    if (p == sv::npos) return false;
    out = tag.substr(p + k.size(), tag.find('"', p + k.size()) - p - k.size());
    return true;
}
uint32_t colour2(sv s) {
    if (s == "x") return 0xffffff;
    return s.empty() ? 0 : uint32_t(strtoul(std::string(s.substr(0, 6)).c_str(), nullptr, 16));
}
std::vector<uint32_t> shown2(sv tag, int count) {
    sv v;
    const uint32_t bc = attr2(tag, "bc", v) ? colour2(v) : 0xffffff;
    std::vector<uint32_t> r{bc, attr2(tag, "bc2", v) ? colour2(v) : bc, attr2(tag, "bc3", v) ? colour2(v) : bc};
    if (!attr2(tag, "sc", v) || v.find(',') == sv::npos) { r.resize(3 + size_t(count), bc); return r; }
    for (size_t p = v.find(','); p != sv::npos;) {
        const size_t q = v.find(',', p + 1);
        r.push_back(colour2(v.substr(p + 1, (q == sv::npos ? v.size() : q) - p - 1)));
        p = q;
    }
    return r;
}
// The text without the four attributes that may change.
std::string rest_of(const std::string& s, size_t tag_at, size_t& tag_end) {
    tag_end = tag_at;
    for (char q = 0; tag_end < s.size(); ++tag_end) {
        if (q) { if (s[tag_end] == q) q = 0; }
        else if (s[tag_end] == '"' || s[tag_end] == '\'') q = s[tag_end];
        else if (s[tag_end] == '>') break;
    }
    std::string t = s.substr(tag_at, tag_end - tag_at);
    for (const char* n : {" bc=\"", " bc2=\"", " bc3=\"", " sc=\""})
        for (size_t p; (p = t.find(n)) != std::string::npos;) t.erase(p, t.find('"', p + strlen(n)) + 1 - p);
    return s.substr(0, tag_at) + t + s.substr(tag_end);
}
void paint_some(Look& l, bool whole_only) {
    for (int k = 1 + int(g() % 4); k-- > 0;) {
        const uint32_t c = colour();
        const uint32_t w = g() % 8;
        if (w == 0 || whole_only) set_whole(l, c);
        else if (w <= 2) set_bc(l, c);
        else if (!l.sc.empty()) set_face(l, int(g() % l.sc.size()), c);
    }
}
struct Stat { long long parts = 0, odd = 0, other_first = 0, same_bytes = 0, chips = 0, undone = 0; } st;

// Everything the mod does with one part, on its real text.
void run_part(const std::string& xml, int count, bool chip) {
    ++st.parts;
    Look l;
    std::string x = xml;
    if (!read_any(xml, count, l)) {
        ++st.other_first;
        CHECK(!write(x, count, l) && x == xml, "refused text changed");
        return;
    }
    const size_t at = xml.find("<o", 2);
    size_t e0 = 0, e1 = 0;
    const std::string rest = rest_of(xml, at, e0);
    const sv tag = sv(xml).substr(at, e0 - at);
    CHECK(write(x, count, l) && x == xml, "unchanged look: %.200s", xml.c_str());
    const bool odd = !l.odd_sc.empty();
    if (odd) { ++st.odd; Look n; CHECK(!read(xml, count, n) && l.sc.empty(), "odd list"); }
    else CHECK(shown(l) == shown2(tag, count), "colours of %.200s", xml.c_str());
    if (chip) ++st.chips;

    // one step, then maybe another player's, then undo of the first
    Look after = l;
    paint_some(after, odd && g() % 2);
    CHECK(write(x, count, after), "write: %.200s", xml.c_str());
    CHECK(rest_of(x, at, e1) == rest, "other bytes: %.200s", xml.c_str());
    Look cur;
    CHECK(read_any(x, count, cur), "read back");
    if (cur.odd_sc.empty() && !after.sc.empty()) CHECK(shown(cur) == shown(after) && shown2(sv(x).substr(at, e1 - at), count) == shown(after), "painted colours: %.300s", x.c_str());
    const bool other = g() % 2 == 0;
    if (other) {
        paint_some(cur, false);
        CHECK(write(x, count, cur) && read_any(x, count, cur), "second write");
    }
    Look u = cur;
    undo_merge(u, l, after);
    CHECK(write(x, count, u), "undo write: %.300s", x.c_str());
    CHECK(rest_of(x, at, e1) == rest, "other bytes after undo");
    Look got;
    CHECK(read_any(x, count, got), "read after undo");
    if (!other) {
        ++st.undone;
        CHECK(shown(got) == shown(l) && got.odd_sc == l.odd_sc && got.bc == l.bc && got.bc2 == l.bc2 && got.bc3 == l.bc3 && got.bare == l.bare,
              "undo: %.300s\n -> %.300s", xml.c_str(), x.c_str());
        st.same_bytes += x == xml;
        // redo
        undo_merge(got, after, l);
        CHECK(shown(got) == shown(after) || odd, "redo");
    } else if (!odd) {
        const auto b = shown(l), a = shown(after), c = shown(cur), r = shown(got);
        CHECK(r.size() == b.size(), "size");
        for (size_t i = 0; i < r.size() && i < b.size(); ++i) CHECK(r[i] == (c[i] == a[i] ? b[i] : c[i]), "slot %zu: %.300s", i, xml.c_str());
    }
}

// The mod's own way through a file (next_elem in build_mode.cpp), so the parts come out as it cuts them.
size_t tag_close(sv x, size_t p) {
    char q = 0;
    for (size_t i = p + 1; i < x.size(); ++i) {
        if (q) { if (x[i] == q) q = 0; }
        else if (x[i] == '"' || x[i] == '\'') q = x[i];
        else if (x[i] == '>') return i + 1;
    }
    return sv::npos;
}
bool cut_part(sv x, size_t& p, sv& part) { // next sibling element at p; false at the parent's end tag
    p = x.find('<', p);
    if (p == sv::npos || x.compare(p, 2, "</") == 0) return false;
    const size_t start = p;
    int depth = 0;
    do {
        p = x.find('<', p);
        if (p == sv::npos) return false;
        const size_t e = tag_close(x, p);
        if (e == sv::npos) return false;
        if (x[p + 1] == '/') --depth;
        else if (x[e - 2] != '/') ++depth;
        p = e;
    } while (depth > 0);
    part = x.substr(start, p - start);
    return true;
}
#ifdef __SANITIZE_ADDRESS__
constexpr bool kSlow = true; // about 50 times slower: only every 25th part of a file
#else
constexpr bool kSlow = false;
#endif
std::map<std::string, int, std::less<>> counts;
bool run_file(const fs::path& f) {
    std::ifstream in(f, std::ios::binary);
    const std::string s((std::istreambuf_iterator<char>(in)), {});
    if (sv(s).substr(0, 600).find("<vehicle") == sv::npos) return false;
    static std::unordered_set<size_t> seen;
    if (!seen.insert(std::hash<std::string>()(s)).second) return false;
    for (size_t p = 0; (p = s.find("<components>", p)) != std::string::npos;) {
        p += 12;
        sv part, v;
        while (cut_part(s, p, part)) {
            if (part.substr(0, 2) != "<c" || (kSlow && g() % 25)) continue;
            const sv ctag = part.substr(0, tag_close(part, 0));
            const sv d = attr2(ctag, "d", v) ? v : sv("01_block");
            const auto k = counts.find(d);
            int n = 0;
            if (k != counts.end()) n = k->second;
            else if (const size_t o = part.find("<o"); o != sv::npos && attr2(part.substr(o, tag_close(part, o) - o), "sc", v)) n = atoi(std::string(v).c_str());
            run_part(std::string(part), n, d == "microprocessor");
        }
    }
    return true;
}

void by_hand() {
    const auto edit = [](std::string x, int n, auto f) { Look l; CHECK(read_any(x, n, l), "%s", x.c_str()); f(l); CHECK(write(x, n, l), "%s", x.c_str()); return x; };
    const auto is = [](const std::string& a, const char* b) { CHECK(a == b, "\n  got  %s\n  want %s", a.c_str(), b); };
    Look l;
    const std::string b1 = "<c><o r=\"1,0,0,0,1,0,0,0,1\" sc=\"3\"><vp y=\"1\"/></o></c>";
    is(edit(b1, 3, [](Look& k) { set_face(k, 1, 0x0059ff); }), "<c><o r=\"1,0,0,0,1,0,0,0,1\" sc=\"3,x,59FF,x\"><vp y=\"1\"/></o></c>");
    is(edit(b1, 3, [](Look& k) { set_face(k, 1, 0xffffff); set_face(k, 3, 1); set_face(k, -1, 1); }), b1.c_str());
    is(edit(b1, 3, [](Look& k) { set_bc(k, 0); }), "<c><o r=\"1,0,0,0,1,0,0,0,1\" bc=\"0\" sc=\"3,x,x,x\"><vp y=\"1\"/></o></c>");
    is(edit(b1, 3, [](Look& k) { set_whole(k, 0xff); }), "<c><o r=\"1,0,0,0,1,0,0,0,1\" bc=\"FF\" sc=\"3\"><vp y=\"1\"/></o></c>");
    // bare list with a bc: the other faces keep it
    is(edit("<c><o r=\"1\" bc=\"B4B9BE\" ac=\"1\" sc=\"2\"/></c>", 2, [](Look& k) { set_face(k, 0, 0); }), "<c><o r=\"1\" bc=\"B4B9BE\" ac=\"1\" sc=\"2,,B4B9BE\"/></c>");
    is(edit("<c><o r=\"1\" ac=\"1\" sc=\"2\"/></c>", 2, [](Look& k) { k.bc3 = 0x30; k.bc2 = 2; set_bc(k, 1); }), "<c><o r=\"1\" bc=\"1\" bc2=\"2\" bc3=\"30\" ac=\"1\" sc=\"2,x,x\"/></c>");
    // empty bc = black, not absent; whole removes bc2 and bc3
    CHECK(read("<c><o bc=\"\" bc2=\"9\" sc=\"2\"/></c>", 2, l) && l.bc == 0 && bc3_of(l) == 0 && l.sc == std::vector<uint32_t>({0, 0}) && l.bare, "empty bc");
    is(edit("<c><o bc=\"\" bc2=\"9\" bc3='8' sc='2,x,' z='\"'/></c>", 2, [](Look& k) { set_whole(k, 0x10203); }), "<c><o bc=\"10203\" sc='2' z='\"'/></c>");
    // no sc, no attributes, sc before r, no blanks, blanks around =
    is(edit("<c><o/></c>", 1, [](Look& k) { set_face(k, 0, 1); set_bc(k, 2); }), "<c><o bc=\"2\" sc=\"1,1\"/></c>");
    is(edit("<c><o sc=\"1\" r=\"5\"></o></c>", 1, [](Look& k) { set_bc(k, 2); }), "<c><o sc=\"1,x\" r=\"5\" bc=\"2\"></o></c>");
    is(edit("<c d='a>b'>\n<!-- <o> --> <o r = \"5\"bc2=\"1\"sc=\"1\" ></o></c >", 1, [](Look& k) { set_whole(k, 2); }), "<c d='a>b'>\n<!-- <o> --> <o r = \"5\" bc=\"2\"sc=\"1\" ></o></c >");
    // written twice: unchanged stays, a change goes to both
    const std::string d2 = "<c><o r=\"1\" bc=\"1\" sc=\"1,5\" bc=\"2\" q=\"1\" q=\"2\" sc=\"1,6\"/></c>";
    is(edit(d2, 1, [](Look&) {}), d2.c_str());
    is(edit(d2, 1, [](Look& k) { set_bc(k, 7); }), "<c><o r=\"1\" bc=\"7\" sc=\"1,5\" bc=\"7\" q=\"1\" q=\"2\" sc=\"1,6\"/></c>");
    // 8 digits (old files), leading zeros, junk; entries that keep their colour keep their text
    CHECK(read("<c><o bc=\"6E6E6EFF\" sc=\"5,FFFFFFFF,0059FF,59FF,zz,12345678F\"/></c>", 5, l) && l.bc == 0x6e6e6e &&
          l.sc == std::vector<uint32_t>({0xffffff, 0x59ff, 0x59ff, 0, 0x123456}), "old colours");
    is(edit("<c><o sc=\"3,FFFFFFFF,0059FF,1\"/></c>", 3, [](Look& k) { set_face(k, 2, 0xffffff); }), "<c><o sc=\"3,FFFFFFFF,0059FF,x\"/></c>");
    // lists of another length: only the whole part, and undo brings the list back
    for (const char* o : {"3,1,2", "2,1,2,3", "3,1,2,3,4", ",1,2,3", "4,1,2,3", "3,"}) {
        const std::string x = std::string("<c><o sc=\"") + o + "\"/></c>";
        Look b, a, c;
        CHECK(!read(x, 3, l) && read_any(x, 3, b) && b.sc.empty(), "%s", o);
        a = b;
        set_whole(a, 0x44);
        std::string y = x;
        CHECK(write(y, 3, a) && read(y, 3, c) && shown(c) == std::vector<uint32_t>(6, 0x44), "%s", y.c_str());
        undo_merge(c, b, a);
        CHECK(write(y, 3, c), "odd undo");
        is(y, x.c_str());
    }
    // undo of a whole-part spray with three different mesh colours (design_check M5)
    const std::string m = "<c><o bc=\"1\" bc2=\"2\" bc3=\"3\" sc=\"2,4,5\"/></c>";
    Look b, a, c;
    std::string y = m;
    CHECK(read(m, 2, b), "m5");
    a = b, set_whole(a, 9);
    CHECK(write(y, 2, a) && read(y, 2, c), "m5");
    undo_merge(c, b, a);
    CHECK(same(c, b) && write(y, 2, c), "m5");
    is(y, m.c_str());
    // someone painted bc since: bc2 and bc3 followed it and stay with it, the faces go back
    c = a, set_bc(c, 7), undo_merge(c, b, a);
    CHECK(shown(c) == std::vector<uint32_t>({7, 7, 7, 4, 5}) && c.bc2 == kNone, "later bc stays");
    // refused
    for (const char* t : {"", "<", "<c", "<c>", "<c/>", "<c></c>", "<c><o></c", "<c>t<o/></c>", "<c><p/><o/></c>", "<c><oo/></c>", "<cc><o/></cc>", "<c><o a></o></c>",
                          "<c><o a=1/></c>", "<c><o a=\"1/></c>", "<c><o a=\"<\" <b=\"\"/></c>", "<c><!-- <o/></c>", "<c><o / ></c>", " <c><o/></c>", "<c><object/></c>"}) {
        std::string s = t;
        CHECK(!read_any(t, 1, l) && !write(s, 1, Look{}) && s == t, "%s", t);
    }
    std::string s = "<c><o/></c>";
    Look w;
    w.bare = false; // no list, wrong length, bad list text
    CHECK(!write(s, 2, w), "no list");
    w.sc = {1};
    CHECK(!write(s, 2, w), "short list");
    w.odd_sc = "2,1\" d=\"x";
    CHECK(!write(s, 2, w) && !read(s, -1, l) && !read(s, 1 << 20, l) && s == "<c><o/></c>", "bad list text");
}

void hostile() {
    const std::string seeds[] = {
        "<c d=\"a\" t=\"3\"><o r=\"1,0,0,0,1,0,0,0,1\" bc=\"B4B9BE\" bc2=\"\" ac=\"1\" sc=\"6,x,,FF0000,1,59FF,x\" gc=\"x,x\" l='a \"b\" c'><vp x=\"1\"/></o></c>",
        "<c><o sc=\"6\"/></c>", "<c><!-- a --><o bc=\"1\" bc=\"2\" sc=\"6,1,2,3\" bc3='4'></o></c>"};
    const char bits[] = "<>/=\"' ,xo#c-!0aF\0\t\xff";
    long long ok = 0, n = 0;
    for (int it = 0; it < 600000; ++it) {
        std::string s = it % 8 ? seeds[g() % 3] : "<c><o ";
        const int edits = it % 8 ? 1 + int(g() % 4) : int(g() % 60);
        for (int k = 0; k < edits; ++k) {
            const char ch = bits[g() % (sizeof bits - 1)];
            const size_t p = it % 8 ? g() % (s.size() + 1) : s.size();
            switch (it % 8 ? g() % 4 : 0) {
            case 0: s.insert(p, 1, ch); break;
            case 1: if (p < s.size()) s[p] = ch; break;
            case 2: s.erase(p, 1 + g() % 5); break;
            default: s.insert(p, s.substr(g() % (s.size() + 1), g() % 20));
            }
        }
        if (it % 16 == 0) s += "/></c>";
        const int count = int(g() % 9) - 1;
        Look b, a, c;
        const std::string before = s;
        ++n;
        if (!read_any(s, count, b)) { CHECK(!write(s, count, b) && s == before, "refused text changed"); continue; }
        ++ok;
        CHECK(write(s, count, b) && s == before, "unchanged: %s", before.c_str());
        a = b;
        paint_some(a, false);
        CHECK(write(s, count, a) && read_any(s, count, c), "paint: %s", before.c_str());
        undo_merge(c, b, a);
        CHECK(write(s, count, c) && read_any(s, count, c) && shown(c) == shown(b) && c.odd_sc == b.odd_sc, "undo: %s\n %s", before.c_str(), s.c_str());
        // a look full of noise
        Look z;
        z.bc = g(), z.bc2 = g(), z.bare = g() % 2 != 0;
        z.sc.resize(g() % 9);
        for (uint32_t& v : z.sc) v = g() % 5 ? g() : kNone;
        if (g() % 4 == 0) for (int k = 0; k < 6; ++k) z.odd_sc += bits[g() % (sizeof bits - 1)];
        const std::string t = s;
        if (!write(s, count, z)) CHECK(s == t, "failed write changed the text");
        undo_merge(z, a, b);
    }
    printf("hostile: %lld texts, %lld of them usable\n", n, ok);
    std::string big = "<c><o "; // nothing slow on long input
    for (int i = 0; i < 200000; ++i) big += "bc=\"1\" ";
    big += "/></c>";
    Look l;
    CHECK(read(big, 6, l), "long");
    set_whole(l, 5);
    CHECK(write(big, 6, l), "long");
}

int main(int argc, char** argv) {
    by_hand();
    hostile();
    for (const auto& p : parts::kParts) {
        counts[p.xml_d ? p.xml_d : "01_block"] = p.sc;
        if (p.child) counts[p.child] = p.child_sc;
    }
    const int step = argc > 1 ? (std::max)(1, atoi(argv[1])) : 10;
    const char* app = getenv("APPDATA");
    const fs::path own = fs::path(app ? app : ".") / "Stormworks/data/vehicles";
    const fs::path dirs[] = {own, fs::path(app ? app : ".") / "Stormworks/saves", argc > 2 ? argv[2] : ""};
    for (const fs::path& d : dirs) {
        if (d.empty()) continue;
        st = {};
        long long files = 0, k = 0;
        std::error_code ec;
        for (auto i = fs::recursive_directory_iterator(d, fs::directory_options::skip_permission_denied, ec); !ec && i != fs::recursive_directory_iterator(); i.increment(ec)) {
            if (i->path().extension() != ".xml" || (d != own && k++ % step)) continue;
            files += run_file(i->path());
        }
        printf("%s: %lld files, %lld parts, %lld not <c><o>, %lld odd lists, %lld chips; %lld undone, %lld of them to the same bytes\n", d.string().c_str(), files, st.parts,
               st.other_first, st.odd, st.chips, st.undone, st.same_bytes);
    }
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
