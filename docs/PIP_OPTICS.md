# Scope optics for modders

How to give an optic true PiP data. Weapon and scope sections keep working as they are: PiP data goes
next to the legacy fields, so the same mod still works on engines without PiP.

## Pick the route

| Need | Recommended route |
| --- | --- |
| Give a normal weapon-pack optic physical data | Add a DLTX profile and runtime alias |
| Tune eye tracking or zeroing without claiming physical measurements | Add a controller-tuning DLTX section |
| Mark an engaged or flipped hybrid magnifier | Add `svp_hybrid_reflex` to the existing runtime section |
| Inspect the profile selected by the engine | Use `svp_dump_optic` or the read-only Lua inspector |
| Publish an optic assembled dynamically at runtime | Use the typed Lua API |

Most mods only need data. The bundled
[`zzz_extra_scope_features.script`](../gamedata/scripts/zzz_extra_scope_features.script) resolves
the active weapon and scope and publishes one complete profile through the typed Lua API; the engine
reads optic values only from that profile. On an executable without the API the script stays inert.
Don't add a second publisher unless your mod owns the whole optic lifecycle.

## Keep each value in the correct DLTX root

DLTX selects the root file from the mod-file name. Give every file a unique author or mod suffix:

| Addon file | Extends | Put these values here |
| --- | --- | --- |
| `mod_system_<author-or-mod>_pip.ltx` | `system.ltx` | Runtime scope, weapon, or upgrade fields such as objective geometry, PiP magnification, and hybrid state |
| `mod_pip_optic_physical_specs_<author-or-mod>.ltx` | `pip_optic_physical_specs.ltx` | Canonical real-world measurements and aliases from runtime sections to those records |
| `mod_pip_optic_profiles_<author-or-mod>.ltx` | `pip_optic_profiles.ltx` | Optional controller response and zeroing values |
| `mod_pip_hybrid_optics_<author-or-mod>.ltx` | `pip_hybrid_optics.ltx` | Fallback hybrid-state registry entries for a standalone compatibility patch |

The section operator is relative to that root:

- use `![existing_section]` to add keys to a section that already exists in that root;
- use `[new_section]` to create a section that does not exist in that root;
- never repeat an existing section as `[existing_section]`; DLTX treats that as an unmarked
  duplicate rather than an override.

For example, an installed scope already exists in `system.ltx`, so its runtime patch uses
`![my_pack_scope]`. Its alias usually does not yet exist in `pip_optic_physical_specs.ltx`, so the
alias uses `[my_pack_scope]` in that separate root.

Do not ship replacement copies of the root files. A replacement can hide every record supplied by
the engine and other addons. Physical data belongs in `pip_optic_physical_specs.ltx`.
`pip_optic_external_aliases.ltx` is reserved for the official MAS/Pizza compatibility package. Other
addons add aliases through DLTX.

## Patch an existing scope

First identify the section that is active in game. Inventory names, icons, and HUD section names are
not reliable identities. Enable diagnostics, aim through the optic, and inspect the resolved
`weapon`, `scope`, `diagnostic_scope`, and `binding_section`:

```text
r__svp_diag 1
svp_dump_optic
```

Patch the reported runtime scope or weapon section and add only the PiP-specific lines:

```ini
; gamedata/configs/mod_system_my_pack_pip.ltx
![my_pack_scope]
; Replace this tuple with values measured from this HUD mesh
scope_objective_lens_offset = 0, 0, 13.3, 0.73
; Add only when the standard magnification fields are absent or incorrect
svp_magnifications = 1-6
```

Do not copy the whole original section into the patch. Preserve its `hud`, legacy
`scope_zoom_factor`, `scope_dynamic_zoom`, controller, upgrade, and 3DSS fields so the same addon
continues to work on engines without true PiP.

The resolver recognizes these runtime additions:

