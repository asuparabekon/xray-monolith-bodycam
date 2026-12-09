# Vector reticles from SVG

The engine builds a 3DSS reticle straight from its drawing. Put `<texture>.svg` and `<texture>.reticle.ini`
(and a grain image `.dds`, if the settings name one) at the path of the reticle texture they replace: in
`gamedata/textures`, or in `appdata/reticles` for a player's own copy. When the game loads that texture (DX11
renderer) it builds a reticle atlas, which 3DSS reticle shaders draw through `gamedata/shaders/r3/reticle_atlas.h`
(layout in `reticle_layout.h`, every byte in `reticle_vector.h`). The atlas holds the drawing's curves, exact at any
zoom, in a few KB to a few hundred KB.

To ship a reticle as a `.dds`, save it from the in-game Reticle Editor (`r__reticle_reload`): the engine writes the atlas
beside the player's drawing as `appdata/reticles/<texture>.dds`, the file to put at the texture's path in a mod.
`svg_to_vector` (built by `tools/reticle_vector/build-linux.sh`) uses the same builder to write `.dds` files outside the game.

## The drawing

The SVG page is the reticle texture: 3DSS stretches it over the sight's reticle area and places its centre, as it
does for any reticle `.dds`, so 3DSS's own sight settings (reticle size, parallax, alignment) apply unchanged. The
page must be square, and every shape on it. Draw the crosshair at the page centre; `[reticle] scale` and
`offset_x`/`offset_y` resize and move the drawing without editing the SVG.

Filled shapes (paths, rectangles, circles, ellipses, polygons) in named Inkscape layers. The layers nest in any
order, except that a mark layer can not sit inside another mark layer, nor `sfp` in `sfp` or `dial` in
`dial`; any other group or layer only holds shapes.

| Layer | Its shapes |
| --- | --- |
| `colour` | Unlit surface, using its own fill and opacity. |
| `illum` | Emission present only in an illuminated Mark Switch state; a same-name colour shape is hidden completely. |
| `fibre` | Independent, always-active ambient-powered emission; no unlit surface and no name replacement. |
| `mark N`, `mark 1, 3` | show only with those Mark Switch marks (1 to 15); everything else shows with every mark |
| `sfp` | always keep their size when the sight zooms; for dual focal plane reticles. Everything else grows with the zoom |
| `dial` | keep their size and turn about the centre with the zoom (`reticle_dial_angle`), like the 3DSS 1P59's magnification dial |

Names are exact Inkscape **shape labels** (Object Properties); the SVG ID is a fallback when a label is absent.
Give the colour and illum shapes the same label, but keep SVG IDs unique. Their geometry, fill and opacity
may differ. Matching happens within the selected mark, including common shapes outside mark layers.
Duplicate names within one role and overlapping mark selections are errors. Unnamed shapes are independent.
An illum shape without a colour counterpart disappears when off. Fibre names never hide other artwork.

Shape `opacity` and inherited `fill-opacity` multiply: colour controls surface transparency, while illum and
fibre control their own emitted strength. The colour counterpart contributes nothing when replaced, even
when the illum shape is translucent. Group `opacity` is rejected because overlapping children would need
isolated compositing; set opacity on the shapes. Clones are not required and `<use>` is not supported.

Every drawn shape needs one of the three role layers. Fills are solid with the nonzero rule; strokes
(convert with Path > Stroke to Path), even-odd fills, gradients, masks, clip paths, filters and stylesheets are
errors. Holes are fine. Contours that overlap inside one path (an Inkscape Combine) are kept and their overlap
draws as covered; a contour lying wholly inside another of the same path draws nothing and the build warns about
it. Path > Union gives the exact outline.

## The settings (`<texture>.reticle.ini`)

Only these keys; anything else is an error. Lengths are in SVG user units, as the drawing.

| Key | Default | Meaning |
| --- | --- | --- |
| `[reticle] scale` | 1 | the drawing's size (2 = twice as large), about the page centre; shapes must stay on the page |
| `[reticle] offset_x`, `offset_y` | 0 | how far the drawing moves, right and up, in % of the page width (-50..50), before scaling: centres a drawing whose crosshair is off the page centre |
| `[illumination] colour` | `sight` | `sight`: the sight's Mark Switch colour lights the reticle (black is off); `drawing`: each lit shape's own fill |
| `[illumination] luminance` | 8 | the lit core's scene luminance at full brightness (0..64; low values model tritium) |
| `[illumination] brightness_steps` | none | up to 8 levels 0..1, one per Mark Switch mark; without them the Mark Switch colour's magnitude (or 1 with `colour = drawing`) |
| `[fibre] strength` | 1 | fibre-layer emission per unit of sky luminance (0..7.9), independent of Mark Switch |
| `[fibre] glow_strength`, `glow_size` | 1, 1 | independent fibre glow energy and size |
| `[illumination] glow_strength`, `glow_size` | 1, 1 | the glow's energy against the core and the scale on its lobes |
| `[holo]` | | a holographic sight: `softness` (1..4), `level` (0.05..2.5), `ghost_level` (0..0.5), `ghost_offset` (x, y) |
| `[mask]` | | a hologram's grain: `image` (uncompressed `.dds`, grey or colour, 8 bits per channel, a power of two from 2 to 1024 each way, beside the settings; it is copied into the atlas), `depth` (0..1), `size` (per repeat), `eye_shift` (per mm of eye movement), `animate` (changes per second, 0..15.9: the grain cross-fades to a new random place in the image; 0 = still) |

