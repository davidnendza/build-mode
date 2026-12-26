// Offline test of src/wire.h: round trips (diff/apply, snapshots, requests, replies, hello, perms) on random data, then
// random and mutated bytes into every decoder. Build: tools/fuzz/build_fuzz.bat. Exit code 0 = all passed.
#include "../../src/wire.h"
#include <algorithm>
#include <cstdio>
#include <random>
using namespace wire;
static std::mt19937_64 rng(12345);
static uint32_t ru(uint32_t n) { return n ? uint32_t(rng() % n) : 0; }
static WComp rcomp(uint32_t id) {
    WComp c;
    c.part = ru(10) == 0 ? kUnknownPart : uint16_t(ru(702));
    c.rot = uint8_t(ru(24)), c.t = uint8_t(ru(4));
    c.x = int16_t(ru(200) - 100), c.y = int16_t(ru(200) - 100), c.z = int16_t(ru(200) - 100);
    c.id = id, c.body = uint16_t(ru(4)), c.child_body = uint16_t(ru(4)), c.by = uint16_t(ru(5)), c.flags = uint8_t(ru(4));
    return c;
}
static uint16_t rwhat() { const uint16_t w[] = {kWhole, kBc, kBc2, kBc3, uint16_t(ru(144)), uint16_t(ru(9))}; return uint16_t(w[ru(6)] | (ru(4) ? 0 : kHalf)); }
static uint32_t rrgb() { const uint32_t c[] = {0, 0xffffff, 0xff0000, 0x123456}; return ru(5) ? c[ru(4)] : ru(0x1000000); }
static WLink rlink(uint32_t id) {
    WLink l;
    l.id = id, l.type = uint8_t(ru(9));
    for (int k = 0; k < 3; ++k) l.a[k] = int16_t(ru(65536)), l.b[k] = int16_t(ru(300) - 150);
    return l;
}
static void rnodes(Image& im, uint32_t part) {
    const uint32_t n = 1 + ru(ru(10) ? 12 : 250);
    for (uint32_t k = 0; k < n; ++k) im.nodes.push_back({part, uint8_t(k), {int8_t(ru(256)), int8_t(ru(256)), int8_t(ru(256))}, uint8_t(ru(9) | (ru(2) ? 0x40 : 0) | (ru(2) ? 0x80 : 0)), std::string(ru(uint32_t(kMaxLabel) + 1), char(' ' + ru(95)))});
}
static void tidy(Image& im) { // as to_image makes it: in order, one colour per place
    std::stable_sort(im.sprayed.begin(), im.sprayed.end(), before);
    im.sprayed.erase(std::unique(im.sprayed.begin(), im.sprayed.end(), [](const WSpray& a, const WSpray& b) { return a.part == b.part && a.what == b.what; }), im.sprayed.end());
}
static Image rimage(uint32_t& next_id) {
    Image im;
    im.session = 1 + ru(5), im.rev = ru(1000);
    for (double& d : im.anchor) d = double(ru(1000)) / 7.0;
    const uint32_t n = ru(ru(4) == 0 ? 400 : 30);
    for (uint32_t k = 0; k < n; ++k) im.comps.push_back(rcomp(next_id++));
    const uint32_t m = ru(10);
    for (uint32_t k = 0; k < m; ++k) im.removed.push_back(rcomp(next_id++));
    for (uint32_t k = ru(3) ? 0 : ru(ru(5) ? 20 : 1500); k > 0; --k) im.sprayed.push_back({ru(next_id), rwhat(), rrgb()});
    for (uint32_t k = ru(5); k > 0; --k) im.gids.push_back(ru(100000));
    for (uint32_t k = ru(4); k > 0; --k) im.builders.push_back(uint16_t(ru(10)));
    for (uint32_t k = ru(3) ? ru(12) : ru(ru(5) ? 60 : 3000); k > 0; --k) im.links.push_back(rlink(next_id++));
    for (uint32_t k = ru(3) ? 0 : ru(ru(5) ? 4 : 40); k > 0; --k) rnodes(im, next_id++);
    tidy(im);
    return im;
}
static Image mutate(const Image& a, uint32_t& next_id) {
    Image b = a;
    const uint32_t edits = 1 + ru(8);
    for (uint32_t e = 0; e < edits; ++e) {
        switch (ru(17)) {
        case 0: b.comps.push_back(rcomp(next_id++)); break;
        case 1: if (!b.comps.empty()) b.comps.erase(b.comps.begin() + ru(uint32_t(b.comps.size()))); break;
        case 2: if (!b.comps.empty()) { WComp& c = b.comps[ru(uint32_t(b.comps.size()))]; c.body = uint16_t(ru(9)); c.flags ^= kPending; } break;
        case 3: if (!b.comps.empty()) { b.removed.push_back(b.comps.back()); b.comps.pop_back(); } break;
        case 4: if (!b.removed.empty()) { b.comps.push_back(b.removed.back()); b.removed.pop_back(); } break;
        case 5: for (WComp& c : b.comps) c.flags &= uint8_t(~kPending); b.removed.clear(); break;
        case 6: b.gids.push_back(ru(1000)); if (b.gids.size() > 3) b.gids.erase(b.gids.begin()); break;
        case 7: b.builders.push_back(uint16_t(ru(9))); break;
        case 8: b.anchor[12] += 1.5, b.moved[ru(3)] = int8_t(int(ru(9)) - 4); break;
        case 9: for (uint32_t k = ru(200); k > 0; --k) b.sprayed.push_back({ru(next_id), rwhat(), rrgb()}); break;
        case 12: b.links.push_back(rlink(next_id++)); break;
        case 13: if (!b.links.empty()) b.links.erase(b.links.begin() + ru(uint32_t(b.links.size()))); break;
        case 14: if (!b.links.empty()) { WLink& l = b.links[ru(uint32_t(b.links.size()))]; l = rlink(l.id); } if (!ru(5)) b.links.clear(); break;
        case 15: if (!b.nodes.empty()) { const uint32_t p = b.nodes[ru(uint32_t(b.nodes.size()))].part; std::erase_if(b.nodes, [&](const WNode& n) { return n.part == p; }); } break;
        case 16: if (!b.nodes.empty() && ru(2)) b.nodes[ru(uint32_t(b.nodes.size()))].label = "changed"; else rnodes(b, next_id++); break;
        case 10: b.sprayed.clear(); break;
        case 11: if (!b.sprayed.empty()) { b.sprayed.erase(b.sprayed.begin() + ru(uint32_t(b.sprayed.size()))); if (!b.sprayed.empty()) b.sprayed[ru(uint32_t(b.sprayed.size()))].rgb = rrgb(); } break;
        }
    }
    tidy(b);
    return b;
}
static bool same(const Image& a, const Image& b) { return checksum(a) == checksum(b); }
int fails = 0;
#define CHECK(x) do { if (!(x)) { ++fails; if (fails < 20) printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
int main() {
    uint32_t next_id = 1;
    // rotations
    CHECK(rot_index(rotations().m[0]) == 0);
    for (int k = 0; k < 24; ++k) CHECK(rot_index(rotations().m[k]) == k);
    int many = 0;
    for (int it = 0; it < 3000; ++it) {
        const Image a = rimage(next_id);
        Image b = mutate(a, next_id);
        if (it % 20 == 0) for (uint32_t k = ru(1200); k > 0; --k) b.comps.push_back(rcomp(next_id++)); // a big drag
        // delta round trip
        std::vector<std::vector<uint8_t>> dm;
        put_deltas(dm, 7, a, b);
        Image c = a;
        uint32_t rev = a.rev;
        for (const auto& m : dm) {
            CHECK(m.size() <= kMaxMsg && m.size() > kHeader + 8);
            Reader r(m.data(), m.size());
            Header h;
            CHECK(get_header(r, h) && h.kind == DELTA);
            CHECK(r.u32() == b.session && r.u32() == ++rev);
            CHECK(apply_diff(r, c));
        }
        CHECK(same(c, b) && c.links == b.links && c.nodes == b.nodes);
        many += dm.size() > 1;
        // snapshot round trip
        std::vector<std::vector<uint8_t>> msgs;
        put_snapshot(msgs, 7, b);
        SnapBuild sb;
        int res = 0;
        for (const auto& m : msgs) {
            CHECK(m.size() <= kMaxMsg);
            Reader r(m.data(), m.size());
            Header h;
            CHECK(get_header(r, h));
            res = feed_snapshot(sb, h.kind, r);
            if (res < 0) break;
        }
        CHECK(res == 1);
        if (res == 1) CHECK(same(sb.im, b) && sb.im.links == b.links && sb.im.nodes == b.nodes);
    }
    printf("delta round trips ok (%d took several messages)\n", many);
    // requests / replies / hello / perms
    for (int it = 0; it < 20000; ++it) {
        WReq q;
        q.req_id = uint32_t(rng()), q.op = uint8_t(ru(14)), q.session = uint32_t(rng()), q.part = int32_t(ru(800)) - 1, q.rot = uint8_t(ru(24)), q.t = uint8_t(ru(8));
        for (int k = 0; k < 3; ++k) q.vp[k] = int32_t(rng()), q.cell[k] = int32_t(rng());
        q.axis = uint8_t(ru(3)), q.out = ru(2) ? 1 : -1, q.has_anchor = ru(2) != 0;
        for (double& d : q.anchor) d = q.has_anchor ? double(rng() % 100000) : 0.0;
        q.vid = uint32_t(rng()), q.force = ru(2) != 0, q.aim_id = uint32_t(rng()), q.rev = uint32_t(rng());
        q.drag = ru(2) != 0, q.sym = uint8_t(ru(4)), q.sym_c2 = int32_t(rng());
        for (int32_t& e : q.end) e = int32_t(rng());
        Writer w;
        put_req(w, q);
        CHECK(w.ok);
        WReq q2;
        Reader r(w.b.data(), w.b.size());
        CHECK(get_req(r, q2));
        CHECK(!memcmp(&q, &q2, offsetof(WReq, anchor)) || (q.req_id == q2.req_id && q.vid == q2.vid));
        CHECK(q2.vid == q.vid && q2.aim_id == q.aim_id && q2.force == q.force && q2.has_anchor == q.has_anchor);
        CHECK(q2.t == q.t && q2.drag == q.drag && q2.sym == q.sym && q2.sym_c2 == q.sym_c2 && !memcmp(q.end, q2.end, sizeof q.end));
        {
            WSetReq a, b;
            a.req_id = uint32_t(rng()), a.session = uint32_t(rng()), a.part = uint32_t(rng()), a.key = uint16_t(rng());
            for (uint32_t k = ru(kMaxText + 1); k > 0; --k) a.text += char(0x20 + ru(0x5f));
            Writer w5;
            put_set(w5, a);
            Reader r5(w5.b.data(), w5.b.size());
            CHECK(w5.ok && get_set(r5, b) && b.req_id == a.req_id && b.session == a.session && b.part == a.part && b.key == a.key && b.text == a.text);
            WReply c, d;
            c.ok = true, c.ver = uint32_t(rng()), c.value = uint32_t(rng());
            for (uint32_t k = ru(kMaxBlob + 1); k > 0; --k) c.blob += char(rng());
            Writer w6;
            put_reply(w6, c);
            Reader r6(w6.b.data(), w6.b.size());
            CHECK(w6.ok && get_reply(r6, d) && d.blob == c.blob && d.ver == c.ver && d.value == c.value);
        }
        {
            WPut a, b;
            a.id = 1 + ru(9), a.size = 1 + ru(uint32_t(kChunk) * 5), a.raw = 1 + ru(kMaxVehicle), a.sum = uint32_t(rng()), a.at = uint32_t(kChunk) * ru((a.size - 1) / uint32_t(kChunk) + 1);
            a.bytes = std::string(piece(a.size, a.at), char(rng()));
            Writer w;
            put_put(w, a);
            Reader r(w.b.data(), w.b.size());
            CHECK(w.ok && w.b.size() + kHeader <= kMaxMsg && get_put(r, b) && b.id == a.id && b.size == a.size && b.raw == a.raw && b.sum == a.sum && b.at == a.at && b.bytes == a.bytes);
            WData c{a.id, a.at, a.bytes}, d;
            Writer w2;
            put_data(w2, c);
            Reader r2(w2.b.data(), w2.b.size());
            CHECK(get_data(r2, d) && d.id == c.id && d.at == c.at && d.bytes == c.bytes);
            WAck e{uint32_t(rng()), uint32_t(rng())}, g;
            Writer w3;
            put_ack(w3, e);
            Reader r3(w3.b.data(), w3.b.size());
            CHECK(get_ack(r3, g) && g.id == e.id && g.have == e.have);
            WGet h{uint32_t(rng()), a.at, uint8_t(1 + ru(kMaxGet))}, i;
            Writer w4;
            put_get(w4, h);
            Reader r4(w4.b.data(), w4.b.size());
            CHECK(get_get(r4, i) && i.id == h.id && i.at == h.at && i.n == h.n);
        }
        WReply p;
        p.req_id = uint32_t(rng()), p.ok = ru(2) != 0, p.session = ru(100);
        p.msg = std::string(ru(300), 'x');
        for (uint32_t k = ru(80); k > 0; --k) p.clash.push_back({int32_t(ru(50)), int32_t(ru(50)), int32_t(ru(50))});
        p.clash_ms = ru(9000), p.value = uint32_t(rng());
        Writer w2;
        put_reply(w2, p);
        WReply p2;
        Reader r2(w2.b.data(), w2.b.size());
        CHECK(w2.ok && get_reply(r2, p2));
        CHECK(p2.value == p.value && p2.req_id == p.req_id && p2.ok == p.ok && p2.clash.size() == std::min(p.clash.size(), kMaxClash) && p2.msg.size() == std::min<size_t>(p.msg.size(), kMaxText));
        WSprayReq sq;
        sq.req_id = uint32_t(rng()), sq.session = uint32_t(rng()), sq.stroke = uint32_t(rng()), sq.rgb = rrgb();
        for (uint32_t k = 1 + ru(uint32_t(kMaxFaces)); k > 0; --k) sq.faces.push_back({uint32_t(rng()), rwhat(), uint8_t(1 + ru(255))});
        Writer ws;
        put_spray(ws, sq);
        WSprayReq sq2;
        Reader rs(ws.b.data(), ws.b.size());
        CHECK(ws.ok && get_spray(rs, sq2) && sq2.faces == sq.faces && sq2.rgb == sq.rgb && sq2.stroke == sq.stroke && sq2.session == sq.session && sq2.req_id == sq.req_id);
        WHello h;
        h.version = "0.13.0", h.nonce = uint32_t(rng());
        for (uint32_t k = ru(120); k > 0; --k) h.have.push_back({ru(9), ru(99)}); // more than fit: capped
        Writer w3;
        put_hello(w3, h);
        WHello h2;
        Reader r3(w3.b.data(), w3.b.size());
        CHECK(get_hello(r3, h2) && h2.nonce == h.nonce && h2.version == h.version && h2.have.size() == std::min(h.have.size(), kMaxHelloReps));
        WPerms pm;
        pm.builder = uint16_t(ru(9)), pm.bits = uint8_t(ru(8)), pm.host_version = "x";
        pm.unlocked.assign(88, uint8_t(ru(256)));
        Writer w4;
        put_perms(w4, pm);
        WPerms pm2;
        Reader r4(w4.b.data(), w4.b.size());
        CHECK(get_perms(r4, pm2) && pm2.unlocked == pm.unlocked && pm2.builder == pm.builder);
    }
    for (int it = 0; it < 3000; ++it) { // the parts from mods
        std::vector<WKind> v(ru(80)), all;
        for (WKind& k : v) k.n = uint16_t(ru(65536)), k.print = uint64_t(rng()) << 32 | rng(), k.price = int32_t(rng()), k.open = uint8_t(ru(2)), k.name = std::string(1 + ru(uint32_t(kMaxKindName)), 'k');
        for (size_t at = 0; at < v.size();) {
            Writer w;
            put_header(w, KINDS, 1, 0);
            const size_t was = at;
            put_kinds(w, v, at);
            CHECK(w.ok && at > was);
            Reader r(w.b.data() + kHeader, w.b.size() - kHeader);
            std::vector<WKind> got;
            CHECK(get_kinds(r, got) && got.size() == at - was);
            all.insert(all.end(), got.begin(), got.end());
        }
        CHECK(all.size() == v.size() && std::equal(all.begin(), all.end(), v.begin(), [](const WKind& a, const WKind& b) { return a.n == b.n && a.print == b.print && a.price == b.price && a.open == b.open && a.name == b.name; }));
        std::vector<uint16_t> ask(1 + ru(60)), back;
        for (uint16_t& k : ask) k = uint16_t(ru(65536));
        Writer w2;
        put_ask(w2, ask);
        Reader r2(w2.b.data(), w2.b.size());
        CHECK(get_ask(r2, back) && back.size() == std::min(ask.size(), kMaxAsk) && std::equal(back.begin(), back.end(), ask.begin()));
        WShape s, s2;
        s.n = uint16_t(ru(9999)), s.size = 1 + ru(kMaxShape), s.raw = 1 + ru(kMaxShape), s.at = ru((s.size - 1) / kChunk + 1) * uint32_t(kChunk), s.bytes = std::string(piece(s.size, s.at), 's');
        Writer w3;
        put_shape(w3, s);
        Reader r3(w3.b.data(), w3.b.size());
        CHECK(w3.ok && w3.b.size() + kHeader <= kMaxMsg && get_shape(r3, s2) && s2.n == s.n && s2.size == s.size && s2.raw == s.raw && s2.at == s.at && s2.bytes == s.bytes);
    }
    printf("request/reply/hello/perms round trips ok\n");
    // hostile input: random bytes and mutated valid messages into every decoder; must never crash or read out of bounds
    size_t accepted = 0;
    for (int it = 0; it < 60000; ++it) {
        std::vector<uint8_t> m;
        if (ru(2)) {
            m.resize(ru(kMaxMsg + 50));
            for (auto& b : m) b = uint8_t(rng());
        } else {
            const Image a = rimage(next_id);
            std::vector<std::vector<uint8_t>> msgs;
            if (ru(3)) put_snapshot(msgs, 1, a);
            else put_deltas(msgs, 1, a, mutate(a, next_id));
            if (msgs.empty()) continue;
            m = msgs[ru(uint32_t(msgs.size()))];
            if (ru(6) == 0) { Writer w; WPut q; q.id = 1, q.size = 1 + ru(2000), q.raw = 9, q.bytes = std::string(piece(q.size, 0), 'v'); put_put(w, q); m = w.b; }
            if (ru(6) == 0) { Writer w; WSetReq q; q.text = std::string(ru(200), 'a'); put_set(w, q); m = w.b; }
            if (ru(6) == 0) { Writer w; WReply q; q.blob = std::string(ru(kMaxBlob), 'b'); put_reply(w, q); m = w.b; }
            if (ru(4) == 0) { Writer w; WSprayReq q; q.rgb = rrgb(); for (uint32_t k = 1 + ru(kMaxFaces); k > 0; --k) q.faces.push_back({ru(99), rwhat()}); put_spray(w, q); m = w.b; }
            if (ru(6) == 0) { Writer w; std::vector<WKind> q(1 + ru(9)); for (WKind& k : q) k.name = "abc"; size_t at = 0; put_kinds(w, q, at); m = w.b; }
            if (ru(6) == 0) { Writer w; WShape q; q.size = 1 + ru(2000), q.raw = 9, q.bytes = std::string(piece(q.size, 0), 'v'); put_shape(w, q); m = w.b; }
            for (uint32_t k = 1 + ru(4); k > 0 && !m.empty(); --k) m[ru(uint32_t(m.size()))] = uint8_t(rng());
            if (ru(4) == 0) m.resize(ru(uint32_t(m.size()) + 1));
        }
        const uint8_t* d = m.empty() ? nullptr : m.data();
        { Reader r(d, m.size()); WReq q; accepted += get_req(r, q); }
        { Reader r(d, m.size()); WSprayReq q; accepted += get_spray(r, q); }
        { Reader r(d, m.size()); WSetReq q; accepted += get_set(r, q); }
        { Reader r(d, m.size()); WReply p; accepted += get_reply(r, p); }
        { Reader r(d, m.size()); WPut q; if (get_put(r, q)) ++accepted, fails += q.bytes.size() > kChunk || q.at + q.bytes.size() > q.size || q.size > kMaxPacked || q.raw > kMaxVehicle; }
        { Reader r(d, m.size()); WData q; accepted += get_data(r, q); }
        { Reader r(d, m.size()); std::vector<WKind> q; accepted += get_kinds(r, q); }
        { Reader r(d, m.size()); std::vector<uint16_t> q; accepted += get_ask(r, q); }
        { Reader r(d, m.size()); WShape q; if (get_shape(r, q)) ++accepted, fails += q.at + q.bytes.size() > q.size || q.size > kMaxShape || q.raw > kMaxShape; }
        { Reader r(d, m.size()); WGet q; accepted += get_get(r, q); }
        { Reader r(d, m.size()); WAck q; accepted += get_ack(r, q); }
        { Reader r(d, m.size()); WHello h; accepted += get_hello(r, h); }
        { Reader r(d, m.size()); WPerms p; accepted += get_perms(r, p); }
        { Reader r(d, m.size()); Image im = rimage(next_id); accepted += apply_diff(r, im); }
        if (m.size() > kHeader + 8) { Reader r(d + kHeader + 8, m.size() - kHeader - 8); Image im = rimage(next_id); accepted += apply_diff(r, im); }
        { Reader r(d, m.size()); Header h; if (get_header(r, h)) { SnapBuild sb; feed_snapshot(sb, h.kind, r); } }
        { Reader r(d, m.size()); SnapBuild sb; sb.active = true; feed_snapshot(sb, uint8_t(ru(3) + SNAP_BEGIN), r); }
    }
    printf("fuzz done (%zu inputs happened to decode)\n", accepted);
    printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails);
    return fails ? 1 : 0;
}
