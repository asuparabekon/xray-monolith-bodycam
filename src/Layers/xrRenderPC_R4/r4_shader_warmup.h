#pragma once

// Shader warm-up (r4_shader_warmup.cpp). Shaders missing from the cache would compile one by one on the render thread:
// at boot, and in play the first frame, aim or weapon raise that draws a PiP or 3DSS sight shader. At device creation
// (the lens glass, the scope shaders and the boot list) and at each level load (the scope shaders), worker threads
// compile them side by side; shader_compile takes that bytecode on a cache miss, and finish waits for the rest before
// the menu or play and writes it to the cache.

// device creation and level load: reads the sources and their includes, then starts the workers, which touch nothing
// but their jobs; a warm-up still running for the same PiP setting is kept
void shader_warmup_start();
// shader_compile on a cache miss: the bytecode compiled ahead for this cache file, source and flags, waiting for
// its worker if it is still compiling; null when the warm-up has none (the caller compiles)
ID3DBlob* shader_warmup_take(LPCSTR cache_file, u32 source_crc, LPCSTR entry, DWORD flags);
// level unload and device destroy: waits for the workers and drops what was not taken
void shader_warmup_stop();

// The boot (device creation, before the application exists) also warms the shaders the previous boot asked for:
// appdata/shader_boot_list.ltx, else the list shipped with the shaders (gamedata/shaders/r3/shader_boot_list.ltx).
// shader_compile: notes a shader the boot asks for (cache hit or not)
void shader_warmup_record(LPCSTR name, LPCSTR type, int skinning, LPCSTR entry, DWORD flags);
// end of renderer creation and of a level load: waits for every job (behind the compile screen at boot, the loading
// screen at a level) and writes them to the shader cache, so nothing the warm-up knows compiles in play
void shader_warmup_finish();
// first frame after boot: writes this boot's shaders to appdata for the next one
void shader_warmup_save_boot_list();
// jobs done and in all, for the compile screen; false when no warm-up runs
bool shader_warmup_progress(u32& done, u32& total);
