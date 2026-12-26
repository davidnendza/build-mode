#!/usr/bin/env python3
"""Bake src/props_table.h from tools/part_props.json: which settings each part has, as the game's Properties panel
shows them, and how a vehicle file holds them. (The json was read from the game and checked
against vehicle files.) Entries with "sure": false are left out.

    python tools/bake_props.py
"""
import json, os, re, sys
HERE = os.path.dirname(os.path.abspath(__file__))
table = open(os.path.join(HERE, '..', 'src', 'parts_table.h'), encoding='utf-8').read()
rows = re.search(r'kParts\[\w*\] = \{(.*?)\n\};', table, re.S).group(1)
stems = re.findall(r'^\s*\{"([^"]+)",', rows, re.M)
at = {s: i for i, s in enumerate(stems)}
cells = {}  # stem: (attrs, children, child stem, child attrs, child children) of parts_table.h
for row in re.findall(r'^\s*\{("[^"]+",.*)\},$', rows, re.M):
    f = re.findall(r'"(?:[^"\\]|\\.)*"|nullptr|\{[^}]*\}|[^,\s]+', row)
    un = lambda t: '' if t == 'nullptr' else t[1:-1].replace('\\"', '"')
    strs = [i for i, t in enumerate(f) if t.startswith('"')]
    k = next(i for i in strs[2:] if f[i - 1].endswith('_surf'))
    c = next(i for i, t in enumerate(f) if i > k + 1 and t.endswith('_edge')) + 1
    cells[un(f[0])] = (un(f[k]), un(f[k + 1]), un(f[c]), un(f[c + 3]), un(f[c + 4]))
assert len(cells) == len(stems)
# An instrument panel's rows that only some of its types have (the panel's code, exe_props.md)
WHEN = {'name': (1, 2, 3, 4, 5, 8, 11, 12, 13), 'channel': (1, 2, 3, 4, 5, 8, 11, 12, 13), 'mode_button': (3, 8), 'mode_backlight': (5,),
        'mode2': (5, 12, 13), 'rot_direction': (8, 13), 'rot_orientation': (4,), 'min': (1, 4), 'max': (1, 4)}
SKIP = {'ore_crabs': 'its bits are in two numbers', 'flag_category': 'only filters the list of flags'}
q = lambda s: '"' + str(s).replace('\\', '\\\\').replace('"', '\\"') + '"'
KIND = {'flag': 'flag', 'enum': 'choice', 'number': 'number', 'decimal': 'number', 'int': 'whole', 'text': 'text'}

defs, choices, use, left = [], [], [[] for _ in stems], []
index, pool = {}, {}
new = [[[c[0], c[1]], [c[3], c[4]]] for c in (cells[s] for s in stems)]  # attributes and elements a new part is written with; [1]: its moving half
KEEP = {'coal_level': 'the game says full, saved ones are empty', 'radar_sweep_limit': 'the panel writes 0.01 as soon as it opens'}
def same(a, b):
    if a == b: return True
    try: return float(a) == float(b)
    except ValueError: return a == b
def start(i, half, where, attr, n, both, add):
    """Part i starts with this setting at n. add: write it even if the part's saved text lacks it."""
    t = new[i][half]
    if where == 'o':
        m = re.search(r'(?:^|(?<= ))' + re.escape(attr) + r'="([^"]*)"', t[0])
        if m and not same(m[1], n): t[0] = t[0][:m.start(1)] + n + t[0][m.end(1):]
        elif not m and add: t[0] += (' ' if t[0] else '') + f'{attr}="{n}"'
        return
    m = re.search('<' + re.escape(where) + r'(?=[ /])([^>]*?) ?/>', t[1])
    names = ['text', 'value'] if both else attr.split(',')
    want = dict(zip(names, [n, n] if both else n.split(',')))
    if both and float(n) == 0: want = {'text': '0'}
    if not both and len(names) > 1: want = {a: v for a, v in want.items() if v != '0'}
    if m:
        had = dict(re.findall(r'([\w]+)="([^"]*)"', m[1]))
        key = 'value' if both else names[0]
        if all(same(had.get(a, '0'), want.get(a, '0')) for a in ([key] if both else names)): return
        had = {a: v for a, v in had.items() if a not in names} | want
        t[1] = t[1][:m.start()] + '<' + where + ''.join(f' {a}="{v}"' for a, v in had.items()) + '/>' + t[1][m.end():]
    elif add: t[1] += '<' + where + ''.join(f' {a}="{v}"' for a, v in want.items()) + '/>'
# No row in the panel, but a missing one is 0 and the sensor then sees nothing (constructors 0x4280b8, 0x41d169)
for stem, attr, n in (('radar_sonar', 'radar_fov', '0.1'), ('radar_sonar_small', 'radar_fov', '0.1'), ('radar_advanced_missile_laser', 'm_fov_x', '0.02'), ('radar_advanced_missile_laser', 'm_fov_y', '0.02')):
    start(at[stem], 0, 'o', attr, n, False, True)
