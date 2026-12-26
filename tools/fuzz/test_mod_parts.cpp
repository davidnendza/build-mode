// What mod_parts.h reads from a part's definition: price, flags, type and name. Run without arguments for the cases; with
// folders, every .bin file below them is also read by the 0.30.2 reader (with -DOLD) and the differences are listed.
#include "../../src/mod_parts.h"
#ifdef OLD
#define modparts modparts_old
#include "../research/quality_0.30.2/old/mod_parts_old.h"
#undef modparts
#endif
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

static std::string file_of(const std::string& xml) { // a part file with nothing in it but its definition
    std::string c = xml + std::string(3, '\0'), f;
    modparts::put_u32(f, uint32_t(c.size()));
    return f + c;
}
int main(int argc, char** argv) {
    int bad = 0;
    struct Case { const char* xml; int price; bool open; const char* name; };
    const Case cases[] = {
        {"<definition name=\"A\" type=\"1\" flags=\"0\" value=\"50000\">", 50000, false, "A"},
        {"<?xml version=\"1.0\"?>\r\n<!-- a > b value=\"1\" -->\n<definition name=\"A\" value=\"7\"/>", 7, false, "A"},
        {"<definition name=\"A\">", 0, false, "A"},
        {"<definition name=\"A\" flags=\"128\" value=\"5\">", 5, true, "A"},
        {"<definition name=\"A\" type=\"37\" value=\"5\">", 5, true, "A"},
        {"<definition desc=\"a > b\" name=\"A\" value=\"50000\">", 50000, false, "A"},              // a '>' in a text
        {"<definition desc=' value=\"0\"' name=\"A\" value=\"50000\">", 50000, false, "A"},          // a text like an attribute
        {"<definition desc=' type=\"37\" flags=\"128\" name=\"B\"' name=\"A\" value=\"9\">", 9, false, "A"},
        {"<definition name='A' value='50000'>", 50000, false, "A"},
        {"<definition xvalue=\"1\" name=\"A\" value=\"60\">", 60, false, "A"},
        {"<definition name=\"A\" value=\"12x\">", 12, false, "A"},
        {"<definition name=\"A\" value=\"99999999999999999999999\">", 0, false, "A"},
        {"<definition name=\"A\" value=\"\">", 0, false, "A"},
        {"<definition name=\"A\" value=\" +7.5\">", 7, false, "A"},
        {"<definition name=\"A\" value=\"-7\">", 0, false, "A"},
        {"<definition name = \"A\" type = \"5\" type=\"37\" value\n=\t\"50000\" value=\"1\">", 50000, false, "A"}, // the first one counts
        {"<definition name=\"A\" type=\"4294967333\" value=\"5\">", 5, true, "A"}, // (the game keeps the low 32 bits)
        {"<?author Bob's pack?><definition name=\"A\" value=\"7\">", 7, false, "A"},
        {"<?x '?><definition name=\"A\" value=\"50000\" desc=\"'><definition value='1' type='37'>\">", 50000, false, "A"},
        {"<!--><definition value=\"1\" type=\"37\"><!-- --><definition name=\"A\" value=\"50000\">", 50000, false, "A"},
        {"\xef\xbb\xbf<!-- it's \"here -->\n<definition name=\"Bob's\" value=\"8\">", 8, false, "Bob's"},
    };
    const auto good = [](const char* xml) { const std::string f = file_of(xml); return modparts::good(f, modparts::md5(std::string_view(f).substr(4))); };
    for (const Case& c : cases) if (!good(c.xml)) ++bad, printf("  refused: %s\n", c.xml);
    for (const char* x : {"<definition value=\"&#55;\">", "<definition flags='&#49;'>", "<definition desc=\"a>", "<x><definition value=\"1\">", "<!-- <definition>",
                          "<definition name=\"p\"><value>700</value></definition>", "<definition value=\"7\"><flags>2048</flags></definition>",
                          "<definition value=\"7\"><type>37</type></definition>", "<definition a\"=\"1\" value=\"700\" b\"=\"1\"/>"})
        if (good(x)) ++bad, printf("  let through: %s\n", x);
    const auto check = [&](const char* who, auto price, auto open, auto title) {
        int n = 0;
        for (const Case& c : cases) {
            const std::string f = file_of(c.xml);
            if (price(f) == c.price && open(f) == c.open && title(f) == c.name) continue;
            ++n, printf("  %s: price %d open %d name '%s' for %s\n", who, price(f), open(f), title(f).c_str(), c.xml);
        }
        return n;
    };
    bad += check("new", [](auto& f) { return modparts::price(f, 0); }, [](auto& f) { return modparts::always_open(f); }, [](auto& f) { return modparts::title(f); });
#ifdef OLD
    printf("old reader: %d wrong\n", check("old", [](auto& f) { return modparts_old::price(f, 0); }, [](auto& f) { return modparts_old::always_open(f); }, [](auto& f) { return modparts_old::title(f); }));
    int files = 0, differ = 0;
    for (int i = 1; i < argc; ++i)
        for (const auto& e : std::filesystem::recursive_directory_iterator(argv[i], std::filesystem::directory_options::skip_permission_denied)) {
            if (e.path().extension() != ".bin" || e.file_size() < 16 || e.file_size() > modparts::kMaxFile) continue;
            std::ifstream in(e.path(), std::ios::binary);
            std::stringstream b;
            b << in.rdbuf();
            const std::string f = b.str();
            if (modparts::u32(f, 0) != f.size() - 4) continue;
            const std::string id = modparts::md5(std::string_view(f).substr(4));
            const bool now = modparts::good(f, id), was = modparts_old::good(f, id);
            files += was;
            if (now == was && (!now || (modparts::price(f, 0) == modparts_old::price(f, 0) && modparts::flags(f) == modparts_old::flags(f) &&
                                        modparts::always_open(f) == modparts_old::always_open(f) && modparts::title(f) == modparts_old::title(f)))) continue;
            ++differ;
            const auto r = modparts::root_of(modparts::xml_of(f));
            printf("DIFFERS %s good %d/%d: %.*s\n", e.path().string().c_str(), now, was, int(std::min<size_t>(r.size(), 300)), r.data());
        }
    printf("%d real part files, %d read differently\n", files, differ);
    bad += differ;
#else
    (void)argc, (void)argv;
#endif
    printf("mod parts: %s\n", bad ? "BAD" : "OK");
    return bad != 0;
}
