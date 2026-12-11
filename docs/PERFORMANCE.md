# Performance

---

## Intro

This engine cuts loading time and the frame hitches that GAMMA hits in play. Every change keeps
the game's output the same unless its section says otherwise, and most can be switched off from
the command line to compare against the original path.

The numbers come from one GAMMA install on Linux (Proton/DXVK, RTX 3080 10 GB, i5-12400F).
A load is timed from its start to the first gameplay frame after the loading screen closes,
not to the end of the loading bar. Windows machines will see different absolute times.

Some savings need the script patches from the
[GAMMA compatibility patch](https://github.com/asuparabekon/xray-monolith-bodycam-gamma-compatibility-patch/blob/main/docs/PERFORMANCE.md),
which has its own notes.

---

## Loading

| Change | What it does | Saving |
|---|---|---|
| THM reads | Reads small uncompressed archive entries directly instead of mapping a large range for each one. | Texture metadata stage 8.5–9.9 s to 2.8 s |
| Bump metadata | Finds a texture's bump map without loading the texture first. | 1.4–2.8 s per level load |
| Texture reuse between maps | On a level change, textures that the new map also uses and that still match the files on disk are kept. | 2.5 s into Jupiter, 6.9 s into Agroprom |
| Load-end memory scans | The automatic heap and address-space scans at the end of each load are opt-in. `stat_memory` still works. | 1.9 s on the first load, growing to 9.9 s by the sixth |
| Shared key pool | Animation keys and skinned vertices are deduplicated in a hashed table instead of a sorted vector that moved memory on every insert. | Animation setup on a first load 3.4 s to 1.8 s |

### Shader compiling

D3DCompile runs one shader per call on one core, and the stock engine compiles every shader missing from
the cache on the main thread as the boot first asks for it. With an empty cache a GAMMA start spent over
three minutes there with the window frozen.

- At device creation worker threads (all cores but two, at most eight) compile the shaders the previous
  start asked for, read from `appdata\shader_boot_list.ltx` (or the copy shipped in
  `gamedata\shaders\r3` on a fresh install), with the long lens and scope shaders first. The list names
  files only: a mod's changed source compiles fresh, a missing file is skipped, and a shader the start
  newly needs compiles as before and joins the next list.
- The main thread waits for all of them before the main menu, behind a screen that shows the progress,
  the shader currently being compiled, and keeps the window responsive, then writes their bytecode to the cache.
- A level load starts the scope shaders the same way and finishes them before the loading screen closes.

With an empty cache, renderer creation on a start went from 206 s to 68 s (6-core CPU, 197 shaders); a
start with a full cache is unchanged.

Smaller changes, not timed on their own:

- `file_list_open_ex` scans `$game_scripts$` once per process outside gameplay instead of on every
  call.
- The list of open files is indexed by name and reader instead of scanned on every open and close.
- An XML node with 16 or more children indexes them by name, so reading `map_spots` attributes no
  longer walks thousands of children per lookup.
- Precache frames stop after 12 frames in a row under 25 ms, instead of always running 60.
- Shader-cache checks read each include file once per process, `CInifile::line_exist` searches a
  section once instead of twice, DLTX matches plain mod file names without `std::regex`, and the
  animation lookups build their search string once instead of once per slot.

Scripts get two read-only `ini_file` queries that replace whole-config loops:
`sections_with_key(key)` returns the names of sections that have the key, in `section_for_each`
order, and `lines_with_key_prefix(prefix)` returns `{section, key, value}` for every matching line,
in `r_line` order. `cse_abstract:custom_data()` returns an object's raw custom data without
building the ini object that `spawn_ini()` creates.

| Switch | Restores |
|---|---|
| `-no_thm_random_reads` | the original THM reads |
| `-no_async_bump_metadata` | loading the texture to find its bump map |
| `-no_texture_transition_reuse` | releasing every texture on a level change |
| `-perf_load_memory_diag` | the load-end memory scans |
| `-fs_list_always_rescan` | rescanning the script folder on every listing |
| `-no_character_preload` | loading character profiles on demand |
| `-precache_full` | all 60 precache frames |

---

## Hitches in play

**Spawning.** A stalker costs about 13 ms to spawn, and A-Life often brings a whole squad online
in one frame. During play the engine now spawns for at most 4 ms per frame and keeps the rest
queued in order, so an item never spawns before its owner. Events sent to an object that is
still queued wait for it instead of being dropped. Loading screens spawn everything at once.
The worst frame in an NPC fight went from 48 ms to 31 ms.

**Character profiles.** The first squad spawn that needed a profile template used to load all
5,264 character profiles mid-game, a 220–250 ms stall about 17 s after a load. They now load
during the level load, on the main thread while the level loads on its own, so the load does not
get longer.

**Slot change callback.** `actor_on_changed_slot` used to fire for every NPC that swapped
weapons, although the callback has no owner argument and every GAMMA handler assumes the actor.
3DSS built a first-person model for each NPC weapon, 25–130 ms each and about 20 in a row after
a level load. It now fires only for the actor's inventory. The worst weapon-swap frame went from
70–83 ms to 47 ms.

**Inventory icons.** An item entering the actor's inventory creates its icon shader at once, the
same cached shader the inventory UI uses, so the icon atlases load with the level instead of on
the first inventory open. That first open went from 207 ms to 95 ms.

**Tutorial XML.** `ui\game_tutorials.xml` used to be parsed on the first tutorial of a session,
58–102 ms through the DXML hook. GAMMA starts a tutorial near the first campfire. With
`keypress_on_start off`, `game_loaded()` now preloads the XML at the point where the press-any-key
screen already did.

**Lua garbage collector.** LuaJIT finishes each collection cycle with an atomic step that the
frame waits for. In GAMMA it took a median of 18 ms because it walked all of the ~175,000 userdata
objects (every luabind handle) to find the dead ones with finalizers. An incremental pre-pass now
sorts userdata into live and possibly dead while the collector is still running in small steps,
so the atomic step only checks objects created since. One extra incremental round over the
`grayagain` list also leaves less for it to redo. Finalizer order is unchanged. The details are
in the comment above `UdPresep` in `src/3rd party/luajit-2/src/lj_gc.c`.

| 1080p, uncapped | Stock | Changed |
|---|---:|---:|
| Atomic step, median / worst | 18.1 / 38.4 ms | 1.1 / 3.8 ms |
| Frame time p99 / p99.9 | 26.2 / 36.3 ms | 19.5 / 25.0 ms |
| Lua heap, median | 72 MB | 76 MB |

---

## Frame time

A big GAMMA fight is limited by two threads. The main thread updates the world and then submits
the frame, while the game thread runs AI and Lua next to it. Both have to fit in 16.7 ms for 60 fps.
These changes take work off both. Numbers are frames over 20 ms in the Jupiter test fights, with
the old and new path switched every 10–15 s in one session, at 1440p with the 60 fps cap.

**Tree instancing.** Trees, bushes and props that share a mesh used to draw one call per
instance. They now draw as one instanced call through an `_inst` twin of the vertex shader. A pass
without a fitting twin keeps the old draw. On the Agroprom walk, draw calls per frame went from
3,297 to 1,628. Switch: `r__tree_inst 0|1`.

**Shadows recorded on a worker.** The sun cascades and the shadowed lamps used to be drawn on the
main thread after the G-buffer. A worker thread now records their draws into D3D11 command lists
while the main thread draws the G-buffer. The main thread then replays them in the original order.
The shadow maps are identical: the check modes (`r__sun_record 4`, `r__lamp_record 2`) redraw them
directly every 30 frames and compare depth, and found 0 mismatches in 5,650 compares.

| Jupiter, frames over 20 ms | Old | Changed |
|---|---:|---:|
| Sun cascades (`r__sun_record 0` / `3`): battle | 32.0% | 16.8% |
| Lamp shadows (`r__lamp_record 0` / `1`): battle | 32.8% | 13.3% |
| Lamp shadows: battle2 | 26.2% | 13.5% |

Jupiter has about 60 shadowed lamps (about 2,800 shadow draws per frame), so the lamp change
matters most there. It makes no difference in Escape.

**A-Life online/offline switching.** About every 320 ms, A-Life checks which objects should come
online or go offline. The check is meant to stop after its share of `process_time` from
`alife.ltx` and resume on the next update. The stock engine compared a microsecond value against
elapsed seconds, so it never stopped and walked every object on the level each time, a 6–12 ms
spike on the game thread. It now keeps to the budget (about 3 ms with GAMMA's settings) and
completes a full pass in about a second. Objects at the switch distance can come online or go
offline up to that much later. Switch: `alife_switch_budget 0|1`.

| Jupiter | Stock | Changed |
|---|---:|---:|
| A-Life update, mean / worst | 8.9 / 14.7 ms | 3.6 / 6.8 ms |
| battle2, frames over 20 ms | 38.0% | 11.8% |
| dogs, frames over 20 ms | 8.8% | 0.9% |

**First-person models.** An item's first-person model used to load on its first use, on the main
or game thread: 50–150 ms the first time a weapon was handed over or picked up. The spawn
prefetcher (`spawn_antifreeze 1`) now also loads it for items spawned into the actor's inventory,
and picking up an item queues the load on a worker. The worst frame in those moments went from
141–159 ms to 46–49 ms.

**Frame limiter.** `r__framelimit` used to wait out the frame interval in a busy loop. It now
sleeps until the last 2 ms and spins only for those, so frames are presented at the same time.
On a walk at the cap, the main thread's CPU use went from 89.5% to 66.2% of the time.

**Render walks.** The main thread spends much of each frame walking the scene and the shader
state, and most of that time was waiting on memory, not work. These walks now touch less of it,
with the same results. Main-thread time per frame, sampled in the Jupiter test, hip / aimed:

| Walk | Old | Changed |
|---|---:|---:|
| Constant buffer binding (no refcount churn on each table switch) | 0.31 / 0.59 ms | 0.10 / 0.13 ms |
| Texture streaming hints (one flat texture list per shader) | 0.91 / 1.38 ms | 0.53 / 0.83 ms |
| Grass instance spans (first items read on the workers) | 0.58 / 0.72 ms | 0.25 / 0.32 ms |
| Spatial tree frustum walk (items by reference, no atomic count) | 0.39 ms (hip) | 0.30 ms (hip) |
| Texture streaming clock (read once per frame, not per request) | 0.32 ms (hip) | 0.01 ms (hip) |
| Static graph walk (prefetch the next sibling) | 1.24 ms (aimed) | 1.11 ms (aimed) |

---

## Texture streaming

The DX11 renderer streams textures by default (`r__tex_stream`). Textures with mipmaps load a small mip tail first, and
more detail arrives as the texture is drawn. A worker thread reads the data, uploads are spread
over frames, and a new texture replaces the old one at a frame boundary once the GPU has finished
with it. HUD and scope textures go first. Scripts and UI still see each texture's full size.

Each drawn object asks for the mip that matches its size on screen: its bounding sphere is measured
with the projection and height of the view it is drawn in (the main view, the HUD or the scope),
at one texel per screen pixel. Sky, UI, LOD billboards and grass have no size estimate and get full
detail. Textures out of view drop back to their small mip after 5 seconds.

A single-mip texture has no smaller level to start from, and videos, generated textures, render
targets, UI textures (`ui\`), and 3DSS/optic bitmap reticles and crosshairs (`scope_reticles`,
`wpn_crosshair`, etc.) do not stream. Those load straight into video memory at full detail so fine
reticle lines and mipmapped UI icon sheets never blur at the 256 px base mip; no texture keeps a
copy in system memory. Block-compressed (BC/DXT) DDS textures only stream to mip levels whose width
and height are multiples of 4 (required by Direct3D 11 for top-level BC textures), falling back to
the legacy loader if mip 0 itself is not 4-aligned. Detail on streamed textures can appear a moment
late.

**VRAM budget.** Every 250 ms the engine reads the video memory budget the driver gives the game
(DXGI 1.4, `VK_EXT_memory_budget` under DXVK). Above `r__tex_stream_vram_pct` percent of it
(default 90), no texture gets more detail until use falls again. This stops upgrades only: small
mips and textures that do not stream still load. `r__tex_stream_vram_pct 0` turns it off.

**On/off.** `r__tex_stream 0` turns streaming off in game: every drawn texture goes to full detail
within a few frames and stays there, and textures loaded afterwards load whole. Back at 1 (the
default), streamed textures drop back again; textures loaded whole while it was off stay whole
until the next level load.

---

## Scopes (PiP)

**Near-field blur.** The defocus pass used to run a 150-tap gather for every scope pixel, always
out to the largest blur radius anywhere in the frame. Two small passes now find, per 16 px tile,
the largest radius that can reach it, and the gather stops there. Taps past that radius have zero
weight, so the image is unchanged. Depth comes from a 16-bit copy of the position buffer's z,
which is exact because that buffer is already 16-bit. At 4K the pass went from 4.2–5.3 ms to
2.7–3.1 ms.

**Reticle glow.** The 3DSS glow blurs ran over the whole screen. They are now clipped to the
eyepiece plus the blurs' reach, and a tile mask skips every pixel no glow lobe can reach. A reticle
is thin lines and dots, so most of the eyepiece is skipped. The output is identical. At 4K the
glow went from 3.4–3.9 ms to 1.0 ms. `-no_glow_clip` and `-no_glow_mask` turn the two parts off.
The tile mask is built in two short steps (4 px blocks, then a 4x4 reduction) instead of one long
loop per tile: 0.227 to 0.078 ms aimed at 1440p, same mask.

**What the scope pass draws.** While aimed, the main view and the scope share one scene list, and
the scope loosens the small-object cut by its magnification so it can resolve distant NPCs.
- The main view drew everything the loosened cut let in: at the swamp base at maximum zoom, 48
  NPC meshes (559k triangles) and about 300 small models a few pixels each. Objects the main
  camera would drop are now marked scope-only, and only the scope draws them. Main dynamic
  G-buffer at maximum zoom: 1.52 to 0.19 ms.
- The scope now culls dynamic objects, water, forward draws and LOD impostors to its own cone,
  as it already did world statics. Scope G-buffer at minimum / maximum zoom (720p): 0.61 / 0.86 to
  0.48 / 0.36 ms. Water draws went from 189 to 105, and LOD impostor building from 0.26 to 0.11 ms
  of CPU.
- The eyepiece glass is drawn into the G-buffer right after the weapon instead of last, so
  everything behind it is rejected by depth instead of shaded and overwritten. Aimed grass
  G-buffer at 1440p: 0.985 to 0.828 ms.

**Scope near plane.** The scope's near plane comes from the nearest weapon vertex inside its
view. Every aimed frame used to skin and test all ~46,500 weapon vertices. Vertices are now
grouped by bone into small chunks with bounds, and a chunk is skipped when its bounds prove no
vertex in it can be nearer. The result is the same: 0 mismatches in 28,200 checked frames.
1.05 to 0.14 ms of CPU per aimed frame.

**Viewport switches.** Lighting switches between the main view and the scope view twice per
shadowed light. Each switch used to create a new texture view for every shared render target.
Each target now keeps its view. Main-thread time for the switches while aimed: 1.13 to 0.31 ms.

**Scope DLSS size.** The scope's DLSS image is half the display height instead of 3/4 (see
UPSCALER.md). Everything after the upscale (filters, the lens composite, the glass) works on the
smaller image too. Circling with a magnified scope at the Clear Sky base, 1440p: uncapped median
frame 17.8–18.1 to 16.5 ms, frames over 20 ms 15–22% to 6.4%; at the 60 fps cap, frames over
20 ms 11.6% to 5.6%.

---

## Measuring

`-perf_trace` writes per-frame CPU timings to `bodycam_perf_cpu.csv` and logs `[PERF-SLOW]` events
for any timed scope over 5 ms (`-perf_slow_ms N` changes the threshold; it raises the record limit,
so use it only when looking for a cause). To time a block of engine code, add one line:

```cpp
PERF_SCOPE("load_tail_level", "spawn events");
```

With `-perf_trace` and `r__svp_stats 2`, `bodycam_perf_gpu_sections.csv` adds the GPU time of each render pass.
None of this runs unless its switch is given.

When adding a change, measure the same save, settings and endpoint before and after, and repeat
with less logging, since detailed logging causes stalls of its own. Check the first frames after
the load too: a faster loading screen does not help if the same stall happens as soon as the
player moves or draws a gun.
