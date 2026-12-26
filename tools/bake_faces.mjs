// Bakes src/faces_table.h: where each rom surface shape lies, for the spray can (face picking and overlays).
//   node tools/bake_faces.mjs [--swbuild DIR] [--rom DIR] [--out PATH]
//
// The game places a surface with one turn made of its orientation and rotation (exe 0x35d080, build 0x6b21ad68), so
// one polygon per shape number is enough for every surface of every part. The polygons come from SWBuild
// lib/blockgeom.mjs geometryFor, which cuts the 18 blocks, wedges and pyramids exactly and gives the surface index of
// every triangle. Each of those surfaces is turned back to the shape's own frame; all surfaces of one shape must then
// be the same polygon, or this stops. (For parts with a mesh SWBuild draws every slope as a square: not used here.)
// Also baked: which parts have no mesh, so that a ray through their empty half goes on.
import { pathToFileURL } from 'node:url';
import { readFileSync, writeFileSync } from 'node:fs';
import path from 'node:path';

const here = import.meta.dirname;
const args = process.argv.slice(2);
const opt = (name, def) => { const i = args.indexOf(name); return i < 0 ? def : args[i + 1]; };
const swbuild = opt('--swbuild', process.env.SWBUILD_DIR || '');
const rom = opt('--rom', process.env.STORMWORKS_ROM || 'C:/Program Files (x86)/Steam/steamapps/common/Stormworks/rom/data/definitions');
const out = opt('--out', path.join(here, '..', 'src', 'faces_table.h'));

const { geometryFor, familyOf } = await import(pathToFileURL(path.join(swbuild, 'lib', 'blockgeom.mjs')).href);
const defs = JSON.parse(readFileSync(path.join(swbuild, 'lib', 'blockdefs.json'), 'utf8'));
const table = readFileSync(path.join(here, '..', 'src', 'parts_table.h'), 'utf8');
// Rows of kParts: the stem, and the moving half's definition after the outline.
const parts = [...table.matchAll(/^    \{"([^"]+)", .*?_edge, (?:nullptr|"([^"]+)"), \{/gm)].map((m) => ({ stem: m[1], child: m[2] }));
const count = Number(/kPartCount = (\d+)/.exec(table)[1]);
if (parts.length !== count) throw new Error(`parts_table.h: read ${parts.length} of ${count} rows`);

// The game's turn (0x35d080), columns first: column 1 is the way the surface faces.
const COS = [1, 0, -1, 0], SIN = [0, 1, 0, -1];
function turn(o, rot) {
  const k = [3, 1, 0, 2, 1, 3][o], c = COS[k], s = SIN[k], cr = COS[rot], sr = SIN[rot];
  return o < 4 ? [cr * c, cr * s, -sr, -s, c, 0, sr * c, sr * s, cr]
               : [cr, s * sr, -c * sr, 0, c, s, sr, -s * cr, c * cr];
}
const back = (m, p) => [0, 1, 2].map((j) => m[3 * j] * p[0] + m[3 * j + 1] * p[1] + m[3 * j + 2] * p[2]);
const sub = (a, b) => a.map((x, i) => x - b[i]);
const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];

// Corners around the polygon, counter-clockwise seen from outside, lowest corner first.
function ordered(pts, n) {
  const mid = [0, 1, 2].map((k) => pts.reduce((a, p) => a + p[k], 0) / pts.length);
  const u = sub(pts[0], mid), w = cross(n, u);
  const ang = (p) => Math.atan2(dot(sub(p, mid), w) * Math.hypot(...u), dot(sub(p, mid), u) * Math.hypot(...w));
  const r = [...pts].sort((a, b) => ang(a) - ang(b));
  let lo = 0;
  r.forEach((p, i) => { if (String(p.map((x) => x + 9)) < String(r[lo].map((x) => x + 9))) lo = i; });
  return [...r.slice(lo), ...r.slice(0, lo)];
}