| Key | Purpose and preferred use |
| --- | --- |
| `scope_objective_lens_offset` | Places and sizes the objective relative to the eyepiece |
| `svp_magnifications` | Optionally overrides ambiguous or incorrect legacy magnification data |
| `s3ds_objective_mm` | Legacy per-section objective-diameter fallback when no canonical physical record can supply `objective_mm` |
| `scope_zero_m` | Per-section zero distance; use the profile root when it is controller tuning shared by the optic |
| `s3ds_middle_grey`, `s3ds_adapt_speed` | Existing 3DSS exposure controls that PiP preserves, accepted at `0`-`2` and `0`-`20` respectively |
| `svp_hybrid_reflex` | State marker for an engaged or inactive reflex-plus-magnifier assembly |

`scope_objective_lens_offset` is `x, y, z, w` in eyepiece-radius units. `x` and `y` are the
objective's lateral offset, `z` is its forward distance, and `w` is its clear radius. The tuple is
specific to the HUD mesh, not merely the optic model. Two weapon variants may share a physical
profile but still require different tuples if their HUD meshes differ. If the field is absent, the
engine detects the objective from the mesh. Check the result with `r__scope_debug 2`; the
`[PIP-OPTIC-GEOM]` log line says whether the geometry came from the section or `engine_detection`.

An authored tuple must contain four finite numbers. The typed route accepts `x` and `y` from `-8`
through `64`; `z` and `w` must be greater than zero and no greater than `64`. Invalid geometry
rejects the complete typed snapshot rather than partially applying it.

`w` is a visual radius in eyepiece-radius units, not a real-world diameter. Objective millimetres
resolve in this order:

1. `objective_mm` from the canonical physical record;
2. `s3ds_objective_mm` on the active weapon, scope, or permanent-scope hint;
3. live engine detection;
4. a renderer fallback derived from mesh-relative `w`.

`svp_magnifications` accepts:

| Form | Meaning |
| --- | --- |
| `4` | Fixed 4x optic |
| `1-6` | Smooth variable 1x through 6x |
| `1,6` | Two-position 1x/6x switch |

Endpoints must be ordered from low to high and be above `0x` and no more than `200x`.
Use the PiP field only when the existing standard 3DSS `magnifications` or `magnification` field is
absent, ambiguous, or wrong for the modeled optic. `svp_magnifications` wins when present; otherwise
the engine consumes those standard fields and then retains the legacy zoom-factor route. A
malformed authored value rejects the profile and logs `![SVP-CONFIG] profile rejected` with the
field and the error.

For a detachable or modular optic, put optic-specific records on the attachment or active
state section reported as `scope`. The attached scope is resolved before the permanent-scope hint
and weapon fallback, so a base-weapon profile cannot mask a recognized attachment. For a permanent
or integrated optic, the weapon section is normally the correct owner.

## Structure a new scope additively

True PiP does not replace the attachment framework or 3DSS definition. Start with a scope that
already works through the normal engine, then layer PiP data onto it:

| Layer | Responsibility |
| --- | --- |
| Attachment framework | Register the scope, inheritance, compatible weapon groups, upgrades, and state transitions |
| Runtime scope section | Keep `hud`, legacy zoom fields, 3DSS fields, objective geometry, and any PiP magnification override |
| HUD section and model | Supply `item_visual` plus real lens and reticle geometry/materials that 3DSS can classify |
| Physical-spec DLTX root | Map the runtime identity to one sourced canonical optic record |
| Profile DLTX root | Optionally tune tracking response and zeroing without rewriting physical measurements |
| Hybrid state | Mark each engaged and inactive runtime section when a reflex and magnifier share the optical path |

MAS-specific tables, addon registries, scope groups, and base-section names remain MAS concerns;
traditional indexed attachments should keep their own `scopes`, `scope_name`, and derived weapon
sections. PiP consumes the final runtime identity and visible HUD geometry; it does not manufacture
either from an LTX name.

Before publishing, verify that each runtime state has a valid `hud` section, that the HUD has an
`item_visual`, and that aiming produces a real scope-lens draw. A correct LTX profile cannot recover
a model with no classified scope lens, or a hybrid with no reflex mesh.

## Add a physical profile with DLTX

Do not replace `pip_optic_physical_specs.ltx`. Add a namespaced file matching the root:

```text
gamedata/configs/mod_pip_optic_physical_specs_<author-or-mod>.ltx
```

To reuse an existing canonical record, add only an alias whose section name exactly matches the
runtime scope or weapon section:

