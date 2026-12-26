// One setting of one part inside its raw <c>..</c> text: read it, change it, put it back (undo).
// Pure C++ (no game or Windows code), tested by tools/fuzz/test_props.cpp.
// A setting is an attribute of <o>, or an element directly inside it (<min text="0.1" value="0.1"/>). What a slot holds is
// kept as the file has it: the attribute's text (still escaped), or the whole element. No value = it isn't there.
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include "paint_xml.h"

namespace props {
using Raw = std::optional<std::string>;
constexpr size_t kMaxRaw = 2048;

// The game puts a text with a " in single quotes and leaves both kinds of quotes as they are (put_attr does the same).
inline std::string escape(std::string_view s) {
    std::string o;
    for (const char c : s) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        default: o += c;
        }
    }
    return o;
}
// The five named ones and numbers below 128; anything else stays as written.
inline std::string unescape(std::string_view s) {
    static constexpr struct { std::string_view n; char c; } kNames[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}};
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        const size_t e = s[i] == '&' ? s.find(';', i) : std::string_view::npos;
        if (e == std::string_view::npos || e - i > 8) { o += s[i]; continue; }
        const std::string_view n = s.substr(i + 1, e - i - 1);
        int c = 0;
        for (const auto& k : kNames)
            if (n == k.n) c = k.c;
        if (n.size() > 1 && n[0] == '#') {
            const bool hex = n[1] == 'x';
            for (size_t k = hex ? 2 : 1; k < n.size() && c >= 0; ++k) {
                const char h = n[k];
                const int d = h >= '0' && h <= '9' ? h - '0' : hex && h >= 'a' && h <= 'f' ? h - 'a' + 10 : hex && h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
                c = d < 0 || c > 127 ? -1 : c * (hex ? 16 : 10) + d;
            }
            if (c > 127) c = -1;
        }
        if (c <= 0) { o += s[i]; continue; }
        o += char(c), i = e;
    }
    return o;
}

namespace detail {
using paint::detail::Attr;
using paint::detail::Tag;
using paint::detail::find_attr;
using paint::detail::find_o;
using paint::detail::split_tag;
using paint::detail::val_of;
using paint::detail::ws;
inline bool name_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == ':'; }
inline bool closed(std::string_view x, const Tag& t) { return x[t.end - 2] == '/'; } // "<o .../>"
// The next element at p, with everything in it: name, [p, end). False: no element there (a closing tag, the end, or
// something this can't read).
inline bool element(std::string_view x, size_t& p, std::string_view& name, size_t& end) {
    for (;;) {
        while (p < x.size() && x[p] != '<') ++p;
        if (x.compare(p, 4, "<!--") != 0) break;
        p = x.find("-->", p + 4);
        if (p == std::string_view::npos) return false;
        p += 3;
    }
    size_t at = p;
    int depth = 0;
    bool first = true;
    while (at < x.size()) {
        if (x.compare(at, 4, "<!--") == 0) {
            at = x.find("-->", at + 4);
            if (at == std::string_view::npos) return false;
            at += 3;
        } else if (x.compare(at, 2, "</") == 0) {
            if (first) return false;
            at = x.find('>', at);
            if (at == std::string_view::npos) return false;
            ++at, --depth;
        } else {
            size_t e = at + 1;
            while (e < x.size() && name_char(x[e])) ++e;
            Tag t;
            if (e == at + 1 || !split_tag(x, at, x.substr(at + 1, e - at - 1), t)) return false;
            if (first) name = x.substr(at + 1, e - at - 1);
            first = false;
            depth += !closed(x, t);
            at = t.end;
        }
        if (depth == 0) { end = at; return true; }
        while (at < x.size() && x[at] != '<') ++at;
    }
    return false;
}
// Where the element is: 1 found, 0 not there (from = where <o>'s children end), -1 unreadable.
inline int find_child(std::string_view x, const Tag& o, std::string_view want, size_t& from, size_t& to) {
    from = to = o.end;
    if (closed(x, o)) return 0;
    size_t p = o.end, end = 0;
    std::string_view n;
    while (element(x, p, n, end)) {
        if (n == want) { from = p, to = end; return 1; }
        p = from = to = end;
    }
    return x.compare(p, 4, "</o>") == 0 ? (from = to = p, 0) : -1;
}
// The attribute of the element that starts el, set or taken away; every other byte stays. False: it can't be done.
inline bool put_attr(std::string& el, std::string_view attr, const Raw& val) {
    if (el.empty() || el[0] != '<' || (val && val->find('<') != std::string::npos)) return false;
    size_t e = 1;
    while (e < el.size() && name_char(el[e])) ++e;
    Tag t;
    const std::string name = el.substr(1, e - 1);
    if (!split_tag(el, 0, name, t)) return false;
    const Attr* const a = find_attr(el, t, attr);
    if (!val) {
        if (a) el = el.substr(0, a->blank) + el.substr(a->end);
        return true;
    }
    const bool dq = val->find('"') != std::string::npos, sq = val->find('\'') != std::string::npos;
    if (dq && sq) return false;
    const char q = dq ? '\'' : '"';
    const std::string v = q + *val + q;
    if (a) { el = el.substr(0, a->val - 1) + v + el.substr(a->val_end + 1); return true; }
    const size_t at = t.at.empty() ? e : t.at.back().end;
    el = el.substr(0, at) + " " + std::string(attr) + "=" + v + el.substr(at);
    return true;
}
// Where an element inside el is: 1 found, 0 not there (from = where it would go), -1 unreadable. closed_: el is "<x/>".
inline int find_inner(std::string_view el, std::string_view want, size_t& from, size_t& to, bool& closed_) {
    size_t e = 1;
    while (e < el.size() && name_char(el[e])) ++e;
    Tag t;
    if (el.empty() || el[0] != '<' || !split_tag(el, 0, el.substr(1, e - 1), t)) return -1;
    from = to = t.end, closed_ = closed(el, t);
    if (closed_) return 0;
    size_t p = t.end, end = 0;
    std::string_view n;
    while (element(el, p, n, end)) {
        if (n == want) { from = p, to = end; return 1; }
        p = from = to = end;
    }
    return el.compare(p, 2, "</") == 0 ? (from = to = p, 0) : -1;
}
} // namespace detail

