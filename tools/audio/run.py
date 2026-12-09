#!/usr/bin/env python3
"""Native audio tools on Linux: build the level baker, run the regression tests. Low priority, memory capped."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
SOUND = REPO / 'src/xrSound'
COMPILE = ['g++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-msse4.2', '-pthread']


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--memory-mib', type=int, default=6144, help='hard cap, at most 6144 MiB')
    sub = parser.add_subparsers(dest='command', required=True)
    build = sub.add_parser('build', help='build bake_level against a patched Linux libphonon')
    build.add_argument('--sdk-lib', type=Path, required=True, help='folder holding the patched libphonon.so')
    build.add_argument('--out', type=Path, required=True)
    test = sub.add_parser('test', help='cache, geometry, planner and path-decoder regressions')
    test.add_argument('--out', type=Path, required=True)
    test.add_argument('--baked', type=Path, help='a baked level file to validate (delta, Zstd, CRC)')
    args = parser.parse_args(argv)
    if not 64 <= args.memory_mib <= 6144:
        parser.error('--memory-mib must be in 64..6144')
    args.out = args.out.resolve()
    if REPO == args.out or REPO in args.out.parents:
        parser.error('generated output belongs outside the source tree')
    args.out.mkdir(parents=True, exist_ok=True)
    prefix = ['systemd-run', '--user', '--scope', '--quiet', '-p', f'MemoryMax={args.memory_mib}M',
              '-p', 'MemorySwapMax=512M', '-p', 'CPUWeight=20', '-p', 'IOWeight=20',
              '--', 'nice', '-n', '15', 'ionice', '-c', '3']

    def run(command):
        subprocess.run(prefix + [str(x) for x in command], check=True, env={**os.environ, 'PYTHONDONTWRITEBYTECODE': '1'})

    if args.command == 'build':
        lib = args.sdk_lib.resolve()
        run(COMPILE + ['-I', REPO / 'sdk/include', '-I', REPO / 'sdk/include/steamaudio',
                       '-I', REPO / 'src/3rd party/steam_audio_serialization', HERE / 'bake_level.cpp',
                       SOUND / 'steam_audio_bake.cpp', SOUND / 'audio_cache_compress.cpp', SOUND / 'audio_cache_decompress.cpp',
                       '-L', lib, f'-Wl,-rpath,{lib}', '-lphonon', '-lzstd', '-o', args.out / 'bake_level'])
        return 0
    for name in ('audio_slots_test', 'audio_sources_test', 'audio_cache_test', 'probe_plan_test', 'path_decode_test',
                 'geometry_input_test', 'pcm_cache_test', 'probe_regions_test', 'probe_grid_test'):
        run(COMPILE + [HERE / 'tests' / (name + '.cpp'), '-o', args.out / name])
        run([args.out / name] + ([args.out / 'cache-fixture.bin'] if name == 'audio_cache_test' else []))
    name = 'audio_cache_decompress_test'
    run(COMPILE + [HERE / 'tests' / (name + '.cpp'), SOUND / 'audio_cache_decompress.cpp', '-lzstd', '-o', args.out / name])
    run([args.out / name, '--generate', args.out / 'decoder-cases.bin'])
    name = 'audio_cache_append_test'
    run(COMPILE + ['-I', REPO / 'src/3rd party/steam_audio_serialization', HERE / 'tests' / (name + '.cpp'),
                   SOUND / 'audio_cache_compress.cpp', SOUND / 'audio_cache_decompress.cpp', '-lzstd', '-o', args.out / name])
    run([args.out / name])
    if args.baked:
        name = 'audio_cache_bake_test'
        run(COMPILE + [HERE / 'tests' / (name + '.cpp'), SOUND / 'audio_cache_decompress.cpp', '-lzstd', '-o', args.out / name])
        run([args.out / name, args.baked.resolve()])
    run([sys.executable, '-B', HERE / 'tests/extract_test.py'])
    run([sys.executable, '-B', HERE / 'tests/fixed_sources_test.py'])
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