```ini
; mod_pip_optic_physical_specs_my_pack.ltx
[my_pack_vudu]
spec = optic_eotech_vudu_1_6x24_ffp
```

For an optic not yet represented, add a uniquely named canonical record and its alias in the same
file. This is the shape of the sourced Vudu record that already ships with the project:

```ini
[optic_eotech_vudu_1_6x24_ffp]
data_grade = manufacturer_family
optic_class = lpvo
runtime_model = geometric
magnification_min = 1
magnification_max = 6
objective_mm = 24
eye_relief_low_min_mm = 83
eye_relief_low_max_mm = 100
eye_relief_high_min_mm = 82
eye_relief_high_max_mm = 100
fov_low_ft_100yd = 102.4
fov_high_ft_100yd = 16.7
```

Do not redefine that section. For another optic, give the canonical section a real manufacturer
and model identity, replace every value with data from its manufacturer or manual, and omit unknown
values instead of copying a similar optic.

The physical reader understands:

| Key | Meaning |
| --- | --- |
| `runtime_model` | `geometric` for a direct-view optic or `display` for a sensor display |
| `magnification_min`, `magnification_max` | Physical endpoints used by pupil calculations and validation |
| `objective_mm` | Clear objective diameter in millimetres |
| `eye_relief_mm` | One eye-relief value for both endpoints |
| `eye_relief_low_mm`, `eye_relief_high_mm` | Endpoint-specific eye relief |
| `eye_relief_*_min_mm`, `eye_relief_*_max_mm` | Manufacturer-published endpoint ranges, averaged by the engine |
| `exit_pupil_low_mm`, `exit_pupil_high_mm` | Explicit endpoint exit pupils; otherwise derived from objective and magnification |
| `pupil_parity`, `pupil_field_low`, `pupil_field_high` | Advanced pupil mapping; omit unless measured or calibrated |
| `transmission` | Measured light transmission from 0 to 1; omission uses neutral transmission |
| `lens_coating` | Eyepiece coating of the glass reflection: `thorlabs_a` (green broadband multicoat, the default), `thorlabs_ab` (brighter yellow-green budget multicoat) or `edmund_mgf2` (faint violet single-layer coat) |
| `lens_data_grade` | How the lens profile was found: `documented` when the maker names the coating, `estimated` from the optic's class, tier and era |

`data_grade`, `optic_class`, and FOV fields retain provenance and review metadata. Neither FOV
fields nor the canonical `magnification_min` and `magnification_max` endpoints set gameplay zoom;
the runtime section still needs its legacy zoom data or a valid `svp_magnifications` override.
Physical `geometric` or `display` values take precedence over matching controller-tuning values.

Physical identity lookup is deterministic:

1. attached scope section;
2. permanent-scope hint;
3. active weapon section.

Controller tuning uses the same identity order and then falls back to `[default]`, the single
script-side default: it carries every tuning key, and the engine's own neutral values apply only
before any profile is published.

Within each identity, built-in aliases are checked before the optional compatibility alias
contract. `pip_optic_external_aliases.ltx` is a single-owner, schema-checked compatibility file;
ordinary weapon packs should extend `pip_optic_physical_specs.ltx` through DLTX instead of
overwriting that contract. A DLTX-added alias is part of the built-in root for this lookup.

An alias section claims its runtime identity even if its `spec` is missing or invalid. Do not add
placeholder aliases such as `spec = unknown`; they terminate lookup at that identity without
providing a usable physical profile. `runtime_model` must resolve to `geometric` or `display`
before the canonical record can drive the runtime.

## Add controller tuning

Physical measurements belong in `pip_optic_physical_specs.ltx`. Game-feel controls belong in a
separate namespaced DLTX file matching `pip_optic_profiles.ltx`:

```ini
; mod_pip_optic_profiles_my_pack.ltx
[my_pack_scope]
s3ds_eye_tracking_speed = 5.5
s3ds_eye_tracking_accel_mm_s2 = 90
s3ds_eye_tracking_limit_mm = 7.5
scope_zero_m = 100
```

