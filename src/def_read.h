// The game's own part definitions, read out of its memory: the same record on client 0x6b21ad68 and server 0x6b21adec
// Pure C++: the memory comes through M::copy(address, to, bytes) -> bool,
// so that a dump or a made-up record can stand in for the game.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>
#include "nodes_table.h"
#include "parts_table.h"

namespace defs {
constexpr size_t kRecord = 0x2d10; // the whole record
constexpr size_t kUsed = 0x380;    // as far as the fields below go
constexpr size_t kSurfaces = 0x48, kNodes = 0x78, kVoxels = 0xa8, kName = 0x288, kTitle = 0x298, kCat = 0x2a8, kType = 0x2ac, kMass = 0x2b0,
                 kValue = 0x2b4, kFlags = 0x2b8, kBrief = 0x2c0, kDesc = 0x2d0, kTags = 0x2e8, kMod = 0x318, kUnlocked = 0x270, kHidden = 0x338, kChildAt = 0x358, kChild = 0x368;
constexpr uint32_t kMaxVoxels = 32768, kMaxSurfaces = 32768, kMaxNodes = 256; // more than any part needs
constexpr uint64_t kNotListed = 0x20000000 | 0x80 | 0x800;                  // retired, second halves, and the like

struct Voxel { int x, y, z; uint32_t flags; };
struct Surface { int x, y, z, face, rot, shape; };
struct Node { int x, y, z, mode, type; std::string label; };
struct Def {
    std::string id, title, tags, mod, child, brief, desc; // mod: "[name]" of the mod it is from, "" the game's own
    int cat = 0, type = 0, value = 0, child_at[3] = {};
    float mass = 0;
    uint64_t flags = 0;
    bool unlocked = false, hidden = false; // hidden: it only came with a vehicle
    std::vector<Voxel> vox;
    std::vector<Surface> surf;
    std::vector<Node> nodes;
};

template <class T> T field(const uint8_t* p, size_t at) { T v; memcpy(&v, p + at, sizeof v); return v; }
template <class M> bool text(M& m, const uint8_t* rec, size_t at, uint32_t most, std::string& o) { // char*, u32 length
    const uint64_t p = field<uint64_t>(rec, at);
    const uint32_t n = field<uint32_t>(rec, at + 8);
    o.clear();
    if (!p || !n) return true;
    if (n > most) return false;
    o.resize(n);
    return m.copy(p, o.data(), n) && memchr(o.data(), 0, n) == nullptr;
}
// A ring's items one after the other. ring: data, u32 capacity, u32 first, u32 count.
template <class M> bool items(M& m, const uint8_t* rec, size_t at, size_t size, uint32_t most, std::vector<uint8_t>& o, uint32_t& n) {
    const uint64_t data = field<uint64_t>(rec, at);
    const uint32_t cap = field<uint32_t>(rec, at + 8), head = field<uint32_t>(rec, at + 12);
    n = field<uint32_t>(rec, at + 16);
    o.clear();
    if (!n) return true;
    if (!data || n > cap || head >= cap || n > most) return false;
    o.resize(size_t(n) * size);
    const uint32_t a = std::min(n, cap - head);
    return m.copy(data + uint64_t(head) * size, o.data(), a * size) && (a == n || m.copy(data, o.data() + a * size, (n - a) * size));
}
// why: what was wrong with it (false).
template <class M> bool read(M& m, uint64_t at, Def& d, const char*& why) {
    uint8_t r[kUsed];
    const auto no = [&](const char* w) { why = w; return false; };
    if (!at || !m.copy(at, r, sizeof r)) return no("record");
    if (!text(m, r, kName, 80, d.id) || d.id.empty()) return no("id");
    if (!text(m, r, kTitle, 400, d.title)) return no("name");
    if (!text(m, r, kTags, 2000, d.tags)) return no("tags");
    if (!text(m, r, kMod, 400, d.mod)) return no("mod name");
    if (!text(m, r, kChild, 80, d.child)) return no("child");
    if (!text(m, r, kBrief, 8000, d.brief) || !text(m, r, kDesc, 8000, d.desc)) return no("description");
    d.cat = field<int>(r, kCat), d.type = field<int>(r, kType), d.mass = field<float>(r, kMass), d.value = field<int>(r, kValue);
    d.flags = field<uint64_t>(r, kFlags), d.unlocked = r[kUnlocked] != 0, d.hidden = r[kHidden] != 0;
    for (int k = 0; k < 3; ++k) d.child_at[k] = field<int>(r, kChildAt + 4 * size_t(k));
    std::vector<uint8_t> b;
    uint32_t n = 0;
    if (!items(m, r, kVoxels, 0x3c, kMaxVoxels, b, n)) return no("cells");
    d.vox.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t* p = b.data() + i * size_t(0x3c);
        d.vox[i] = {field<int>(p, 0), field<int>(p, 4), field<int>(p, 8), field<uint32_t>(p, 12)};
    }
    if (!items(m, r, kSurfaces, 8, kMaxSurfaces, b, n)) return no("surfaces");
    d.surf.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t p[0x40];
        if (!m.copy(field<uint64_t>(b.data(), i * size_t(8)), p, sizeof p)) return no("a surface");
        d.surf[i] = {field<int>(p, 0), field<int>(p, 4), field<int>(p, 8), field<int>(p, 0xc), field<int>(p, 0x10), field<int>(p, 0x38)};
    }
    if (!items(m, r, kNodes, 0x40, kMaxNodes, b, n)) return no("nodes");
    d.nodes.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t* p = b.data() + i * size_t(0x40);
        Node& o = d.nodes[i];
        o.x = field<int>(p, 0x20), o.y = field<int>(p, 0x24), o.z = field<int>(p, 0x28), o.mode = field<int>(p, 0x30), o.type = field<int>(p, 0x34);
        if (!text(m, p, 0, 400, o.label)) return no("a node's label");
    }
    return true;
}

