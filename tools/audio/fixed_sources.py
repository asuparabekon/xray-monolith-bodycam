#!/usr/bin/env python3
"""Write gamedata/configs/steam_audio_bake_sources.ltx: every level's fixed sound sources, read from the game's own
data the way the engine sees it (xrdb_extract: MO2 profile over the Anomaly folder). Each source gets a probe at bake
time. The baker alone reads the file, so the game's system config stays small.

    fixed_sources.py --gamma GAMMA_DIR --out gamedata/configs/steam_audio_bake_sources.ltx [--profile G.A.M.M.A]

Sources:
- static level sounds: levels\\<level>\\level.snd_static (src/xrGame/level_sounds.cpp, SStaticSound::Load);
- spawned objects that play sound: logic with the ph_sound scheme (in the object's custom data or the cfg ltx it
  names), or a sound device model (MODELS). The Duty megaphone in Bar, for one, is driven by a script and has only
  ph_idle logic: its model is what marks it;
- anomalies whose section has an idle_sound (CCustomZone::Load). GAMMA's dynamic anomalies are spawned by script
  and are not in all.spawn.

Positions are the objects' origins, often on a wall or shelf; the baker moves each off the nearest surface
(steam_audio_bake.cpp, PlaceSeeds). Bake the levels again after regenerating.
"""
import argparse
import math
import re
import struct
import sys
from pathlib import Path

import xrdb_extract as db

MODELS = ('el_tehnika\\rupor', 'el_tehnika\\speakerphone', 'el_tehnika\\radiola', 'el_tehnika\\priemnik',
          'el_tehnika\\transiver', 'devices\\dev_fmradio')


def chunks(d, p=0, end=None):
    end = len(d) if end is None else end
    while p + 8 <= end:
        cid, size = struct.unpack_from('<II', d, p)
        if p + 8 + size > end:
            raise ValueError('chunk past its parent')
        yield cid & 0x7fffffff, p + 8, size
        p += 8 + size


def zstr(d, p):
    e = d.index(b'\0', p)
    return d[p:e].decode('cp1251', 'replace'), e + 1


def static_sounds(d):
    """(wav, x, y, z) of each level.snd_static entry."""
    for _, p, size in chunks(d):
        for cid, q, _ in chunks(d, p, p + size):
            if cid == 0:
                wav, q = zstr(d, q)
                yield (wav,) + struct.unpack_from('<3f', d, q)


def graph_levels(d, p):
    """Level name of each game graph vertex (all.spawn chunk 4, CGameGraph header, levels, 42-byte vertices)."""
    _, vertices = struct.unpack_from('<BH', d, p)
    q = p + 11 + 16
    count = d[q]
    q += 1
    names = {}
    for _ in range(count):
        name, q = zstr(d, q)
        q += 12
        names[d[q]] = name
        _, q = zstr(d, q + 1)
        q += 16
    return [names.get(struct.unpack_from('<I', d, q + 42 * i + 24)[0] & 0xff) for i in range(vertices)]


def spawn_objects(d):
    """dict(section, name, level, pos, angle, custom, visual) per all.spawn object (M_SPAWN packet, cse_alife_object,
    and cse_visual for physic objects)."""
    top = {cid: (p, s) for cid, p, s in chunks(d)}
    levels = graph_levels(d, top[4][0])
    p1, s1 = top[1]
    objects = {cid: (p, s) for cid, p, s in chunks(d, p1, p1 + s1)}[1]
    for _, p, s in chunks(d, objects[0], objects[0] + objects[1]):
        data = {cid: (q, n) for cid, q, n in chunks(d, p, p + s)}[1]
        q = {cid: (r, n) for cid, r, n in chunks(d, data[0], data[0] + data[1])}[0][0] + 4  # packet size, M_SPAWN
        section, q = zstr(d, q)
        name, q = zstr(d, q)
        pos = struct.unpack_from('<3f', d, q + 2)
        angle = struct.unpack_from('<3f', d, q + 14)
        q += 2 + 24 + 8
        flags, = struct.unpack_from('<H', d, q)
        q += 2
        version = 0
        if flags & 0x20:
            version, = struct.unpack_from('<H', d, q)
            q += 2
        q += (2 if version > 120 else 0) + (2 if version > 69 else 0)
        if version > 70:
            q += 2 + struct.unpack_from('<H', d, q)[0]
        q += (2 if version > 79 else 0) + 2
        vertex, = struct.unpack_from('<H', d, q)
        custom, q = zstr(d, q + 18)
        visual = zstr(d, q + 8)[0] if section in ('physic_object', 'physic_destroyable_object') else ''
        yield dict(section=section, name=name, pos=pos, angle=angle, custom=custom, visual=visual,
                   level=levels[vertex] if vertex < len(levels) else None)