Use this layer for controller behavior, not as a substitute for known objective, eye-relief, or
exit-pupil measurements. See
[`pip_optic_profiles.ltx`](../gamedata/configs/pip_optic_profiles.ltx) for the supported tuning keys.
Values from the physical record win. When the record has none, eye relief, exit pupil and parity can
come from controller tuning; transmission, pupil-field scale and geometric tunneling use physical-model
defaults. Twilight dimming follows the zoom vignette over each optic's own zoom range, darker as the eye's
pupil opens at night; `s3ds_twilight_strength` scales it (displays have none). Keep controller profiles to tracking and zeroing unless you need
one of those fallbacks.

Accepted controller bounds are:

| Profile key | Range |
| --- | ---: |
| `s3ds_tunneling_parallax` | `0`-`0.15` |
| `s3ds_tunneling_min`, `s3ds_tunneling_max` | `0`-`1` |
| `s3ds_tunneling_softness` | `0`-`0.1` |
| `s3ds_eye_tracking_speed` | `0.1`-`30` |
| `s3ds_eye_tracking_accel_mm_s2` | `1`-`500` |
| `s3ds_eye_tracking_limit_mm` | `0`-`20` |
| `s3ds_eye_relief_low_mm`, `s3ds_eye_relief_high_mm` | `20`-`150` |
| `s3ds_exit_pupil_low_mm`, `s3ds_exit_pupil_high_mm` | `0`-`100` |
| `s3ds_pupil_parity` | `-1`-`1` |
| `s3ds_pupil_field_low`, `s3ds_pupil_field_high` | `0`-`6` |
| `s3ds_transmission`, `s3ds_twilight_strength` | `0`-`1` |
| `s3ds_glass_tint_r`, `s3ds_glass_tint_g`, `s3ds_glass_tint_b` | `0`-`1` |
| `s3ds_glass_tint_strength` | `0`-`1` |
| `scope_zero_m` | `0`, or `2`-`1000` |
| `eye_coupling` | `0` or `1` |

An out-of-range value rejects the complete typed profile, so do not depend on silent clamping.

The four glass tint keys multiply the view through the lens, independently of the reticle. RGB
defaults to white and strength to zero, which is neutral. The F11 Optics Workbench shows them under
**Glass tint** and saves them per optic in the user file `pip_optics_user.ltx`. Typed API names omit
`s3ds_`. Values loaded from `pip_optics_user.ltx` are range-checked before publication: an
out-of-range value, or a paired endpoint that crosses its partner, is dropped with one
`![SVP-EDIT] user entry ignored` log line, and the rest of the optic's profile still applies.

`eye_coupling` classifies the viewing model: `1` for an eyepiece image that follows the eye and
`0` for a rigid digital panel such as a thermal or sensor display. The bound physical record's
`optic_class` selects the default, and an `eye_coupling` line in the optic's `pip_optic_profiles.ltx`
section overrides it. A rigid panel keeps
eyepiece parallax and tunneling off while its overlay owns the image; a true ocular in front of a
tube, such as the 1PN23, should carry an authored `eye_coupling = 1`. An optic that resolves no
record or authored line uses any explicit `[default]` profile value; if that is absent, it is
eye-coupled. The reticle type does not change the classification.

The classification follows the optic the eye actually looks through, not the sensor. A clip-on
thermal mounted ahead of a host scope projects its image through the host's objective and
eyepiece, so the assembly keeps `eye_coupling = 1` and its parallax shadow; only a sight whose
display is viewed directly with no ocular behind it is a rigid panel. Do not author
`eye_coupling = 0` on a clip-on.

## Hybrid magnifiers

A hybrid is a reflex or holographic sight viewed through a flip-to-side magnifier. With the magnifier
engaged, PiP draws the red dot inside the magnified view and hides the unmagnified copy. If no
current capture of the dot is available, the unmagnified copy stays visible. (The dot's real mesh is
drawn into the scope image through the objective camera after the magnified world.)

`svp_hybrid_reflex` describes the current runtime state. It does not perform the flip, select zoom,
hide a lens, create missing scope or reflex meshes, or turn an ordinary dot into a hybrid. Mark
every state explicitly:

