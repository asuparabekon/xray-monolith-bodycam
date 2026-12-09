"""Judges a rostok_steam_audio run: the engine log and the per-case Steam Audio mix dumps.

    python3 tools/audio/tests/steam_audio_report.py <out>/log.txt <dump-dir>

A dump is steam_audio_dump_<case>.raw (float32 stereo, 44.1 kHz) from the hold phase through the tail. Checks:
every Steam Audio case claimed the megaphone and is audible; the stock case claimed nothing; the side the sound
comes from matches the side the simulation put the source on; an occluded source is duller than an open one;
the tail decays instead of stopping; no underruns, no clicks; the audio thread stays inside its frame budget.
Every case rostok_steam_audio.lua defines must run, the pathing bake must finish, and a check that cannot be
evaluated fails instead of turning into a note.
"""

from array import array
from collections import deque
from pathlib import Path
import math
import re
import statistics
import sys

RATE = 44100
HOLD_S = 6
FRAME_MS = 1024 * 1000 / RATE
BAKED = 4 + 3  # snd_steam_audio_status: scene, mix bus and the baked pathing regions


def required_cases():
    """The case names rostok_steam_audio.lua runs, in its order."""
    names = ['warmup'] + [f'ring{a:03d}' for a in range(0, 360, 45)] + [f'far{a:03d}' for a in range(0, 360, 90)]
    names.append('inside_bar')
    for prefix in ('far270', 'inside_bar'):
        names += [f'{prefix}_paths_off', f'{prefix}_reflections_off'] + [f'{prefix}_paths_yaw{t:03d}' for t in range(0, 360, 90)]
    names += [f'open_paths_yaw{t:03d}' for t in range(0, 360, 90)]
    names += ['container_inside', 'container_inside_paths_off', 'container_inside_reflections_off', 'container_outside',
              'container_outside_reflections_off', 'near_front', 'near_turned_left', 'near_turned_right', 'stock']
    return names


def db(value):
    return 20 * math.log10(max(value, 1e-9))


def rms(samples):
    return math.sqrt(sum(s * s for s in samples) / len(samples)) if samples else 0.0


def analyse(path):
    hold = RATE * HOLD_S
    half_second = RATE // 2
    count = hold_count = difference_count = early_count = 0
    power = left_power = right_power = difference_power = early_power = max_jump = 0.0
    previous_left = previous_right = previous_mono = 0.0
    last = deque(maxlen=half_second)
    with path.open('rb') as stream:
        while data := stream.read(65536):
            if len(data) % 8:
                raise ValueError(f'{path}: truncated stereo float frame')
            samples = array('f')
            samples.frombytes(data)
            if sys.byteorder != 'little':
                samples.byteswap()
            for i in range(0, len(samples), 2):
                left, right = samples[i], samples[i + 1]
                if count:
                    max_jump = max(max_jump, abs(left - previous_left), abs(right - previous_right))
                previous_left, previous_right = left, right
                mono = (left + right) * 0.5
                if count < hold:
                    power += mono * mono
                    left_power += left * left
                    right_power += right * right
                    hold_count += 1
                    if count:
                        difference_power += (mono - previous_mono) ** 2
                        difference_count += 1
                    previous_mono = mono
                else:
                    if early_count < half_second:
                        early_power += mono * mono
                        early_count += 1
                    last.append(mono)
                count += 1
    level_rms = math.sqrt(power / max(hold_count, 1))
    return {
        'seconds': count / RATE,
        'level': db(level_rms),
        'balance': db(math.sqrt(right_power / max(hold_count, 1))) - db(math.sqrt(left_power / max(hold_count, 1))),
        'brightness': math.sqrt(difference_power / max(difference_count, 1)) / max(level_rms, 1e-9),
        'max_jump': max_jump,
        'tail_early': db(math.sqrt(early_power / max(early_count, 1))) - db(level_rms),
        'tail_late': db(rms(last) if len(last) >= half_second else 0) - db(level_rms),
    }


