# Steam Audio

`snd_steam_audio 1` (the default) renders the game's sounds through Valve's Steam Audio
4.8.1 (`phonon.dll`, loaded at run time from the engine's `bin` folder):
occlusion and transmission through the level geometry, real-time reflections
for the loudest sources and the listener's room, sound paths around obstacles
through baked probes, and binaural output. With it off, or for sounds outside
`snd_steam_audio_scope`, the stock OpenAL path plays as before. It is
independent of the bodycam module.

The gunshot tails (`snd_indoor_tails`, `snd_npc_tails`) belong with it: a
recorded tail layer also plays its class's indoor take, crossfaded by how
enclosed the listener is, and an NPC's shot plays the recorded tails of its
weapon at the shooter.

## Settings menu

In a loaded game, open the ImGui overlay with the `rs_editor` console command,
then choose **Mods → Spatial Audio Overhaul**. The menu groups controls into
Spatial, Reverb, Gunfire, Quality and Diagnostics. Right-click a control to restore
its default value. The enable switch controls the spatial renderer; gunshot
tails and indoor shot boost also work with the original renderer.

Changes apply during play. Direction detail and HRTF changes take effect after
**Restart audio**. **Save settings** writes the current game configuration to
`user.ltx`; the acoustic debug overlay is a temporary setting and is not saved.

## Files

| Files | Contents |
| --- | --- |
| `gamedata/scripts/spatial_audio_imgui.script` | ImGui controls for spatial effects, reverb, gunfire, quality and debugging. |
| `src/xrSound/steam_audio.h`, `.cpp`, `steam_audio_config.cpp` | The engine hooks, settings, LTX configuration/material tables, voices' start and parameters, start and shutdown. `steam_audio_internal.h` holds what the module's files share. |
| `src/xrSound/steam_audio_gains.h` | Gains of the direct, path, reflection and room-reverb branches (engine-free). |
| `src/xrSound/steam_audio_mixer.cpp`, `_emitters.cpp` | The audio thread and its workers: voice rendering (direct, paths, propagation delay, echoes), the mix bus, the room reverb, and the reflection emitters (per object and per area). |
| `src/xrSound/steam_audio_simulation.cpp` | The simulation thread: direct sound, reflections and pathing, and the stand-in direct result a sound starts with. |
| `src/xrSound/steam_audio_scene.cpp` | The acoustic scene: level geometry and materials, doors, vehicles and bodies. |
| `src/xrSound/steam_audio_baked.cpp`, `steam_audio_bake_identity.h` | Baked level data: cache lookup and loading, regions; the cache identity (geometry and config hashes, region record) shared with the baker. |
| `src/xrSound/steam_audio_bake.*`, `steam_audio_bake_*.h`, `audio_cache_compress.*` | The level baker: probe placement and planning, the Steam Audio bake, the SAB1 writer. Engine-free; `steam_audio_bake_engine.cpp` feeds it from the game for `-steam_audio_bake`. |
| `src/xrSound/steam_audio_local.cpp` | Engine-traced propagation extras: wall thickness, ground, wind, distant echoes, baked-path endpoint coverage. |
| `src/xrSound/steam_audio_debug.cpp` | Statistics, the stuck-thread log, the debug overlay's snapshot. |
| `src/xrSound/steam_audio_loudspeaker.h` | Source-side PA presence resonance, soft driver compression and high-frequency rolloff for Rostok broadcasts; causal filters with no extra queue. |
| `src/xrSound/steam_audio_physics.h`, `.inl` | Engine-free models Steam Audio lacks: transmission by thickness, ground effect, wind, near field, distant echoes, the delay line. Standard C++ only. |
| `src/xrSound/steam_audio_probe_grid.h` | Which baked probe spheres can contain a point; engine-free, tested natively. |
| `src/xrSound/steam_audio_cache.h`, `audio_cache_decompress.*` | The SAB1 container reader and the delta/Zstd batch decoder (engine-free, tested natively). |
| `src/xrSound/steam_audio_slots.h` | Reflection emitter lifetime and voice stealing. |
| `src/xrSound/steam_audio_sources.h` | Which simulation source a world sound uses: one per object and class of sound, kept between its sounds, plus `SameAcousticPlace` reuse checks (engine-free, tested natively). |
| `src/xrSound/steam_audio_fft.h`, `_path_decode.h`, `_path_decode_sdk.h` | The headphone path decoder (magnitude least squares fit of the active HRTF). |
| `src/xrGame/steam_audio_console.cpp` | Console settings, the game material lookup for the level geometry, and the tracker that sends nearby NPCs (kept warm) and doors, gates and vehicles (as boxes) to the renderer. |
| `src/xrGame/gunfire_tails.*` | Indoor and NPC gunshot tails. |
| `src/xrEngine/steam_audio_debug.*` | Path overlay (`snd_steam_audio_debug 1`). |
| `gamedata/configs/mod_system_steam_audio.ltx` | Source lists, acoustic materials and their thickness and ground resistivity, directivity, bake settings, tail layers (`[steam_audio]`, `[steam_audio_materials]`, `[steam_audio_material_physics]`, `[steam_audio_directivity]`, `[steam_audio_bake]`, `[gunfire_tails]`). |
| `sdk/include/steamaudio/` | Steam Audio 4.8.1 headers (Apache 2.0, see `THIRD-PARTY-NOTICES.txt`). |

The core zip ships the patched `phonon.dll`. The pinned SDK patch, regression tests and
build instructions are in [tools/audio/sdk](../tools/audio/sdk/README.md).

## Baked level data

Paths around obstacles and the listener's room reverb come from data baked per
level ahead of play. The game's executable bakes a level when started with
`-steam_audio_bake <level>` (below) and quits without starting the engine.
The baker reads the level's collision model (`level.cform`, the same triangles
the game's acoustic scene is built from) and its AI map (`level.ai`), places
probes where a listener can stand (spacing from `[steam_audio_bake]`) and at
the fixed sounds in `configs\steam_audio_bake_sources.ltx`, adds the probes the geometry
needs so every floor sees one and routes stay short, then bakes paths and the
room reverb region by region. Large levels are planned in tiles on every CPU
thread. Then it picks a coarse path layer out of the same probes and bakes it
into a second file.

The engine loads `appdata\steam_audio_cache\<level>.bin` (a local rebuild)
first, then `gamedata\steam_audio\<level>.bin`, and `<level>.coarse.bin` from
the same places. Release caches ship as the
separate MO2 mod **Xray Monolith Bodycam Steam Audio Cache**. The file is a SAB1
container, version 3: delta-encoded path indices in checksummed Zstandard
frames, each probe's room reverb stored once. Versions 1 (reverb in every
region) and 2 (the pre-release LZO format) are rejected: bake them again.