```ini
; gamedata/configs/mod_system_my_pack_pip_hybrids.ltx
![my_dot_magnifier_engaged]
svp_magnifications = 3
svp_hybrid_reflex = true

![my_dot_magnifier_off]
svp_hybrid_reflex = false

![my_dot_magnifier_flipped]
svp_hybrid_reflex = false
```

The explicit values mean:

| Resolved value | Behavior |
| --- | --- |
| `true` | The magnifier is on the optical axis and reflex capture is eligible |
| `false` | The state is explicitly off, flipped, or otherwise non-hybrid |
| field absent | Normal non-hybrid optic, whatever the reticle type |

Only `true` makes a hybrid; the reticle type alone never does. Do not place `true` on a shared reflex
parent or on both sides of a flip transition.

For fully authored physical behavior, the engaged state should also provide:

- the real fixed or variable magnification;
- a mesh-specific objective offset, or a verified engine-detection fallback;
- a physical-profile alias for the magnifier actually modeled;
- working scope-lens and reflex meshes classified by the existing 3DSS material path.

For example, only an attachment that really models an EOTECH G33 should reuse its shipped record:

```ini
; gamedata/configs/mod_pip_optic_physical_specs_my_pack.ltx
[my_dot_magnifier_engaged]
spec = optic_eotech_g33_3x
```

Otherwise add a new sourced `optic_...` record for the actual magnifier. The inactive reflex state
does not inherit the magnifier's physical profile merely because it belongs to the same assembly.

Put the Boolean on the exact live state section or installed-upgrade section. Hybrid resolution
checks an installed upgrade first, then a direct field on a non-modular weapon, the attached scope,
a permanent-scope hint, and finally the exact-name registry. Direct weapon fields are skipped on a
modular host, so its attachment or upgrade should own the state. The fallback registry can still
match a weapon name; never register a generic modular host as a hybrid identity.

If a flip controller keeps one section and changes only a bone animation, static LTX cannot express
both states. Expose distinct runtime states, or deliberately own and republish the complete typed
optic snapshot and lifecycle. The typed API is not a Boolean setter, and a dynamic publisher must
not compete with the bundled publisher.

For a standalone compatibility patch that should not touch the original runtime sections, extend
the fallback registry:

```ini
; gamedata/configs/mod_pip_hybrid_optics_my_pack.ltx
[my_dot_magnifier_engaged]
svp_hybrid_reflex = true

[my_dot_magnifier_flipped]
svp_hybrid_reflex = false
```

Direct runtime fields win over the registry. Do not replace `pip_hybrid_optics.ltx`, and do not
define both routes unless their values agree.

The shipped 3DSS magnifier contract uses reticle type 12, but hybrid capability is not tied to that
number. Keep the reticle type required by the optic's working shader contract.

With `r__svp_diag 1`, an engaged state should report
`[PIP-OPTIC-GEOM] ... hybrid=true authored=true` followed by
`[SVP-HYBRID] state=drawn`. An off or flipped state should report
`hybrid=false authored=true` and must not produce a successful hybrid draw. Depending on whether
that state still activates an objective viewport, its renderer state may be `not_hybrid`,
`inactive`, or `wrong_domain`. A live thermal display reports `thermal`: the reflex capture is
skipped by design while the sensor overlay owns the image. `empty` means the scope or reflex
capture map has no candidates.
`no_draw` means candidates existed but none passed the visibility, ownership, relation, projection,
or draw checks. `stale_identity` or `stale_type` points to a runtime identity or reticle-state
mismatch. Use `svp_dump_optic` to inspect the accepted scope, reticle type, physical profile, and
hybrid presence/value. `r__svp_reflex_capture 0` keeps the one-power fallback for an A/B test.

## Typed Lua API

Probe the global functions with `rawget` and call them through `pcall`; an engine without the
typed API simply lacks them. A publisher calls `svp_optic_api_connect()` once, which switches the
render to the typed optic route.

```lua
local function connect_true_pip()
    local connect_fn = rawget(_G, "svp_optic_api_connect")
    if type(connect_fn) ~= "function" then
        return false
    end
    connect_fn()
    return true
end
```

The public functions are:

| Function | Purpose |
| --- | --- |
| `svp_optic_api_connect()` | Activate the typed route |
| `svp_optic_api_describe()` | Return the field descriptors, types, bounds, and constraints |
| `svp_validate_optic_fields(table)` | Validate an authored profile fragment without publishing it |
| `svp_validate_optic_profile(table)` | Validate a complete profile without publishing it |
| `svp_optic_context_live(token)` | False once the engine dropped the context (a viewport reset), which requires a new begin |
| `svp_begin_optic_context(context, weapon, weapon_id, scope, zoom_type, identity_source, diagnostic_scope)` | Begin one weapon and optic identity and receive a nonzero token |
| `svp_apply_optic_profile(token, table)` | Atomically validate and publish a complete snapshot, returning a structured result |
| `svp_clear_optic_profile(token)` | Clear the current snapshot if the token still owns it |
| `svp_current_optic_profile()` | Return the accepted profile and its provenance for inspection. The owner's `context_token` is left out; `has_owner` says whether a publisher holds it |

Read-only inspection is safe for other mods:

```lua
local current_fn = rawget(_G, "svp_current_optic_profile")

if type(current_fn) == "function" then
    local ok, profile = pcall(current_fn)
    if ok and profile.valid then
        printf("active PiP spec %s from %s", profile.spec_section, profile.binding_section)
    end
end
```

A direct publisher must begin a context, submit the full table, clear its token on zoom
out or ownership change, and begin again once `svp_optic_context_live` reports the token dropped. Unknown table keys, missing
fields, out-of-range values, stale tokens, and changed identity fields are rejected as one unit.
Use `svp_optic_api_describe()` rather than duplicating field limits in another script.
Use the `typed_table` builder in
[`zzz_extra_scope_features.script`](../gamedata/scripts/zzz_extra_scope_features.script) as the
canonical field list and the validator in
[`svp_optic_config_script.cpp`](../src/xrGame/svp_optic_config_script.cpp) as the authoritative
types and ranges. A complete read-only consumer demonstrating
descriptor introspection, fragment validation, and provenance reads is
[`pip_optic_api_example.script`](pip_optic_api_example.script) (copy it into `gamedata/scripts` to
run it); it is inert on engines without the API and silent unless `r__svp_diag` is enabled. The bundled publisher raises
the `pip_optic_published` script callback (context key, context token) after every accepted
profile, so a consumer reads the published state on that event instead of waiting.

## Global lens and ADS settings

These console variables apply to every optic. The F11 **Picture in Picture** window sets them and
they are saved in `user.ltx`. Right-click a lens control or ADS Closeness to restore its default;
the tooltip shows the value. On the Lens pages, the Vignette, Scene, Reflections, Ghosts & Lights and Tube
groups each have a **Section Defaults** button, and **All Lens Defaults** resets all five. Reticle
Edge Softness and Off-centre Reticle Fade are on the Optics page; Scope Effects is on the General page.
Scope Effects draws the lens image, tunnel, exit pupil, reflections and light ghosts
in scopes ([`svp_scope_effects.cpp`](../src/xrGame/svp_scope_effects.cpp)).

| Control | Cvar | Range | Default |
| --- | --- | --- | --- |
| Scope Effects | `g_svp_scope_effects` | `0`/`1` | `1` |
| Scene → Warp Amount | `r__scope_distortion` | `0`-`1` | `0.02` |
| Fisheye Adjustment | `r__scope_fisheye` | `-0.2`-`0.2` | `0` |
| Edge Warp Adjustment | `r__scope_edge_warp` | `-0.2`-`0.2` | `0` |
| Edge Start Radius | `r__scope_edge_radius` | `0`-`0.95` | `0` |
| Edge Falloff | `r__scope_edge_falloff` | `1`-`8` | `3` |
| Internal Image Ghosts | `r__svp_reference_ghosts` | `0`-`1` | `1` |
| ADS Reflection (0 off, 1 as opaque as at the hip) | `r__svp_lens_environment_ads` | `0`-`1` | `0.25` |
| Tube Illumination | `r__svp_tube_illumination` | `0`-`4` | `0.005` |
| Vignette strength | `r__svp_vignette_strength` | `0`-`1` | `0.8` |
| Vignette width at minimum / maximum zoom | `r__svp_vignette_low`, `r__svp_vignette_high` | `0`-`0.9` | `0.06`, `0.23` |
| Reticle Edge Softness | `r__reticle_softness` | `1`-`4` | `1` |
| Off-centre Reticle Fade | `r__reticle_offaxis` | `0`-`1` | `1` |
| ADS Closeness | `g_svp_ads_position_multiplier` | `0.5`-`2` | `1.7` |

