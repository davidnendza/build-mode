// ---- the spray can (game thread): aiming, strokes, colours ----
// Included by build_mode.cpp before update_ghost. The can only finds which faces the crosshair passes over; the host
// paints them (Op::spray). What was sprayed shows at once as an overlay (can_hud.inc) until the copies respawn.

bool g_can = false;               // in hand
int g_can_width = 0;              // index into kWidthName
constexpr int kWhole = 3;         // ... the whole block
bool g_can_soft = true;           // puffs mix with the paint that is there and fade out to the edge; else solid colour
constexpr double kFlow = 6;       // soft: how fast the middle fills up (after a second 1 - e^-6 is covered)
constexpr double kSoftReach[3] = {0.8, 2.0, 3.2}; // soft: how far from the aim a face's middle still gets some, in cells, by width
uint32_t g_can_color[9] = {0xffffff, 0xa0a5aa, 0x3c4046, 0x0c0c0c, 0xc81e1e, 0xf07814, 0xf5c814, 0x28963c, 0x0059ff};
int g_can_slot = 1;

uint32_t can_rgb() { return g_can_color[g_can_slot - 1]; }
void save_colors() {
    std::string list;
    char t[8];
    for (uint32_t c : g_can_color) snprintf(t, sizeof t, "%06X", c), list += (list.empty() ? "" : ",") + std::string(t);
    if (swml4::set("paint_colors", swml_json::Value(list)) != SWML_OK) swlog("colours not saved (kept for this session)");
}
void light_color(int slot) {
    if (slot != g_can_slot) g_search_focus.store(false); // (the hex box holds the old key's colour)
    g_can_slot = slot;
    g_hud_cslot.store(slot);
}
void set_color(int slot, uint32_t rgb) {
    const bool same = g_can_color[slot - 1] == rgb;
    g_can_color[slot - 1] = rgb;
    g_hud_color[slot - 1].store(rgb);
    if (!same) save_colors();
}

void set_soft(bool on) {
    g_can_soft = on, g_hud_soft.store(on);
    if (swml4::set("soft_spray", swml_json::Value(on ? 1 : 0)) != SWML_OK) swlog("soft_spray not saved (kept for this session)");
    say(on ? "soft spray: colours mix, hold longer for more" : "solid spray: full colour, sharp edges");
}