Each cache records hashes of the acoustic mesh (every vertex, triangle and
acoustic material), of the AI map and of the bake settings
(`steam_audio_bake_identity.h`, shared by the engine and the baker). At load
the engine compares the format, SDK, geometry, settings and CRC; the AI-map
hash is provenance only. A level whose geometry or settings differ gets no
baked data, direct sound and traced reflections still work, and the log says
to bake it again.

Steam Audio keeps a table of probes squared per batch, so a level with more
than `max_probes` probes is split into overlapping regions. A sound finds a
path to the listener when both are in the listener's region. Only that
region's batch is in memory: when the listener enters another region, the load
thread reads it from the file and it replaces the old one; until then the old
region serves as far as its overlap reaches. The room reverb
(source and listener together) is baked at the same probes and replaces the
traced room reverb wherever the listener stands within one
(`snd_steam_audio_baked_reverb 0` keeps it traced).

A blocked sound in another region (a loudspeaker across the base, a distant
gunfight) takes its path from the coarse layer instead: one batch over the
whole level, always in memory, paths only (`[steam_audio_bake_coarse]`). Its
probes are some of the regions': every region probe sees one within
`radius`, and where two do not see each other within `vis_range`, the region
probes on the shortest way between them join them. Rostok's layer has 1,143
probes in 350 KB; the largest, Zaton's, about 4,300 (`max_probes` stops a bake
that would need more). The room reverb ignores it: the patched SDK ([steam-audio-xray](https://github.com/asuparabekon/steam-audio-xray)) leaves batches
without baked reverb out of the reverb lookup (stock 4.8.1 reads another
batch's reverb with their probe indices and crashes).

### Bake your own map

Every stock GAMMA level ships baked. A custom level needs its own file:

1. In MO2, add an executable: the game's `AnomalyDX11AVX.exe` with the
   arguments `-steam_audio_bake <level>`, where `<level>` is the level's folder
   under `gamedata\levels` (for example `my_swamp`). Run it with your map mod
   enabled.
2. A console window shows the progress; the game itself does not start. It
   takes from minutes for a small level to hours for a big one, and needs a
   few GB of free memory. The room reverb, most of the work, runs on the
   graphics card when its driver provides OpenCL (Windows with an NVIDIA, AMD
   or Intel driver), otherwise on the CPU; under Proton it is always the CPU.
   The window closes when the bake ends.
3. The result is `appdata\steam_audio_cache\<level>.bin` and
   `<level>.coarse.bin`, and the game already uses them. To ship them, copy
   both into your mod's `gamedata\steam_audio`. No file means the bake failed:
   the log says why.

Bake again after changing the level's geometry or AI map; the game ignores a
file baked for other geometry. A level baked before the coarse layer existed
only needs `-steam_audio_bake_coarse <level>`: it writes `<level>.coarse.bin`
alone, in minutes rather than hours, and leaves `<level>.bin` as it is. The log (`appdata\logs`) has the same progress
lines, starting with `[STEAM-AUDIO-BAKE]`, and the reason when a bake fails.
A sound at a fixed place off the AI map (a radio on a shelf) gets its own
probe when its position is listed under its level's section in
`configs\steam_audio_bake_sources.ltx`, one `x, y, z` line each. The baker
moves it off the surface it sits on, as the game does.

## What a sound goes through

| Stage | Control | Behaviour |
| --- | --- | --- |
| Loudspeaker source | `snd_steam_audio_loudspeaker` (default 1, not saved) | Sounds under the `loudspeaker =` prefixes of `[steam_audio]` (the Rostok megaphone recordings) get a broad presence resonance and soft driver compression before propagation, so direct sound, reflections and paths carry the same PA character. Applies to broadcasts started after the change. |
| Travel time | `snd_steam_audio_propagation` | Every branch of a world sound (direct, reflections, room reverb, paths, echoes) is read from the voice's emission history distance / 343 m/s late; reflection responses start at the direct arrival. The delay gliding as the distance changes is the Doppler shift (1 + v/c). |
| Directivity | `[steam_audio_directivity]` | Speech and gunfire radiate forward from where their object faces (Steam Audio's weighted dipole, on the direct sound; shared reflection emitters stay omni). |
| Simulation sources | | An object's world sounds of one class (gunfire, its distant layers and tails, speech, explosions, the rest) share one Steam Audio source at its position, kept while they play and for 3 s after (at most 128). Each new shot of a burst starts on the direct sound and paths the source already has, instead of waiting for its first simulation. A source follows its newest sound. When a new sound's first trace crosses between clear (at least five of seven rays) and blocked (at most two), the source drops its results, or, if it is playing, leaves the sound a source of its own; that sound starts over from rays to the listener, with no path until its first pathing run. A sound with no object gets a source of its own. A source with no sound playing is not simulated. |
| Direct sound | `[steam_audio_material_physics]` | Steam Audio's volumetric occlusion; through a blocking wall, transmission by its thickness. The thickness model applies to every blocked source and can only muffle more than SDK transmission. |
| Paths | `snd_steam_audio_pathing` | Sound bends around obstacles along the baked probe routes. The patched SDK resolves the actual endpoint connections, removes visible probe detours and uses one route for distance, arrival direction and per-bend loss. A path is used only when both source and listener have visible probe coverage: in the listener's region for a source within it, else in the level's coarse layer. A route that a body, door or vehicle now blocks is dropped, with no search for a replacement; the routes through the other nearby probes still carry the sound. A source keeps its paths for up to a second while it, the listener and the doors and vehicles stay put; the others are found again every 133 ms, in the order they would be heard: a new far sound arrives distance / 343 m/s after it starts, so it can wait a run or two unheard. The headphone path decoder fits the active HRTF by magnitude least squares to keep directional high-frequency detail. |
| Outdoors | `snd_steam_audio_outdoor` | Far sounds dip over soft ground (two-ray model, Delany-Bazley; only the dip, the reflection itself is in the traced reflections) and carry less upwind. |
| Reflections | `snd_steam_audio_reflections`, `_full_voices` | The 32 loudest sounds and nearby NPCs have their own traced reflections; quiet sounds in another space share an area emitter (an 8 m cell and floor); the rest get the listener's room reverb. |
| Echoes | `snd_steam_audio_echoes` | Gunfire and explosions outdoors are thrown back by facades, cliffs and tree lines 40-600 m away (with the recorded tails only when they are off, `snd_steam_audio_keep_tails 0`). |
| Bodies | `snd_steam_audio_bodies` | NPCs and creatures within 25 m are soft boxes in the scene; a body is left out while its owner sounds. |
| Near field | `snd_steam_audio_near_field` | Within a metre the far ear is shadowed more. |
| Flat sounds | `snd_steam_audio_flat_stock` | The player's own sounds, music and stereo world sounds play on the stock path with no added latency; the player's own also feed the room reverb. |
| Output queue | `snd_steam_audio_queue` (default 2) | Steam Audio's mix is queued two 23 ms frames ahead (world sounds about 35 ms after the stock path). A near-underrun adds a frame at once, up to 4, until the mix next goes idle. |
| HRTF and order | `snd_steam_audio_hrtf` (a SOFA file), `snd_steam_audio_order` (1 or 2) | Read when Steam Audio starts. |

`snd_indoor_shot_boost` applies the same enclosure-dependent gain to the
player's dry shot and its recorded indoor tail; at full enclosure the default
is +5 dB. NPC positional tails and the outdoor-tail crossfade keep their levels.

Native tests for this module are in `tools/audio/tests/` and run with
`python3 tools/audio/run.py test --out "$RUN/tests"`.

## Console variables

`snd_steam_audio`, `_scope`, `_full_voices`, `_body_send`, `_doppler`,
`_reflections`, `_pathing`, `_direct_gain`, `_reflections_gain`,
`_pathing_gain`, `_rays`, `_bounces`, `_duration`, `_transition`,
`_keep_tails`, `_workers`, `_queue`, `_flat_stock`, `_gunfire_gain`, `_indoor_room`,
`_occlusion_samples`, `_occlusion_radius`, `_propagation`, `_outdoor`,
`_near_field`, `_bodies`, `_echoes`, `_hrtf`, `_order`, `_baked_reverb`,
`_loudspeaker`, `_stats`, `_debug`, `_dump`, `_status` (read only),
`_restart` (test only); `snd_indoor_tails`, `snd_npc_tails`,
`snd_indoor_shot_boost`. Each is described where it is declared:
`src/xrSound/steam_audio.h` (the `Settings`), `src/xrGame/gunfire_tails.h`
(the three tail commands) and `src/xrGame/steam_audio_console.cpp` (`_restart`).

## Hooks

The renderer is reached only through the calls below; a port copies the files
above and re-creates these. The table is generated from the source
(`python3 tools/bodycam-hooks.py --write`; `--check` fails when it is
out of date).

<!-- hooks:begin (generated by tools/bodycam-hooks.py) -->

16 engine files, 67 hook lines.

| Engine file | Hook lines | Functions that contain hooks |
| --- | ---: | --- |
| `src/xrEngine/GameMtlLib.h` | 1 | `(declarations)` |
| `src/xrEngine/imgui_base.cpp` | 2 | `(declarations)`, `xrayOpenInShellFn_Disabled` |
| `src/xrEngine/x_ray.cpp` | 7 | `(declarations)`, `WinMain_impl` |
| `src/xrGame/console_commands.cpp` | 2 | `(declarations)`, `CCC_RegisterCommands` |
| `src/xrGame/HudSound.cpp` | 5 | `(declarations)`, `HUD_SOUND_ITEM::LoadSound`, `HUD_SOUND_ITEM::DestroySound` |
| `src/xrGame/HudSound.h` | 4 | `(declarations)` |
| `src/xrGame/step_manager.cpp` | 2 | `(declarations)`, `CStepManager::material_sound::play_next` |
| `src/xrGame/WeaponMagazined.cpp` | 3 | `(declarations)`, `CWeaponMagazined::PlaySoundShot` |
| `src/xrSound/Sound.h` | 1 | `(declarations)` |
| `src/xrSound/SoundRender_Core.cpp` | 7 | `(declarations)`, `CSoundRender_Core::stop_emitters`, `CSoundRender_Core::restart_emitters`, `CSoundRender_Core::_restart`, `CSoundRender_Core::set_geometry_occ`, `CSoundRender_Core::play_no_feedback` |
| `src/xrSound/SoundRender_Core.h` | 5 | `(declarations)` |
| `src/xrSound/SoundRender_Core_Processor.cpp` | 5 | `(declarations)`, `CSoundRender_Core::update`, `CSoundRender_Core::render_update` |
| `src/xrSound/SoundRender_Core_StartStop.cpp` | 3 | `CSoundRender_Core::steam_audio_borrow_target`, `CSoundRender_Core::steam_audio_return_target` |
| `src/xrSound/SoundRender_CoreA.cpp` | 4 | `(declarations)`, `CSoundRender_CoreA::switch_device`, `CSoundRender_CoreA::_clear`, `CSoundRender_CoreA::update_listener` |
| `src/xrSound/SoundRender_Emitter_FSM.cpp` | 5 | `(declarations)`, `CSoundRender_Emitter::take_render_results`, `CSoundRender_Emitter::update_culling` |
| `src/xrSound/SoundRender_TargetA.cpp` | 11 | `(declarations)`, `CSoundRender_TargetA::_destroy`, `CSoundRender_TargetA::start`, `CSoundRender_TargetA::render`, `CSoundRender_TargetA::stop`, `CSoundRender_TargetA::rewind`, `CSoundRender_TargetA::update`, `CSoundRender_TargetA::fill_parameters`, `CSoundRender_TargetA::fill_block` |

<!-- hooks:end -->
