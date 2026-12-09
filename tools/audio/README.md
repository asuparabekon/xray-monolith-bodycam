# Audio tools

Linux tools for the Steam Audio level baker and the sound module's native
regression tests. Mod makers bake from the game instead
([docs/STEAM_AUDIO.md](../../docs/STEAM_AUDIO.md#bake-your-own-map)). `$RUN`
below is an output directory outside the source tree; nothing here deploys into
the game.

`run.py` runs each step at low priority (CPU/IO weight 20, nice 15, idle I/O)
under a memory cap of 6 GiB or less (`--memory-mib`).

```sh
python3 tools/audio/run.py build --sdk-lib "$SDK_LIB" --out "$RUN/bin"
python3 tools/audio/run.py test --out "$RUN/tests" --baked "$RUN/l05_bar.bin"
```

`$SDK_LIB` holds the patched Linux `libphonon.so` ([sdk/README.md](sdk/README.md)).

## Baking from extracted files

`bake_level` runs the same baker as `-steam_audio_bake`
(`src/xrSound/steam_audio_bake.cpp`) on files instead of the game's file system:

```sh
"$RUN/bin/bake_level" "$DATA" gamedata/configs/mod_system_steam_audio.ltx l05_bar "$RUN/l05_bar.bin"
"$RUN/bin/bake_level" "$DATA" gamedata/configs/mod_system_steam_audio.ltx l05_bar "$RUN/probes.txt" --plan
"$RUN/bin/bake_level" "$DATA" gamedata/configs/mod_system_steam_audio.ltx l05_bar "$RUN/l05_bar.coarse.bin" --coarse
```

`$DATA` holds `gamemtl.xr`, `materials/*.ltx` (the game's loose material
overrides: `bake_level` refuses to bake when one changes a library material's `flag_passable` or
`flag_dynamic`, which decide the collision mesh; bake in the game then) and `levels/<level>/level.cform` and `level.ai`;
`extract_maps.py --gamma GAMMA_DIR --out DATA` extracts them for every enabled
map, resolving MO2 and archive priority. The config is read as written, without
the game's mod overrides. `--plan` writes the probes (`x y z radius`, game
coordinates) and bakes nothing; `--coarse` bakes only the coarse path layer;
`--both` writes `OUTPUT.bin` and `OUTPUT.coarse.bin` from one plan, like the game. Planning and paths use every CPU thread; the
room reverb goes to the first OpenCL GPU (Radeon Rays) and to the CPU when there
is none. The game's `phonon.dll` does the same on Windows; Proton's OpenCL sees
no GPU, so bakes there use the CPU, and this Linux tool is the fast way to bake
on Linux. Zaton plans in about a minute and 5 GB;
labx8 bakes in 33 s with the GPU (RTX 3080), 79 s without.

`fixed_sources.py --gamma GAMMA_DIR --out gamedata/configs/steam_audio_bake_sources.ltx`
rewrites the fixed sound sources from the game's data: static level sounds
(`level.snd_static`) and spawned objects with `ph_sound` logic or a radio or
loudspeaker model, and anomalies with an idle sound (`all.spawn`). The baker moves each off the surface it sits on
as the game's Clearance does (`SourceClearance`); `bake_level` reads the file
beside the config it is given. Rebake after regenerating it
(3,624 sources on 33 levels with GAMMA's 2026-12 data).

## Tests

`run.py test` covers reflection emitter lifetime, simulation source reuse, PCM
decoding, cache failure recovery, the probe planner, path decoding, geometry
input, probe regions, the probe sphere grid, the cache batch writer's bytes and
round trip, the cache decoder against a malformed-input corpus, and the archive
extractor's failure cases. `--baked FILE` also checks a real baked file's CRC,
layout and Zstd frames (Linux libzstd, SSE4.2).

`tests/audio_cache_sdk_test.cpp` loads a baked file's regions through a
supplied Steam Audio library and checks probe counts, the route batches' paths
and the reverb batches' reverb.
`tests/sdk_cancel_test.cpp` documents why nothing cancels a bake: the SDK 4.8.1
cancellation calls crash path workers (`SDK_UNSAFE_CANCEL=1` reproduces it in a
separate process). The `.lua` files are live game fixtures.

## Cache storage

Baked files are SAB1 container version 3: a header with the geometry, settings
and AI-map hashes (`src/xrSound/steam_audio_bake_identity.h`, the header the
engine checks a file with), per region its bounds, probes, route batch (paths)
and reverb batch, then a CRC32C. Each probe's room reverb is stored once, in its
home region's reverb batch: the first region, in file order, whose core holds it
(`FindHomes`; the coarse layer has none). Loading a region decodes its route
batch and the reverb batches of its probes' homes and copies each probe's reverb
in (`iplProbeBatchCopyBakedProbe`). Batches are Zstandard 1.5.7 frames at level 19, each checksummed,
with path-index vectors delta encoded without quantization. The runtime rejects version 1
(reverb in every region batch) and version 2 (pre-release LZO) files.

`src/xrSound/audio_cache_decompress.cpp` is the runtime decoder: it checks the
packet version, decoded size, ordered non-overlapping ranges, frame bounds and
Zstd errors before rebuilding the indices. `audio_cache_compress.cpp` validates
the SDK FlatBuffer and writes the delta packets; the baker decodes every batch
back and compares it with what Steam Audio wrote before appending it. The
vendored Zstd source and SDK serialization headers have their provenance and
licenses under `src/3rd party`.

## SDK route patch

The patched Steam Audio build, its regression tests and build steps are in
[sdk/README.md](sdk/README.md).