# Attributes that count as 0 when they are missing, with no row in the panel for these parts, but the same value on every
# saved one: a fluid part without its filter takes no fluid. (Seen in 1,098 vehicles.)
# A part nobody saved goes by the saved ones of its type, if they all agree (leaving out those where players set it).
DEFS = os.environ.get('STORMWORKS_ROM', 'C:/Program Files (x86)/Steam/steamapps/common/Stormworks/rom/data/definitions') + '/'
def type_of(stem):
    m = re.search(r'<definition\b[^>]*? type="(\d+)"', open(DEFS + stem + '.xml', encoding='utf-8', errors='replace').read())
    return m and m[1]
saved = json.load(open(os.path.join(HERE, 'start_values.json'), encoding='utf-8'))
count = saved.pop('parts')
bodies = [(i, 0, s) for i, s in enumerate(stems)] + [(i, 1, cells[s][2]) for i, s in enumerate(stems) if cells[s][2]]
kind = {s: type_of(s) for s in {b[2] for b in bodies} | set(count) if os.path.exists(DEFS + s + '.xml')}
guessed = []
for attr, by in saved.items():
    sure, one = {}, {}
    for s, (n, have, values) in by.items():
        value, most = max(values.items(), key=lambda v: v[1])
        one[s] = value if most >= .99 * have else '' # ('': set by players)
        if have >= .9 * n and one[s]: sure[s] = value
    for i, half, s in bodies:
        if s in sure: start(i, half, 'o', attr, sure[s], False, True)
        elif not count.get(s) and kind.get(s) not in (None, '0'):
            alike = {one.get(o) for o in count if kind.get(o) == kind[s]} - {''}
            if len(alike) == 1 and None not in alike: start(i, half, 'o', attr, next(iter(alike)), False, True); guessed.append(f'{s} {attr}')
start(at['steam_coal_hopper'], 0, 'o', 'ore_filter', '-1', False, True) # (many players switch ores off on this one)
halves = {}
for s in stems:
    if cells[s][2]: halves.setdefault(cells[s][2], []).append(at[s])
entries = []
given = json.load(open(os.path.join(HERE, 'part_props.json'), encoding='utf-8'))
for e in given if isinstance(given, list) else given['settings']:
    block = (e.get('group') or '').split(' / ')[-1]  # the panel's heading, where the label alone doesn't say which one it is
    if block == 'Composite Channels': e['label'] = 'Composite Channel ' + e['label']
    elif re.match(r'(Axis|Hotkey|Instrument) \d+$|Trigger$', block) and not e['label'].startswith(block): e['label'] = block + ' ' + e['label']
    by = e.get('def_by_part')
    if by: entries += [{**e, 'def': d, 'key': f"{e['key']}_{d}", 'parts': [p for p in e['parts'] if by[p] == d]} for d in sorted(set(by.values()))]
    else: entries.append(e)
odd = []
for e in entries:
    if e['key'] in SKIP: left.append(f"{e['key']} ({SKIP[e['key']]})"); continue
    # What the workbench gives a new part: `new`, else what a missing one means. PartDef has what most saved ones hold, which
    # players may have set; that is put right too, unless the workbench's value isn't certain (KEEP).
    if e.get('sure', True) and e['kind'] != 'text' and not e.get('bits') and 'bit' not in e and '/' not in e['where'] and e['key'] not in KEEP:
        said = e.get('new') is not None
        n = e['new'] if said else e.get('def')
        n = n if isinstance(n, str) else '%g' % n
        for half, where in ((0, [at[p] for p in e['parts'] if p in at]), (1, [i for p in e['parts'] for i in halves.get(p, [])])):
            for i in where: start(i, half, e['where'], e['attr'], n, bool(e.get('both_attrs')), said and n != str(e.get('def')))
    who = [at[p] for p in e['parts'] if p in at]
    if not e.get('sure', True) or not who:
        left.append(e['key'])
        continue
    kind = KIND[e['kind']]
    opts = [(str(v), str(l)) for v, l in e.get('options') or []]
    if kind == 'flag':
        off, on = e.get('written') or ['0', '1']
        opts = [(str(off), 'Off'), (str(on), 'On')]
    assert kind not in ('flag', 'choice') or opts, e['key']
    child = e['where'] != 'o'
    outer, _, inner = e['where'].partition('/')
    bits = sum(1 << b for b in e.get('bits') or ([e['bit']] if 'bit' in e else []))
    attr = 'text' if e.get('both_attrs') else e['attr']
    if bits: opts = [('false', 'Off'), ('true', 'On')]
    lo, hi = e.get('min'), e.get('max')
    d = e.get('def')
    d = '' if d is None else str(d)
    if kind in ('flag', 'choice') and not bits and d not in [v for v, _ in opts]: odd.append(f"{e['key']}={d}")  # the panel says "not set"
    if kind in ('number', 'whole'): float(d)
    first = pool.setdefault(tuple(opts), len(choices))
    if first == len(choices): choices += opts
    index[e['key']] = len(defs)
    m = re.fullmatch(r'(display_\d)_(.+)', e['key'])
    when = [int(v) for v in e['show_when']['in']] if e.get('show_when') else WHEN.get(m.group(2)) if m else None
    defs.append(('{%s, %s, %s, %s, Kind::%s, %s, %s, %d, %d, %d, %r, %r, %r, %s, %s, 0x%xull, %s, %s, 0x%x, %s}', when and m.group(1) + '_type', (
        q(e['label']), q(outer if child else attr), q(attr), 'true' if child else 'false', kind, 'true' if e.get('both_attrs') else 'false',
        'true' if e.get('display') == 'percent' else 'false', int(e.get('maxlen') or 128), first, len(opts),
        float(lo if lo is not None else 0), float(hi if hi is not None and lo is not None else 0), float(e.get('step') or 0), q(d), q(inner) if inner else 'nullptr', bits, 'true' if bits and (e.get('mask') == 'i64' or d.startswith('-')) else 'false', '%d', sum(1 << w for w in when or ()), q(e['allowed']) if kind == 'text' and e.get('allowed') else 'nullptr')))
    for i in who: use[i].append(len(defs) - 1)
