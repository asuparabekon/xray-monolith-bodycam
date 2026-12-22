# Source provenance

This v0.4.2 source snapshot combines the Bodycam fork with upstream engine and PiP work.

| Component | Source / checkpoint |
| --- | --- |
| Published Bodycam baseline | `asuparabekon/xray-monolith-bodycam` v0.3.1, commit `84a127c8` |
| Monolith MT integration | `themrdemonized/xray-monolith` (`dev`), merged through `1ff278a7e` (2026.12.21, Screen Space Shaders 24) |
| PiP integration | `xray-monolith-pip`, integrated through `406e7c015`; original PiP work credited to TheLostInPlace and m22 |
| Grass pipeline | TheLostInPlace's fps-clean grass work, ported onto the Bodycam scope pass |
| Reticle command-line tool | pugixml 1.14 under `src/3rd party/pugixml`, used only by `tools/reticle_vector` (the engine reads SVG with TinyXML); see `THIRD-PARTY-NOTICES.txt` |
| Steam Audio | Valve Steam Audio 4.8.1 (`sdk/include/steamaudio/`, `src/3rd party/steam_audio_serialization/`, `tools/audio/sdk/steam-audio-routes.patch`), patched as [steam-audio-xray](https://github.com/asuparabekon/steam-audio-xray) and built into `phonon.dll`, and Zstandard 1.5.7 (`src/3rd party/zstd/`) |
| Upscalers | Screen Space Shaders 24's, from `themrdemonized/xray-monolith`: NVIDIA Streamline 2.11.1 (`src/3rd party/streamline-sdk-v2.11.1/`, `sl.*.dll`, `nvngx_dlss.dll`) and AMD FidelityFX FSR 3 (`src/3rd party/FidelityFX-SDK-release-FSR3/`); the scope's DLSS instance is new in the bodycam fork; see `THIRD-PARTY-NOTICES.txt` |
| ImPlot | Vendored under `src/3rd party/implot/` (from upstream `xray-monolith`); see `THIRD-PARTY-NOTICES.txt` |
| Reference motion and optics | Accepted reference checkpoint `2b72576a7c8b4c0d6c2fb28f4f7483373ccb66ad`; original recording/export inputs are maintained separately |
| LuaJIT | `src/3rd party/luajit-2` (2.0.4) with an incremental userdata pass in the garbage collector (`lj_gc.c`) |
| Optick submodule | `bombomby/optick`, pinned by the Git submodule entry and `.gitmodules` |

## Included assets and notices

Reference character packets are included under `gamedata/bodycam_reference/character/`.
Optics constants are under `gamedata/bodycam_reference/optics/`.
Generated source headers retain their source/generator notices.

The root [License.txt](../License.txt), [THIRD-PARTY-NOTICES.txt](../THIRD-PARTY-NOTICES.txt),
component licenses and source-level notices remain part of the distribution. This summary does
not replace those notices or grant additional rights to third-party material.

## Separate projects

- [GAMMA compatibility patch](https://github.com/asuparabekon/xray-monolith-bodycam-gamma-compatibility-patch):
  mod-specific shaders, scripts, optional gun smokes, optional grass optimisation, and reticle assets
  built for G.A.M.M.A. 0.9.5.1, 3D Shader Scopes for GAMMA 5.05 (5.03+ compatible) and Atmospherics
  2.69 RC8.2; its
  `PROVENANCE.md` records their sources.

Development handoffs, investigations, and the live-test and performance tools are kept outside this
public snapshot.