// What differs between a part as read and as tools/bake_parts.py and bake_nodes.py made it from the game's files, "" nothing.
// The first difference only. child: its second half as read (nullptr: not found).
inline std::string differs(const parts::PartDef& p, const Def& d, const Def* child, const nodes::NodeDef* nodes_at, size_t nnodes) {
    const auto num = [](const char* what, long long got, long long want) { return std::string(what) + " " + std::to_string(got) + ", table " + std::to_string(want); };
    if (d.id != p.stem) return "id " + d.id;
    if (d.title != p.name) return "name \"" + d.title + "\"";
    if (d.cat != p.cat) return num("drawer", d.cat, p.cat);
    if (d.mass != p.mass && !(p.mass == 0 && d.mass == 1)) return "mass " + std::to_string(d.mass) + ", table " + std::to_string(p.mass); // (absent in the file: 1)
    if (d.flags & kNotListed) return "flags say not listed";
    if (d.child != (p.child ? p.child : "")) return "second half \"" + d.child + "\"";
    if (p.child && !child) return "its second half isn't there";
    if (d.surf.size() != p.sc) return num("surfaces", (long long)d.surf.size(), p.sc);
    std::vector<Voxel> vox = d.vox;
    std::vector<Surface> surf = d.surf;
    if (vox.empty()) vox.push_back({0, 0, 0, 1});
    if (vox.size() != p.nvox_parent) return num("cells", (long long)vox.size(), p.nvox_parent);
    const auto aims = [](const std::vector<Voxel>& v) { // no flagged cell at all: every one is solid
        const bool any = std::any_of(v.begin(), v.end(), [](const Voxel& c) { return c.flags != 0; });
        std::vector<uint8_t> a;
        for (const Voxel& c : v) a.push_back(c.flags || !any);
        return a;
    };
    std::vector<uint8_t> aim = aims(vox);
    if (p.child) {
        for (int k = 0; k < 3; ++k)
            if (d.child_at[k] != p.child_at[k]) return num("second half's place", d.child_at[k], p.child_at[k]);
        if (child->surf.size() != p.child_sc) return num("second half's surfaces", (long long)child->surf.size(), p.child_sc);
        std::vector<Voxel> cv = child->vox;
        if (cv.empty()) cv.push_back({0, 0, 0, 1});
        const std::vector<uint8_t> ca = aims(cv);
        aim.insert(aim.end(), ca.begin(), ca.end());
        const int* o = d.child_at;
        for (Voxel c : cv) c.x += o[0], c.y += o[1], c.z += o[2], vox.push_back(c);
        for (Surface s : child->surf) s.x += o[0], s.y += o[1], s.z += o[2], surf.push_back(s);
    }
    if (vox.size() != p.nvox) return num("all cells", (long long)vox.size(), p.nvox);
    std::map<std::array<int, 3>, size_t> at;
    for (size_t i = 0; i < vox.size(); ++i) {
        if (vox[i].x != p.vox[i][0] || vox[i].y != p.vox[i][1] || vox[i].z != p.vox[i][2]) return "cell " + std::to_string(i) + " is elsewhere";
        at.emplace(std::array<int, 3>{vox[i].x, vox[i].y, vox[i].z}, i);
    }
    size_t n = 0;
    for (const Surface& s : surf) { // (one off the part's cells isn't in the table)
        const auto it = at.find({s.x, s.y, s.z});
        if (it == at.end()) continue;
        aim[it->second] = 1;
        if (n >= p.nsurf) return "more surfaces on its cells than the table";
        const parts::Surface& t = p.surf[n];
        if (t.voxel != it->second || t.face != s.face || t.shape != s.shape || t.rot != s.rot)
            return "surface " + std::to_string(n) + ": face " + std::to_string(s.face) + " shape " + std::to_string(s.shape) + " rot " + std::to_string(s.rot);
        ++n;
    }
    if (n != p.nsurf) return num("surfaces on its cells", (long long)n, p.nsurf);
    for (size_t i = 0; i < vox.size(); ++i)
        if (aim[i] != p.aim[i]) return "cell " + std::to_string(i) + (aim[i] ? " is solid" : " isn't solid");
    // Nodes a wire can go to: one of a kind in a cell. A label with a key's name in it is another in the table.
    std::vector<std::tuple<int, int, int, int, int>> seen;
    n = 0;
    for (const Node& o : d.nodes) {
        if (o.type != 0 && o.type != 1 && !(o.type >= 4 && o.type <= 8)) continue;
        const auto key = std::make_tuple(o.x, o.y, o.z, o.type, o.mode);
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        seen.push_back(key);
        if (n >= nnodes) return "more nodes than the table";
        const nodes::NodeDef& t = nodes_at[n];
        if (t.x != o.x || t.y != o.y || t.z != o.z || t.type != o.type || (t.out != 0) != (o.mode == 0)) return "node " + std::to_string(n) + " \"" + o.label + "\"";
        bool plain = o.label.size() <= 40 && o.label.find("[$[") == std::string::npos && o.label.find("  ") == std::string::npos;
        for (const char c : o.label) plain = plain && c >= 0x20 && c < 0x7f;
        if (plain && !o.label.empty() && o.label.front() != ' ' && o.label.back() != ' ' && o.label != t.label) return "node label \"" + o.label + "\"";
        ++n;
    }
    if (n != nnodes) return num("nodes", (long long)n, (long long)nnodes);
    return {};
}

