// ---- moving a whole build (host side) ----
// Included by build_mode.cpp before host_request. Every part is stored relative to the anchor, so the build moves by
// moving that; all copies are then made anew there (Session::redo) and the old ones go as in any other respawn.

std::vector<std::array<double, 3>> people(const Host& h); // coop.inc: every player's character (its middle)

// The cells of the build, at m, that are inside another open build where that one is now. Its copies may still be at the
// place it was moved from, so cells_clash alone can miss it.
std::vector<Vox> builds_clash(const Session& s, const double m[16], const std::vector<Vox>& cells) {
    std::vector<Vox> out;
    std::vector<uint8_t> hit(cells.size());
    for (const auto& o : g_sessions) {
        if (o->id == s.id || o->m.comps.empty()) continue;
        const double* a = o->m.anchor;
        for (size_t i = 0; i < cells.size(); ++i) {
            double c[3];
            world_of_m(m, cells[i], c);
            for (int n = 0; n < 9 && !hit[i]; ++n) { // its middle and its corners (a bit inside: touching is fine)
                double p[3];
                for (int r = 0; r < 3; ++r) {
                    p[r] = c[r] - a[12 + r];
                    for (int k = 0; k < 3 && n; ++k) p[r] += m[4 * k + r] * ((n - 1) >> k & 1 ? 1 : -1) * (0.5 * kVoxel - 0.01);
                }
                Vox v{};
                for (int k = 0; k < 3; ++k) vset(v, k, int(std::floor(std::clamp(gizmo::dot(p, a + 4 * k) / kVoxel, -1e6, 1e6) + 0.5)));
                const auto it = o->m.occ.find(cell_key(v));
                hit[i] = it != o->m.occ.end() && o->m.comps[size_t(it->second.comp)].def->aim[it->second.vox];
            }
        }
    }
    for (size_t i = 0; i < cells.size(); ++i)
        if (hit[i]) out.push_back(cells[i]);
    return out;
}
// How much of a player's body (pos: 0.59 m above the feet) the build's solid cells would take, with the build at m.
int body_in_build(const Model& md, const double m[16], const double pos[3]) {
    int n = 0;
    for (double up : {-0.5, -0.3, -0.1, 0.1, 0.3, 0.5})
        for (int side = 0; side < 5; ++side) {
            const double p[3] = {pos[0] + (side == 1 ? 0.22 : side == 2 ? -0.22 : 0) - m[12], pos[1] + up - m[13], pos[2] + (side == 3 ? 0.22 : side == 4 ? -0.22 : 0) - m[14]};
            Vox c{};
            for (int k = 0; k < 3; ++k) vset(c, k, int(std::floor((p[0] * m[4 * k] + p[1] * m[4 * k + 1] + p[2] * m[4 * k + 2]) / kVoxel + 0.5)));
            const auto it = md.occ.find(cell_key(c));
            n += it != md.occ.end() && md.comps[size_t(it->second.comp)].def->aim[it->second.vox];
        }
    return n;
}
// Is there ground, a wall or the like in the way of the build going `dist` metres along `dir` (unit)? Rays from its
// front cells: those that go first, and others spread evenly (kMoveRays in all). Vehicles don't count here (cells_clash), players neither.
constexpr size_t kMoveRays = 400;
bool ground_in_way(uintptr_t app, const Session& s, const std::vector<Vox>& cells, const double dir[3], double dist, const std::vector<std::array<double, 3>>& who) {
    if (!g_ray_ok) return false;
    const double* m = s.m.anchor;
    std::unordered_set<uint64_t> has;
    for (const Vox& c : cells) has.insert(cell_key(c));
    std::vector<Vox> front;
    for (const Vox& c : cells) {
        Vox n = c;
        for (int k = 0; k < 3; ++k) vset(n, k, int(std::floor(vax(c, k) + dir[0] * m[4 * k] + dir[1] * m[4 * k + 1] + dir[2] * m[4 * k + 2] + 0.5)));
        if (n == c || !has.count(cell_key(n))) front.push_back(c);
    }
    if (front.size() > kMoveRays) {
        const auto ahead = [&](const Vox& c) { double p[3]; world_of_m(m, c, p); return gizmo::dot(p, dir); };
        std::nth_element(front.begin(), front.begin() + kMoveRays / 2, front.end(), [&](const Vox& a, const Vox& b) { return ahead(a) > ahead(b); });
        const size_t rest = front.size() - kMoveRays / 2;
        for (size_t i = 0; i < kMoveRays / 2; ++i) front[kMoveRays / 2 + i] = front[kMoveRays / 2 + i * rest / (kMoveRays / 2)];
        front.resize(kMoveRays);
    }
    for (const Vox& c : front) {
        double from[3], to[3], hit[3];
        world_of_m(m, c, from);
        for (int k = 0; k < 3; ++k) to[k] = from[k] + dir[k] * (dist + 0.25 * kVoxel); // (a quarter of a block in the ground is fine: a vehicle can rest so)
        for (int tries = 0; tries < 12; ++tries) {
            void* user = nullptr;
            if (!world_ray(app, from, to, hit, &user)) break;
            const bool person = std::any_of(who.begin(), who.end(), [&](const auto& p) { return std::hypot(p[0] - hit[0], p[2] - hit[2]) < 0.35 && hit[1] > p[1] - 0.5 && hit[1] < p[1] + 1.2; }); // (not the ground at their feet)
            if (!person && !vehicle_of_user(app + kAppScene, user)) return true;
            double left = 0;
            for (int k = 0; k < 3; ++k) from[k] = hit[k] + dir[k] * 0.02, left += (to[k] - from[k]) * dir[k];
            if (left <= 0) break;
        }
    }
    return false;
}
// Moves the build d blocks along its directions (gizmo::axes). Empty: done; else why not, and nothing changed.
std::string move_build(const Host& h, Session& s, const int d[3]) {
    int sum = 0;
    for (int k = 0; k < 3; ++k) {
        if (d[k] < -2 * gizmo::kMoveMax || d[k] > 2 * gizmo::kMoveMax) return "that is too far";
        sum += std::abs(d[k]);
        if (std::abs(s.moved[k] + d[k]) > gizmo::kMoveMax) return "a build can move " + std::to_string(gizmo::kMoveMax) + " blocks each way from where you opened it";
    }
    if (!sum) return "it is there already";
    double ax[3][3], by[3] = {}, m[16];
    gizmo::axes(s.m.anchor, ax);
    for (int k = 0; k < 3; ++k)
        for (int i = 0; i < 3; ++i) by[i] += ax[k][i] * d[k] * kVoxel;
    memcpy(m, s.m.anchor, sizeof m);
    for (int i = 0; i < 3; ++i) m[12 + i] += by[i];
    // What it is in already doesn't count (a vehicle that was pulled may touch others): it may get out, not further in.
    const std::vector<Vox> cells = solid_cells(s.m);
    const std::vector<uint32_t> own = all_groups(s);
    std::vector<Vox> now_in, then_in;
    if (const uint32_t v = cells_clash(h.app + kAppScene, m, cells, own, &then_in)) {
        cells_clash(h.app + kAppScene, s.m.anchor, cells, own, &now_in);
        if (now_in.empty() || then_in.size() > now_in.size()) return "another vehicle is in the way (" + std::to_string(v) + ")";
    }
    if (const size_t n = builds_clash(s, m, cells).size(); n && n > builds_clash(s, s.m.anchor, cells).size()) return "another build is in the way";
    const std::vector<std::array<double, 3>> who = people(h);
    for (const auto& p : who)
        if (body_in_build(s.m, m, p.data()) > body_in_build(s.m, s.m.anchor, p.data())) return "someone is standing in the way (or on it): step aside first";
    const double dist = std::sqrt(gizmo::dot(by, by)), dir[3] = {by[0] / dist, by[1] / dist, by[2] / dist};
    const auto key = [&](int by1) { return std::array<int, 3>{s.moved[0] + by1 * d[0], s.moved[1] + by1 * d[1], s.moved[2] + by1 * d[2]}; };
    const auto was = s.been.find(key(1)); // where it has stood with all these parts, it fits, however it rested there
    std::vector<uint32_t> ids;
    for (const Comp& c : s.m.comps) ids.push_back(c.id);
    std::sort(ids.begin(), ids.end());
    const bool stood = was != s.been.end() && std::includes(was->second.begin(), was->second.end(), ids.begin(), ids.end());
    if (!stood && ground_in_way(h.app, s, cells, dir, dist, who)) return "the ground or a wall is in the way";
    s.been[key(0)] = std::move(ids);
    if (!s.release_static) note_dynamic_copy(s.m.anchor + 12, false); // (respawn notes the new place)
    memcpy(s.m.anchor, m, sizeof m);
    for (int k = 0; k < 3; ++k) s.moved[k] += d[k];
    s.redo = true;
    mark_dirty(h, s);
    s.flush_now = s.dirty;
    swlog("session %u moved by (%d, %d, %d) blocks to (%.2f, %.2f, %.2f)", s.id, d[0], d[1], d[2], m[12], m[13], m[14]);
    return {};
}
