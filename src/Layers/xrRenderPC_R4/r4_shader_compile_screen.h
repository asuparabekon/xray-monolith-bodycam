#pragma once
#include <functional>

// The compile screen (r4_shader_compile_screen.cpp). At boot, before the application exists, shaders missing from the
// cache compile for a minute or more on the main thread, which would stop handling window messages and look frozen.
// While they compile the main thread keeps the window responsive and shows their progress.

// runs compile on a worker thread and waits for it with the screen shown at boot; otherwise calls it here
HRESULT shader_compile_screen_run(const std::function<HRESULT()>& compile, LPCSTR shader = nullptr);
// waits for an event, with the screen shown at boot
void shader_compile_screen_wait(HANDLE event, LPCSTR shader = nullptr);
// after boot, before each Present: draws the screen over the engine's frame, fading out, then frees it
void shader_compile_screen_fade();
// device destroy: frees the screen if the boot ended before its fade
void shader_compile_screen_close();