Mark Switch remains configured by the sight/weapon LTX (`ms_count`, `ms_colors`). An explicit black colour
is off even with `colour = drawing`; missing colours use SVG fills. A single illuminated state is always on:
no additional always-on mode is needed. For an ACOG, use low ordinary illumination (`luminance = 0.03`)
and an independent fibre layer; daytime fibre fades with ambient light and leaves the low constant emission.
The existing brightness steps change levels within Mark Switch states; they do not create another switch.

Ghosting needs both a nonzero `ghost_level` and a nonzero `ghost_offset` to show a separate image.
For example, `ghost_level = 0.15` and `ghost_offset = 3, -2` produce a faint displaced copy.
An offset of `0, 0` overlaps the original and only increases its brightness.

The mask multiplies the light by the image over its mean, so the average brightness is kept; keep the mean low
(dark image, bright grains). Grain a screen pixel cannot resolve fades out (the shader takes a grain to be about
4 mask pixels). `r__reticle_grain` scales the depth.

## Files

| File | Role |
| --- | --- |
| `reticle_vector.h` | API: SVG text + settings text + a file reader in, RGBA8 texels + diagnostics out. Engine-free, reentrant. |
| `reticle_vector_svg.*` | The drawing: layers, styles, transforms, path data, arcs, shapes. |
| `reticle_vector_xml.*` | The XML, read by the engine's TinyXML (xrXMLParser), in its own file because xrCore builds without C++ exceptions. |
| `reticle_vector_build.cpp` | Settings, shapes on the viewBox square, contour orientation, per-cell pieces, the shape grid and the layout; the grain image read from an uncompressed `.dds`. |
| `../../xrRenderPC_R4/r4_reticle_vector.*` | Glue: file lookup, the D3D11 texture, `r__reticle_svg`, the live editing commands. Hook: `CTexture::Load` (dx10SH_Texture.cpp), normal-texture branch. |
| `../reticle_glow_settings.h`, `../../xrRenderPC_R4/r4_reticle_atlas.*` | An atlas's glow settings (`reticle_glow_of`); a `.dds` atlas's are read once, when it is first drawn. |
| `../../xrRenderPC_R4/r4_3dss_reticle.*` | The `r__reticle_*` settings and the shader constants `reticle_atlas_params`, `reticle_atlas_control`, `reticle_holo_eye`, `reticle_atlas_reflex_glow`, `reticle_offaxis`. |
| `../../xrRenderPC_R4/r4_rendertarget_phase_3dss_reticle.cpp` | The reticle phase (reflex reticles, then lenses) and the glow: targets, passes, composite. It binds SSS's motion vectors for the lens, which marks itself out of SSS TAA; without that the reticle smears and shimmers when the sight moves. |
| `gamedata/shaders/r3/reticle_{layout,atlas,vector,core,offaxis}.h` | The atlas layout shared with the builder, and the HLSL that opens and draws it. |
| `gamedata/shaders/r3/reticle_glow*`, `reticle_emission_combine.ps` | The glow passes and the composite. |
| `tools/reticle_vector/svg_to_vector.cpp` | The command-line builder (`build-linux.sh` builds it with g++); it reads the XML with pugixml (`reticle_vector_xml_pugixml.cpp`, the same `ReadXml`) |

`svg_to_vector <drawing.svg> <out.dds>` builds one atlas. `svg_to_vector --all <reticles dir> <textures dir>`
builds every `<texture>.svg` under a folder laid out like `gamedata/textures`.

## Which file wins

1. The player's own reticle, `appdata/reticles/<texture>.svg` + `.reticle.ini`, ahead of everything. The folder
   is listed at the first texture load and again on each `r__reticle_edit` / `r__reticle_reload`; files added
   while the game runs count after a reload. A grain image is looked for beside it first, then beside the
   shipped drawing.
2. A `.dds` in `$level$` or `$game_saves$`: as for every texture.
3. `r__reticle_svg 0` (default): a `.dds` in `gamedata/textures`, then the `.svg`. Mod managers merge mods into
   one folder, so the engine cannot tell which mod a file came from; shipped `.dds` files keep priority.
4. `r__reticle_svg 1` (authoring): the `.svg` before the `.dds`.

An `.svg` without `.reticle.ini`, or one that does not build, logs `! [RETICLE-SVG]` with the reasons and the
texture loads as usual. A built one logs `* [RETICLE-SVG] <texture>: N shapes in M pieces, W x H RGBA8`.

An atlas of another format than the engine's (`RETICLE_FORMAT_VERSION`) draws nothing and logs
`! [RETICLE] <texture>.dds is reticle atlas format N` once; rebuild it from its SVG.

## Live editing