class Matching(set):
    """Names matching a test, for a lookup whose names are not known ahead (xrdb_extract asks `name in wanted`)."""
    def __init__(self, test):
        super().__init__()
        self.test = test

    def __contains__(self, name):
        return self.test(name.lower())


def read_files(gamma, profile, wanted):
    """{lower-case virtual name: bytes} of the files in `wanted`."""
    registry = db.resolve(db.mo2_tree(db.mo2_layers(gamma, profile), wanted), wanted)
    out = {}
    for name, (kind, real, _, entry) in registry.items():
        if kind == 'loose':
            content = Path(real).read_bytes()
        else:
            content, valid = db.archive_read(real, entry[1], entry[2], entry[3], entry[4])
            if not valid:
                raise ValueError(f'archive CRC mismatch: {name}')
        out[name.lower()] = content
    return out


def loaded_ltx(files):
    """The system ltx files in the order CInifile loads them from configs\\system.ltx (src/xrCore/Xr_ini.cpp): each
    #include in place, an include with "*.ltx" listing like FS.file_list (the include text matched by PatternMatch
    against every file path below its folder, '*' spanning folders, by name); then the root's DLTX files
    mod_system_*.ltx, listed the same way, except those meant for a longer root (mod_system_a_ plus at least five
    characters when system_a.ltx is listed)."""
    names = sorted(files)
    base, mods = [], []

    def listed(folder, mask):
        match = re.compile(''.join('.*' if c == '*' else '.' if c == '?' else re.escape(c) for c in mask), re.S).fullmatch
        return [n for n in names if n.startswith(folder) and match(n[len(folder):])]

    def load(name, out):
        if name not in files or name in base or name in mods:
            return
        out.append(name)
        folder = name.rsplit('\\', 1)[0] + '\\'
        for line in files[name].decode('cp1251', 'replace').splitlines():
            m = re.match(r'\s*#include\s+"([^"]+)"', line)
            if m and '*.ltx' in m.group(1):
                for n in listed((folder + m.group(1)).rsplit('\\', 1)[0] + '\\', m.group(1)):
                    load(n, out)
            elif m:
                load((folder + m.group(1).replace('/', '\\')).lower(), out)

    load('configs\\system.ltx', base)
    longer = [n[len('configs\\'):-4] for n in listed('configs\\', 'system_*.ltx')]
    for n in listed('configs\\', 'mod_system_*.ltx'):
        short = n[len('configs\\'):]
        if not any(short.startswith(f'mod_{root}_') and len(short) >= len(root) + 10 for root in longer):
            load(n, mods)
    return base + mods


def zone_up(angle):
    """The object's up (XFORM().j) from its spawn angles: Fmatrix::setXYZ, i.e. setHPB(y, x, z)."""
    p, h, b = angle
    sh, ch, sp, cp, sb, cb = math.sin(h), math.cos(h), math.sin(p), math.cos(p), math.sin(b), math.cos(b)
    return (sp * sh * cb + ch * sb, cp * cb, sh * sb - sp * ch * cb)


