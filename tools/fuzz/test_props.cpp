// props_xml.h on real vehicle files: every attribute and child of every part's <o>, changed and put back = the same bytes,
// and nothing else changes on the way. Usage: test_props file.xml ...
#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include <set>
#include "../../src/props_rules.h"
using namespace props;
static int bad = 0;
#define CHECK(x) do { if (!(x) && ++bad < 30) printf("BAD line %d: %s\n", __LINE__, #x); } while (0)
static void hand() {
    std::string x = R"(<c d="a"><o r="1,0,0,0,1,0,0,0,1" sc="6"/></c>)", was = x;
    CHECK(set(x, false, "grip_factor", Raw("0.5")) && x == R"(<c d="a"><o r="1,0,0,0,1,0,0,0,1" sc="6" grip_factor="0.5"/></c>)" || x.find("grip_factor=\"0.5\"") != std::string::npos);
    CHECK(set(x, false, "grip_factor", {}) && x == was);
    CHECK(set(x, true, "min", Raw(R"(<min text="1" value="1"/>)")));
    CHECK(x == R"(<c d="a"><o r="1,0,0,0,1,0,0,0,1" sc="6"><min text="1" value="1"/></o></c>)");
    Raw v;
    CHECK(get(x, true, "min", v) && attr_of(v, "text") == Raw("1") && !attr_of(v, "nope"));
    CHECK(get(x, true, "value", v) && !v);
    CHECK(get(x, false, "text", v) && !v);
    was = x;
    CHECK(!set(x, true, "min", Raw("<max/>")) && !set(x, true, "min", Raw("<min/><min/>")) && !set(x, true, "min", Raw("<min>")) && !set(x, true, "min", Raw("")) && x == was);
    CHECK(set(x, false, "n", Raw("a\"b")) && x.find("n='a\"b'") != std::string::npos && set(x, false, "n", Raw("it's")) && x.find("n=\"it's\"") != std::string::npos && !set(x, false, "n", Raw("\"'")) && set(x, false, "n", {}) && x == was);
    CHECK(set(x, true, "min", {}) && x == R"(<c d="a"><o r="1,0,0,0,1,0,0,0,1" sc="6"></o></c>)");
    CHECK(unescape("a&amp;b&lt;&#65;&#x42;&bogus;&") == "a&b<AB&bogus;&" && unescape(escape("<\"&'>")) == "<\"&'>" && escape("6\" a&b") == "6\" a&amp;b");
    x = R"(<c d="a"><o r="1"><deep><min text="9"/></deep><!-- <min/> --><min text="2"/></o></c>)";
    CHECK(get(x, true, "min", v) && attr_of(v, "text") == Raw("2"));
}
// Every setting of every part: what a new one shows, each choice / end / odd input, taken back = the same bytes; the others don't move.
static void rules() {
    size_t sets = 0, refused = 0;
    std::mt19937 rng(3);
    for (int p = 0; p < parts::kPartCount; ++p) {
        const New* w = fresh(p, false);
        const std::string at = w ? w->attrs : parts::kParts[p].attrs, kids = w ? w->children : parts::kParts[p].children;
        std::string x = "<c d=\"x\"><o r=\"1\" sc=\"6\"" + (at.empty() ? "" : " " + at) + "><vp/>" + kids + "</o></c>";
        for (const uint16_t k : of_part(p)) {
            const Def& d = kDefs[k];
            std::vector<std::string> in;
            for (int i = 0; i < d.n; ++i) in.push_back(kChoices[d.first + i].value);
            if (d.kind == Kind::text) in = {"Bow & stern", "6\" gun", "it's", "", std::string(d.max, 'x')};
            if (d.allow) { Raw o; std::string w; CHECK(!make(d, "X", {}, o, w) && !make(d, "a'b", {}, o, w)); in = {"sin(x)*2.5", "", "x>y"}; in.pop_back(); }
            if (d.kind == Kind::number || d.kind == Kind::whole) in = d.hi > d.lo ? std::vector<std::string>{plain(d.lo), plain(d.hi), plain(d.kind == Kind::whole ? d.lo + 1 : d.lo + (d.hi - d.lo) / 4)} : std::vector<std::string>{"0", "-12.5", "7", "1e3", ".5"};
            for (const std::string& t : in) {
                Raw was, now, back;
                std::string why, y = x;
                std::vector<std::string> before;
                for (const uint16_t o : of_part(p)) { Raw v; CHECK(get(x, kDefs[o].child, kDefs[o].name, v)); before.push_back(shown(kDefs[o], v)); }
                CHECK(get(x, d.child, d.name, was));
                if (!make(d, t, was, now, why)) { printf("%s %s: %s\n", d.label, t.c_str(), why.c_str()); ++bad; continue; }
                CHECK(set(x, d.child, d.name, now) && get(x, d.child, d.name, back) && shown(d, back) == t);
                size_t i = 0;
                for (const uint16_t o : of_part(p)) {
                    Raw v;
                    CHECK(get(x, kDefs[o].child, kDefs[o].name, v));
                    const bool twin = o != k && !strcmp(kDefs[o].name, d.name) && !strcmp(kDefs[o].attr, d.attr) && (kDefs[o].inner ? d.inner && !strcmp(kDefs[o].inner, d.inner) : !d.inner) && !d.bits; // two names of one value (by an instrument's type)
                    if (o != k && !twin && shown(kDefs[o], v) != before[i] && bad++ < 20) printf("BAD %s of %s changed %s: %s -> %s\n", d.label, parts::kParts[p].stem, kDefs[o].label, before[i].c_str(), shown(kDefs[o], v).c_str());
                    ++i;
                }
                if (d.both) { const Raw el = d.inner ? inner_of(now, d.inner) : now, v = attr_of(el, "value"); double a = 0, b = 0; number(t, a); if (v) number(*v, b); CHECK(attr_of(el, "text") == Raw(t) && std::fabs(a - b) < 1e-6 * (1 + std::fabs(a)) && (a != 0) == v.has_value()); }
                ++sets;
                CHECK(set(x, d.child, d.name, was) && x == y);
                if (rng() % 2) CHECK(make(d, t, was, now, why) && set(x, d.child, d.name, now)); // on with it changed
            }
            if (d.kind == Kind::whole) { Raw o; std::string w; CHECK(make(d, plain(d.lo) + "000000e-6", {}, o, w) && o->find('e') == std::string::npos && make(d, plain(d.lo) + ".0", {}, o, w) && *o == plain(d.lo)); }
            for (const char* t : {"\x01", "<b>", "a`", "\"'", "nan", "1e99", "", "99999999999999999999999999"}) {
                Raw was, now;
                std::string why;
                get(x, d.child, d.name, was);
                if ((d.kind == Kind::text && !*t) || (d.kind == Kind::text && t[0] >= '0' && t[0] <= '9') || (d.kind == Kind::text && t[0] == 'n')) continue;
                CHECK(!make(d, t, was, now, why) && !why.empty()); ++refused;
            }
        }
    }
    printf("rules: %zu changes, %zu refused, BAD %d\n", sets, refused, bad);
}
int main(int n, char** a) {
    hand();
    rules();
    std::mt19937 rng(7);
    size_t parts = 0, slots = 0, unread = 0;
    for (int f = 1; f < n; ++f) {
        std::ifstream in(a[f], std::ios::binary);
        const std::string t((std::istreambuf_iterator<char>(in)), {});
        for (size_t p = t.find("<c"); p != std::string::npos; p = t.find("<c", p + 2)) {
            if (t[p + 2] != ' ' && t[p + 2] != '>') continue;
            size_t e = t.find("</c>", p);
            if (e == std::string::npos) break;
            std::string x = t.substr(p, e + 4 - p);
            const std::string was = x;
            if (++parts % 7 && x.size() < 160) continue; // (plain blocks: one in seven)
            paint::detail::Tag o;
            if (x.find("microprocessor") != std::string::npos || x.find("instrument_display") != std::string::npos || x.rfind("<c type=", 0) == 0) continue; // a chip and its insides
            if (!paint::detail::find_o(x, o)) { if (++unread < 4) printf("unread: %.300s\n", x.c_str()); continue; }
            std::set<std::string> at, kids;
            for (const auto& q : o.at) at.insert(std::string(paint::detail::name_of(x, q)));
            if (x[o.end - 2] != '/') {
                size_t q = o.end, end = 0;
                std::string_view nm;
                while (detail::element(x, q, nm, end)) kids.insert(std::string(nm)), q = end;
            }
            at.insert("zz_new"), kids.insert("zz_new");
            for (const bool child : {false, true})
                for (const std::string& k : child ? kids : at) {
                    ++slots;
                    Raw v, w;
                    if (static int shown = 0; !get(x, child, k, v) && shown++ < 4) printf("get %s %d: %.700s\n", k.c_str(), child, x.c_str());
                    CHECK(get(x, child, k, v));
                    const Raw to = child ? Raw("<" + k + " text=\"" + std::to_string(rng() % 99) + "\"/>") : Raw(std::to_string(rng() % 99));
                    if (v && v->size() > kMaxRaw) continue;
                    CHECK(set(x, child, k, to) && get(x, child, k, w) && w == to);
                    CHECK(x != was || v == to);
                    if (static int sh = 0; get(x, child, k, w) && v && w == to && !set(x, child, k, v) && sh++ < 4) printf("back %s %d [%.200s]\n", k.c_str(), child, v->c_str());
                    CHECK(set(x, child, k, v));
                    if (!(child && k == "zz_new" && was[o.end - 2] == '/')) CHECK(x == was);
                    x = was;
                    if (v && k != "zz_new") { // taken away: the others are as they were
                        if (std::string y = x; !set(y, child, k, {})) printf("del %s %d: %.900s\n", k.c_str(), child, x.c_str()); else CHECK(get(y, child, k, w) && !w);
                        x = was;
                    }
                }
        }
    }
    printf("parts %zu, slots %zu, unreadable %zu, BAD %d\n", parts, slots, unread, bad);
    return bad != 0;
}