def parse_log(path):
    cases, current, stats = [], None, []
    for line in open(path, encoding='latin-1'):
        m = re.search(r'\[LIVE-CASE\] scenario=rostok_steam_audio(?:_container)? case=(\d+) name=(\S+)(.*)', line)
        if m:
            fields = dict(re.findall(r'(\w+)=(\S+)', m.group(3)))
            current = {
                'index': int(m.group(1)),
                'name': m.group(2),
                'fields': fields,
                'voices': [],
                'starts': 0,
                'phase': None,
            }
            cases.append(current)
            continue
        m = re.search(r'\[LIVE-PHASE\] scenario=rostok_steam_audio(?:_container)? case=\d+ phase=(\w+)', line)
        if m and current:
            current['phase'] = m.group(1)
        m = re.search(r'\[LIVE-FACING\].* dot=(\S+)', line)
        if m and current:
            current['facing'] = float(m.group(1))
        if '[STEAM-AUDIO] voice start' in line and current:
            current['starts'] += 1
            current.setdefault('lines', set()).add(line.split('voice start ')[1].split()[0])
        m = re.search(
            r'\[STEAM-AUDIO\] voice dist=(\S+) rel=(\S+),(\S+),(\S+) direct=(\d) occlusion=(\S+) '
            r'transmission=(\S+),(\S+),(\S+) air=\S+ pathing=(\d)',
            line,
        )
        if (
            m
            and current
            and current['phase'] == 'hold'
            and (' name=' + current['fields'].get('line', '<missing>')) in line
        ):
            current['voices'].append(
                {
                    'dist': float(m.group(1)),
                    'rel_x': float(m.group(2)),
                    'occlusion': float(m.group(6)),
                    'transmission_high': float(m.group(9)),
                    'pathing': int(m.group(10)),
                }
            )
        m = re.search(r'\[STEAM-AUDIO\] stats (.*)', line)
        if m:
            stats.append({k: float(v) for k, v in re.findall(r'(\w+)=(-?[\d.]+)', m.group(1))})
    text = open(path, encoding='latin-1').read()
    return cases, stats, text