// What a ray meets on the build. surf: the face (an index into def->surf), or faces::kMesh.
struct FaceHit {
    int comp = -1, surf = 0;
    bool half = false; // the part's moving half
    Vox cell{0, 0, 0};
    double p[3] = {}, n[3] = {}; // in cells, the build's axes; n is unit length and points off the face
    double dist = 0;             // in cells
    float share = 1;             // of the paint that lands here (soft spray)
};
double dot3(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
// The face a ray hits in one cell of a part. side: the cell's side it came in through (0..5: +x -x +y -y +z -z, the
// build's axes), -1 if it started inside.
bool face_in_cell(const Model& md, int comp, int vox, const Vox& cell, const double o[3], const double d[3], int side, double reach, FaceHit& h) {
    const Comp& c = md.comps[size_t(comp)];
    const double rel[3] = {o[0] - c.vp.x, o[1] - c.vp.y, o[2] - c.vp.z};
    double po[3], pd[3], out[3] = {0, 0, 0}, ps[3], t = 0;
    if (side >= 0) out[side / 2] = side & 1 ? -1 : 1;
    faces::to_part(c.R, c.t, rel, po), faces::to_part(c.R, c.t, d, pd), faces::to_part(c.R, c.t, out, ps);
    const int s = faces::surface_at(c.def, vox, po, pd, side < 0 ? -1 : faces::side_of(ps), &t);
    if (s == faces::kMiss || t > reach) return false;
    h.comp = comp, h.surf = s, h.cell = cell, h.dist = t, h.half = vox >= c.def->nvox_parent;
    for (int k = 0; k < 3; ++k) h.p[k] = o[k] + t * d[k], h.n[k] = side < 0 ? -d[k] : out[k];
    float n[3];
    if (s >= 0 && faces::normal(c.def, s, n)) {
        const double m[3] = {(c.t & 1) ? -n[0] : n[0], (c.t & 2) ? -n[1] : n[1], (c.t & 4) ? -n[2] : n[2]};
        for (int k = 0; k < 3; ++k) h.n[k] = c.R[k] * m[0] + c.R[3 + k] * m[1] + c.R[6 + k] * m[2];
    }
    return true;
}
// o, d: the ray in cells and the build's axes (cells are centred on whole numbers), d unit length.
bool face_ray(const Model& md, const double o[3], const double d[3], double reach, FaceHit& h) {
    // The walk doesn't look at the cell the ray starts in: a slope there is in front of everything else.
    const Vox at{int(std::floor(o[0] + 0.5)), int(std::floor(o[1] + 0.5)), int(std::floor(o[2] + 0.5))};
    if (const auto it = md.occ.find(cell_key(at)); it != md.occ.end() && md.comps[size_t(it->second.comp)].def->aim[it->second.vox] &&
        face_in_cell(md, it->second.comp, it->second.vox, at, o, d, -1, reach, h) && h.surf >= 0) return true;
    return walk_cells(md, o, d, reach, [&](int owner, int vox, const Vox& cell, int axis, int out) {
        return face_in_cell(md, owner, vox, cell, o, d, 2 * axis + (out < 0), reach, h);
    });
}
void view_ray(const Model& md, const double eye[3], const double dir[3], double o[3], double d[3]) {
    const double* a = md.anchor;
    const double e[3] = {eye[0] - a[12], eye[1] - a[13], eye[2] - a[14]};
    for (int k = 0; k < 3; ++k) o[k] = dot3(e, a + 4 * k) / kVoxel, d[k] = dot3(dir, a + 4 * k);
}
// On its cell's side, right against another part's full face: nobody sees it.
bool face_covered(const Model& md, const FaceHit& h) {
    const int k0 = faces::side_of(h.n) / 2;
    if (std::fabs(h.n[k0]) < 0.999 || std::fabs(std::fabs(h.p[k0] - vax(h.cell, k0)) - 0.5) > 1e-4) return false; // not on the side
    Vox v = h.cell;
    for (int k = 0; k < 3; ++k) vset(v, k, vax(v, k) + int(std::lround(h.n[k])));
    const auto it = md.occ.find(cell_key(v));
    if (it == md.occ.end()) return false;
    const Comp& o = md.comps[size_t(it->second.comp)];
    const double back[3] = {-h.n[0], -h.n[1], -h.n[2]};
    double b[3];
    faces::to_part(o.R, o.t, back, b);
    const int side = faces::side_of(b);
    for (int i = 0; i < o.def->nsurf; ++i)
        if (const parts::Surface& f = o.def->surf[i]; f.voxel == it->second.vox && f.face == side && (f.shape == 1 || f.shape == 5)) return true;
    return false;
}
// The face around a point, looked at straight on from `up` cells above it.
bool face_near(const Model& md, const double p[3], const double n[3], FaceHit& h, double up = 0.6) {
    const double o[3] = {p[0] + up * n[0], p[1] + up * n[1], p[2] + up * n[2]}, d[3] = {-n[0], -n[1], -n[2]};
    // The start may be inside a cell already (over a slope: the slope's own one), which the walk doesn't look at.
    const Vox c{int(std::floor(o[0] + 0.5)), int(std::floor(o[1] + 0.5)), int(std::floor(o[2] + 0.5))};
    const auto it = md.occ.find(cell_key(c));
    if (it == md.occ.end() || !md.comps[size_t(it->second.comp)].def->aim[it->second.vox] || !face_in_cell(md, it->second.comp, it->second.vox, c, o, d, -1, 1.2, h)) {
        if (!face_ray(md, o, d, 1.2, h)) return false;
    } else if (h.surf < 0) {
        return false; // inside a part that stands on the face
    }
    return dot3(h.n, n) > 0.3 && !face_covered(md, h);
}
// Where a face of a part is: its middle, and the way it looks. False when nobody sees that surface.
bool face_middle(const Model& md, const Comp& c, int surf, FaceHit& f) {
    float n[3], p[8][3];
    const int corners = faces::polygon(c.def, surf, p);
    if (!corners || !faces::normal(c.def, surf, n)) return false;
    double mid[3] = {};
    for (int i = 0; i < corners; ++i)
        for (int k = 0; k < 3; ++k) mid[k] += p[i][k] / corners;
    const int8_t* x = c.def->vox[c.def->surf[surf].voxel];
    auto turn = [&](double a, double b, double d, double out[3]) { // the part's frame to the build's axes
        const double m[3] = {(c.t & 1) ? -a : a, (c.t & 2) ? -b : b, (c.t & 4) ? -d : d};
        for (int k = 0; k < 3; ++k) out[k] = c.R[k] * m[0] + c.R[3 + k] * m[1] + c.R[6 + k] * m[2];
    };
    double cell[3], at[3];
    turn(x[0], x[1], x[2], cell), turn(mid[0], mid[1], mid[2], at), turn(n[0], n[1], n[2], f.n);
    f.comp = int(&c - md.comps.data()), f.surf = surf;
    for (int k = 0; k < 3; ++k) vset(f.cell, k, vax(c.vp, k) + int(std::lround(cell[k]))), f.p[k] = vax(c.vp, k) + at[k];
    return true;
}
// Everything one puff at `hit` paints: the width, then the mirrored side. soft: a round spot around the point itself,
// less towards its edge.
void puff(const Model& md, const FaceHit& hit, int width, const geo::Sym& sym, std::vector<FaceHit>& out, bool soft = false) {
    out.clear();
    out.push_back(hit);
    if ((width == 1 || width == 2) && hit.surf >= 0) {
        const double reach = kSoftReach[width];
        auto share = [&](const double p[3]) { // by the distance on the face's plane
            double d2 = 0, off = 0;
            for (int i = 0; i < 3; ++i) off += (p[i] - hit.p[i]) * hit.n[i];
            for (int i = 0; i < 3; ++i) d2 += std::pow(p[i] - hit.p[i] - off * hit.n[i], 2);
            const double f = std::max(0.0, 1 - d2 / (reach * reach));
            return float(f * f);
        };
        int k = 0;
        for (int i = 1; i < 3; ++i)
            if (std::fabs(hit.n[i]) > std::fabs(hit.n[k]) + 1e-6) k = i;
        const int a = (k + 1) % 3, b = (k + 2) % 3;
        const int far_n = soft ? int(std::ceil(reach)) : width;
        if (soft) {
            double p[3];
            p[a] = vax(hit.cell, a), p[b] = vax(hit.cell, b);
            p[k] = hit.p[k] - (hit.n[a] * (p[a] - hit.p[a]) + hit.n[b] * (p[b] - hit.p[b])) / hit.n[k];
            out[0].share = share(p);
        }
        for (int da = -far_n; da <= far_n; ++da)
            for (int db = -far_n; db <= far_n; ++db) {
                if ((!da && !db) || (!soft && std::abs(da) + std::abs(db) > width)) continue;
                double p[3];
                p[a] = vax(hit.cell, a) + da, p[b] = vax(hit.cell, b) + db;
                p[k] = hit.p[k] - (hit.n[a] * (p[a] - hit.p[a]) + hit.n[b] * (p[b] - hit.p[b])) / hit.n[k]; // on the same plane
                const float part = soft ? share(p) : 1.f;
                if (part < 0.02f) continue;
                if (FaceHit h; face_near(md, p, hit.n, h)) h.share = part, out.push_back(h);
            }
        // The corners of slopes (inverse pyramids most of all) don't reach the middle of their cell, so nothing above
        // finds them: the small faces in the same cells, by where they are.
        for (int da = -far_n; da <= far_n; ++da)
            for (int db = -far_n; db <= far_n; ++db) {
                if (!soft && std::abs(da) + std::abs(db) > width) continue;
                Vox v = hit.cell;
                vset(v, a, vax(v, a) + da), vset(v, b, vax(v, b) + db);
                const double mid = hit.p[k] - (hit.n[a] * (vax(v, a) - hit.p[a]) + hit.n[b] * (vax(v, b) - hit.p[b])) / hit.n[k];
                const int at = int(std::floor(mid + 0.5));
                for (int dk = -1; dk <= 1; ++dk) {
                    vset(v, k, at + dk);
                    const auto it = md.occ.find(cell_key(v));
                    if (it == md.occ.end()) continue;
                    const Comp& c = md.comps[size_t(it->second.comp)];
                    if (!c.def->aim[it->second.vox]) continue;
                    for (int i = 0; i < c.def->nsurf; ++i) {
                        const parts::Surface& s = c.def->surf[i];
                        if (s.voxel != it->second.vox || s.shape < 2 || s.shape == 5) continue; // (whole squares were found)
                        FaceHit f, seen;
                        if (!face_middle(md, c, i, f) || dot3(f.n, hit.n) <= 0.3) continue;
                        double off = 0;
                        for (int x = 0; x < 3; ++x) off += (f.p[x] - hit.p[x]) * hit.n[x];
                        const float part = soft ? share(f.p) : 1.f;
                        if (std::fabs(off) > 0.6 || part < 0.02f) continue;
                        if (std::any_of(out.begin(), out.end(), [&](const FaceHit& h) { return h.comp == f.comp && h.surf == f.surf; })) continue;
                        if (face_near(md, f.p, f.n, seen, 0.3) && seen.comp == f.comp && seen.surf == f.surf) seen.share = part, out.push_back(seen);
                    }
                }
            }
    }
    if (!sym.mode) return;
    const int a = sym.mode - 1;
    for (size_t i = 0, n = out.size(); i < n; ++i) {
        FaceHit m = out[i];
        m.p[a] = sym.c2 - m.p[a], m.n[a] = -m.n[a];
        if (FaceHit h; face_near(md, m.p, m.n, h, i ? 0.6 : 0.02)) h.share = m.share, out.push_back(h); // (the aimed face has its twin right there)
    }
}
// How a hit goes on the wire (wire::What). A mesh takes the part's main colour.
uint16_t what_of(const Comp& c, const FaceHit& h, int width) {
    if (width == kWhole) return wire::kWhole;
    if (h.surf >= 0) return h.surf < c.def->sc ? uint16_t(h.surf) : uint16_t(wire::kHalf | (h.surf - c.def->sc));
    return h.half ? uint16_t(wire::kBc | wire::kHalf) : uint16_t(wire::kBc);
}

// ---- strokes ----
struct Stroke {
    bool on = false;
    uint32_t session = 0, id = 0, rgb = 0;
    bool first = true;
    bool told = false; // said that a part is unknown
    double eye[3], dir[3], dist = 0; // the last tick's view, and how far away it hit (cells)
    std::unordered_map<uint64_t, float> open; // part and place sprayed in this colour: how much of it still shows what was there
} g_stroke;
uint32_t g_stroke_next = uint32_t(GetTickCount64()) * 2654435761u; // from a random start, like request ids
void end_stroke() { g_stroke.on = false, g_hud_spraying.store(false); }
void start_stroke(const Replica& s) {
    if (!++g_stroke_next) ++g_stroke_next;
    g_stroke = Stroke{};
    g_stroke.on = true, g_stroke.session = s.id, g_stroke.id = g_stroke_next, g_stroke.rgb = can_rgb();
}
void spray_tick(const Replica& s, const View& view) {
    Stroke& q = g_stroke;
    if (q.rgb != can_rgb()) q.rgb = can_rgb(), q.open.clear();
    const double dt = q.first ? 0.02 : 1.0 / 60; // per game tick, not by the clock: its 16 ms steps would leave gaps in a fast stroke
    const bool soft = g_can_soft;
    if (q.first) memcpy(q.eye, view.eye, sizeof q.eye), memcpy(q.dir, view.dir, sizeof q.dir);
    // A fast swing leaves no gaps: rays between the last view and this one, about a cell apart where they hit.
    const double turn = std::sqrt(std::pow(view.dir[0] - q.dir[0], 2) + std::pow(view.dir[1] - q.dir[1], 2) + std::pow(view.dir[2] - q.dir[2], 2));
    const double moved = std::sqrt(std::pow(view.eye[0] - q.eye[0], 2) + std::pow(view.eye[1] - q.eye[1], 2) + std::pow(view.eye[2] - q.eye[2], 2)) / kVoxel;
    const double dist = q.dist > 0 ? q.dist : g_reach / kVoxel;
    const double gap = soft && g_can_width < kWhole ? std::max(0.75, kSoftReach[g_can_width] / 2) : 1 / 1.3;
    const int n = std::clamp(int(std::ceil((turn * dist + moved) / gap)), 1, 32);
    const double flow = soft ? kFlow * dt / (q.first ? 1 : n) : 0; // the same paint however fast it moves
    const geo::Sym sym = cur_sym(&s);
    std::vector<coop::Client::Puff> found;
    static std::unordered_map<uint64_t, size_t> at_found;
    at_found.clear();
    static std::vector<FaceHit> hits;
    double at = 0;
    bool mesh = false;
    for (int i = q.first ? n : 1; i <= n; ++i) {
        const double f = double(i) / n;
        double e[3], d[3], len = 0;
        for (int k = 0; k < 3; ++k) e[k] = q.eye[k] + (view.eye[k] - q.eye[k]) * f, d[k] = q.dir[k] + (view.dir[k] - q.dir[k]) * f, len += d[k] * d[k];
        if (!(len > 1e-6)) continue;
        for (double& v : d) v /= std::sqrt(len);
        double o[3], v[3];
        view_ray(s.m, e, d, o, v);
        FaceHit h;
        if (!face_ray(s.m, o, v, g_reach / kVoxel, h)) continue;
        at = h.dist;
        puff(s.m, h, g_can_width, sym, hits, soft);
        for (const FaceHit& x : hits) {
            const Comp& c = s.m.comps[size_t(x.comp)];
            if (!known(c.def)) {
                if (!q.told) q.told = true, say(chips::is_chip(c.def) ? "microcontrollers can't be painted here (the workbench can)" : "Build Mode doesn't know that part, so it can't paint it");
                continue;
            }
            const uint16_t what = what_of(c, x, g_can_width);
            mesh = mesh || (what & ~wire::kHalf) == wire::kBc;
            // A face that is as good as covered gets the rest at once, so that long spraying ends in the can's exact colour.
            const uint64_t key = uint64_t(c.id) << 16 | what;
            float& open = q.open.try_emplace(key, 1.f).first->second;
            if (open <= 0) continue;
            float cover = soft ? float(1 - std::exp(-flow * x.share)) : 1.f;
            open *= 1 - cover;
            if (open < 0.02f) open = 0, cover = 1;
            const auto [k, fresh] = at_found.try_emplace(key, found.size());
            if (fresh) found.push_back({c.id, what, cover});
            else found[k->second].cover = 1 - (1 - found[k->second].cover) * (1 - cover);
        }
    }
    q.first = false, q.dist = at;
    memcpy(q.eye, view.eye, sizeof q.eye), memcpy(q.dir, view.dir, sizeof q.dir);
    coop::add_paint(s.id, q.id, q.rgb, found);
    static bool told = false;
    if (mesh && !told) told = true, say("this part has no flat faces here: its whole shape takes the colour");
}
void take_color(const View& view) {
    const Replica* s = my_session();
    double o[3], d[3];
    FaceHit h;
    if (s) view_ray(s->m, view.eye, view.dir, o, d);
    if (!s || !face_ray(s->m, o, d, g_reach / kVoxel, h)) { say("look at a part of your build to take its colour"); return; }
    const Comp& c = s->m.comps[size_t(h.comp)];
    if (!known(c.def)) { say("Build Mode doesn't know that part, so it can't take its colour"); return; }
    Req q{Op::eyedrop};
    q.session = s->id, q.cell = h.cell, q.part = what_of(c, h, 0);
    if (send(q, c.id)) coop::g_cl.pend.slot = g_can_slot; // (the lit key may change before the answer)
}
void set_can(bool on) {
    if (on == g_can) return;
    if (on && !my_session()) { say("the spray can needs a build: place the first part"); return; }
    end_stroke();
    if (g_panel) set_panel(false);
    g_can = on, g_eraser = false;
    if (on && g_hand_ready.load()) g_hand_wait.store(GetTickCount64()); // (can_hand.inc takes over from its next tick)
    g_hud_can.store(on);
    if (on) drop_hold();
    else if (const Replica* s = my_session(); s && (coop::unsent() || !s->img.sprayed.empty() || coop::g_cl.pend.op == Op::spray)) coop::defer_flush(s->id); // the copies take the paint now
}

// ---- what the can shows in the world ----
void to_world(const Model& md, const Comp& c, const double q[3], double out[3]) { // from the part's frame
    const double m[3] = {(c.t & 1) ? -q[0] : q[0], (c.t & 2) ? -q[1] : q[1], (c.t & 4) ? -q[2] : q[2]};
    double v[3];
    for (int k = 0; k < 3; ++k) v[k] = (vax(c.vp, k) + c.R[k] * m[0] + c.R[3 + k] * m[1] + c.R[6 + k] * m[2]) * kVoxel;
    for (int r = 0; r < 3; ++r) out[r] = md.anchor[r] * v[0] + md.anchor[4 + r] * v[1] + md.anchor[8 + r] * v[2] + md.anchor[12 + r];
}
void overlay_face(Overlay& o, const Model& md, const Comp& c, int surf, uint32_t rgb, float cover) {
    float p[8][3], n[3];
    Overlay::Poly q{};
    q.c = faces::polygon(c.def, surf, p);
    if (!q.c || !faces::normal(c.def, surf, n)) return;
    q.rgb = rgb, q.cover = cover, q.pending = c.pending;
    double tip[3], a[3];
    const double zero[3] = {0, 0, 0}, nd[3] = {n[0], n[1], n[2]};
    to_world(md, c, zero, a), to_world(md, c, nd, tip);
    for (int k = 0; k < 3; ++k) q.n[k] = (tip[k] - a[k]) / kVoxel;
    for (int i = 0; i < q.c; ++i) {
        const double v[3] = {p[i][0] + 0.04 * n[0], p[i][1] + 0.04 * n[1], p[i][2] + 0.04 * n[2]}; // 1 cm off the face
        to_world(md, c, v, q.p[i]);
        for (int k = 0; k < 3; ++k) q.mid[k] += q.p[i][k] / q.c;
    }
    o.poly.push_back(q);
}
bool surf_covered(const Model& md, const Comp& c, int surf) {
    FaceHit f;
    return !face_middle(md, c, surf, f) || face_covered(md, f); // (no visible face)
}
// All paint on this build that its copies don't show: the host's list, then this player's not answered yet.
struct FreshPaint { uint32_t part; uint16_t what; uint32_t rgb; float cover; bool mine; };
std::vector<FreshPaint> fresh_paint(const Replica& s) {
    std::vector<FreshPaint> v;
    v.reserve(s.img.sprayed.size() + 64);
    for (const wire::WSpray& w : s.img.sprayed) v.push_back({w.part, w.what, w.rgb, 1, false});
    auto add = [&](const coop::Client::Coat& c) {
        if (c.session == s.id)
            for (const auto& [part, what, cover] : c.faces) v.push_back({part, what, c.rgb, cover, true});
    };
    if (coop::busy() && coop::g_cl.pend.op == Op::spray && !coop::g_cl.sent_seen) add(coop::g_cl.sent_coat);
    for (const auto& c : coop::g_cl.coats) add(c);
    return v;
}
void publish_overlay(const Replica& s, const View& view, const FaceHit* hit) {
    static uint32_t k_epoch = 0, k_id = 0, k_rev = 0, k_paint = 0;
    static std::shared_ptr<const Overlay> made;
    static bool cut = false;      // not everything fit: made again when the player has walked 2 m
    static double k_eye[3] = {};
    const double walked = std::pow(view.eye[0] - k_eye[0], 2) + std::pow(view.eye[1] - k_eye[1], 2) + std::pow(view.eye[2] - k_eye[2], 2);
    static ULONGLONG k_at = 0, k_cost = 0; // soft paint changes every tick: a big picture is made less often
    if (made && k_epoch == coop::g_cl.epoch && k_id == s.id && GetTickCount64() - k_at < std::min<ULONGLONG>(k_cost / 200, 200)) {
    } else if (!made || (cut && walked > 4) || k_epoch != coop::g_cl.epoch || k_id != s.id || k_rev != s.img.rev || k_paint != coop::g_cl.paint_rev) {
        k_epoch = coop::g_cl.epoch, k_id = s.id, k_rev = s.img.rev, k_paint = coop::g_cl.paint_rev;
        cut = false, memcpy(k_eye, view.eye, sizeof k_eye);
        const auto began = std::chrono::steady_clock::now();
        auto o = std::make_shared<Overlay>();
        const std::vector<FreshPaint> list = fresh_paint(s);
        if (!list.empty()) {
            std::unordered_map<uint32_t, const Comp*> by_id;
            for (const Comp& c : s.m.comps) by_id[c.id] = &c;
            // One colour per face; the whole part counts for each of its faces. Paint of this player's that is still on its
            // way mixes with what is known; where the vehicle's own colour shows, which isn't, it is drawn see-through.
            struct Mix {
                uint32_t rgb = 0;
                float cover = 0;
                void add(uint32_t c, float part) {
                    if (part >= 1 || !(cover > 0)) rgb = c, cover = part >= 1 ? 1 : part;
                    else if (cover >= 1) rgb = paint::mix(rgb, c, int(std::lround(part * 255)));
                    else {
                        const float all = 1 - (1 - cover) * (1 - part);
                        rgb = paint::mix(rgb, c, int(std::lround(part / all * 255))), cover = all;
                    }
                }
            };
            std::unordered_map<uint64_t, Mix> color;
            std::unordered_map<uint32_t, Mix> shape; // parts whose mesh colour changed
            for (const FreshPaint& w : list) {
                const auto k = by_id.find(w.part);
                if (k == by_id.end() || !known(k->second->def)) continue;
                const parts::PartDef& d = *k->second->def;
                const bool half = (w.what & wire::kHalf) != 0;
                const uint16_t what = uint16_t(w.what & ~wire::kHalf);
                if (what == wire::kWhole) {
                    const bool both = !half && w.mine; // (a player's "whole" is both halves)
                    for (int i = half ? d.sc : 0; i < (half || both ? int(d.nsurf) : int(d.sc)); ++i) color[uint64_t(w.part) << 16 | uint16_t(i)].add(w.rgb, w.cover);
                } else if (what <= wire::kFaceMax) {
                    color[uint64_t(w.part) << 16 | uint16_t(half ? d.sc + what : what)].add(w.rgb, w.cover);
                }
                if ((what == wire::kWhole || what == wire::kBc) && !faces::is_plain(&d)) shape[w.part].add(w.rgb, w.cover);
            }
            for (const auto& [key, mix] : color) {
                const Comp& c = *by_id[uint32_t(key >> 16)];
                if (const int sf = int(key & 0xffff); sf < c.def->nsurf && !surf_covered(s.m, c, sf)) overlay_face(*o, s.m, c, sf, mix.rgb, mix.cover);
            }
            constexpr size_t kMaxPoly = 3000, kMaxShape = 3000;
            if (o->poly.size() > kMaxPoly) { // the nearest ones
                auto d2 = [&](const Overlay::Poly& p) { return std::pow(p.mid[0] - view.eye[0], 2) + std::pow(p.mid[1] - view.eye[1], 2) + std::pow(p.mid[2] - view.eye[2], 2); };
                std::nth_element(o->poly.begin(), o->poly.begin() + kMaxPoly, o->poly.end(), [&](const auto& a, const auto& b) { return d2(a) < d2(b); });
                o->poly.resize(kMaxPoly), cut = true;
            }
            for (const auto& [id, mix] : shape) {
                const Comp& c = *by_id[id];
                if (o->line.size() + c.def->nedge > kMaxShape) break;
                for (int e = 0; e < c.def->nedge; ++e) {
                    Overlay::Line l;
                    double a[3], b[3];
                    for (int k = 0; k < 3; ++k) a[k] = c.def->edge[e][k] / double(parts::kEdgeScale), b[k] = c.def->edge[e][3 + k] / double(parts::kEdgeScale);
                    to_world(s.m, c, a, l.a), to_world(s.m, c, b, l.b), l.rgb = mix.rgb, l.cover = mix.cover;
                    o->line.push_back(l);
                }
            }
        }
        made = std::move(o);
        k_at = GetTickCount64(), k_cost = ULONGLONG(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count());
    }
    std::lock_guard<std::mutex> lk(g_overlay_mu);
    g_overlay = made, g_overlay_until = GetTickCount64() + 500;
    g_overlay_on_build = hit != nullptr;
    if (hit) {
        double v[3] = {hit->p[0] * kVoxel, hit->p[1] * kVoxel, hit->p[2] * kVoxel};
        for (int r = 0; r < 3; ++r) g_overlay_hit[r] = s.m.anchor[r] * v[0] + s.m.anchor[4 + r] * v[1] + s.m.anchor[8 + r] * v[2] + s.m.anchor[12 + r];
    }
}
// The faces the next puff paints, outlined in the colour (dark ones in grey, or they couldn't be seen).
void can_ghost(const Replica& s, const View& view, Ghost& g) {
    const geo::Sym sym = cur_sym(&s);
    if (g_can && sym.mode) add_mirror_plane(g, s, sym);
    double o[3], d[3];
    FaceHit h;
    view_ray(s.m, view.eye, view.dir, o, d);
    const bool hit = g_can && face_ray(s.m, o, d, g_reach / kVoxel, h);
    publish_overlay(s, view, hit ? &h : nullptr);
    if (!hit) return;
    const uint32_t c = can_rgb(), r = c >> 16, gr = c >> 8 & 255, b = c & 255;
    const uint32_t abgr = r * 3 + gr * 6 + b < 700 ? 0xffa0a0a0 : 0xff000000 | b << 16 | gr << 8 | r;
    static std::vector<FaceHit> hits;
    puff(s.m, h, g_can_width, sym, hits, g_can_soft);
    for (const FaceHit& x : hits) {
        if (x.share < 0.15f) continue; // (only a haze)
        const Comp& p = s.m.comps[size_t(x.comp)];
        float q[8][3];
        const int n = g_can_width == kWhole || x.surf < 0 ? 0 : faces::polygon(p.def, x.surf, q);
        if (!n) add_part_outline(g, s.m.anchor, p.def, p.R, p.t, p.vp, abgr);
        for (int i = 0; i < n; ++i) {
            double w[2][3];
            for (int e = 0; e < 2; ++e) {
                const float* v = q[(i + e) % n];
                const double at[3] = {v[0], v[1], v[2]};
                to_world(s.m, p, at, w[e]);
            }
            add_line(g, w[0], w[1], abgr);
        }
    }
}

// ---- the colour panel ----
void load_palette() {
    if (g_pal_n.load()) return;
    auto hsv = [](double h, double s, double v) {
        auto f = [&](double n) {
            const double k = std::fmod(n + h / 60, 6);
            return uint32_t(std::lround(255 * (v - v * s * std::max(0.0, std::min({k, 4 - k, 1.0})))));
        };
        return f(5) << 16 | f(3) << 8 | f(1);
    };
    int n = 0;
    for (int i = 0; i < kPalCols; ++i) g_pal[n++] = hsv(0, 0, 1 - i / double(kPalCols - 1));
    for (int i = 0; i < kPalCols; ++i) g_pal[n++] = hsv(i * 30, 0.9, 0.95);
    for (int i = 0; i < kPalCols; ++i) g_pal[n++] = hsv(i * 30, 0.8, 0.45);
    for (int i = 0; i < kPalCols; ++i) g_pal[n++] = hsv(i * 30, 0.4, 0.95);
    // The game keeps the workbench's own colours in save.xml: <c><value r="254" g="211" b="97"/></c>, a missing one is 255.
    std::string x;
    FILE* f = nullptr;
    if (const std::wstring d = appdata_dir(); !d.empty() && !_wfopen_s(&f, (d + L"save.xml").c_str(), L"rb") && f) {
        char b[4096];
        for (size_t got; x.size() < (4u << 20) && (got = fread(b, 1, sizeof b, f)) > 0;) x.append(b, got);
        fclose(f);
    }
    const size_t a = x.find("<custom_colors>"), z = a == std::string::npos ? a : x.find("</custom_colors>", a);
    for (size_t at = a; z != std::string::npos && n < kPalMax && (at = x.find("<value", at)) < z;) {
        const size_t end = x.find('>', at);
        if (end >= z) break;
        const std::string tag = x.substr(at, end - at);
        uint32_t c = 0;
        for (const char* k : {" r=\"", " g=\"", " b=\""}) {
            const size_t v = tag.find(k);
            c = c << 8 | uint32_t(v == std::string::npos ? 255 : std::clamp(atoi(tag.c_str() + v + 4), 0, 255));
        }
        g_pal[n++] = c;
        at = end;
    }
    g_pal_n.store(n);
}
// One tick of the colour panel. Returns true if the digit or wheel was used here.
bool color_step(const std::vector<PanelEv>& evs, int digit, const std::vector<int>& skeys) {
    const int w = g_win_w.load(), h = g_win_h.load();
    if (w <= 0 || h <= 0) return false;
    char q[sizeof g_hex];
    {
        std::lock_guard<std::mutex> lk(g_search_mu);
        memcpy(q, g_hex, sizeof q);
    }
    size_t n = strlen(q);
    for (const int c : skeys) {
        if (c == -3) g_search_focus.store(false);
        else if (c == -2) n = 0;
        else if (c == -1) n = n ? n - 1 : 0;
        else if (n < 6 && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            q[n++] = char(c >= 'a' ? c - 32 : c), q[n] = 0;
            if (n == 6) set_color(g_can_slot, uint32_t(strtoul(q, nullptr, 16)));
        }
        q[n] = 0;
    }
    const Layout L = layout(w, h, 0);
    const ColorLayout C = color_layout(L, w);
    for (const PanelEv& e : evs) {
        if (!e.down) continue;
        const float x = float(e.x), y = float(e.y);
        const bool hex = in_hex(C, x, y);
        if (hex) n = 0, q[0] = 0;
        g_search_focus.store(hex);
        if (const int s = swatch_at(C, x, y); s >= 0) {
            set_color(g_can_slot, g_pal[s].load());
            set_panel(false);
            return true;
        }
        if (const int slot = slot_at(L, x, y)) light_color(slot);
    }
    {
        std::lock_guard<std::mutex> lk(g_search_mu);
        memcpy(g_hex, q, sizeof q);
    }
    if (digit)
        if (const int s = swatch_at(C, float(g_cur_x.load()), float(g_cur_y.load())); s >= 0) {
            light_color(digit), set_color(digit, g_pal[s].load());
            return true;
        }
    return false;
}
