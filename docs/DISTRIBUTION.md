# Distribution

The Bodycam build ships as three packages: the core, the Bodycam GAMMA Patch and the optional Steam Audio
Cache. The engine repo carries only
gamedata that works on plain Anomaly, and every file that replaces another mod's file ships in a
separate MO2 mod.

| Package | Repo | Install |
| --- | --- | --- |
| Core: engine and core gamedata | this repo | `bin` into `Anomaly\bin`, the db0 into `Anomaly\db\mods` |
| Bodycam GAMMA Patch (required on G.A.M.M.A. or with 3DSS) | `asuparabekon/xray-monolith-bodycam-gamma-compatibility-patch` | MO2 installer; the conflicts it must win are in its README |
| Xray Monolith Bodycam Steam Audio Cache (optional) | release asset, built with `-steam_audio_bake` | MO2 mod: `gamedata\steam_audio\<level>.bin` and `<level>.coarse.bin` for each level |

The grass optimisation, once its own package (`xray-monolith-bodycam-grass-optimisation-patch`), is an
option of the Bodycam GAMMA Patch's installer.

The core zip holds `bin\` (exe, pdb, Steam Audio's `phonon.dll` for `snd_steam_audio`, NVIDIA's
`sl.interposer.dll`, and `bin\streamline\` with the Streamline plugins and `nvngx_dlss.dll` for
`ssfx_upscaler dlss`; docs/UPSCALER.md),
`db\mods\00_modded_exes_gamedata.db0`, `README.md`, `License.txt`, `THIRD-PARTY-NOTICES.txt`,
`docs/DISTRIBUTION.md` and a `BUILD-MANIFEST.txt` with the sha256 of each file and the repo commit.
The mod zip, built as `Bodycam GAMMA Patch <version>.zip` and published as
`Bodycam-GAMMA-Patch-<version>.zip`, is an MO2 installer (FOMOD): `fomod/`, `core/`
(`meta.ini`, `README.md`, `PROVENANCE.md` and the gamedata every install gets) and `options/<id>/gamedata/`
for each option. The repo's `installer.ini` assigns files to options.

No gamedata path ships in two packages except core files a mod overrides on purpose
(`night_vision.h` and, in the grass option, the two `deffer_tree_branch_*.vs` stubs, in the Bodycam
GAMMA Patch) and core mirrors. The mirrors are core scripts and texts the Bodycam GAMMA Patch ships as exact
copies, because a G.A.M.M.A. install keeps older Monolith copies of them loose in `Anomaly\gamedata`,
which outrank the core db0. They must match the core files of the same engine version, line endings
aside.

## What the core may contain

Only what plain Anomaly and this exe need, modelled on upstream xray-monolith's gamedata. Core shaders
resolve their includes from this repo and the base Anomaly archive alone.

Passes built on another mod ship with the Bodycam GAMMA Patch, even when the engine creates them: the
PiP lens glue (`scope_color_write`, `scope_depth_write`, `svp_taa_stamp`, `svp_distort_stamp`,
`svp_lens_stencil*`, `scope_vertex`), the Reference reticle, glyph, mesh, tonemap and capture-light
passes, the glass fallback and emission passes, the physical glass shading headers (`scope_glass_*.h` except
`scope_glass_tint.h`, `scope_reference_glass*.h`, `svp_hooks_*.h` except `svp_hooks_common.h` and
`svp_hooks_shadow.h`), and the Screen Space Shaders
fog and weapon depth of field passes. `EnsureScopeShaders` (`svp_optics.cpp`) creates them only when
the 3D Shader Scopes framework (`scope_3dss_common.h`, `scope_common.h`, `scope_color_write.ps`) is
installed; on plain Anomaly it logs that the framework is not installed and creates nothing, and the
shader warm-up skips files that do not exist. `scope_defines.h` stays in the core: the engine's C++
includes it for the scope phase numbers the patch shaders read. Data tables keep their engine half in the core (the
`optic_*` rows of `pip_optic_physical_specs.ltx`, an empty `pip_hybrid_optics.ltx`); the rows naming
G.A.M.M.A. weapons and 3DSS sights ship in the patch as DLTX (`mod_pip_*_gamma_patch.ltx`).

Everything that patches 3DSS, SSS, Beef's NVG, Boomsticks or GAMMA scripts, and the GAMMA weapon rows
for PiP's data tables (DLTX `mod_pip_*_gamma_patch.ltx`), belongs in the Bodycam GAMMA Patch.