| Command | |
| --- | --- |
| `r__reticle_edit <texture> <settings file>` | rebuilds a loaded reticle from its drawing with these settings and swaps it in |
| `r__reticle_reload <texture>` | loads a reticle again from its sources (after the player's own was written or deleted); a player's reticle is also written to `appdata/reticles/<texture>.dds`, the file to ship at the texture's path |
| `r__reticle_edit_status` | the last result: `pending`, `ok: ...` or `error: ...` (details in the log) |
| `r__reticle_source <texture>` | what the texture is drawn from: bitmap, your drawing (SVG), shipped drawing (SVG) or built .dds |
| `r__reticle_inspect <1..8>` | magnifies the scene and the HUD together, to look at a reticle up close; never saved |

Edits are applied on the render thread at the start of the next frame.

## Limits

An atlas holds at most 4095 pieces (a shape crossing several grid cells is one piece per cell), 65535 curves and
65535 grid list entries; a shape in several marks counts once per mark. An arc that computes to a nonfinite value,
or geometry outside the integer packing range, is an authoring error. A grain image's dimensions are checked against
the power-of-two 2..1024 limit before its pixels are read.

## Shader side

`reticle_atlas.h`: `reticle_atlas_open`, `reticle_atlas_view` (a place on the reticle texture, -1 .. 1), `reticle_atlas_marks`,
`reticle_atlas_lighting`, `reticle_atlas_emission`, `reticle_atlas_paint` and `reticle_atlas_inline` (the light
added straight into the scene, hue kept by a soft clip). It reads `markswitch_current.y` (the console's
`markswitch_has_color`): 1 when the sight defines Mark Switch colours, so an explicit black is off; 0 draws the
drawing's colours. A shader that opens a texture without the header draws it as the old bitmap.

## The glow

With `r__reticle_bloom_exclusion 1` the reticles' light goes to its own targets instead of the frame, so the
scene's bloom never takes it. After tone mapping the engine spreads it in three Gaussian lobes (full, half and
quarter size), skipping the 16 px tiles no light reaches, and adds it with the eye's exposure; under night vision
it is added before the night vision pass, which intensifies it like the rest of the scene. The atlas's
`glow_strength` / `glow_size` scale it per sight; with several sights in view each setting takes the largest.

A reticle shader takes part when `reticle_atlas_emission_external()` is true:

- lens reticles (`scopelense(1..3)`, `reticle_atlas_control.x`): write `SV_Target2 = reticle_atlas_core_out(...)`
  and `SV_Target3 = reticle_atlas_glow_out(...)`; the engine replaces what is behind (ONE/ZERO) on those
  targets and leaves the colour target's blend alone. While `reticle_atlas_reflex_glow.y` is 1,
  `$user$reticle_image_emission` / `$user$reticle_image_glow` hold the frame's reflex glow, for a lens that shows
  the image behind it (a magnifier over a red dot).
- reflex reticles (`scopelense(10)` in the material, `reticle_atlas_reflex_glow.x` 1): drawn in the reticle phase
  with the glow targets bound and added to (ONE/ONE); write colour 0 and the light to slots 2 and 3.

Otherwise the shader adds its light inline with `reticle_atlas_inline`.

| Setting | Default | Meaning |
| --- | --- | --- |
| `r__reticle_svg` | 0 | 1 = build `<name>.svg` even when a `.dds` is shipped |
| `r__reticle_bloom_exclusion` | 1 | 1 = the glow above, 0 = light added inline |
| `r__reticle_brightness` | 1 | scale on each atlas's authored luminance (0..8) |
| `r__reticle_glow_size` | 3, 12, 40 | lobe sigmas in px at 1080p (tight, mid, wide) |
| `r__reticle_glow_weight` | 1, 0.35, 0.15 | lobe weights |
| `r__reticle_glow_shoulder` | 1 | how fast light above display white turns the core white |
| `r__reticle_glow_exposure` | 1 | power of the eye's exposure on the lobes (1..4) |
| `r__reticle_glow_lowlum` | 0.2 | the glow's exposure floor |
| `r__reticle_glow_halo` | 0.55 | the display level the lobes approach |
| `r__reticle_glow_tint` | 0.5 | how much the glow covers the image behind it |
| `r__reticle_offaxis` | 1 | how much reflex marks fade off the lens axis (`reticle_offaxis.h`), faded in with aiming |
| `r__reticle_holo_level` | 1 | scale on each holographic atlas's level (0..2) |
| `r__reticle_grain` | 1 | scale on each holographic atlas's grain depth (0..2) |
| `r__reticle_line_weight` | 0 | thin line weight, 0 = true darkness, 1 = bold |
| `r__reticle_softness` | 1 | edge filter width in pixels (1..4) |
| `r__reticle_debug` | 0 | 1 = atlases that fail validation show magenta |

## Extension point

A renderer extension that draws a sight itself (a picture-in-picture scope) binds the glow targets with
`C3DSSReticleGlow` around its draw and notes the sight with `CRenderTarget::reticle_glow_note`; on 3DSS's side it
replaces `reticle_scope_view.h` (Bodycam GAMMA Patch), the place of the reticle at a lens pixel.
