// chips.h, chip_check.h, strict.h: test_chips <library chips and vehicle files...>
#include "../../src/chips.h"
#include "../../src/strict.h"
#include "../../src/pieces.h"
#include <fstream>
#include <iterator>
#include <map>
#include <ctime>
int bad = 0;
#define NO(...) (printf(__VA_ARGS__), putchar('\n'), ++bad)
int cells(std::string_view) { return 1; }
std::string veh(const std::string& c) { return "<vehicle data_version=\"3\"><bodies><body><components>" + c + "</components></body></bodies></vehicle>"; }
std::string read(const char* p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
int main(int ac0, char** av0) {
    std::vector<std::string> list{""}; // an argument "@file": a list of files, one a line
    for (int i = 1; i < ac0; ++i) if (av0[i][0] == '@') { std::ifstream f(av0[i] + 1); for (std::string l; std::getline(f, l);) { while (!l.empty() && l.back() == '\r') l.pop_back(); if (!l.empty()) list.push_back(l); } } else list.push_back(av0[i]);
    std::vector<const char*> av; for (auto& l : list) av.push_back(l.c_str());
    const int ac = int(av.size());
    const int I[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    std::string e;
    // shapes
    for (int w = 1; w <= 16; ++w)
        for (int l = 1; l <= 16; ++l) {
            const auto* d = chips::def(w, l);
            if (!d || d->sc != 2 * (w * l + w + l) || d->nvox != w * l || !chips::is_chip(d) || chips::from_code(chips::code(d)) != d || chips::code(d) == 0xffff || chips::code(d) < parts::kPartCount) NO("shape %d x %d", w, l);
            std::map<std::pair<int, int>, int> seen;
            for (int i = 0; i < d->nsurf; ++i) if (seen[{d->surf[i].voxel, d->surf[i].face}]++ || !(d->face_mask[d->surf[i].voxel] >> d->surf[i].face & 1)) NO("surface %d of %d x %d", i, w, l);
            int m = 0; for (int i = 0; i < d->nvox; ++i) for (int f = 0; f < 6; ++f) m += d->face_mask[i] >> f & 1;
            if (m != d->nsurf) NO("faces %d x %d", w, l);
        }
    if (chips::def(0, 1) || chips::def(17, 1) || chips::from_code(0xffff) || chips::is_chip(&parts::kParts[0])) NO("def bounds");
    // crafted definitions
    auto D = [](std::string at, std::string nodes = "", std::string br = "", std::string co = "") { return "<microprocessor_definition name=\"a\" " + at + "><nodes>" + nodes + "</nodes><group><data><inputs/><outputs/></data><components>" + co + "</components><components_bridge>" + br + "</components_bridge><groups/></group></microprocessor_definition>"; };
    auto C = [](std::string d, std::string part = "microprocessor") { return veh("<c d=\"" + part + "\"><o r=\"1,0,0,0,1,0,0,0,1\" sc=\"10\">" + d + "<vp/></o></c>"); };
    auto N = [](int id, std::string at, std::string pos = "") { return "<n id=\"1\" component_id=\"" + std::to_string(id) + "\"><node label=\"p\" " + at + "><position " + pos + "/></node></n>"; };
    auto B = [](int id, int t) { return "<c type=\"" + std::to_string(t) + "\"><object id=\"" + std::to_string(id) + "\"/></c>"; };
    const std::string s2 = "width=\"2\" length=\"1\"", long1(9000, 'a');
    std::string many, pins, amp, eps; for (int i = 0; i < 129; ++i) eps += "<n/>"; for (int i = 1; i < 5002; ++i) many += B(i, 1); for (int i = 0; i < 129; ++i) pins += N(0, ""); for (int i = 0; i < 5000; ++i) amp += "&lt;";
    const std::pair<const char*, std::string> no[] = {
        {"huge", C(D("width=\"60000\" length=\"60000\""))}, {"17", C(D("width=\"17\" length=\"1\""))}, {"0", C(D("width=\"0\" length=\"1\""))}, {"-1", C(D("width=\"-1\" length=\"1\""))}, {"no size", C(D(""))}, {"single quotes", C(D("width='2' length=\"1\""))}, {"2.5", C(D("width=\"2.5\" length=\"1\""))}, {"hex", C(D("width=\"0x99\" length=\"1\""))}, {"blank", C(D("width=\" 2\" length=\"1\""))}, {"2^32+1", C(D("width=\"4294967297\" length=\"1\""))},
        {"two", C(D(s2) + D(s2))}, {"in a block", C(D(s2), "button_push")}, {"nested", C(D(s2, D(s2)))}, {"empty element", C("<microprocessor_definition width=\"900\" length=\"900\"/>")}, {"deeper", C("<x>" + D(s2) + "</x>")}, {"beside o", veh("<c d=\"microprocessor\">" + D(s2) + "</c>")}, {"on the vehicle", "<vehicle data_version=\"3\">" + D(s2) + "<bodies><body><components><c><o><vp/></o></c></components></body></bodies></vehicle>"},
        {"pin to nothing", C(D(s2, N(5, "mode=\"1\"")))}, {"wrong gate", C(D(s2, N(5, "mode=\"1\""), B(5, 1)))}, {"shared gate", C(D(s2, N(5, "mode=\"1\"") + N(5, "mode=\"1\"", "x=\"1\""), B(5, 0)))}, {"pin type 4", C(D(s2, N(5, "type=\"4\""), B(5, 1)))}, {"pin to inner gate", C(D(s2, N(5, "mode=\"1\""), "", B(5, 0)))},
        {"gate 60", C(D(s2, "", "", B(1, 60)))}, {"bridge 10", C(D(s2, "", B(1, 10)))}, {"twice", C(D(s2, "", B(1, 1) + B(1, 1)))}, {"many gates", C(D(s2, "", "", many))}, {"many pins", C(D(s2, pins))}, {"empty pins", C(D(s2, eps))}, {"pin without node", C(D(s2, "<n component_id=\"5\"/>", B(5, 6)))}, {"two nodes", C(D(s2, "<n><node/><node/></n>"))}, {"last pin without node", C(D(s2, N(0, "") + "<n></n>"))}, {"two positions", C(D(s2, "<n><node><position/><position x=\"1\"/></node></n>"))}, {"gate elsewhere", C(D(s2, N(5, "mode=\"1\"") + "</nodes><zz><components_bridge>" + B(5, 0) + "</components_bridge></zz><nodes>"))}, {"nodes twice", C(D(s2, "</nodes><nodes>"))}, {"gate without object", C(D(s2, "", "<c type=\"1\"/>" + B(1, 1)))}, {"two objects", C(D(s2, "", "<c type=\"1\"><object id=\"1\"/><object id=\"2\"/></c>"))}, {"nodes in a gate", C(D(s2, "", "", "<c type=\"1\"><object id=\"1\"><nodes/></object></c>"))},
        {"long", C(D(s2, "", "", "<c type=\"56\"><object id=\"3\" script=\"" + long1 + "\"/></c>"))}};
    for (auto& [n, x] : no) if (strict::vehicle(x, 1000, cells, e)) NO("LET THROUGH: %s", n);
    const std::pair<const char*, std::string> yes[] = {{"plain", C(D(s2))}, {"16", C(D("width=\"16\" length=\"16\""))}, {"pins", C(D(s2, N(5, "mode=\"1\"") + N(6, "type=\"5\"", "x=\"1\""), B(5, 0) + B(6, 5)))}, {"escaped script", C(D(s2, "", "", "<c type=\"56\"><object id=\"3\" script='" + amp + "'/></c>"))}, {"n inside a gate", C(D(s2, "", "", "<c type=\"1\"><object id=\"1\"><in1 component_id=\"2\"/><n/><n/></object></c>"))}, {"no gate", C(D(s2, N(0, "")))}, {"inner twice", C(D(s2, "", B(1, 1), B(1, 1) + B(1, 1)))}};
    for (auto& [n, x] : yes) if (!strict::vehicle(x, 1000, cells, e)) NO("REFUSED: %s: %s", n, e.c_str());
    { // nothing takes long: a text of '&' alone, as large as an upload may be
        std::string a = "<microprocessor_definition width=\"1\" length=\"1\""; for (int i = 0; i < 125; ++i) a += " a" + std::to_string(i) + "=\"" + std::string(8180, '&') + "\""; a += "/>";
        const clock_t t0 = clock(); const bool ok = strict::vehicle(C(a), 1000, cells, e); const double s = double(clock() - t0) / CLOCKS_PER_SEC;
        printf("a million '&': %s, %.2f s\n", ok ? "taken" : "refused", s); if (s > 0.5) NO("too slow");
    }
    { // the pins the game drops
        chip::Info in; const char* w = "";
        if (!chip::check(D("width=\"2\" length=\"2\"", N(0, "") + N(0, "type=\"1\" mode=\"1\"") + N(0, "type=\"5\"") + N(0, "", "x=\"2\"") + N(0, "", "x=\"1\" y=\"1\"") + N(0, "type=\"6\"", "x=\"1\" z=\"1\"")), in, w) || in.pins.size() != 2 || in.pins[0].type != 5 || in.pins[1].type != 6) NO("pin rule: %zu %s", in.pins.size(), w);
    }
    // real files
    size_t lib = 0, in_veh = 0, vehs = 0, biggest = 0; std::map<std::string, int> refused;
    for (int i = 1; i < ac; ++i) {
        const std::string x = read(av[i]);
        if (x.find("<microprocessor ") != std::string::npos && x.find("<vehicle") == std::string::npos) {
            std::string d; chip::Info in; const char* w = "";
            ++lib;
            if (!chips::from_library(x, d, in, w)) { ++refused[w]; NO("%s: %s", av[i], w); continue; }
            biggest = std::max(biggest, d.size());
            if (d.find("_states") != std::string::npos || d.find("<microprocessor ") != std::string::npos) NO("%s: states left", av[i]);
            for (int t = 0; t < 8; ++t) {
                const std::string c = chips::comp_text(d, in, I, uint8_t(t), 3, 0, -4);
                if (!strict::vehicle(veh(c), 10, cells, e)) { NO("%s placed: %s", av[i], e.c_str()); break; }
            }
        } else if (x.find("<vehicle") != std::string::npos) {
            ++vehs;
            for (size_t p = 0; (p = x.find("<microprocessor_definition", p)) != std::string::npos;) {
                size_t q = x.find("</microprocessor_definition>", p); if (q == std::string::npos) break; q += 28;
                chip::Info in; const char* w = ""; ++in_veh;
                if (!chip::check(std::string_view(x).substr(p, q - p), in, w)) { ++refused[w]; if (refused[w] < 4) printf("  %s: %s\n", av[i], w); ++bad; }
                else {
                    size_t s = x.find("<logic_slots", q), se = x.find("</logic_slots>", q), n = 0, oe = x.find("</o>", q);
                    if (s != std::string::npos && s < oe && se != std::string::npos && se < oe) { for (size_t k = s; (k = x.find("<slot", k)) < se; ++k) ++n; if (n != in.pins.size()) { ++refused["slots"]; if (refused["slots"] < 4) printf("  %s: %zu slots, %zu pins\n", av[i], n, in.pins.size()); } }
                }
                p = q;
            }
        }
    }
    for (auto& [w, n] : refused) printf("  %d x %s\n", n, w.c_str());
    printf("chips: %zu library files (largest %zu bytes), %zu chips in %zu vehicles: %s\n", lib, biggest, in_veh, vehs, bad ? "BAD" : "OK");
    return bad != 0;
}
