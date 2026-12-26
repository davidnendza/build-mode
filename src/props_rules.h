// What settings a part has (props_table.h, baked from the game's own Properties panel) and what may be typed into them.
// Pure C++, tested by tools/fuzz/test_props.cpp.
#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <span>
#include <vector>
#include "props_table.h"
#include "props_xml.h"

namespace props {
inline std::span<const uint16_t> of_part(int part) {
    if (part < 0 || part >= parts::kPartCount) return {};
    return {kUse + kFirst[part], size_t(kFirst[part + 1] - kFirst[part])};
}
// What a new part is written with in place of PartDef::attrs and children, or null.
inline const New* fresh(int part, bool half) {
    static const auto at = [] {
        std::vector<int16_t> v(size_t(parts::kPartCount) * 2, int16_t(-1));
        for (size_t i = 0; i < std::size(kNew); ++i) v[size_t(kNew[i].part) * 2 + kNew[i].half] = int16_t(i);
        return v;
    }();
    const int16_t i = at[size_t(part) * 2 + half];
    return i < 0 ? nullptr : kNew + i;
}
// An ordinary decimal: no hex, no "inf", no spaces.
inline bool number(std::string_view s, double& v) {
    if (s.empty() || s.size() > 24) return false;
    size_t i = s[0] == '-' || s[0] == '+', digits = 0;
    bool dot = false;
    for (; i < s.size(); ++i) {
        if (s[i] >= '0' && s[i] <= '9') ++digits;
        else if (s[i] == '.' && !dot) dot = true;
        else break;
    }
    if (!digits) return false;
    if (i < s.size()) { // an exponent, as some files have
        if (s[i] != 'e' && s[i] != 'E') return false;
        size_t k = i + 1;
        k += k < s.size() && (s[k] == '-' || s[k] == '+');
        if (k >= s.size() || s.size() - k > 3) return false;
        for (; k < s.size(); ++k)
            if (s[k] < '0' || s[k] > '9') return false;
    }
    v = std::strtod(std::string(s).c_str(), nullptr);
    return std::isfinite(v) && std::fabs(v) < 3.4e38;
}
inline std::string float_text(double v) { // as the game writes a float
    char b[40];
    snprintf(b, sizeof b, "%.8g", double(float(v)));
    return b;
}
inline std::string plain(double v) { // as short as it reads back: 0.3, 1.25
    char b[40];
    snprintf(b, sizeof b, "%.6g", v);
    return b[0] == '-' && b[1] == '0' && !b[2] ? "0" : b;
}
// An on/off switch that is one or more bits of a number (the ore and fluid filters).
inline uint64_t mask_of(const std::string& t) { return t[0] == '-' ? uint64_t(std::strtoll(t.c_str(), nullptr, 10)) : std::strtoull(t.c_str(), nullptr, 10); }
// What a setting holds, as text (a missing one: what the game takes then).
inline std::string shown(const Def& d, const Raw& v) {
    if (d.bits) return (mask_of(v && !v->empty() ? *v : d.def) & d.bits) == d.bits ? "true" : "false";
    const Raw el = d.child && d.inner ? inner_of(v, d.inner) : v;
    if (d.child && std::strchr(d.attr, ',')) { // "x,y,z": together; one that is missing is 0
        if (!el) return d.def;
        std::string all;
        for (const char* p = d.attr; *p; p += p[1] ? 2 : 1) {
            const Raw a = attr_of(el, std::string_view(p, 1));
            all += (all.empty() ? "" : ",") + (a ? *a : std::string("0"));
        }
        return all;
    }
    Raw a = d.child ? attr_of(el, d.attr) : v;
    if (!a && d.both) a = attr_of(el, "value");
    return a ? unescape(*a) : d.def;
}
inline int choice_of(const Def& d, std::string_view value) { // -1: none of them
    for (int i = 0; i < d.n; ++i)
        if (value == kChoices[d.first + i].value) return i;
    return -1;
}
// `typed` (as shown() gives it) as what the file gets; now: what it has. False: why it can't be.
inline bool make(const Def& d, std::string typed, const Raw& now, Raw& out, std::string& why) {
    const std::string label = d.label;
    double v = 0;
    switch (d.kind) {
    case Kind::flag: case Kind::choice:
        if (choice_of(d, typed) < 0) { why = label + ": that isn't one of the choices"; return false; }
        break;
    case Kind::number: case Kind::whole: {
        while (!typed.empty() && typed.back() == ' ') typed.pop_back();
        while (!typed.empty() && typed.front() == ' ') typed.erase(0, 1);
        if (!number(typed, v)) { why = label + ": that isn't a number"; return false; }
        if (d.kind == Kind::whole && v != std::floor(v)) { why = label + ": a whole number"; return false; }
        const double slack = 1e-6 * std::fmax(1.0, std::fabs(d.hi));
        if (d.lo < d.hi && (v < d.lo - slack || v > d.hi + slack)) {
            const double k = d.percent ? 100 : 1;
            why = label + ": from " + plain(d.lo * k) + " to " + plain(d.hi * k) + (d.percent ? " %" : "");
            return false;
        }
        if (d.kind == Kind::whole) { // (the game stops reading at a point or an e)
            if (std::fabs(v) > 2147483647.0) { why = label + ": that's too much"; return false; }
            typed = std::to_string((long long)(v));
        }
        break;
    }
    case Kind::text:
        if (typed.size() > d.max) { why = label + ": at most " + std::to_string(d.max) + " characters"; return false; }
        for (const char c : typed)
            if (c < 0x20 || c > 0x7e || std::strchr("<>;{}`", c) || (d.allow && !std::strchr(d.allow, c))) { why = label + ": the workbench doesn't take a " + (c < 0x20 || c > 0x7e ? std::string("sign like that") : std::string(1, c)); return false; }
        if (typed.find('"') != std::string::npos && typed.find('\'') != std::string::npos) { why = label + ": either \" or ', not both"; return false; }
        break;
    }
    if (d.bits) {
        const uint64_t was = mask_of(now && !now->empty() ? *now : d.def), m = typed == "true" ? was | d.bits : was & ~d.bits;
        char b[32];
        d.wide ? snprintf(b, sizeof b, "%lld", (long long)(m)) : snprintf(b, sizeof b, "%u", unsigned(m));
        out = b;
        return true;
    }
    if (!d.child) { out = escape(typed); return true; }
    const std::string none = label + ": Build Mode can't read it";
    std::string outer = now ? *now : "<" + std::string(d.name) + "/>", el = outer;
    if (d.inner) el = inner_of(outer, d.inner).value_or("<" + std::string(d.inner) + "/>");
    if (std::strchr(d.attr, ',')) {
        size_t at = 0;
        for (const char* p = d.attr; *p; p += p[1] ? 2 : 1) {
            const size_t e = std::min(typed.find(',', at), typed.size());
            if (!detail::put_attr(el, std::string_view(p, 1), typed.substr(at, e - at))) { why = none; return false; }
            at = std::min(e + 1, typed.size());
        }
    } else if (!detail::put_attr(el, d.attr, escape(typed)) || (d.both && !detail::put_attr(el, "value", float(v) == 0 ? Raw{} : Raw(float_text(v))))) {
        why = none;
        return false;
    }
    if (d.inner && !put_inner(outer, d.inner, el)) { why = none; return false; }
    if (d.inner) el = std::move(outer);
    out = std::move(el);
    return true;
}
} // namespace props