const shapes = new Map(); // shape -> { key, pts, n: how many surfaces agree }
for (const { stem } of parts) {
  if (!familyOf(stem)) continue;
  const g = geometryFor(stem);
  if (g.tier !== 'exact' || g.unmapped) throw new Error(`${stem}: no exact geometry`);
  defs[stem].surfaces.forEach(([o, rot, shape, ...cell], i) => {
    const pts = new Map();
    let n = null;
    const m = turn(o, rot);
    g.surfaceIndex.forEach((x, v) => {
      if (x !== i) return;
      const at = (a) => [0, 1, 2].map((k) => a[3 * v + k]);
      const p = back(m, sub(at(g.positions), cell).map((x4) => x4 * 4)); // quarters of a cell
      const q = p.map((x4) => Math.round(x4) + 0);
      if (p.some((x4, k) => Math.abs(x4 - q[k]) > 1e-4 || Math.abs(q[k]) > 2)) throw new Error(`${stem} surface ${i}: corner off the grid`);
      pts.set(String(q), q);
      n = back(m, at(g.normals));
    });
    if (pts.size < 3 || pts.size > 4) throw new Error(`${stem} surface ${i}: ${pts.size} corners`);
    const poly = ordered([...pts.values()], n), key = JSON.stringify(poly), had = shapes.get(shape);
    if (had && had.key !== key) throw new Error(`${stem} surface ${i}: shape ${shape} is ${key}, was ${had.key}`);
    if (had) ++had.n;
    else shapes.set(shape, { key, pts: poly, n: 1 });
  });
}
// Every shape a part of the table uses must be known (0 and 3 are open sides and pipe connectors: no face).
for (const { stem, child } of parts)
  for (const id of child ? [stem, child] : [stem])
    for (const s of defs[id].surfaces)
      if (s[2] !== 0 && s[2] !== 3 && !shapes.has(s[2])) throw new Error(`${id}: shape ${s[2]} is in no block, wedge or pyramid`);

const hasMesh = (id) => {
  const x = readFileSync(path.join(rom, `${id}.xml`), 'latin1');
  const from = x.indexOf('<definition');
  return /\bmesh_(data|0|1)_name="[^"]/.test(x.slice(from, x.indexOf('>', from)));
};
const plain = parts.filter((p) => !hasMesh(p.stem) && !(p.child && hasMesh(p.child))).map((p) => p.stem);

const most = Math.max(...shapes.keys());
const L = [
  "// Generated by tools/bake_faces.mjs from SWBuild's block geometry and the game's definitions. Do not edit by hand.",
  '#pragma once',
  '#include <cstdint>',
  '',
  'namespace faces {',
  '// Where a surface of each rom shape lies in its cell, before its orientation and rotation turn it (facing +y): quarters',
  '// of a cell from the centre, counter-clockwise from outside. n = 0: no visible face (0 open side, 3 pipe connector) or',
  '// a shape no part has.',
  'struct Shape { uint8_t n; int8_t p[4][3]; };',
  `inline constexpr int kShapes = ${most + 1};`,
  'inline constexpr Shape kShape[kShapes] = {',
];
for (let s = 0; s <= most; ++s) {
  const e = shapes.get(s);
  L.push(e ? `    {${e.pts.length}, {${e.pts.map((p) => `{${p}}`).join(',')}}}, // ${s}` : `    {0, {}}, // ${s}`);
}
L.push('};', '// Parts without a mesh: nothing there takes the main colour where they have no face.',
  'inline constexpr const char* kPlain[] = {', ...plain.map((s) => `    "${s}",`), '};', '} // namespace faces', '');
writeFileSync(out, L.join('\r\n'));
console.log(`${shapes.size} shapes from ${[...shapes.values()].reduce((a, e) => a + e.n, 0)} surfaces, all agree; ${plain.length} parts without a mesh; ${out}`);
