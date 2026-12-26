// Vehicle files made small for the network (a 3.7 MB file is mostly the same few lines over and over). Pure C++, so
// tools/fuzz/test_pack.cpp can run it alone. Own code instead of Windows' compressor: that one may be missing under Wine.
// The stream: (count, that many plain bytes, length - kMin, how far back) again and again; numbers are 7 bits a byte.
// It ends after the plain bytes of the last group. The unpacked size travels beside it.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace pack {

constexpr size_t kMin = 5;
constexpr int kTries = 24;

inline void num(std::string& o, uint32_t v) {
    while (v >= 0x80) o += char(v | 0x80), v >>= 7;
    o += char(v);
}
inline bool num(std::string_view s, size_t& i, uint32_t& v) {
    v = 0;
    for (int sh = 0; sh < 35; sh += 7) {
        if (i >= s.size()) return false;
        const uint8_t b = uint8_t(s[i++]);
        if (sh == 28 && b > 15) return false;
        v |= uint32_t(b & 0x7f) << sh;
        if (!(b & 0x80)) return true;
    }
    return false;
}

// s: under 2 GB.
inline std::string squeeze(std::string_view s) {
    std::string o;
    o.reserve(s.size() / 8 + 16);
    constexpr int kBits = 17;
    std::vector<int32_t> head(size_t(1) << kBits, -1), prev(s.size(), -1);
    const auto hash = [&](size_t i) {
        uint64_t v = 0;
        memcpy(&v, s.data() + i, kMin);
        return size_t((v * 0x9E3779B185EBCA87ull) >> (64 - kBits));
    };
    const size_t n = s.size();
    size_t i = 0, from = 0, missed = 0; // missed: tries in a row without a match (mod files hold data that can't shrink: hurry past it)
    const auto seen = [&](size_t k) {
        if (k + kMin <= n) { const size_t h = hash(k); prev[k] = head[h], head[h] = int32_t(k); }
    };
    const auto best_at = [&](size_t k, size_t& back) {
        size_t best = 0;
        if (k + kMin > n) return best;
        int left = kTries;
        for (int32_t c = head[hash(k)]; c >= 0 && left-- > 0; c = prev[size_t(c)]) {
            if (best && (k + best >= n || s[size_t(c) + best] != s[k + best])) continue;
            size_t m = 0;
            while (k + m < n && s[size_t(c) + m] == s[k + m]) ++m;
            if (m > best) best = m, back = k - size_t(c);
            if (best > 512) break;
        }
        return best >= kMin ? best : 0;
    };
    while (i < n) {
        size_t back = 0, len = best_at(i, back);
        if (!len) {
            seen(i);
            i = std::min(n, i + 1 + std::min<size_t>(++missed / 64, 32));
            continue;
        }
        missed = 0;
        if (len < 64) { // one byte later might match longer
            seen(i);
            size_t b2 = 0;
            const size_t l2 = best_at(i + 1, b2);
            if (l2 > len + 1) ++i, len = l2, back = b2, seen(i);
        } else {
            seen(i);
        }
        num(o, uint32_t(i - from)), o.append(s.data() + from, i - from);
        num(o, uint32_t(len - kMin)), num(o, uint32_t(back));
        for (size_t k = 1; k < len; ++k) seen(i + k);
        i += len, from = i;
    }
    num(o, uint32_t(n - from)), o.append(s.data() + from, n - from);
    return o;
}

// False: not a stream that unpacks to exactly `size` bytes. Never writes more than that.
inline bool unsqueeze(std::string_view p, size_t size, std::string& o) {
    o.clear();
    o.reserve(size);
    size_t i = 0;
    for (;;) {
        uint32_t lit = 0, len = 0, back = 0;
        if (!num(p, i, lit) || lit > p.size() - i || lit > size - o.size()) return false;
        o.append(p.data() + i, lit), i += lit;
        if (i == p.size()) return o.size() == size;
        if (!num(p, i, len) || !num(p, i, back)) return false;
        const uint64_t m = uint64_t(len) + kMin;
        if (!back || back > o.size() || m > size - o.size()) return false;
        const size_t at = o.size() - back;
        if (back >= m) o.append(o, at, size_t(m));
        else for (size_t k = 0; k < m; ++k) o += o[at + k];
    }
}

inline uint32_t sum(std::string_view s) { // FNV-1a
    uint32_t h = 2166136261u;
    for (const char c : s) h = (h ^ uint8_t(c)) * 16777619u;
    return h;
}

} // namespace pack