// A dump: "BMDEFS01", u32 records, u32 bytes in each record, the records' addresses (u64); then pieces of memory: u64 address, u32 size, the bytes.
// Dump reads it back; Taping writes down what a read of the real memory touched.
struct Dump {
    std::vector<uint64_t> at;
    std::map<uint64_t, std::string> mem;
    bool copy(uint64_t a, void* to, size_t n) const {
        auto it = mem.upper_bound(a);
        if (it == mem.begin()) return false;
        --it;
        const uint64_t off = a - it->first;
        if (off > it->second.size() || n > it->second.size() - off) return false;
        memcpy(to, it->second.data() + off, n);
        return true;
    }
    void keep(uint64_t a, const void* p, size_t n) { // the longest from an address stays
        std::string& s = mem[a];
        if (s.size() < n) s.assign(static_cast<const char*>(p), n);
    }
    std::string file() const {
        std::string o = "BMDEFS01";
        const auto put = [&](const auto& v) { o.append(reinterpret_cast<const char*>(&v), sizeof v); };
        put(uint32_t(at.size())), put(uint32_t(kRecord));
        for (const uint64_t a : at) put(a);
        for (const auto& [a, s] : mem) put(a), put(uint32_t(s.size())), o += s;
        return o;
    }
    bool parse(std::string_view f) {
        size_t p = 16;
        if (f.size() < p || f.substr(0, 8) != "BMDEFS01") return false;
        uint32_t n;
        memcpy(&n, f.data() + 8, 4);
        if (n > 20000 || f.size() - p < n * size_t(8)) return false;
        at.resize(n);
        if (n) memcpy(at.data(), f.data() + p, n * size_t(8));
        for (p += n * size_t(8); p < f.size();) {
            uint64_t a;
            uint32_t len;
            if (f.size() - p < 12) return false;
            memcpy(&a, f.data() + p, 8), memcpy(&len, f.data() + p + 8, 4), p += 12;
            if (f.size() - p < len) return false;
            mem[a] = std::string(f.substr(p, len)), p += len;
        }
        return true;
    }
};
template <class M> struct Taping {
    M& m;
    Dump& d;
    bool copy(uint64_t a, void* to, size_t n) {
        if (!m.copy(a, to, n)) return false;
        d.keep(a, to, n);
        return true;
    }
};
} // namespace defs
