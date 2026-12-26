#!/usr/bin/env python3
"""Bake the Build Mode part table (src/parts_table.h) from the game's own part definitions.

    python tools/bake_parts.py [--rom DIR] [--saves DIR] [--swbuild DIR] [--out PATH]

Which parts: the game's workbench inventory rule (exe 0x676560, build 0x6b21ad68): every rom definition except flags & 0x20000000 (retired),
flags & 0x80 (second bodies, winch/hose ends, linear heads), flags & 0x800 and the id "microprocessor".
That is 702 parts on 1.15.33. Drawer = the category attribute (absent = 0, Blocks); order inside a drawer =
the display name compared case-insensitively byte by byte, id breaking ties. kParts is in that order.

Per part: voxels (a missing coordinate is 0, no voxels = one voxel at 0,0,0), surfaces (./surfaces only:
their count is <o sc=..>), mass, DLC (decided per type like exe 0x389380), and for the 21 parts with a
child_name the second body: its definition and voxel_location_child. The child's cells and surfaces are
appended to the parent's (shifted by the child offset: child cell = vp + R*Mir(t)*(at + child voxel)), so
occupancy, the attach rule and removal treat the pair as one part; make_xml writes the child as its own body.

Settings: the game reads a missing <o> attribute as the serializer default and keeps the constructor value
for a missing child element, which for many parts is not what a freshly placed part gets (fluid_filter 0 =
takes no fluid, max_force_scale 0 = no force, ...). So --saves (game-written vehicles, header has bodies_id=)
gives each part type the settings its saved instances nearly always carry: every <o> attribute and child
element (except colours, custom_name, r, sc, vp, logic_slots) present in at least 60% of the instances,
with its most common value. Parts never seen in a save get none (they still load).

Ghost outline: parts whose geometry (SWBuild lib/blockgeom.mjs via tools/export_part_edges.mjs) has at most
MAX_MESH_EDGES feature edges use it; the rest use the outline of their voxel cells (crease edges of the union,
collinear runs merged). Stored as int16 in 1/32 voxel units.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from xml.sax.saxutils import quoteattr
from collections import Counter, defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
SWBUILD = os.environ.get('SWBUILD_DIR', '') # another project, not in this repository
ROM_DEFS = os.environ.get('STORMWORKS_ROM', 'C:/Program Files (x86)/Steam/steamapps/common/Stormworks/rom/data/definitions')
SAVES = os.path.join(os.environ.get('APPDATA', ''), 'Stormworks', 'data', 'vehicles')

CATEGORIES = ['Blocks', 'Vehicle Control', 'Mechanics', 'Propulsion', 'Specialist Equipment', 'Logic', 'Displays',
              'Sensors', 'Decorative', 'Fluid', 'Electric', 'Jet Engines', 'Weapons', 'Modular Engines', 'Industry',
              'Windows']
EXCLUDE_FLAGS = 0x20000000 | 0x80 | 0x800
MAX_MESH_EDGES = 192   # a detailed part keeps its strongest mesh edges up to this many, twice that past 64 cells
MAX_EDGES = 1000
EDGE_SCALE = 32

# Hull building: the full block, the three wedge slopes (45 deg, 1:2, 1:4), the corner caps for the 45 deg and
# 1:2 slopes (pyramid = outside corner, inverse = inside corner), and one window.
DEFAULT_HOTBAR = ['01_block', '02_wedge', '05_wedge_2', '08_wedge_4', '03_pyramid', '04_invpyramid', '06_pyramid_2',
                  '07_invpyramid_2', 'window_1x1']

SKIP_O_ATTRS = {'r', 'sc', 'bc', 'bc2', 'bc3', 'ac', 'gc', 'gca', 'custom_name'}
SKIP_O_CHILDREN = {'vp', 'logic_slots'}
SETTING_SHARE = 0.6   # the value itself (not just the attribute) must be on this share of the type's saved parts
SETTING_MIN = 5       # and the type must have at least this many saved parts
# Free text and per-instance names: never a default, whatever the saves say.
SKIP_O_FREE_TEXT = ('property_text', 'audio_data', 'label', 'name', 'text_')
SD_ITEMS = set(range(31, 72)) | set(range(74, 79)) | set(range(150, 155))


def parse_xml(path):
    # The game's XML has attribute names that start with a digit (00="1"), which is not well-formed; prefix them.
    raw = open(path, 'rb').read()
    return ET.fromstring(re.sub(rb' (\d\w*)=', rb' a\1=', raw))


def unprefix(s):
    return re.sub(r' a(\d\w*)=', r' \1=', s)


def ival(a, k, d=0):
    try:
        return int(float(a.get(k, d)))
    except ValueError:
        return d


def dlc_of(a):  # exe 0x389380: 1 Search and Destroy, 2 Space
    t = ival(a, 'type')
    if t == 44 or (t == 32 and ival(a, 'inventory_default_item') in SD_ITEMS):
        return 1
    if (t == 16 and ival(a, 'logic_gate_subtype') == 62) or (t == 24 and ival(a, 'water_component_type') in (29, 31, 34)) \
            or (t == 45 and ival(a, 'flags') & 0x80000000) or (t == 47 and ival(a, 'rocket_type') == 2) or t == 60:
        return 2
    return 0


def pos_of(el):
    p = el.find('position')
    return tuple(ival(p.attrib, k) for k in 'xyz') if p is not None else (0, 0, 0)


def load_def(rom, stem):
    root = parse_xml(os.path.join(rom, stem + '.xml'))
    vel = root.findall('./voxels/voxel')
    vox = [pos_of(v) for v in vel] or [(0, 0, 0)]
    # Voxel flags: 0 marks a cell the part only keeps clear (a seat's leg and head room, a button's front), with no
    # solid of its own. Aiming goes through those cells (a part with no flagged cell at all is aimed at everywhere).
    fl = [ival(v.attrib, 'flags') for v in vel] or [1]
    aim = [1 if f or not any(fl) else 0 for f in fl]
    surfs = []
    se = root.find('surfaces')
    for s in (se.findall('surface') if se is not None else []):
        surfs.append((ival(s.attrib, 'orientation'), ival(s.attrib, 'rotation'), ival(s.attrib, 'shape')) + pos_of(s))
    child_at = None
    c = root.find('voxel_location_child')
    if c is not None:
        child_at = tuple(ival(c.attrib, k) for k in 'xyz')
    return root.attrib, vox, surfs, child_at, aim


def simplify_edges(segs, budget):
    """Mesh feature edges -> at most budget segments that still look like the part.

    The edges are joined into polylines (through vertices where exactly two edges meet and turn less than 60
    degrees), and each polyline is simplified by Douglas-Peucker with a growing tolerance until everything fits, so
    a round rim becomes fewer, longer chords instead of vanishing. If even the coarsest pass doesn't fit, whole
    polylines are kept by weight (length * fold), largest first, so what stays is connected outline, not scattered
    strokes."""
    import math
    def key(p):
        return (round(p[0], 3), round(p[1], 3), round(p[2], 3))
    edges = []
    for sg in segs:
        a, b = key(sg[:3]), key(sg[3:6])
        if a != b:
            edges.append((a, b, sg[6] if len(sg) > 6 else 90))
    if len(edges) <= budget:
        return [list(a) + list(b) for a, b, _ in edges]
    adj = defaultdict(list)
    for i, (a, b, _) in enumerate(edges):
        adj[a].append(i)
        adj[b].append(i)
    def other(i, v):
        a, b, _ = edges[i]
        return b if a == v else a
    def through(v):  # a polyline passes straight on through v
        ids = adj[v]
        if len(ids) != 2:
            return False
        p0, p1 = other(ids[0], v), other(ids[1], v)
        u = [v[k] - p0[k] for k in range(3)]
        w = [p1[k] - v[k] for k in range(3)]
        nu, nw = math.sqrt(sum(x * x for x in u)), math.sqrt(sum(x * x for x in w))
        return nu > 0 and nw > 0 and sum(u[k] * w[k] for k in range(3)) / (nu * nw) > 0.5  # under 60 degrees
    used = [False] * len(edges)
    chains = []  # (points, weight)
    for i0 in range(len(edges)):
        if used[i0]:
            continue
        used[i0] = True
        a, b, f = edges[i0]
        pts, weight = [a, b], math.dist(a, b) * min(f, 90) / 90
        for forward in (True, False):  # grow from the b end, then from the a end
            while True:
                v = pts[-1] if forward else pts[0]
                if not through(v):
                    break
                nxt = [i for i in adj[v] if not used[i]]
                if not nxt:
                    break  # closed loop
                i = nxt[0]
                used[i] = True
                q = other(i, v)
                weight += math.dist(v, q) * min(edges[i][2], 90) / 90
                if forward:
                    pts.append(q)
                else:
                    pts.insert(0, q)
        chains.append((pts, weight))
    def dp(pts, tol):  # Douglas-Peucker; a closed loop is split at its farthest point first
        if len(pts) < 3:
            return pts
        if pts[0] == pts[-1]:
            far = max(range(1, len(pts) - 1), key=lambda k: math.dist(pts[0], pts[k]))
            return dp(pts[:far + 1], tol)[:-1] + dp(pts[far:], tol)
        a, b = pts[0], pts[-1]
        ab = [b[k] - a[k] for k in range(3)]
        L2 = sum(x * x for x in ab)
        best, bi = -1.0, 0
        for k in range(1, len(pts) - 1):
            ap = [pts[k][j] - a[j] for j in range(3)]
            t = max(0.0, min(1.0, sum(ap[j] * ab[j] for j in range(3)) / L2)) if L2 > 0 else 0.0
            d = math.dist(pts[k], [a[j] + t * ab[j] for j in range(3)])
            if d > best:
                best, bi = d, k
        if best <= tol:
            return [a, b]
        return dp(pts[:bi + 1], tol)[:-1] + dp(pts[bi:], tol)
    for tol in (0.01, 0.03, 0.06, 0.1, 0.16, 0.25):  # voxel units (a cell is 1)
        simple = [(dp(pts, tol), w) for pts, w in chains]
        if sum(len(p) - 1 for p, _ in simple) <= budget:
            break
    out = []
    for pts, _ in sorted(simple, key=lambda c: -c[1]):
        if len(out) + len(pts) - 1 > budget:
            continue  # a smaller polyline may still fit
        out += [list(pts[k]) + list(pts[k + 1]) for k in range(len(pts) - 1)]
    return out


def voxel_hull_edges(cells):
    """Crease edges of the union of unit cubes centred on integer cells, collinear unit runs merged."""
    occ = set(cells)
    runs = defaultdict(list)  # (axis, a, b) -> list of positions along axis where a unit edge is a crease
    for axis in range(3):
        u, v = [k for k in range(3) if k != axis]
        cand = set()
        for c in occ:
            for du in (0, 1):
                for dv in (0, 1):
                    e = list(c)
                    e[u] += du
                    e[v] += dv
                    cand.add(tuple(e))  # edge corner (in cell-corner coords: corner = cell + offset - 0.5)
        for e in cand:
            around = []
            for du in (0, 1):
                for dv in (0, 1):
                    c = list(e)
                    c[u] -= du
                    c[v] -= dv
                    around.append(tuple(c) in occ)
            n = sum(around)
            # around order: (0,0) (0,1) (1,0) (1,1) offsets; flat when 0, 4 or two side by side
            flat = n in (0, 4) or (n == 2 and not (around[0] == around[3]))
            if not flat:
                runs[(axis, e[u], e[v])].append(e[axis])
    segs = []
    for (axis, a, b), ps in runs.items():
        u, v = [k for k in range(3) if k != axis]
        ps.sort()
        start = prev = ps[0]
        for p in ps[1:] + [None]:
            if p is not None and p == prev + 1:
                prev = p
                continue
            p0 = [0.0] * 3
            p1 = [0.0] * 3
            p0[axis], p1[axis] = start - 0.5, prev + 0.5
            p0[u] = p1[u] = a - 0.5
            p0[v] = p1[v] = b - 0.5
            segs.append(p0 + p1)
            if p is not None:
                start = prev = p
    return segs


def scan_saves(saves_dir):
    """Per part type: instance count, and Counters of <o> attribute values and child element XML."""
    n = Counter()
    attrs = defaultdict(lambda: defaultdict(Counter))
    kids = defaultdict(lambda: defaultdict(Counter))
    files = 0
    if not saves_dir or not os.path.isdir(saves_dir):
        return files, n, attrs, kids
    for f in sorted(os.listdir(saves_dir)):
        if not f.endswith('.xml'):
            continue
        path = os.path.join(saves_dir, f)
        with open(path, 'rb') as fh:
            if b'bodies_id=' not in fh.read(400):
                continue  # not written by the game
        try:
            root = parse_xml(path)
        except ET.ParseError:
            continue
        files += 1
        for body in root.iter('body'):
            comps = body.find('components')
            for c in (comps.findall('c') if comps is not None else []):
                stem = c.get('d', '01_block')
                o = c.find('o')
                if o is None:
                    continue
                n[stem] += 1
                for k, v in o.attrib.items():
                    if k not in SKIP_O_ATTRS:
                        attrs[stem][k][v] += 1
                for ch in o:
                    if ch.tag not in SKIP_O_CHILDREN:
                        kids[stem][ch.tag][unprefix(ET.tostring(ch, encoding='unicode').strip())] += 1
    return files, n, attrs, kids


def free_text(name):
    return any(t in name for t in SKIP_O_FREE_TEXT)


# A setting goes in only when one value is on most saved parts of the type: then it is what a freshly placed part
# carries (its constructor value, which the writer keeps because it differs from the serializer default), not a
# player's tuning. Values the saves disagree on are left out, so the part loads with the serializer default.
def settings_for(stem, n, attrs, kids):
    total = n.get(stem, 0)
    if total < SETTING_MIN:
        return '', ''
    a = []
    for k, vals in attrs[stem].items():
        name = unprefix(' ' + k)[1:]
        if free_text(name):
            continue
        v, c = vals.most_common(1)[0]
        if c >= SETTING_SHARE * total:
            a.append('%s=%s' % (name, quoteattr(v)))
    ch = []
    for tag, vals in kids[stem].items():
        if free_text(tag):
            continue
        v, c = vals.most_common(1)[0]
        if c >= SETTING_SHARE * total:
            ch.append(v)
    return ' '.join(a), ''.join(ch)


def c_str(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'


def sort_key(p):
    return (p['cat'], p['name'].lower().encode('latin-1', 'replace'), p['stem'])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rom', default=ROM_DEFS)
    ap.add_argument('--saves', default=SAVES)
    ap.add_argument('--swbuild', default=SWBUILD, help='SWBuild repo (lib/blockgeom.mjs gives the ghost outlines)')
    ap.add_argument('--out', default=os.path.join(HERE, '..', 'src', 'parts_table.h'))
    args = ap.parse_args()

    parts = []
    excluded = Counter()
    for f in sorted(os.listdir(args.rom)):
        if not f.endswith('.xml'):
            continue
        stem = f[:-4]
        a, vox, surfs, child_at, aim = load_def(args.rom, stem)
        flags = ival(a, 'flags')
        if flags & EXCLUDE_FLAGS or stem == 'microprocessor':
            excluded['flags' if flags & EXCLUDE_FLAGS else 'microprocessor'] += 1
            continue
        cat = ival(a, 'category')
        if not 0 <= cat < 16:
            sys.exit('%s: category %d' % (stem, cat))
        parts.append(dict(stem=stem, name=a.get('name', stem), cat=cat, mass=float(a.get('mass', '0') or 0), dlc=dlc_of(a),
                          vox=vox, aim=aim, surfs=surfs, child=a.get('child_name') or '', child_at=child_at))
    parts.sort(key=sort_key)
    print('%d parts (%s excluded)' % (len(parts), dict(excluded)))

    # Children: their own cells/surfaces, appended shifted by voxel_location_child.
    for p in parts:
        p['nvox_parent'] = len(p['vox'])
        p['nsurf_parent'] = len(p['surfs'])
        p['child_sc'] = 0
        if p['child']:
            if p['child_at'] is None:
                sys.exit('%s: child_name without voxel_location_child' % p['stem'])
            _, cv, cs, _, caim = load_def(args.rom, p['child'])
            ax, ay, az = p['child_at']
            p['vox'] = p['vox'] + [(x + ax, y + ay, z + az) for x, y, z in cv]
            p['aim'] = p['aim'] + caim
            p['surfs'] = p['surfs'] + [(o, r, sh, x + ax, y + ay, z + az) for o, r, sh, x, y, z in cs]
            p['child_sc'] = len(cs)

    files, n, attrs, kids = scan_saves(args.saves)
    print('saves: %d game-written files, %d components' % (files, sum(n.values())))
    seen = 0
    for p in parts:
        p['attrs'], p['kids'] = settings_for(p['stem'], n, attrs, kids)
        p['child_attrs'], p['child_kids'] = settings_for(p['child'], n, attrs, kids) if p['child'] else ('', '')
        seen += n.get(p['stem'], 0) > 0

    # Ghost outlines.
    tmp = os.path.join(tempfile.gettempdir(), 'bm_part_edges.json')
    stems = [p['stem'] for p in parts] + sorted({p['child'] for p in parts if p['child']})
    r = subprocess.run(['node', os.path.join(HERE, 'export_part_edges.mjs'), args.swbuild, tmp] + stems,
                       capture_output=True, text=True)
    mesh = {}
    if r.returncode == 0:
        mesh = json.load(open(tmp, encoding='utf-8'))
    else:
        print('export_part_edges.mjs failed, voxel outlines only:\n' + r.stderr[-2000:])
    n_mesh = 0
    for p in parts:
        segs = list(mesh.get(p['stem'], {}).get('segs', []))
        if segs and p['child']:  # the moving half too, where it sits
            kid = mesh.get(p['child'], {}).get('segs', [])
            if not kid:
                segs = []
            else:
                o = p['child_at']
                segs += [[s[0] + o[0], s[1] + o[1], s[2] + o[2], s[3] + o[0], s[4] + o[1], s[5] + o[2]] + s[6:] for s in kid]
        if segs:
            n_mesh += 1
            segs = simplify_edges(segs, MAX_MESH_EDGES * (2 if len(p['vox']) > 64 else 1))  # big parts: more detail
        else:
            segs = voxel_hull_edges(p['vox'])
        if len(segs) > MAX_EDGES:
            segs = segs[:MAX_EDGES]
        lim = 32767 / EDGE_SCALE
        for sg in segs:
            if any(abs(v) > lim for v in sg):
                sys.exit('%s: outline out of int16 range' % p['stem'])
        p['edges'] = [[int(round(v * EDGE_SCALE)) for v in sg] for sg in segs]

    out = []
    w = out.append
    w('// Generated by tools/bake_parts.py from the game\'s rom/data/definitions. Do not edit by hand.')
    w('//')
    w('// Component XML: <c d="ID" t="T"><o r="R" sc="N" attrs><vp x= y= z=/>children</o></c>')
    w('//   d   omitted when xml_d is nullptr (01_block); t omitted when 0 (no mirror)')
    w('//   r   nine ints, column-major (row i, col j = r[3*j+i]); always write it, because an')
    w('//       absent r means (0,0,1,-1,0,0,0,-1,0), not the identity')
    w('//   world cell = vp + R * Mir(t) * vox[i], Mir(t) = diag(t&1 ? -1:1, t&2 ? -1:1, t&4 ? -1:1)')
    w('// A part with a child (pivots, turrets, hinges, linear tracks): vox/surf hold the child\'s cells after the')
    w('// parent\'s (index >= nvox_parent), already shifted by child_at; the child is written as the only component')
    w('// of its own <body> at vp + R*Mir(t)*child_at with the same r and t.')
    w('// Faces: 0 +x, 1 -x, 2 +y, 3 -y, 4 +z, 5 -z, in the part\'s own frame.')
    w('#pragma once')
    w('#include <cstdint>')
    w('#include <string_view>')
    w('')
    w('namespace parts {')
    w('')
    w('inline constexpr int kCategoryCount = 16;')
    w('inline constexpr const char* kCategoryName[kCategoryCount] = {%s};' % ', '.join(c_str(c) for c in CATEGORIES))
    w('inline constexpr const char* kDlcName[3] = {"", "Search and Destroy DLC", "Space DLC"};')
    w('inline constexpr float kEdgeScale = %d.0f; // edge coordinates are voxel units * kEdgeScale' % EDGE_SCALE)
    w('')
    w('struct Surface {')
    w('    uint16_t voxel;  // index into PartDef::vox')
    w('    uint8_t face;    // 0 +x, 1 -x, 2 +y, 3 -y, 4 +z, 5 -z')
    w('    uint8_t shape;   // rom <surface shape>: 0 connection only, 1 full square, 2 triangle, others slopes')
    w('    uint8_t rot;     // rom <surface rotation>')
    w('};')
    w('')
    w('// Two halves of a list of cells as one (for the parts whose list would be too long for one array in the source).')
    w('template <size_t A, size_t B> struct Joined { int8_t cell[A + B][3]; };')
    w('template <size_t A, size_t B> constexpr Joined<A, B> join(const int8_t (&a)[A][3], const int8_t (&b)[B][3]) {')
    w('    Joined<A, B> r{};')
    w('    for (size_t i = 0; i < A + B; ++i)')
    w('        for (size_t k = 0; k < 3; ++k) r.cell[i][k] = i < A ? a[i][k] : b[i - A][k];')
    w('    return r;')
    w('}')
    w('')
    w('struct PartDef {')
    w('    const char* stem;           // definition file stem')
    w('    const char* xml_d;          // value for d=, nullptr = write no d attribute')
    w('    const char* name;           // display name (rom <definition name>)')
    w('    uint8_t cat;                // inventory drawer, index into kCategoryName')
    w('    uint8_t dlc;                // 0 none, 1 Search and Destroy, 2 Space (kDlcName)')
    w('    float mass;')
    w('    uint16_t sc;                // the parent\'s surface count, for <o sc=..>')
    w('    uint16_t nvox, nvox_parent; // all cells (parent then child), the parent\'s')
    w('    uint16_t nsurf;')
    w('    int8_t min[3], max[3];      // box of vox (local)')
    w('    const int8_t (*vox)[3];     // local cells, anchor (0,0,0) is the <vp> cell')
    w('    const uint8_t* face_mask;   // per voxel: bit f set = some surface on face f')
    w('    const uint8_t* full_mask;   // per voxel: bit f set = full square (shape 1) on face f')
    w('    const Surface* surf;')
    w('    const char* attrs;          // extra attributes for <o> ("" none): what saved parts of this type carry')
    w('    const char* children;       // extra child elements of <o>, after <vp/> ("" none)')
    w('    const uint8_t* mate_mask;   // per voxel: bit f set = a surface on face f that connects (any shape but the slope')
    w('                                // faces 6-8 and 21-66: the editor merge test 0x524700, shape 0 counts)')
    w('    uint16_t nedge;')
    w('    const int16_t (*edge)[6];   // ghost outline, local voxel units * kEdgeScale (x0 y0 z0 x1 y1 z1)')
    w('    const char* child;          // second body\'s definition, nullptr none')
    w('    int8_t child_at[3];')
    w('    uint16_t child_sc;')
    w('    const char* child_attrs;')
    w('    const char* child_children;')
    w('    const uint8_t* aim;         // per voxel: 1 = a solid cell you can aim at; 0 = room the part keeps clear')
    w('};')
    w('')

    total_vox = total_surf = total_edges = 0
    rows = []
    for p in parts:
        vox = p['vox']
        if max(abs(c) for v in vox for c in v) > 127:
            sys.exit('%s: voxel out of int8 range' % p['stem'])
        idx = {}
        for i, v in enumerate(vox):
            idx.setdefault(v, i)
        fm = [0] * len(vox)
        full = [0] * len(vox)
        mate = [0] * len(vox)
        aim = list(p['aim'])
        surf = []
        for o, rot, shape, x, y, z in p['surfs']:
            vi = idx.get((x, y, z))
            if vi is None:
                continue  # a surface off the part's cells (a few rom parts): nothing to attach to
            if not 0 <= o <= 5:
                sys.exit('%s: orientation %d' % (p['stem'], o))
            fm[vi] |= 1 << o
            aim[vi] = 1  # a cell with a surface is solid
            if shape == 1:
                full[vi] |= 1 << o
            if not (6 <= shape <= 8 or 21 <= shape <= 66):
                mate[vi] |= 1 << o
            surf.append((vi, o, shape, rot))
        mn = [min(v[a] for v in vox) for a in range(3)]
        mx = [max(v[a] for v in vox) for a in range(3)]
        cid = 'p_' + re.sub(r'\W', '_', p['stem'])
        total_vox += len(vox)
        total_surf += len(surf)
        total_edges += len(p['edges'])
        half = len(vox) if len(vox) * 3 <= 16384 else len(vox) // 2 # SWML publishes no array with more numbers than that
        cells = lambda v: '{%s}' % ','.join('{%d,%d,%d}' % c for c in v)
        if half == len(vox):
            w('inline constexpr int8_t %s_vox[][3] = %s;' % (cid, cells(vox)))
        else:
            w('inline constexpr int8_t %s_vox_1[][3] = %s;' % (cid, cells(vox[:half])))
            w('inline constexpr int8_t %s_vox_2[][3] = %s;' % (cid, cells(vox[half:])))
            w('inline constexpr auto %s_joined = join(%s_vox_1, %s_vox_2);' % (cid, cid, cid))
            w('inline constexpr const int8_t (&%s_vox)[%d][3] = %s_joined.cell;' % (cid, len(vox), cid))
        w('inline constexpr uint8_t %s_fm[] = {%s};' % (cid, ','.join(str(m) for m in fm)))
        w('inline constexpr uint8_t %s_full[] = {%s};' % (cid, ','.join(str(m) for m in full)))
        w('inline constexpr uint8_t %s_mate[] = {%s};' % (cid, ','.join(str(m) for m in mate)))
        w('inline constexpr uint8_t %s_aim[] = {%s};' % (cid, ','.join(str(m) for m in aim)))
        w('inline constexpr Surface %s_surf[] = {%s};' % (cid, ','.join('{%d,%d,%d,%d}' % s for s in surf) or '{0,0,0,0}'))
        w('inline constexpr int16_t %s_edge[][6] = {%s};' % (cid, ','.join('{%s}' % ','.join(str(v) for v in sg) for sg in p['edges']) or '{0,0,0,0,0,0}'))
        rows.append((p, cid, mn, mx, len(vox), len(surf)))
    w('')
    w('inline constexpr PartDef kParts[] = {')
    for p, cid, mn, mx, nv, ns in rows:
        xml_d = 'nullptr' if p['stem'] == '01_block' else c_str(p['stem'])
        ca = p['child_at'] or (0, 0, 0)
        w('    {%s, %s, %s, %d, %d, %sf, %d, %d, %d, %d, {%d,%d,%d}, {%d,%d,%d}, %s_vox, %s_fm, %s_full, %s_surf, %s, %s, %s_mate, %d, %s_edge, %s, {%d,%d,%d}, %d, %s, %s, %s_aim},' % (
            c_str(p['stem']), xml_d, c_str(p['name']), p['cat'], p['dlc'], repr(float(p['mass'])), p['nsurf_parent'], nv,
            p['nvox_parent'], ns, mn[0], mn[1], mn[2], mx[0], mx[1], mx[2], cid, cid, cid, cid, c_str(p['attrs']),
            c_str(p['kids']), cid, len(p['edges']), cid, c_str(p['child']) if p['child'] else 'nullptr', ca[0], ca[1], ca[2],
            p['child_sc'], c_str(p['child_attrs']), c_str(p['child_kids']), cid))
    w('};')
    w('inline constexpr int kPartCount = %d;' % len(rows))
    w('inline constexpr int kMaxEdges = %d; // most outline edges of any part' % max(len(p['edges']) for p in parts))
    w('inline constexpr int kMaxCells = %d; // most cells of any part (with its child)' % max(len(p['vox']) for p in parts))
    w('')
    w('// Default hotbar, slots 1-9.')
    for s in DEFAULT_HOTBAR:
        if s not in {p['stem'] for p in parts}:
            sys.exit('hotbar part %s is not in the catalog' % s)
    w('inline constexpr const char* kDefaultHotbar[9] = {%s};' % ', '.join(c_str(s) for s in DEFAULT_HOTBAR))
    w('')
    w('inline const PartDef* find(std::string_view stem) {')
    w('    for (const PartDef& p : kParts)')
    w('        if (stem == p.stem) return &p;')
    w('    return nullptr;')
    w('}')
    w('')
    w('}  // namespace parts')
    w('')

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, 'w', encoding='utf-8', newline='\n') as fh:
        fh.write('\n'.join(out))
    per_cat = Counter(p['cat'] for p in parts)
    print('per drawer:', ', '.join('%s %d' % (CATEGORIES[c], per_cat[c]) for c in range(16)))
    print('settings from saves for %d part types; mesh outlines %d, voxel outlines %d' % (seen, n_mesh, len(parts) - n_mesh))
    print('wrote %s: %d parts, %d cells, %d surfaces, %d outline edges, %d bytes' % (
        os.path.abspath(args.out), len(parts), total_vox, total_surf, total_edges, os.path.getsize(args.out)))


if __name__ == '__main__':
    main()
