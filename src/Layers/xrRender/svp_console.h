#ifndef svp_consoleH
#define svp_consoleH
#pragma once

// true PiP second viewport (SVP) console vars, the complete extern set
// definitions and registration live in svp_console.cpp

extern ECORE_API int scope_svp_enabled; // effective true PiP mode: r__svpscope, or 0 without the PiP lens shaders
void svp_set_lens_shaders_installed(bool installed); // the renderer's shader folder check, once per device
// false: no PiP work at all, not even at load (glass variants, probes, typed Lua API); stock 3DSS runs alone
extern ECORE_API bool svp_lens_shaders_installed;
extern ECORE_API int scope_debug; // scope debug overlay level
extern ECORE_API int ps_r__3db_debug; // ballistics overlay level

// render / perf
extern ECORE_API int ps_r__svp_diag;
extern ECORE_API int ps_r__svp_cop_diag;
extern ECORE_API float ps_r__scope_fisheye;
extern ECORE_API float ps_r__scope_edge_warp;
extern ECORE_API float ps_r__scope_distortion;
extern ECORE_API float ps_r__scope_edge_radius;
extern ECORE_API float ps_r__scope_edge_falloff;
extern ECORE_API float ps_r__svp_reference_ghosts; // scale of the Reference ghost images, 1 keeps the profile value
extern ECORE_API int ps_r__svp_reference_coating; // 0 turns the Reference glass material off
extern ECORE_API int ps_r__svp_reference_native_compare; // 1 shows the stock scope image and glass
extern ECORE_API int ps_r__svp_report;
extern ECORE_API int ps_r__scope_glass;
extern ECORE_API int ps_r__scope_glass_debug;
// session-lifetime ever-fired ledger latches, set at the gated call sites, swept once per session
extern ECORE_API u32 svp_ledger_cull_reject;
extern ECORE_API u32 svp_ledger_ssa_culled;
extern ECORE_API u32 svp_ledger_cull_reject_ident;
extern ECORE_API u32 svp_ledger_lights_mirrored;
extern ECORE_API u32 svp_ledger_lights_skipped;
extern ECORE_API u32 svp_ledger_lod_scale;
extern ECORE_API u32 svp_ledger_distort_guard;
extern ECORE_API u32 svp_ledger_disc_latch;
extern ECORE_API u32 svp_ledger_fwd_keep;
extern ECORE_API u32 svp_ledger_grass_cull;
extern ECORE_API float ps_r__svp_adaptive_res;
extern ECORE_API float ps_r__svp_lod;
extern ECORE_API float ps_r__svp_cull_ssa;
extern ECORE_API int ps_r__svp_cull;
extern ECORE_API int ps_r__svp_light_cull;
extern ECORE_API int ps_r__svp_skip_motionblur;
extern ECORE_API int ps_r__svp_skip_hud_distort;
extern ECORE_API int ps_r__svp_wpn_dof;
extern ECORE_API int ps_r__svp_emissive;
extern ECORE_API int ps_r__svp_skip_ssr;
extern ECORE_API int ps_r__svp_skip_volumetric;
extern ECORE_API int ps_r__svp_skip_grass;
extern ECORE_API int ps_r__svp_grass_cull;
extern ECORE_API int ps_r__svp_sss_sun;

// optics derivation
extern ECORE_API float ps_r__svp_near;
extern ECORE_API int ps_r__svp_roll_stabilize;
extern ECORE_API int ps_r__svp_taa_mask;
extern ECORE_API int ps_r__svp_bloom;
extern ECORE_API int ps_r__svp_local_exposure;
extern ECORE_API int ps_r__svp_light_capture;
extern ECORE_API int ps_r__svp_npc_detail;
extern ECORE_API int ps_r__svp_thermal_sim;
extern ECORE_API float ps_r__svp_twilight;
extern ECORE_API float ps_r__svp_parallax;
extern ECORE_API float ps_r__svp_near_blur;
extern ECORE_API int ps_r__svp_authored_optics;
extern ECORE_API int ps_r__svp_reflex_capture;
extern ECORE_API int ps_r__svp_measured_optics; // measured lens geometry fills unauthored optics, registered in svp_console.cpp
extern ECORE_API float ps_r__svp_lens_environment;
extern ECORE_API float ps_r__svp_lens_environment_ads;
extern ECORE_API float ps_r__svp_lens_edge_width;
extern ECORE_API float ps_r__svp_tube_illumination;
extern ECORE_API float ps_r__svp_lens_direct;
extern ECORE_API float ps_r__svp_lens_ghosts;
extern ECORE_API float ps_r__svp_lens_opacity;
extern ECORE_API int ps_r__svp_lens_debug;
extern ECORE_API int ps_r__svp_lens_diagnostics;
extern ECORE_API int ps_r__svp_frame_burst;
extern ECORE_API int ps_r__svp_frame_burst_scale;
extern ECORE_API int ps_r__svp_lens_env_convention;
extern ECORE_API float ps_r__svp_lens_hue;
extern ECORE_API float ps_r__svp_lens_saturation;
extern ECORE_API float ps_r__svp_lens_blur;
extern ECORE_API float ps_r__svp_lens_dirt;
extern ECORE_API float ps_r__svp_lens_head;
extern ECORE_API int ps_r__svp_lens_shooter;
extern ECORE_API int ps_r__svp_lens_shooter_hip;
extern ECORE_API float ps_r__svp_lens_shooter_ads;
extern ECORE_API float ps_r__svp_lens_shooter_x, ps_r__svp_lens_shooter_y, ps_r__svp_lens_shooter_z;
extern ECORE_API float ps_r__svp_lens_head_albedo;

// glass / reticle cosmetics
extern ECORE_API int ps_r__svp_chroma;
extern ECORE_API float ps_r__svp_field_curve;
extern ECORE_API int ps_r__svp_field_stop;
extern ECORE_API float ps_r__svp_rain_optic;
extern ECORE_API float ps_r__svp_rain_debug;
extern ECORE_API int ps_r__svp_uv_debug;
extern ECORE_API float ps_r__svp_sharpen;
extern ECORE_API int ps_r__svp_nvg_objective;
extern ECORE_API int ps_r__svp_clipon;
extern ECORE_API int ps_r__svp_nearblur_scatter;
// the scope view renders below its image size and DLSS upscales it (set by EnsureTargetSVP, not a cvar)
extern bool g_svp_scope_upscaled;

// registers every svp console command, called once from xrRender_initconsole
extern void svp_console_init();

// prints the [SVP-LEDGER] inert-path sweep, called once per session from svpCamera
extern void svp_ledger_sweep();

#endif
