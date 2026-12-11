# Upscaler

---

## Intro

`r__upscaler` renders the main view below display size and rebuilds it at display size with NVIDIA
DLSS Super Resolution, or renders at display size and uses DLSS as anti-aliasing only (DLAA). The
scene is drawn with a sub-pixel offset that changes every frame, and DLSS combines the frames
along the motion vectors. The scope's magnified view gets the same treatment (see Scope).

| Value | Mode | Scene size per axis |
| --- | --- | --- |
| `off` | Native rendering, the stock path | 100% |
| `dlaa` | DLAA | 100% |
| `quality` | DLSS Quality | about 67% |
| `balanced` | DLSS Balanced | about 58% |
| `performance` | DLSS Performance | 50% |

The setting applies on `vid_restart`. `r__upscaler_preset` (`default`, `j`, `k`, `l`, `m`, also applied on `vid_restart`) sets the NGX DLSS render preset hint before feature creation. The log reports the chosen sizes and preset as `[UPSCALER] DLSS 1707x960 -> 2560x1440 (preset default)`,
or why the upscaler stayed off.

---

## Requirements

- An NVIDIA RTX GPU and a driver with DLSS. `nvngx_dlss.dll` ships next to the exe.
- Screen Space Shaders, for the motion vectors (`rt_ssfx_motion_vectors`). Plain Anomaly has none,
  so the upscaler stays off.
- MSAA off.
- Proton: `PROTON_ENABLE_NVAPI=1` in the launch options, so the game sees the NVIDIA GPU.

DLSS replaces the Screen Space Shaders TAA, which does not run while the upscaler is on, in the
main view or the scope. The negative texture mip bias DLSS needs (`log2` of the scene size over the
display size) applies to both scenes; the scope uses the main view's mode, so the ratio is the same.

---

## Frame order

The main view runs in two stages, the same every frame.

At scene size, with the sub-pixel offset in the camera and HUD projections:

1. G-buffer, lights, shadows, the scope view (which has its own sizes and offset, see Scope).
2. Combine (tone mapping), water, rain, the forward pass (transparent objects, particles, the HUD
   weapon's forward parts, the scope lens mesh), volumetric light.
3. The bloom build, from combine's highlight output, which exists only at scene size.

The upscale: DLSS takes the tone-mapped colour, the depth and the motion vectors, and writes the display-size image. A resolve pass then rebuilds a display-size G-buffer
(depth, position, albedo, motion vectors) from the nearest scene texel, for the passes that test
against the scene or read it by pixel.

At display size, without the offset: the scope's optical image and lens glass, distortion,
sunshafts, fog scattering, motion blur, the scope reticles and physical glass, the blur chain and
Screen Space Shaders bloom, depth of field, LUT, gas mask, night vision, heat vision, SMAA, the
final combine, the reticle glow, lens flares, post-process effects and the UI.

The input is tone mapped: combine writes an 8-bit image and the HDR values exist only inside the
combine shader, so DLSS runs in its LDR mode.

### Scope

The optical image, the lens glass and the reticles are drawn after the upscale, so DLSS never sees
the magnified view. The glass composition (`r__scope_glass`) is the same pass as without the
upscaler, with the combine's quad and constants; it reads the resolved G-buffer and comes after
the forward and volumetric passes, which draw nothing between the eye and the eyepiece. Under
night vision the glass light replaces the accumulated light at the glass pixels and the combine
runs again on those pixels only, so the lens takes the same night vision encoding as without the
upscaler.

A render target has its scene size (`Width`, `Height`) and its post-stage size (`PostWidth`,
`PostHeight`). Passes after the upscale (the optical image, reticle glow and emission, the night
vision tube, the lens disc measurement) size and address their screen-space data with the
post-stage size.

Without the upscaler, the scope's image is the size of the eyepiece disc on screen times
`r__svp_adaptive_res`, up to the display height, so the lens shows it without magnifying it.

With the upscaler on, the image is a square of half the display height (720 at 1440p), a little
under a typical eyepiece's size on screen: a lens magnifies it slightly, and the largest at most 2x,
which trades a little softness for GPU time. DLSS's input floor is half its output, so at this size the faster modes render fewer scope
pixels. DLSS fixes a feature's output size when it is created, and creating one stalls the frame
for about 150 ms, so the image never changes size in play. Each lens renders its own scene size:
the disc size above at the mode's scale, inside the range the feature accepts (logged as
`[UPSCALER] scope DLSS 720x720, lens input ...` at 1440p). The scope's features are created with the
main view's, at `vid_restart` or level load while PiP is on (or when PiP is switched on), along
with the scope's targets. The scope scene has its own sub-pixel offset, and DLSS in the same
mode rebuilds the image the lens samples:

- With the Reference optical image, the finished capture (after the weapon depth of field) is
  upscaled in DLSS's HDR mode, before the Reference filters.
- Otherwise the scene image (after the near-field defocus) is upscaled into `rt_secondVP`.

The scope's post stage is that image size, without the offset: the hybrid reflex draws there.
Without the upscaler the scope renders at the image size and keeps the Screen Space Shaders TAA.

### History

DLSS starts a new history when the previous frame was not upscaled (menu, loading screen, a lowered
scope), and on
`Device.CameraCut()`: teleports (`CActor::ForceTransform`, `set_actor_position`) and camera
switches (`CActor::cam_Set`).

---

## Code

`src/Layers/xrRenderPC_R4/upscaler/` holds the module: `upscaler.*` (setting, sizes, jitter,
history, the upscale point) and `dlss.*` (the NGX backend). The main render target is created at
scene size; its post-processing targets are display size, and the targets both stages use have a
display-size twin whose GPU resources they trade at the upscale and again at the next frame
(`CRT::swap`), so every reference to them follows with no new views. Shaders: `gamedata/shaders/r3/upscaler_*`.
The scope module's target switch calls it too (`CRenderTarget::SetActive` in `svp_target.cpp`,
`CRender::renderViewports` in `svp_render.cpp`); the table below leaves out the scope module's files.

The NVIDIA SDK is the `src/3rd party/DLSS` submodule (release `v310.9.16`).

## Hook inventory

<!-- hooks:begin (generated by tools/bodycam-hooks.py) -->

19 engine files, 64 hook lines.

| Engine file | Hook lines | Functions that contain hooks |
| --- | ---: | --- |
| `src/Layers/xrRender/Blender_Recorder_StandartBinding.cpp` | 2 | `svp_wpn_dof_off` |
| `src/Layers/xrRender/SH_RT.h` | 1 | `(declarations)` |
| `src/Layers/xrRender/SH_Texture.h` | 1 | `(declarations)` |
| `src/Layers/xrRender/xrRender_console.cpp` | 6 | `(declarations)`, `xrRender_initconsole` |
| `src/Layers/xrRenderDX10/dx11TextureStreaming.inl` | 3 | `(declarations)` |
| `src/Layers/xrRenderDX10/StateManager/dx10SamplerStateCache.cpp` | 1 | `dx10SamplerStateCache::SetSceneMipBias` |
| `src/Layers/xrRenderDX10/StateManager/dx10SamplerStateCache.h` | 3 | `(declarations)` |
| `src/Layers/xrRenderDX10/StateManager/dx10StateManager.cpp` | 1 | `dx10StateManager::MarkStencil` |
| `src/Layers/xrRenderDX10/StateManager/dx10StateManager.h` | 2 | `(declarations)` |
| `src/Layers/xrRenderPC_R4/r4.cpp` | 6 | `(declarations)`, `CRender::rimp_select_sh_static`, `CRender::create`, `CRender::destroy`, `CRender::reset_begin`, `CRender::reset_end` |
| `src/Layers/xrRenderPC_R4/r4_R_render.cpp` | 4 | `(declarations)`, `CRender::render_forward` |
| `src/Layers/xrRenderPC_R4/r4_rendertarget.cpp` | 8 | `(declarations)`, `CRenderTarget::CRenderTarget` |
| `src/Layers/xrRenderPC_R4/r4_rendertarget.h` | 4 | `(declarations)` |
| `src/Layers/xrRenderPC_R4/r4_rendertarget_phase_combine.cpp` | 14 | `(declarations)`, `CRenderTarget::phase_combine` |
| `src/xrEngine/device.cpp` | 2 | `CRenderDevice::on_idle` |
| `src/xrEngine/device.h` | 3 | `(declarations)` |
| `src/xrGame/Actor.cpp` | 1 | `CActor::ForceTransform` |
| `src/xrGame/ActorCameras.cpp` | 1 | `CActor::cam_Set` |
| `src/xrGame/script_game_object2.cpp` | 1 | `CScriptGameObject::SetActorPosition` |

<!-- hooks:end -->
