#pragma once
// Bodycam log diagnostics. Off unless a level is set on the console.
namespace Bodycam
{
// Level 1: one line per decision or event. Level 2: per-frame traces.
bool DiagnosticsEnabled(int level);

// F8 HUD precision probe, bodycam_hud_precision_probe 1: one [F8-HUD] line per frame (not saved).
extern int g_hud_precision_probe;
void ProbeHudPrecision(const Fmatrix& item_transform);

// F8 camera-relative HUD, bodycam_hud_relative (default 1, not saved): 0 stores the HUD in world space as before.
extern int g_hud_relative;
}
