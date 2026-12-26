// Workshop mods' parts in vehicle files. The definition of such a part is a file <vehicle name>/<md5>.bin beside the
// vehicle: its length (u32), then the content, whose md5 it is: the XML ending in a zero, how many files are in it (u16),
// and those (name ending in a zero, u32 length, bytes: meshes, scripts). The vehicle names the part by that md5; or, when
// the content starts with a u32 1 and a name ending in a zero, by that name up to its last dot. The game itself checks nothing of it
// Pure C++, tested by tools/fuzz/test_mod_parts.cpp.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include "xtag.h"

namespace modparts {

constexpr size_t kMaxFile = 1u << 20, kMaxAll = 20u << 20, kMaxKinds = 256; // (the biggest known is 442 kB)
using Files = std::map<std::string, std::string>; // md5 -> the whole file

inline std::string md5(std::string_view s) {
    static constexpr uint8_t r[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                                      4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    static constexpr uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1,
        0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453,
        0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942,
        0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
        0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d,
        0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    std::string m(s);
    m += '\x80';
    while (m.size() % 64 != 56) m += '\0';
    for (int i = 0; i < 8; ++i) m += char(uint64_t(s.size()) * 8 >> 8 * i);
    for (size_t at = 0; at < m.size(); at += 64) {
        uint32_t w[16];
        for (int i = 0; i < 16; ++i) {
            w[i] = 0;
            for (int k = 0; k < 4; ++k) w[i] |= uint32_t(uint8_t(m[at + size_t(4 * i + k)])) << 8 * k;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        for (int i = 0; i < 64; ++i) {
            const uint32_t f = i < 16 ? (b & c) | (~b & d) : i < 32 ? (d & b) | (~d & c) : i < 48 ? b ^ c ^ d : c ^ (b | ~d);
            const int g = i < 16 ? i : i < 32 ? (5 * i + 1) % 16 : i < 48 ? (3 * i + 5) % 16 : 7 * i % 16;
            const uint32_t x = a + f + K[i] + w[g];
            a = d, d = c, c = b, b += x << r[i] | x >> (32 - r[i]);
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d;
    }
    std::string o;
    for (const uint32_t v : h)
        for (int k = 0; k < 4; ++k) o += "0123456789abcdef"[v >> (8 * k + 4) & 15], o += "0123456789abcdef"[v >> 8 * k & 15];
    return o;
}

inline bool is_id(std::string_view d) { return d.size() == 32 && d.find_first_not_of("0123456789abcdef") == std::string_view::npos; }
inline uint32_t u32(std::string_view s, size_t i) {
    return uint32_t(uint8_t(s[i])) | uint32_t(uint8_t(s[i + 1])) << 8 | uint32_t(uint8_t(s[i + 2])) << 16 | uint32_t(uint8_t(s[i + 3])) << 24;
}
inline void put_u32(std::string& o, uint32_t v) { for (int k = 0; k < 4; ++k) o += char(v >> 8 * k); }
inline size_t xml_at(std::string_view p) { // where it starts in the content; npos: broken
    if (p.size() < 4 || u32(p, 0) != 1) return 0;
    const size_t z = p.find('\0', 4);
    return z == std::string_view::npos ? z : z + 1;
}
inline std::string_view xml_of(std::string_view f) { // f: good()
    f.remove_prefix(4);
    f.remove_prefix(xml_at(f));
    return f.substr(0, f.find('\0'));
}
// The name of its own the content gives the part; empty: vehicles use the md5.
inline std::string_view own_name(std::string_view content) {
    const size_t x = xml_at(content);
    if (!x || x == std::string_view::npos) return {};
    const std::string_view n = content.substr(4, x - 5);
    return n.substr(0, n.rfind('.'));
}
// The definition's own start tag, found as the game's reader (rapidxml) finds it: comments and <?...?> lines end only at
// their own end marks, and a '>' in a text doesn't end the tag.
inline std::string_view root_of(std::string_view x) {
    for (size_t p = 0; (p = x.find('<', p)) != std::string_view::npos;) {
        const bool note = x.compare(p, 4, "<!--") == 0, line = x.compare(p, 2, "<?") == 0;
        const size_t e = note ? x.find("-->", p + 4) : line ? x.find("?>", p + 2) : tag_close(x, p);
        if (e == std::string_view::npos) return {};
        if (!note && !line) return x.compare(p, 11, "<definition") == 0 && p + 11 < x.size() && strchr(" \t\r\n>", x[p + 11]) ? x.substr(p, e - p) : std::string_view{};
        p = e;
    }
    return {};
}
// A number of its start tag, as the game reads one: 0 when it isn't there.
inline long long number(std::string_view root, const char* name) {
    std::string_view v;
    return xattr(root, name, v, true) ? strtoll(std::string(v).c_str(), nullptr, 10) : 0;
}
// Has a start tag that number() and the game read alike? Refused is only what no real part has: a quote inside an
// attribute's name, a number written as &#55;, and one given as an element (<value>7</value>) instead.
inline bool plain(std::string_view xml) {
    const std::string_view root = root_of(xml);
    if (root.empty()) return false;
    char before = 0, q = 0; // the last character that is no blank; the quote we are in
    for (const char c : root) {
        if (q) { if (c == q) q = 0; }
        else if (c == '"' || c == '\'') { if (before != '=') return false; q = c; }
        if (!strchr(" \t\r\n", c)) before = c;
    }
    for (const char* n : {"value", "flags", "type"}) {
        std::string_view v;
        if (xattr(root, n, v, true) ? v.find('&') != std::string_view::npos : xml.find(std::string("<") + n) != std::string_view::npos) return false;
    }
    return true;
}
// Whole, and the part it says it is?
inline bool good(std::string_view f, std::string_view id) {
    if (!is_id(id) || f.size() < 16 || f.size() > kMaxFile || u32(f, 0) != f.size() - 4) return false;
    const std::string_view p = f.substr(4);
    const size_t x = xml_at(p);
    if (x == std::string_view::npos) return false;
    if (x) { // a name as the game's own parts have, and none that could pass for an md5
        const std::string_view n = own_name(p);
        if (n.empty() || n.size() > 64 || is_id(n)) return false;
        for (const char c : n)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("_-. ()+", c))) return false;
    }
    const size_t z = p.find('\0', x);
    if (z == std::string_view::npos || z + 3 > p.size()) return false;
    if (!plain(p.substr(x, z - x))) return false;
    size_t i = z + 1;
    const int n = uint8_t(p[i]) | uint8_t(p[i + 1]) << 8;
    i += 2;
    for (int k = 0; k < n; ++k) {
        const size_t e = p.find('\0', i);
        if (e == std::string_view::npos || p.size() - e < 5) return false;
        const uint32_t len = u32(p, e + 1);
        i = e + 5;
        if (len > p.size() - i) return false;
        i += len;
    }
    return p.size() - i <= 1 && md5(p) == id; // (some end in one more zero)
}
// The file of the part a vehicle calls d.
inline Files::const_iterator find(const Files& files, std::string_view d) {
    if (d.empty()) return files.end(); // a plain block has no name
    if (is_id(d)) return files.find(std::string(d));
    auto k = files.begin();
    while (k != files.end() && own_name(std::string_view(k->second).substr(4)) != d) ++k;
    return k;
}
inline uint64_t flags(std::string_view f) { return uint64_t(number(root_of(xml_of(f)), "flags")); }
inline std::string title(std::string_view f) { // its name for people
    std::string_view v;
    if (!xattr(root_of(xml_of(f)), "name", v, true)) return {};
    std::string o(v.substr(0, 60));
    for (char& c : o) if (uint8_t(c) < 32 || uint8_t(c) > 126) c = '?';
    return o;
}
// Open without research, whatever it is (as the workbench's lock check).
inline bool always_open(std::string_view f) { return (flags(f) & 0x880) || uint32_t(number(root_of(xml_of(f)), "type")) == 0x25; }
// Its price before the game has read it, as money::cost_from_def has it after (free: the flags of parts it never charges for).
inline int price(std::string_view f, uint64_t free) {
    const int v = int(number(root_of(xml_of(f)), "value"));
    return (flags(f) & free) || v < 0 || v > 100000000 ? 0 : v;
}

// A vehicle file with its part files as one lot, for the way between a player and the host: the XML alone when there are
// none, else the XML, a zero, and for each its name, length and bytes. (No XML holds a zero.)
inline std::string bundle(std::string xml, const Files& files) {
    if (files.empty()) return xml;
    xml += '\0';
    for (const auto& [id, f] : files) xml += id, put_u32(xml, uint32_t(f.size())), xml += f;
    return xml;
}
// False: it isn't one, or a part in it isn't good.
inline bool unbundle(std::string& s, Files& files) {
    files.clear();
    const size_t z = s.find('\0');
    if (z == std::string::npos) return true;
    const std::string_view v(s);
    size_t i = z + 1;
    if (i == s.size() || s.size() - i > kMaxAll + kMaxKinds * 36) return false;
    while (i < s.size()) {
        if (s.size() - i < 36 || files.size() >= kMaxKinds) return false;
        const std::string id(v.substr(i, 32));
        const uint32_t n = u32(v, i + 32);
        i += 36;
        if (n > s.size() - i || !good(v.substr(i, n), id) || !files.emplace(id, v.substr(i, n)).second) return false;
        i += n;
    }
    s.resize(z);
    return true;
}

} // namespace modparts