// False: a text this can't read (nothing may be changed then).
inline bool get(std::string_view c_xml, bool child, std::string_view name, Raw& out) {
    using namespace detail;
    out.reset();
    Tag o;
    if (!find_o(c_xml, o)) return false;
    if (!child) {
        if (const Attr* a = find_attr(c_xml, o, name)) out = std::string(val_of(c_xml, *a));
        return true;
    }
    size_t from, to;
    const int r = find_child(c_xml, o, name, from, to);
    if (r > 0) out = std::string(c_xml.substr(from, to - from));
    return r >= 0;
}
// Every other byte stays, but for "<o/>" that gets its first child. False (c_xml untouched): it can't be done.
inline bool set(std::string& c_xml, bool child, std::string_view name, const Raw& to) {
    using namespace detail;
    Tag o;
    if (!find_o(c_xml, o) || (to && to->size() > kMaxRaw)) return false;
    std::string next;
    if (!child) {
        std::string tag = c_xml.substr(o.start, o.end - o.start);
        if (!put_attr(tag, name, to)) return false;
        next = c_xml.substr(0, o.start) + tag + c_xml.substr(o.end);
    } else {
        if (to) { // exactly one element of that name
            size_t p = 0, end = 0;
            std::string_view n;
            if (to->empty() || (*to)[0] != '<' || !element(*to, p, n, end) || p != 0 || end != to->size() || n != name) return false;
        }
        size_t from, till;
        const int r = find_child(c_xml, o, name, from, till);
        if (r < 0) return false;
        if (!r && !to) return true;
        if (closed(c_xml, o)) next = c_xml.substr(0, o.end - 2) + ">" + *to + "</o>" + c_xml.substr(o.end);
        else next = c_xml.substr(0, from) + (to ? *to : std::string()) + c_xml.substr(till);
    }
    Raw back;
    if (!get(next, child, name, back) || back != to) return false;
    c_xml = std::move(next);
    return true;
}
// An attribute of an element kept as a whole ("<min text="0.1"/>").
inline Raw attr_of(const Raw& element, std::string_view name) {
    using namespace detail;
    if (!element || element->size() < 2) return {};
    size_t e = 1;
    while (e < element->size() && name_char((*element)[e])) ++e;
    Tag t;
    if (!split_tag(*element, 0, std::string_view(*element).substr(1, e - 1), t)) return {};
    if (const Attr* a = find_attr(*element, t, name)) return std::string(val_of(*element, *a));
    return {};
}
// An element inside one kept as a whole, itself whole.
inline Raw inner_of(const Raw& element, std::string_view name) {
    size_t from, to;
    bool c;
    if (!element || detail::find_inner(*element, name, from, to, c) != 1) return {};
    return element->substr(from, to - from);
}
inline bool put_inner(std::string& el, std::string_view name, const std::string& to) {
    size_t from, till;
    bool c = false;
    const int r = detail::find_inner(el, name, from, till, c);
    if (r < 0) return false;
    if (!r && c) {
        size_t e = 1;
        while (e < el.size() && detail::name_char(el[e])) ++e;
        el = el.substr(0, from - 2) + ">" + to + "</" + el.substr(1, e - 1) + ">";
    } else el = el.substr(0, from) + to + el.substr(till);
    return true;
}
} // namespace props