### Scene distortion

Warp Amount blends the authored optical scene warp from flat (`0`) to
authored (`1`); the Flat button sets it to zero. It also scales native scope fisheye and the four
additional distortion controls, which add to the authored warp rather than replace it. Edge Start
Radius protects the inner part of the field from Edge Warp Adjustment and Edge Falloff sets how
tightly it gathers at the rim; both do nothing while Edge Warp Adjustment is zero. All scene
distortion keeps the optical centre and aperture rim fixed. First-focal-plane marks follow the
distorted scene; second-focal-plane marks and dials stay fixed. Magnification, pupil and tube
coverage, glass reflection and ghost strength do not change with Warp Amount. On the physical PiP
route, ghost offsets stay relative to the primary image, so flattening does not collapse the ghosts
into it.

### Ghosts and reflections

Internal Image Ghosts scales the secondary copies of the scene image on
the physical PiP route; Light Highlights controls environmental-light highlights on the glass
separately, and neither changes reticle ghosting. What the scope view draws after its lighting
(reflections, water, rain, glass, particles, volumetric light, sunshafts) is reconstructed through the
installed tone curve. With a curve that clips at display white, clipped pixels cannot recover their
HDR energy, which keeps near-white fire particles from turning a false colour. With ADS Reflection
at 0, environment reflections disappear during ADS and direct glass highlights
remain.

### Tube illumination

Tube Illumination lights the visible inner surfaces of the scope with the selected
illumination state; `0` disables it. Fibre and reticle bloom are independent of it. SVG reticles
supply the colour, opacity and luminance; a bitmap reticle needs an explicit lit Mark Switch colour.
Only interior surfaces the eye can see receive light, so a centred view with no exposed tube shows
none. It does not change tunnelling width or pupil coverage.

### Vignette

The vignette darkens the inside edge of the lens image. Width is a fraction of the lens radius,
interpolated from the low to the high value across the active optic's magnification range;
fixed-power optics use the low value. ADS closeness does not affect it, and strength `0` disables
it. It darkens the image colour, not its pupil coverage, so it never fades the reticle. It is
separate from the physical tube shadow and twilight transmission.

### Reticle softness and fade

Reticle Edge Softness broadens antialiasing for SVG and bitmap marks
on magnified, holographic and red-dot sights without changing their scale; `1` keeps the original
filter. Off-centre Reticle Fade fades every reticle layer toward the edge of the sight while the
centred mark stays. It also sets soft pupil attenuation: at `0`, visible pupil pixels keep the
authored mark opacity and fully blocked pixels still clip; higher values blend toward optical
transmission. This applies to the colour and emission passes, including captured reflex light, but
not to SVG colour, illumination or fibre opacity.

### ADS closeness

ADS Closeness changes the lens-to-camera distance during PiP ADS: `2` halves the authored
distance, `0.5` doubles it, and `1` keeps it. The weapon, hands and attached optic move together
without changing their rotation, the HUD FOV or the reticle scale, at the weapon's ADS transition
speed including attachment modifiers. Hip fire and ordinary side aim return to the authored
placement; an active PiP side sight keeps the adjustment. The neutral optical eye is recalibrated
to the new distance, so closeness is not treated as misalignment, while sway and tunnelling still
apply. Moving the lens closer enlarges the lens, its scene and its reticle together; it does not
widen the capture or change the selected magnification. Classic and Reference apply the same
adjustment.

### Weapon depth of field

With Screen Space Shaders, weapon depth of field also reaches the weapon
seen inside the scope image. The capture runs HUD pixels through the installed `SSFX_DOF` function
and `pp_blur` shader, so the SSS settings `ssfx_wpn_dof_1` and `ssfx_wpn_dof_2` control it,
including profiles that use peripheral blur instead of depth blur. PiP has no blur settings of its
own. Night vision stays on the main display pass. With no active SSS blur the extra passes are
skipped.

