#!/usr/bin/env python3
"""Extract all enabled maps' acoustic inputs through the existing MO2/archive resolver."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import xrdb_extract as db

class AcousticInputs(set):
    def __contains__(self, name):
        return name == 'gamemtl.xr' or bool(re.fullmatch(r'materials\\.+\.ltx|levels\\[^\\]+\\level\.(ai|cform)', name))

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--gamma', type=Path, required=True)
    ap.add_argument('--profile', default='G.A.M.M.A')
    ap.add_argument('--out', type=Path, required=True)
    a = ap.parse_args()
    wanted = AcousticInputs(['level.ai', 'level.cform', 'gamemtl.xr', 'materials.ltx'])
    registry = db.resolve(db.mo2_tree(db.mo2_layers(str(a.gamma), a.profile), wanted), wanted)
    if 'gamemtl.xr' not in registry:
        raise ValueError('material library missing')
    a.out.mkdir(parents=True, exist_ok=True)
    records = {}
    for name, (kind, real, origin, entry) in sorted(registry.items()):
        if kind == 'loose':
            content = Path(real).read_bytes()
        else:
            content, valid = db.archive_read(real, entry[1], entry[2], entry[3], entry[4])
            if not valid:
                raise ValueError(f'archive CRC mismatch: {name}')
        digest = hashlib.sha256(content).hexdigest()
        path = a.out / name.replace('\\', '/')
        if path.exists():
            if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
                raise ValueError(f'existing input differs: {path}; use a new run')
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            temporary = path.with_suffix(path.suffix + '.tmp')
            temporary.write_bytes(content)
            temporary.replace(path)
        records[name] = dict(sha256=digest, bytes=len(content), origin=origin, source=real)
        print(name, len(content), flush=True)
        del content
    stale = [p for p in (a.out / 'materials').rglob('*.ltx') if str(p.relative_to(a.out)).replace('/', '\\') not in records]
    if stale:
        raise ValueError(f'{stale[0]} is no longer a game input; use a new run')
    levels = sorted({n.split('\\')[1] for n in records if n.startswith('levels\\')})
    complete = [n for n in levels if all(f'levels\\{n}\\level.{ext}' in records for ext in ('ai','cform'))]
    manifest = dict(profile=a.profile, levels=complete, incomplete=sorted(set(levels)-set(complete)), inputs=records)
    (a.out / 'inputs.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(f'{len(complete)} maps with both collision and navigation; incomplete={manifest["incomplete"]}', flush=True)

if __name__ == '__main__':
    main()