def sections_with(texts, key):
    """Sections of the system ltx (texts in load order) that have `key`, their own or inherited, under CInifile's DLTX
    rules (Xr_ini.cpp): section names lower case, whitespace dropped from keys; plain sections first, then the overrides
    ![name] (of an existing section) and @[name] merged in; in either, keys add, !key deletes, [name]:a,!b adds parent
    a and removes b; !![name] removes a section after its children inherited from it. Within a pass CInifile settles a
    key or parent list set by several files by include depth (SortAndFilterSection); this does not, so it refuses
    that, and list edits of `key` (<key, >key), wherever they could decide whether a section has `key`."""
    passes, deleted = ([], []), set()
    header = re.compile(r'^(!!|!|@)?\[([^\]]+)\]\s*(?::\s*(.*))?$')
    for file, text in enumerate(texts):
        events = None
        for line in text.splitlines():
            line = line.split(';', 1)[0].split('//', 1)[0].strip()
            m = header.match(line)
            if m and m.group(1) == '!!':
                deleted.add(m.group(2).strip().lower())
                events = None
            elif m:
                events = passes[1 if m.group(1) else 0]
                events.append((file, m.group(1) or '', m.group(2).strip().lower(), m.group(3) or ''))
            elif events is not None and line and not line.startswith('#'):
                events.append((file, None, None, re.sub(r'\s', '', line.split('=', 1)[0]).lower()))
    own, parents, setters = {}, {}, {}
    keyed, ancestors = set(), {}  # sections that set `key`, and every parent listed, whatever order the edits take
    for number, events in enumerate(passes):
        section = None
        for file, marks, name, text in events:
            if marks is None:
                if section is not None:
                    bare = text.lstrip('!<>')
                    if bare == key:
                        setters.setdefault((number, section, key), set()).add(file)
                        keyed.add(section)
                        if text[0] in '<>':
                            raise ValueError(f'[{section}] edits the list {key}: not modelled')
                    (own[section].discard(bare) if text.startswith('!') else own[section].add(text))
                continue
            section = None if marks == '!' and name not in own else name  # CInifile drops an override of a missing section
            if section is None:
                continue
            own.setdefault(name, set())
            listed = parents.setdefault(name, [])
            edits = [x.strip().lower() for x in text.split(',') if x.strip()]
            if edits:
                setters.setdefault((number, name, ':'), set()).add(file)
            for p in edits:
                ancestors.setdefault(name, set()).add(p.lstrip('!'))
                if p.startswith('!'):
                    listed[:] = [q for q in listed if q != p[1:]]
                elif p not in listed:
                    listed.append(p)
    reach = {}

    def could(section, depth=0):  # has `key` under some order of the edits
        if section not in reach:
            reach[section] = depth < 32 and (section in keyed or any(could(p, depth + 1) for p in ancestors.get(section, ())))
        return reach[section]
    for number, section, what in setters:
        if len(setters[number, section, what]) > 1 and could(section):
            raise ValueError(f'[{section}] {"parents" if what == ":" else what} set by several files: depth order not modelled')
    memo = {}

    def has(section, depth=0):
        if section not in memo:
            memo[section] = depth < 32 and (key in own.get(section, ()) or any(has(p, depth + 1) for p in parents.get(section, ())))
        return memo[section]
    return {section for section in own if section not in deleted and has(section)}


def sources(gamma, profile):
    """{level: [(x, y, z), ...]}, sorted."""
    files = read_files(gamma, profile, Matching(lambda n: n == 'spawns\\all.spawn' or bool(re.fullmatch(r'levels\\[^\\]+\\level\.snd_static', n))))
    found = {}
    for name, content in files.items():
        if name.endswith('level.snd_static'):
            for _, x, y, z in static_sounds(content):
                found.setdefault(name.split('\\')[1], set()).add((x, y, z))
    objects = list(spawn_objects(files['spawns\\all.spawn']))
    cfg = re.compile(r'cfg\s*=\s*([^\s;]+)')
    names = {'configs\\' + m.group(1).lower() for o in objects for m in [cfg.search(o['custom'])] if m}
    configs = read_files(gamma, profile, names)
    system = read_files(gamma, profile, Matching(lambda n: n.startswith('configs\\') and n.endswith('.ltx')))
    sounding = sections_with((system[n].decode('cp1251', 'replace') for n in loaded_ltx(system)), 'idle_sound')
    for o in objects:
        logic = o['custom']
        m = cfg.search(logic)
        if m:
            logic += configs.get('configs\\' + m.group(1).lower(), b'').decode('cp1251', 'replace')
        if not o['level']:
            continue
        if o['section'].lower() in sounding:  # an anomaly: its sounds play on the ground it faces (CCustomZone::PlayOwnSound)
            found.setdefault(o['level'], set()).add(o['pos'] + zone_up(o['angle']))
        elif re.search(r'\bph_sound\b', logic) or any(model in o['visual'].lower() for model in MODELS):
            found.setdefault(o['level'], set()).add(o['pos'])
    return {level: sorted(points) for level, points in sorted(found.items())}


def write_file(path, found):
    """One section per level, one line per source: short lines, as the game's ini reader holds a line in a 4 KB buffer.
    Positions as exact float32 (.9g): a source 4 mm above a floor must not land on it."""
    lines = ['; Fixed sound sources per level, game coordinates "x, y, z", an anomaly\'s with its up "x, y, z, up x, up y, up z":',
             '; each gets a probe, moved off the surface it sits on. Generated by tools/audio/fixed_sources.py from the',
             '; game\'s data; do not edit by hand. Not part of a baked file\'s identity: bake the levels again after regenerating.']
    for level, points in found.items():
        lines += ['', f'[{level}]'] + [', '.join(f'{v:.9g}' for v in point) for point in points]
    path.write_bytes(('\r\n'.join(lines) + '\r\n').encode('cp1251'))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--gamma', required=True, help='the GAMMA folder (profiles\\, mods\\, ModOrganizer.ini)')
    ap.add_argument('--profile', default='G.A.M.M.A')
    ap.add_argument('--out', type=Path, required=True)
    a = ap.parse_args()
    found = sources(a.gamma, a.profile)
    write_file(a.out, found)
    print(f'{sum(map(len, found.values()))} sources on {len(found)} levels written to {a.out}')


if __name__ == '__main__':
    sys.exit(main())
