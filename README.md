# X-Ray Monolith Bodycam

A fork of the [X-Ray Monolith](https://github.com/themrdemonized/xray-monolith) MT engine for
S.T.A.L.K.E.R. Anomaly and G.A.M.M.A. It adds a bodycam camera and weapon-handling layer,
true picture-in-picture scopes, vector reticles, Steam Audio spatial sound, faster loading and
faster grass. DX11 only.

## What's new in v0.4.2

- **Screen Space Shaders 24.** The engine is merged with upstream's SSS 24 support. If you use SSS, update it to
  24: older versions draw a wrong picture on this engine.
- **DLSS and FSR 3.** SSS 24's upscalers replace the fork's `r__upscaler`, so AMD and Intel cards can upscale too.
  Turn them on in SSS 24's Upscalers page in MCM. With DLSS, a magnified scope still gets its own upscale, and
  scope optics draw at display size. See [docs/UPSCALER.md](docs/UPSCALER.md).
- **3DSS for GAMMA 5.06.** Supported with Bodycam GAMMA Patch 2.3; update the two together.
- **NPC aim.** With NPC aim settle on, an NPC's aim eases onto its target and keeps up with a moving one, and its
  shots, sniper shots included, go where the weapon points. See [NPCs](docs/CLASSIC.md#npcs).
- **PiP without its lens shaders.** Without the Bodycam GAMMA Patch's lens shaders, `r__svpscope` stays off, says
  why in the log, and 3DSS draws its own scope.
- **Crash fixes.** Loading a save with weapons on a Hideout Furniture showcase, and the use of freed sampler
  states in the recorded sun shadows, the likely cause of the Dead City crash reported on AMD.
- **Texture streaming.** Non-power-of-two compressed textures (for example reeds) no longer turn invisible on
  native Windows. Thanks to Trohmm.
- **Upstream 2026.12.21.** Everything from X-Ray Monolith up to that release. Among it: the game stays off Intel
  E-cores and prefers AMD X3D cores, and an option finishes the current shell when you cancel a shotgun reload.

## What's new in v0.4.1

- **Scope DLSS.** With `r__upscaler` on, a magnified scope gets its own DLSS upscale inside the eyepiece,
  with sub-pixel jitter and edge anti-aliasing. The scope image is half the display height; larger
  eyepieces magnify it slightly. It is created with the main view's, so aiming never rebuilds it.
- **DLSS preset.** `r__upscaler_preset` (Video options) picks the DLSS render preset: Default, J, K, L or
  M, applied on video restart. Thanks to Trohmm.
- **Faster scopes.** While aimed, the main view no longer draws the distant objects only the magnified
  scope resolves, and the scope culls everything to its own view cone and skips the area outside the
  eyepiece. Circling with a magnified scope at the Clear Sky base (1440p, 60 fps cap), frames over 20 ms
  went from 11.6% to 5.6% in the last step alone. See [docs/PERFORMANCE.md](docs/PERFORMANCE.md#scopes-pip).
- **Faster frames.** The main thread's render walks (constant buffers, texture streaming hints, grass,
  spatial queries) do less work per frame, and switching between the main and scope views no longer
  creates texture views. See [docs/PERFORMANCE.md](docs/PERFORMANCE.md#frame-time).
- **Reference lens.** Water, the sun, SSR, rain, lightning, window glass, other see-through objects and
  screen-space sunshafts now show through the lens; the lens tint reacts to the scene's exposure; scope
  water reflects the sky by default (`r__svp_skip_ssr 0`).
- **Texture streaming.** Non-power-of-two compressed textures (for example reeds) no longer get stuck at
  their lowest detail when an upgrade fails, and UI textures are no longer streamed, so inventory icons
  stay sharp. Thanks to Trohmm.
- **Fixes.**
  - Changing the hands models while a Reference scope is active no longer reads freed memory.
  - A script asking for an NPC item's bones no longer loads its first-person model (spawn stutter).
  - The gunfire echo no longer keeps its outdoor value after you step through a doorway.
  - A new scope size no longer stalls for about 200 ms.

Update the core and Bodycam GAMMA Patch 2.2 together.

## What's new in v0.4

- **Steam Audio.** On by default (`snd_steam_audio`), sound plays through Valve's Steam Audio. Walls between you and a
  source muffle it, nearby geometry reflects it, and it reaches you around corners along paths baked for
  each level. Output is binaural. The baked level data ships as a separate MO2 mod, Xray Monolith Bodycam
  Steam Audio Cache; custom maps bake their own with `-steam_audio_bake <level>`.
- **Movement Physics.** Walking into a 20 cm bump used to cost 75% of your speed; now you ride over it.
  Drops fall at gravity and keep your momentum. On in the built-in presets.
- **NPCs.** Stalkers aim like the player: the aim settles onto a target instead of locking on, the first
  shot waits until the weapon is up, and bursts climb with recoil. On in the built-in presets. See
  [NPCs](docs/CLASSIC.md#npcs).
- **Camera-relative HUD.** The first-person weapon no longer shakes far from the level centre.
- **Faster loading.** Texture metadata loads in 2.8 s instead of 8.5–9.9 s, bump maps are found without
  loading the texture, and textures the next map shares are kept. See [docs/PERFORMANCE.md](docs/PERFORMANCE.md).
- **Shader compiling.** With an empty shader cache (a first start, or after clearing it) shaders compile
  side by side on all but two cores behind a Compiling Shaders screen showing progress and the shader
  currently compiling, which fades into the main menu. On a 6-core CPU that start went from 206 s to 68 s,
  and the window no longer looks frozen. Level loads finish their scope shaders behind the loading screen,
  so none compile in play. See [docs/PERFORMANCE.md](docs/PERFORMANCE.md#shader-compiling).
- **Fewer stalls.** The Lua garbage collector's pause went from 18 ms to 1 ms, and NPCs swapping weapons
  no longer stall the game.
- **Texture streaming.** The DX11 renderer loads textures at low detail first and adds the detail each
  one needs on screen, with no copies kept in system memory. 3DSS/optic bitmap reticles and crosshairs are
  excluded and always load at full detail. `r__tex_stream 0` turns streaming off in game.
- **Upscaling.** `r__upscaler` renders below display size and rebuilds the image with NVIDIA DLSS, or uses
  DLSS as anti-aliasing (DLAA). See [docs/UPSCALER.md](docs/UPSCALER.md).
- **Faster frames.** Sun shadow casters are recorded on a worker thread while the scene draws, static
  trees draw instanced, Steam Audio mixes on its own threads, and the frame limiter sleeps until the last 2 ms instead of
  spinning. See [docs/PERFORMANCE.md](docs/PERFORMANCE.md).
- **Weapon feel.**
  - Mouse Smoothing filters jitter out of the mouse before Classic's camera lag. It is on at 30.5 ms and
    keeps the total turn the same.
  - Stalker 2 Style Arm IK is now Arm Inverse Kinematics. Its arm chain replaces the shoulder pin: the
    shoulders follow the camera on a spring and the collarbone shrugs toward a hand the arm can barely
    reach.
  - Wrist and arm follow are set as settle times in seconds. Aiming, sprinting, stamina and weapon weight
    change how stiff they are.
  - Each regrip action has its own chance.
  - Wrists settle more slowly by default (0.94 s).
  - With Movement Physics on, landing animations scale with how hard you land (Bodycam GAMMA Patch).
- **Scopes.**
  - Optical zoom no longer changes with the camera FOV or the weapon's position.
  - The barrel seen past the scope skews with perspective when you turn.
  - Lens settings for tint per optic, reflections while aiming, fading when the eye is off centre and an
    inner vignette that follows zoom.
  - Tube sights light their inside.
  - The scope glass is shaded on the lens itself, with each optic's coating and reflections, and the
    reticle sits under the glass.
  - Screen Space Shaders' blur works inside the scope.
  - At 4K the reticle glow went from 3.4–3.9 ms to 1.0 ms and the near blur from 4.2–5.3 ms to 2.7–3.1 ms.
    The image is the same.
  - A reticle drawing fills the area of the 3DSS reticle it replaces, and its settings file sizes and
    moves it from there.
  - Built for 3D Shader Scopes for GAMMA 5.05 (5.03+ compatible) and Atmospherics 2.69 RC8.2 (via Bodycam
    GAMMA Patch).
  - Lens dirt comes from the authored dirt maps: it softens the glass reflection where it lies and shows on
    the scope image as haze against bright light. The Dirt slider (`r__svp_lens_dirt`) scales both.
  - New defaults: no inked lens edge, a slightly rougher glass reflection (0.1), a lighter vignette
    (strength 0.8, width 0.06 at minimum zoom) and dimmer tube illumination (0.005).
- **Sound.** Footsteps play at the foot that stepped.
- **Fixes.**
  - The scope glass no longer disappears for two frames when you stop aiming.
  - The Elite detector shows its map again.
  - Deadzone presets turn the deadzone camera on.
  - A GPU hang when many bullet marks are on screen, a crash during parallel level loads, and file-system
    races are fixed.
  - Changing the scope resolution no longer leaks video memory.
  - The AUG's scope shows its real field of view; it was 56% too wide.
  - A weapon's laser dot no longer disappears when it is aimed past a nearby wall with `r__hom_dynamic`
    on.
  - At high frame rates the Bodycam camera turns evenly; it used whole milliseconds, so the speed of an
    even turn jumped 15–25% between frames at 144–240 fps.
  - With PiP off, reticles no longer smear or shimmer under Screen Space Shaders' TAA while the sight
    moves.
- **For modders.**
  - Merged X-Ray Monolith MT (`dev-mt`) up to `a5b7ae2a5`.
  - The Scope Effects switch is the PiP console variable `g_svp_scope_effects`, replacing the bodycam
    setting `scope_effects_enable`, and its checkbox moved to the Picture in Picture page.
  - New console commands: `r__shader_reload` (recompile a shader in game), `r__reticle_source` (log what
    a reticle is drawn from), `r__tex_stream`, `r__tree_inst`, `r__sun_record`, `r__lamp_record` and
    `alife_switch_budget`.
  - `bodycam_stalker2_arm_ik_*` settings are now `bodycam_arm_ik_*`; rename them in `user.ltx`.
    `mouse_smoothing_speed` is gone.
  - Several `r__svp_*` commands that only held fixed values are removed.
  - Reticle atlases are format 14. An older atlas draws nothing and logs one message; rebuild it from its
    SVG.
  - Reticle settings files: `[reticle]` takes `scale`, `offset_x` and `offset_y`; fibre settings have their
    own `[fibre]` section (`strength`, `glow_strength`, `glow_size`). `units`, `legacy_span`,
    `calibrated_magnification`, `tritium`, `fringe`, `flicker` and the `center` layer are gone. A
    `[mask] image` must be an uncompressed linear `.dds`.
  - `actor_on_changed_slot` fires only for the actor's inventory, not for NPCs.
  - Each start writes the shaders it compiled to `appdata\shader_boot_list.ltx`, and the next start with an
    empty cache compiles those ahead; `gamedata\shaders\r3\shader_boot_list.ltx` serves a fresh install. A
    mod can replace the Compiling Shaders picture with `textures\ui\ui_shader_compile.dds`.
  - New script functions: `ini_file:sections_with_key`, `ini_file:lines_with_key_prefix` and
    `cse_abstract:custom_data()`.

Update the core, Bodycam GAMMA Patch 2.1 and the Steam Audio Cache together. The grass optimisation is
now an option of the Bodycam GAMMA Patch's installer; disable the separate Bodycam Grass Optimisation mod.

## Performance

[docs/PERFORMANCE.md](docs/PERFORMANCE.md) describes the loading, hitch, texture streaming and
scope changes and what each one saves. GAMMA script changes are documented in the GAMMA Patch
repository.

## Features

### Bodycam

Two motion modes, picked with `bodycam_motion_mode`:

- Classic (`0`) works on top of the game's own first-person animations. The camera trails your aim,
  the weapon has inertia and lowers while you walk, sprint starts ease in, footsteps move the
  camera, shots kick the weapon, and the arms solve around the gun (Arm Inverse Kinematics).
  Movement Physics gives the character controller momentum: low edges are ridden over,
  step-downs are walked and falls keep their speed. Each feature has its own switch and works
  with the others off. See [docs/CLASSIC.md](docs/CLASSIC.md).
- Reference (`1`) drives the character from recorded reference rig data, shipped under
  `gamedata/bodycam_reference/character/`.

Stalker NPCs can follow the same rules as the player (`bodycam_npc_enable`): their aim settles
onto a target instead of locking on, the first shot waits for the weapon to come up, bursts climb
with recoil, and moving and turning widen the spread. Each rule has its own switch; see
[NPCs](docs/CLASSIC.md#npcs).

The first-person weapon is stored relative to the camera, so it no longer shakes far from the
level centre. `bodycam_hud_relative 0` brings back the old world-space path for comparison.

Settings live in the in-game ImGui menu and the Modded Exes options page. Six built-in presets ship,
and you can save your own; they go to `bodycam_user.ltx` and never touch the shipped defaults.

### Scopes

`r__svpscope 2` renders the scope as a second camera at the objective lens instead of
magnifying the main view. Each optic gets its real objective size, eye relief, exit pupil and
magnification, so the tunnel and vignette come from where your eye sits. Hybrid magnifiers render
the red dot through the magnified view. Night vision is applied inside the scope, and the scope
glass reflects the scene around you. `r__svpscope 0` keeps the stock path.

### Reticles

Scope and red-dot reticles are drawn from SVG drawings, so they stay sharp at any zoom,
with first and second focal plane parts, Mark Switch colours and a glow that adapts to the light.
This is a 3D Shader Scopes (3DSS) feature and also works with PiP off. The reticles and the in-game editor
ship in the Bodycam GAMMA Patch.

### Spatial audio

Steam Audio is on by default (`snd_steam_audio 0` turns it off). The game's sounds play through Valve's Steam Audio: sound is muffled and
filtered by the walls between you and the source, reflects off nearby geometry, finds its way
around corners along baked paths, and is rendered binaurally for headphones. Gunshots get
recorded indoor and NPC tails. Settings are in the ImGui overlay under Mods → Spatial Audio
Overhaul. It works with either motion mode, or with the bodycam layer off. See
[docs/STEAM_AUDIO.md](docs/STEAM_AUDIO.md).

### Upscaling

Screen Space Shaders 24's `ssfx_upscaler` renders the scene below display size and rebuilds it with
NVIDIA DLSS or AMD FSR 3; `ssfx_upscaler_resolution` picks the scale. Post-processing and the UI stay
at display size; with DLSS a magnified scope gets its own DLSS upscale. Set it on SSS 24's Upscalers page in
MCM: SSS applies that page on every game load, over the console and `user.ltx`, and it starts disabled. DLSS
needs an RTX GPU; see [docs/UPSCALER.md](docs/UPSCALER.md).

### Grass

TheLostInPlace's grass renderer is built in: it batches grass draws, keeps grass data on
the GPU and skips grass that is hidden. The Bodycam GAMMA Patch's grass optimisation option turns it on.

## Install

Install the core and, on G.A.M.M.A. or with 3D Shader Scopes, the Bodycam GAMMA Patch from the same
release. Packages from different releases break scopes.

1. **Core**: copy `bin\` into `Anomaly\bin` and `db\mods\00_modded_exes_gamedata.db0` into
   `Anomaly\db\mods`. Both are needed; the exe alone is not enough. The core runs on plain Anomaly.
2. **Bodycam GAMMA Patch**: install its zip in MO2. Its installer asks which of the mods it patches you
   use, and whether to install the grass optimisation. Let it win the file conflicts listed in its README.
3. **Steam Audio Cache** (optional, for `snd_steam_audio`): install its zip in MO2. It holds the baked
   acoustics of the 33 G.A.M.M.A. levels; without it, sound does not reach you around
   corners and the room reverb is traced while you play.

Clear `appdata\shaders_cache` after installing or updating. [docs/DISTRIBUTION.md](docs/DISTRIBUTION.md)
lists what each package contains.

## Build

Windows 10 or newer and Visual Studio 2026 (v145 toolset; VS 2022 v143 also builds with `/p:PlatformToolset=v143`)
with the C++ desktop workload, MSVC, the Windows SDK, MFC and ATL.

```powershell
git clone --recursive https://github.com/asuparabekon/xray-monolith-bodycam.git
```

Open `src/engine-vs2026.sln`, pick an x64 DX11 configuration and build.

## Console

| Command | Effect |
| --- | --- |
| `bodycam_motion_mode 0` / `1` | Classic or Reference motion |
| `r__svpscope 0` / `2` | Stock scopes or true PiP |
| `snd_steam_audio 0` / `1` | Stock OpenAL sound or Steam Audio (default) |
| `ssfx_upscaler off` / `fsr` / `dlss` | Native rendering, FSR 3 or DLSS (Screen Space Shaders 24) |
| `r__svp_diag 1` | Log scope activation and passes |
| `r__svp_cop_diag 1` / `2` | Log optic camera and HUD pose, `2` adds per-frame alignment |
| `r__svp_report 1` | Write a one-off configuration report |
| `r__scope_debug 1`-`4` | Show camera, buffer, mask and geometry overlays |
| `svp_dump_optic` | Print the optic profile the engine resolved and where it came from |

## For modders

- [docs/PIP_OPTICS.md](docs/PIP_OPTICS.md): optic data, hybrid magnifiers and the typed Lua optic API.
- [docs/FIRST_PERSON_LUA_API.md](docs/FIRST_PERSON_LUA_API.md): camera, HUD and weapon transforms for scripts.
- [docs/BODYCAM_HUD_ANIMATION_POLICY.md](docs/BODYCAM_HUD_ANIMATION_POLICY.md): turning off weapon lowering during HUD animations.
- [docs/BODYCAM_PORTING.md](docs/BODYCAM_PORTING.md): moving the bodycam module to another X-Ray build.
- [docs/STEAM_AUDIO.md](docs/STEAM_AUDIO.md): the spatial audio renderer, its settings, and baking a custom map's
  level data (`-steam_audio_bake`).

Tested with 3D Shader Scopes for GAMMA, ARC 3DSS, the Modular Attachment System (MAS), MAS for GAMMA,
Pizza's Ultimate Sight Selection and hybrid reflex/magnifier combinations. MAS and Pizza are optional.

## Reporting problems

Include:

- the weapon and optic section names;
- whether it happens with `r__svpscope 0`, `2` or both;
- `appdata/logs/pip.log`;
- the current `appdata/logs/xray_*.log`;
- the relevant portion of the MO2 mod list;
- a short video if it depends on movement.

For scope activation or zoom problems, reproduce once with `r__svp_diag 1`; for camera problems,
also with `r__svp_cop_diag 2`.

## Credits

- [X-Ray Monolith](https://github.com/themrdemonized/xray-monolith) and its contributors;
- the original PiP work in the [gc64 fork](https://github.com/CnRJay/xray-monolith-gc64);
- TheLostInPlace and m22 for the PiP scopes and the fps-clean grass pipeline;
- Valve for [Steam Audio](https://github.com/ValveSoftware/steam-audio) (Apache 2.0, see
  `THIRD-PARTY-NOTICES.txt`);
- NVIDIA for [Streamline](https://github.com/NVIDIA-RTX/Streamline) and DLSS, and AMD for FidelityFX FSR 3;
- the authors and maintainers of 3DSS, ARC, MAS, MASG, and the supported weapon packs;
- the OpenXRay, IX-Ray, Call of Chernobyl, and wider Anomaly modding communities.

## License

This repository inherits the upstream X-Ray engine licensing terms. See
[License.txt](License.txt). The original S.T.A.L.K.E.R. engine code is available for
non-commercial use under its applicable terms.
