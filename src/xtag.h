// Reading a tag of a vehicle file. No Windows and no game in here: tools/fuzz/test_strict.cpp runs it.
#pragma once
#include <cstring>
#include <string_view>

inline size_t tag_close(std::string_view x, size_t p) { // index just past the '>' of the tag starting at p (quotes skipped)
    char q = 0;
    for (size_t i = p + 1; i < x.size(); ++i) {
        if (q) { if (x[i] == q) q = 0; }
        else if (x[i] == '"' || x[i] == '\'') q = x[i];
        else if (x[i] == '>') return i + 1;
    }
    return std::string_view::npos;
}
// The start tag a text begins with; all of the text when it has no end.
inline std::string_view first_tag(std::string_view x) {
    const size_t e = tag_close(x, 0);
    return e == std::string_view::npos ? x : x.substr(0, e);
}
// Attribute value from a start tag (as written, entities left alone; only one in double quotes, or with any_quotes in either
// kind). It goes from attribute to attribute: text inside another one's value that looks like name="..." is not one, or a
// file could show the mod another part than the game.
inline bool xattr(std::string_view tag, const char* name, std::string_view& out, bool any_quotes = false) {
    const auto ws = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    const std::string_view want(name);
    size_t p = 0;
    if (p < tag.size() && tag[p] == '<')
        while (p < tag.size() && !ws(tag[p])) ++p;
    while (p < tag.size()) {
        while (p < tag.size() && ws(tag[p])) ++p;
        const size_t a = p;
        while (p < tag.size() && !ws(tag[p]) && tag[p] != '=' && tag[p] != '>' && tag[p] != '"' && tag[p] != '\'') ++p;
        if (p >= tag.size() || tag[p] == '>') return false;
        const std::string_view n = tag.substr(a, p - a);
        while (p < tag.size() && ws(tag[p])) ++p; // (blanks may stand on both sides of the '=')
        const bool eq = p < tag.size() && tag[p] == '=';
        if (eq)
            for (++p; p < tag.size() && ws(tag[p]);) ++p;
        if (p >= tag.size() || (tag[p] != '"' && tag[p] != '\'')) continue; // (a name without a value)
        const char q = tag[p];
        const size_t e = tag.find(q, p + 1);
        if (e == std::string_view::npos) return false;
        if (eq && n == want) {
            if (q != '"' && !any_quotes) return false;
            out = tag.substr(p + 1, e - p - 1);
            return true;
        }
        p = e + 1;
    }
    return false;
}