def main():
    log, dumps = Path(sys.argv[1]), Path(sys.argv[2])
    cases, stats, text = parse_log(log)
    failures, notes = [], []

    def need(condition, what):
        if not condition:
            failures.append(what)

    need(bool(cases), 'scenario emitted case markers')
    need(
        any(c['fields'].get('steam') == '1' and not c['fields'].get('skipped') for c in cases),
        'at least one Steam Audio case ran',
    )
    scenes = list(re.finditer(r'\[STEAM-AUDIO\] scene (tris=.*)', text))
    scene = scenes[-1] if scenes else None
    need(scene, 'Steam Audio built the level scene')
    if scene:
        notes.append('scene ' + scene.group(1))
    need('! [STEAM-AUDIO]' not in text, 'no Steam Audio error lines')
    isolated = text.split('[LIVE-ISOLATION]', 1)
    if len(isolated) == 2:
        need(
            not any('[STEAM-AUDIO] voice start' in l and 'mega_duty_propaganda' in l for l in isolated[1].splitlines()),
            'natural propaganda restarted during the isolated fixture',
        )
    rows = []
    bakes = [int(m) for m in re.findall(r'\[LIVE-BAKE\] scenario=rostok_steam_audio status=(\d+)', text)]
    need(bool(bakes) and bakes[-1] >= BAKED, f'pathing bake finished (status {bakes[-1] if bakes else "not logged"}, '
         f'needs {BAKED})')
    for case in cases:
        if case['fields'].get('skipped'):
            failures.append(f"{case['name']}: no AI node at that spot, skipped")
            continue
        dump = dumps / f"steam_audio_dump_{case['index']}.raw"
        steam = case['fields'].get('steam') == '1'
        if not steam:
            need(case['starts'] == 0, f"{case['name']}: Steam Audio off but a voice started")
            continue
        need(
            case['starts'] >= 1 or case['name'] != 'warmup' and any(c['starts'] for c in cases[: cases.index(case)]),
            f"{case['name']}: no Steam Audio voice",
        )
        if not dump.exists():
            failures.append(f"{case['name']}: no dump")
            continue
        try:
            a = analyse(dump)
        except ValueError as error:
            failures.append(str(error))
            continue
        need(a['seconds'] >= HOLD_S, f"{case['name']}: capture shorter than the hold phase")
        v = case['voices']
        sim = (
            {key: statistics.median(x[key] for x in v) for key in ('dist', 'rel_x', 'occlusion', 'transmission_high')}
            if v
            else {}
        )
        sim['pathing'] = max((x['pathing'] for x in v), default=0)
        need(v, f"{case['name']}: no controlled-source simulation samples; the directional check cannot run")
        rows.append((case, a, sim))
        stripped = case['fields'].get('reflections') == '0' or case['fields'].get('pathing') == '0'
        # Every case with pathing on must be audible: at a blocked spot that is the sound going round.
        # Removing pathing behind an opaque obstacle is allowed to make the control quiet.
        need(
            case['fields'].get('pathing') == '0' or a['level'] > -60,
            f"{case['name']}: mix is silent ({a['level']:.1f} dBFS)",
        )
        need(a['max_jump'] < 0.5, f"{case['name']}: a sample jump of {a['max_jump']:.2f} full scale (click)")
        need(
            stripped or len(case.get('lines', ())) > 1 or a['tail_late'] < a['tail_early'] - 6,
            f"{case['name']}: the tail does not decay ({a['tail_early']:.1f} dB then {a['tail_late']:.1f} dB)",
        )
        if 'rel_x' in sim and abs(sim['rel_x']) > 0.5 and sim['occlusion'] > 0.5:
            need(
                abs(a['balance']) > 2 and (a['balance'] > 0) == (sim['rel_x'] > 0),
                f"{case['name']}: heard {a['balance']:+.1f} dB right of left, simulated side x={sim['rel_x']:+.2f}",
            )

    print(
        f"{'case':18} {'dist':>5} {'rel_x':>6} {'occl':>5} {'trans':>6} {'path':>4} {'level':>7} {'bal':>6} {'bright':>6} {'tail':>11}"
    )
    for case, a, sim in rows:
        print(
            f"{case['name']:18} {sim.get('dist', 0):5.1f} {sim.get('rel_x', 0):+6.2f} {sim.get('occlusion', 0):5.2f} "
            f"{sim.get('transmission_high', 0):6.3f} {sim.get('pathing', 0):4d} {a['level']:7.1f} {a['balance']:+6.1f} "
            f"{a['brightness']:6.3f} {a['tail_early']:5.1f}/{a['tail_late']:5.1f}"
        )
    ring = [
        (a, sim)
        for case, a, sim in rows
        if not case['name'].startswith(('near', 'warmup')) and sim.get('occlusion') is not None
    ]
    open_ = [a['brightness'] for a, sim in ring if sim['occlusion'] > 0.8]
    blocked = [a['brightness'] for a, sim in ring if sim['occlusion'] < 0.3]
    if open_ and blocked:
        need(
            statistics.mean(blocked) < statistics.mean(open_),
            f"occluded spots are not duller (brightness {statistics.mean(blocked):.3f} vs open {statistics.mean(open_):.3f})",
        )
    else:
        failures.append(f'{len(open_)} open and {len(blocked)} occluded spots: the dullness check needs both')
    # Propagation: what the paths add at the blocked spots, and where the path sound comes from.
    by_name = {case['name']: (a, sim) for case, a, sim in rows}
    ran = set(by_name) | {c['name'] for c in cases if c['fields'].get('steam') == '0' and not c['fields'].get('skipped')}
    for name in required_cases():
        need(name in ran, f'{name}: required case did not run or has no capture')
    for spot in ('far270', 'inside_bar', 'open'):
        sweep = [
            (int(name[-3:]), by_name[name][0]['balance']) for name in by_name if name.startswith(spot + '_paths_yaw')
        ]
        if len(sweep) == 4:
            sin_part = sum(b * math.cos(math.radians(t)) for t, b in sweep) / 2
            cos_part = sum(b * math.sin(math.radians(t)) for t, b in sweep) / 2
            azimuth = math.degrees(math.atan2(sin_part, cos_part))
            notes.append(
                f"{spot}: path sound comes from {azimuth:+.0f} deg off the straight line to the megaphone "
                f"(balance swing {math.hypot(sin_part, cos_part):.1f} dB; + = right of it)"
            )
        if spot != 'open' and spot in by_name and spot + '_paths_off' in by_name:
            full, off = by_name[spot][0]['level'], by_name[spot + '_paths_off'][0]['level']
            refl = by_name.get(spot + '_reflections_off', ({'level': float('nan')},))[0]['level']
            notes.append(
                f"{spot}: everything {full:.1f} dBFS, paths off {off:.1f} dBFS ({full - off:+.1f} dB from paths), "
                f"reflections off {refl:.1f} dBFS"
            )
    if 'container_inside' in by_name and 'container_inside_paths_off' in by_name:
        contribution = by_name['container_inside'][0]['level'] - by_name['container_inside_paths_off'][0]['level']
        notes.append(f'container: enabling pathing raises the controlled output by {contribution:.1f} dB')
        need(
            contribution > 3,
            f'container: pathing does not make the expected audible contribution ({contribution:.1f} dB)',
        )

    # The container: blocked and reverberant inside, compared with just outside its opening and the open street.
    # Full-minus-dry power is a comparison proxy, not isolated reverb energy: coherent cross terms remain.
    # Reverb-to-dry ratio: the reflections' power (everything minus reflections off) over the dry power.
    def reverb_to_dry(full, dry):
        if full not in by_name or dry not in by_name:
            return None
        p_full, p_dry = 10 ** (by_name[full][0]['level'] / 10), 10 ** (by_name[dry][0]['level'] / 10)
        return 10 * math.log10(max(p_full - p_dry, 1e-12)) - 10 * math.log10(p_dry)

    inside_rd = reverb_to_dry('container_inside', 'container_inside_reflections_off')
    outside_rd = reverb_to_dry('container_outside', 'container_outside_reflections_off')
    street_rd = reverb_to_dry('near_front', 'open_paths_yaw000')
    if inside_rd is not None:
        inside = by_name['container_inside']
        fmt = lambda v: 'n/a' if v is None else f'{v:+.1f} dB'
        notes.append(
            f"container inside: {inside[0]['level']:.1f} dBFS, occlusion {inside[1].get('occlusion', float('nan')):.2f}, "
            f"brightness {inside[0]['brightness']:.3f}; reverb-to-dry {fmt(inside_rd)} "
            f"(just outside {fmt(outside_rd)}, open street {fmt(street_rd)})"
        )
        if street_rd is not None:
            need(
                inside_rd > street_rd + 3,
                f"the container is not more reverberant than the street "
                f"(reverb-to-dry {inside_rd:+.1f} dB inside, {street_rd:+.1f} dB on the street)",
            )
    elif 'LIVE-CONTAINER] scenario=rostok_steam_audio found=0' in text:
        failures.append('the container was not found near the megaphone')
    if stats:
        worst = max(s.get('audio_max_ms', 0) for s in stats)
        need(worst < FRAME_MS, f"audio thread frame took {worst:.2f} ms (frame is {FRAME_MS:.1f} ms)")
        need(sum(s.get('underruns', 0) for s in stats) == 0, 'audio underruns')
        need(sum(s.get('bus_restarts', 0) for s in stats) == 0, 'the mix bus stopped while playing')
        notes.append(
            'cost: audio frame avg %.3f ms max %.3f ms, direct %.2f ms, reflections max %.1f ms, pathing max %.1f ms'
            % (
                statistics.mean(s['audio_ms'] for s in stats if s.get('audio_frames'))
                if any(s.get('audio_frames') for s in stats)
                else 0,
                worst,
                max(s.get('direct_ms', 0) for s in stats),
                max(s.get('reflections_ms', 0) for s in stats),
                max(s.get('pathing_ms', 0) for s in stats),
            )
        )
    else:
        failures.append('no [STEAM-AUDIO] stats lines')
    for note in notes:
        print('note:', note)
    for what in failures:
        print('FAIL:', what)
    print('rostok_steam_audio:', 'FAIL' if failures else 'PASS')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
