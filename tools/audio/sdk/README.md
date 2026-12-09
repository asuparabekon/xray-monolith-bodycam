# Steam Audio route patch

`steam-audio-routes.patch` targets Valve Steam Audio 4.8.1, upstream commit
`480dd64f513cc8a6437e7d5b9eb0d3f1d30c2fac`. The engine uses its baked paths with
`snd_steam_audio_pathing 1`. Keep SDK checkouts, dependencies and build output
outside this directory.

## Changes

- Resolve the actual source-to-listener route once and use it for distance,
  arrival direction and attenuation. Reject blocked endpoint connectors.
- Remove unnecessary probe detours using visibility checks. Four alternating
  refinement passes move intermediate points toward their neighboring chord or
  along either adjacent leg. Each trial checks both new segments; searches stop
  at 2 cm resolution or 14 iterations. This shortens a route within its existing
  connectivity; it does not search for a globally shortest route.
  A source's routes through different listener probes often pull to the same
  points; those take the first one's refined result instead of refining again
  (the refinement is most of the pathing cost).
- Apply the default single-edge loss to individual bends instead of feeding a
  periodic formula an accumulated angle that can exceed a full turn. Custom
  deviation callbacks still receive the accumulated angle and retain their gain.
- Emit the resolved route, including endpoint connections, through visualization.
- Correct the non-IPP complex multiply-accumulate fallback's unaligned SSE load,
  which crashed in the game's reflection processing. AVX can mask the fault, so
  the alignment test must also run without AVX.
- Fix GPU (Radeon Rays) reflection baking. Reverb batches test each probe
  against its own source and listener, and terminating one ray no longer skips
  tests for other probes. Rays that hit within the listener radius stop, as on
  the CPU backend. Inactive rays stay synchronized, bounce choices are sampled
  per ray, and the histogram keeps arrivals up to its 2.56 s capacity.
- Store Radeon Rays BVH node links as raw integer bits, with matching kernels
  (in `core/build/radeonrays.patch`). Float conversion lost links in trees with
  more than 2^24 nodes.
- On Windows, listing OpenCL devices returns an error when `OpenCL.dll` cannot
  be loaded, instead of crashing with a delay-load exception.
- Leave probe batches without baked reflections out of the reflection probe
  lookup. A paths-only batch (the coarse path layer) beside batches with baked
  reverb took a share of the interpolation weights, and the reverb data was read
  with its probe indices, past the end of its arrays.
- Add `iplProbeBatchCopyBakedProbe`: copies one probe's baked data of a layer
  (energy field and reverb) from another batch. The baker bakes each probe's
  reverb once and the game copies it into every region batch that holds it.
- The reflection probe lookup keeps the nearest 8 probes whose sphere holds the
  point, not the first 8 the tree walk meets: with overlapping spheres a near
  probe could lose its slot to a far one.

The baked file format and gains are unchanged. `OpenCL.dll` is delay-loaded, so
the DLL still loads without an OpenCL driver.
The engine's magnitude least squares headphone path decoder is not part of this
patch.

## Apply and test

Use an existing checkout of the pinned upstream commit. The helper checks the
commit and patch applicability, leaves unrelated edits intact, and performs no
checkout, reset, network access or installation:

```sh
python tools/audio/sdk/apply_patch.py "$SDK_SOURCE"          # check only
python tools/audio/sdk/apply_patch.py "$SDK_SOURCE" --apply
cmake -S tools/audio/sdk/tests -B "$RUN/sdk-tests" \
  -DSTEAMAUDIO_SOURCE="$SDK_SOURCE" -DCMAKE_BUILD_TYPE=Release
cmake --build "$RUN/sdk-tests" --parallel 1
ctest --test-dir "$RUN/sdk-tests" -C Release --output-on-failure
```

Add `-DSTEAMAUDIO_TEST_OPENCL=ON` to also run the GPU kernel test. It needs
OpenCL headers, a loader and a GPU driver, and is skipped when no OpenCL GPU is
found.

The tests keep assertions enabled in Release builds. They cover alignment and
scalar tails, loss composition and custom callbacks, actual endpoint visibility,
open-space detours, near-edge continuity, arrival direction and nonfinite input.
For MSVC, use its default SSE2 target for the alignment test; do not add global
`/arch:AVX*` flags.

## Build the DLL

Follow the pinned SDK's `core/doc/build-instructions.rst` to prepare dependencies.
The release DLL is built with MSVC 14.44, Embree 4.4, PFFFT and Radeon Rays.
Build Radeon Rays (commit `b22632c1daf94c2fbd0ea3a85c3f48b306fd8f43`) as static
libraries with the patched `core/build/radeonrays.patch` applied:

```sh
cmake -S "$SDK_SOURCE/core" -B "$RUN/sdk-build" \
  -DCMAKE_BUILD_TYPE=Release -DSTEAMAUDIO_BUILD_TESTS=OFF \
  -DSTEAMAUDIO_BUILD_BENCHMARKS=OFF -DSTEAMAUDIO_BUILD_SAMPLES=OFF \
  -DSTEAMAUDIO_ENABLE_EMBREE=ON -DSTEAMAUDIO_ENABLE_IPP=OFF \
  -DSTEAMAUDIO_ENABLE_RADEONRAYS=ON -DSTEAMAUDIO_ENABLE_TRUEAUDIONEXT=OFF
cmake --build "$RUN/sdk-build" --config Release --target phonon --parallel 1
```

Check that the generated compilation flags contain `IPL_USES_EMBREE` and
`IPL_USES_RADEONRAYS`; CMake can disable an unavailable backend. The phonon
target delay-loads `OpenCL.dll`. Check with `dumpbin /dependents` that it is
listed only under the delay load dependencies.

Building with MSVC under Wine on Linux needs these toolchain workarounds, which
are separate from the patch: short `Q:` drive paths; explicit absolute source
and binary directories for CMake subdirectories; a unique build directory for
each Embree common library; and translating the obsolete Embree options
QUADS/HAIR/SUBDIV to QUAD/CURVE/SUBDIVISION; a CMake project for Radeon Rays in
place of its premake files; and an `OpenCL.lib` import library made from Wine's
`opencl.dll` exports.

Before shipping a new build, run these tests on Windows, check real maps in the
game, and ship the new DLL in the core zip. Keep the previous DLL so it can be restored.

## Maintenance repository

The patched SDK source is published as [steam-audio-xray](https://github.com/asuparabekon/steam-audio-xray).
This directory holds the matching patch and its tests for engine checkouts, with the upstream pin.