## Version-safe extension rules

1. Preserve legacy weapon, zoom, 3DSS, and Mark Switch fields; PiP fields are additive.
2. Namespace new filenames and canonical sections with the author or mod identity.
3. Use `[new_section]` for a new section and `![existing_section]` only when patching a section
   already defined in the same LTX root.
4. Never ship a replacement `pip_optic_physical_specs.ltx`,
   `pip_optic_profiles.ltx`, `pip_hybrid_optics.ltx`, or `zzz_extra_scope_features.script` for a
   data-only addon.
5. Treat API and table versions as exact contracts. Feature-probe optional capabilities.
6. Increment a compatibility patch's own version whenever aliases, required sections, or runtime
   mappings change, and keep its manifest, metadata, and LTX control version synchronized.
7. Keep detachable-optic data on the attachment identity; reserve weapon-level profiles for
   permanent or integrated glass.
8. Mark both engaged and inactive hybrid states. Missing is not equivalent to explicit `false`.
9. Test fixed, variable, and switched endpoints after attach, detach, reload, and state changes.
10. Test both `r__svpscope 0` and `2`. Without the typed API the bundled publisher stays inert and
    the stock 3DSS behaviour is unchanged.

Enable `print_dltx_warnings 1` while authoring. Then use `r__svp_diag 1` and `svp_dump_optic` to
confirm the active identity, canonical spec, resolved values, and the winning DLTX source. The
runtime also writes `[PIP-OPTIC]`, `[PIP-OPTIC-ZOOM]`, `[PIP-OPTIC-GEOM]`, and script `[SVP-CONFIG]`
lines to the log for concrete bug reports. The engine's `[SVP-CONFIG]` begin, publish, and apply
lines go to `pip.log`.

## Limits

True PiP is off while `r3_msaa` is on; the scope falls back to the legacy route. On an executable
with the typed API, an optic that never resolves a typed config does not activate the second
viewport, so every optic needs a resolvable identity. Reticle glow uses one shared emission buffer
per channel, so sights visible at the same time share one blur radius.

## Renderer notes

Reticle record offsets live in `gamedata/shaders/r3/reticle_layout.h`, shared by C++ and HLSL.
Changing that layout needs matching changes in the engine's builder and in the decoder in
`gamedata/shaders/r3/reticle_vector.h` and `reticle_atlas.h`, and a format-version review.

Reticle glow settings belong to the render target and expire each frame. The active main scope
supplies the composite settings; without a valid active-scope atlas, visible main-view sights
contribute their component maxima, independent of draw order. Capture draws do not overwrite
main-view settings. Illumination and fibre keep separate buffers and controls but share the blur
sequence. Fibre blur targets are allocated on first use and kept until the render target is
destroyed; `r__scope_glass_debug 1` logs that allocation's size and CPU time once. The tube
shader's interior reflectance and enclosure gain are empirical constants, not measured material
properties.

Native reticle projection reads the weapon zoom FOV from `m_hud_fov_params.z` and the base player
FOV in degrees from `.w`; `.xy` keep the scope and minimum zoom factors. This lets the Reticle Editor's
Inspect enlarge the view without changing SFP calibration or turning a magnification dial. The
values are cleared with the other HUD constants when no weapon is active, and shaders keep their
fallback when an older engine leaves them unset.

The weapon pose publishes the ratio between its placed and authored lens depth. Capture fitting and
reticle projection, for atlas and bitmap reticles alike, use the authored depth; physical
occlusion, lens rasterization and eye tracking use the actual pose. A stale or mismatched pose
snapshot falls back to unmodified presentation.

HUD matrices are stored relative to the HUD camera (`world = hud + Device.vHudOrigin`, see
[BODYCAM_PORTING.md](BODYCAM_PORTING.md#camera-relative-hud)). The eyepiece and objective that the lens
capture reads from HUD draws, and the focal-plane points derived from them, are in that frame. The SVP
camera, the weapon pose snapshot and full-screen passes that rebuild positions through `m_inv_V` are in
world space, so the optics code converts where the two meet.
