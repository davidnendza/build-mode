// Outline edges of each part, for Build Mode's ghost: run with node from anywhere.
//   node export_part_edges.mjs <SWBuild repo> <out.json> <stem> [<stem> ...]
// Reads the part's triangles from SWBuild lib/blockgeom.mjs geometryFor (block-local voxel units, cell size 1, cell
// centres on integers; surface triangles plus the detail meshes windows use) and keeps the feature edges: edges with
// one triangle (open border) or whose two triangles meet at more than 20 degrees. Coplanar seams are dropped. Each
// segment is [x0, y0, z0, x1, y1, z1, fold degrees] (180 for a border); the baker ranks them by fold and length.
import { pathToFileURL } from 'node:url';
import { writeFileSync } from 'node:fs';
import path from 'node:path';

const [repo, out, ...stems] = process.argv.slice(2);
const { geometryFor } = await import(pathToFileURL(path.join(repo, 'lib', 'blockgeom.mjs')).href);
const q = (v) => Math.round(v * 1000) / 1000;
const key = (p) => `${q(p[0])},${q(p[1])},${q(p[2])}`;
const cosLimit = Math.cos((20 * Math.PI) / 180);
const result = {};
for (const stem of stems) {
  const g = geometryFor(stem);
  const tris = [];
  const add = (pos) => { for (let i = 0; i + 8 < pos.length; i += 9) tris.push([pos.slice(i, i + 3), pos.slice(i + 3, i + 6), pos.slice(i + 6, i + 9)]); };
  add(g.positions || []);
  for (const d of g.details || []) add(d.positions || []);
  const edges = new Map(); // "a|b" -> {a, b, normals[]}
  for (const t of tris) {
    const u = [t[1][0] - t[0][0], t[1][1] - t[0][1], t[1][2] - t[0][2]];
    const v = [t[2][0] - t[0][0], t[2][1] - t[0][1], t[2][2] - t[0][2]];
    let n = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]];
    const len = Math.hypot(...n);
    if (len < 1e-9) continue; // degenerate
    n = n.map((x) => x / len);
    for (let k = 0; k < 3; ++k) {
      const a = t[k], b = t[(k + 1) % 3];
      const ka = key(a), kb = key(b);
      if (ka === kb) continue;
      const id = ka < kb ? `${ka}|${kb}` : `${kb}|${ka}`;
      if (!edges.has(id)) edges.set(id, { a: ka < kb ? a : b, b: ka < kb ? b : a, normals: [] });
      edges.get(id).normals.push(n);
    }
  }
  const segs = [];
  for (const e of edges.values()) {
    // The fold angle: 180 for an open border, else the largest angle between two of its triangles' normals
    // (back-to-back thin panels, |d| ~ 1, count as no fold).
    let fold = e.normals.length === 1 ? 180 : 0;
    for (let i = 0; i < e.normals.length; ++i)
      for (let j = i + 1; j < e.normals.length; ++j) {
        const d = e.normals[i][0] * e.normals[j][0] + e.normals[i][1] * e.normals[j][1] + e.normals[i][2] * e.normals[j][2];
        if (Math.abs(d) < cosLimit) fold = Math.max(fold, (Math.acos(Math.max(-1, Math.min(1, d))) * 180) / Math.PI);
      }
    if (fold > 0) segs.push([...e.a.map(q), ...e.b.map(q), Math.round(fold)]);
  }
  result[stem] = { tris: tris.length, segs };
}
writeFileSync(out, JSON.stringify(result));
for (const [s, r] of Object.entries(result)) console.log(s.padEnd(24), 'tris', String(r.tris).padStart(4), 'edges', r.segs.length);
