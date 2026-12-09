#pragma once
// Opt-in, bounded engine-allocation ownership diagnostics. Does not cover SDK malloc.
XRCORE_API void perf_alloc_start();
XRCORE_API void perf_alloc_snapshot(const char* phase);

XRCORE_API void perf_alloc_refresh();