defs = [f % tuple(index[w] if x == '%d' else x for x in v) if w else f % tuple(-1 if x == '%d' else x for x in v) for f, w, v in defs]
flat, firsts = [], [0]
for u in use: flat += u; firsts.append(len(flat))
L = ['// Generated by tools/bake_props.py from tools/part_props.json. Do not edit by hand.', '#pragma once', '#include "parts_table.h"', 'namespace props {',
     'enum class Kind : uint8_t { flag, choice, number, whole, text }; // flag: choice 0 is off, 1 on',
     'struct Choice { const char *value, *label; };',
     '// name: the attribute of <o>, or (child) the element inside it that has the value in attr (both: and as a number in value=).',
     '// lo, hi: what the game lets you set (equal: anything). def: what a missing one means.',
     'struct Def { const char *label, *name, *attr; bool child; Kind kind; bool both, percent; uint16_t max, first, n; double lo, hi, step; const char* def;',
     '    const char* inner;  // the value is in this element inside that one',
     '    uint64_t bits; bool wide; // a switch that is these bits of a number (wide: 64 of them, signed)',
     '    int16_t when; uint32_t when_is; const char* allow; }; // shown while setting `when` holds one of the numbers whose bits are set in when_is (-1: always)',
     '    // allow: the only signs the text box takes (null: any it can hold)',
     'inline constexpr Choice kChoices[] = {']
L += ['    {%s, %s},' % (q(v), q(l)) for v, l in choices] + ['    {"", ""}};', f'inline constexpr int kDefCount = {len(defs)};', 'inline constexpr Def kDefs[] = {']
L += ['    ' + d + ',' for d in defs] + ['};', '// kParts[i] has the settings kUse[kFirst[i]] up to kUse[kFirst[i + 1]], in the panel\'s order.', 'inline constexpr uint16_t kUse[] = {']
for i in range(0, len(flat), 24): L.append('    ' + ', '.join(map(str, flat[i:i + 24])) + ',')
L += ['};', 'inline constexpr uint16_t kFirst[parts::kPartCount + 1] = {']
for i in range(0, len(firsts), 24): L.append('    ' + ', '.join(map(str, firsts[i:i + 24])) + ',')
old = [[[c[0], c[1]], [c[3], c[4]]] for c in (cells[s] for s in stems)]
fresh = [(i, h, *new[i][h]) for i in range(len(stems)) for h in (0, 1) if new[i][h] != old[i][h]]
if '-v' in sys.argv:
    print('by their type:', ', '.join(guessed))
    print('never saved:', ', '.join(s for _, _, s in bodies if not count.get(s)))
    for i, h, a, c in fresh: print(stems[i], h, '\n    was', *old[i][h], '\n    now', a, c)
L += ['};', '// What a new part is written with instead of PartDef::attrs / children (from saved vehicles), as the workbench does it:', '// those lack settings where a missing one means something else (an engine with no power, a radar that sees nothing), or', '// have what many players set.',
      'struct New { uint16_t part; bool half; const char *attrs, *children; };', 'inline constexpr New kNew[] = {']
L += ['    {%d, %s, %s, %s}, // %s' % (i, 'true' if h else 'false', q(a), q(c), stems[i]) for i, h, a, c in fresh]
L += ['};', '} // namespace props', '']
open(os.path.join(HERE, '..', 'src', 'props_table.h'), 'w', encoding='utf-8', newline='\r\n').write('\n'.join(L))
print('missing means none of the choices:', ', '.join(odd));
print(len(fresh), 'parts start with something else than PartDef has');
print(len(defs), 'settings on', sum(bool(u) for u in use), 'parts; most on one:', max(map(len, use)), '; left out:', ', '.join(left) or 'none')
