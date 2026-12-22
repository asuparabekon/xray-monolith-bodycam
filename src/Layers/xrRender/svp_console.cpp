#include "stdafx.h"
#pragma hdrstop

#include "svp_console.h"

#include "../../xrEngine/xr_ioconsole.h"
#include "../../xrEngine/xr_ioc_cmd.h"
#include "../../xrEngine/device.h"
#include "../../xrEngine/svp_console_policy.h"

int scope_svp_enabled = 0; // effective true PiP mode: r__svpscope while the PiP lens shaders are installed, else 0
static int svp_scope_requested = 0; // r__svpscope as set, the value user.ltx keeps
bool svp_lens_shaders_installed = true; // until the renderer looks in the shader folder

// every PiP reader follows scope_svp_enabled, so missing lens shaders leave the stock route alone
static void svp_scope_mode_apply()
{
	const int mode = svp_lens_shaders_installed ? svp_scope_requested : 0;
	if (mode == scope_svp_enabled)
		return;
	scope_svp_enabled = mode;
	Device.m_SecondViewport.SetOpticScopeMode(static_cast<u8>(mode));
}

void svp_set_lens_shaders_installed(bool installed)
{
	if (!installed && svp_lens_shaders_installed)
		Msg("* [SVP] PiP lens shaders not installed, true PiP off (stock scope route)");
	svp_lens_shaders_installed = installed;
	svp_scope_mode_apply();
}
// SVP perf diagnostics: throttled log of [SVP-RES] over-render ratio + [SVP-ALLOC] target size while scoped, 0 = off
int ps_r__svp_diag = 0;
bool g_svp_scope_upscaled = false;
// svp optics diagnostics, 1 = throttled [SVPCOP]/[SVP-HUD]/[SVP-BARREL], 2 = adds the per-frame [SVP-AIM] reticle-vs-screen-center delta
int ps_r__svp_cop_diag = 0;
float ps_r__svp_reference_ghosts = 1.f;
float ps_r__scope_fisheye = 0.f;
float ps_r__scope_edge_warp = 0.f;
float ps_r__scope_distortion = 0.02f; // Blend all scene distortion from flat (0) to authored (1).
float ps_r__scope_edge_radius = 0.f;
float ps_r__scope_edge_falloff = 3.f;
int ps_r__svp_reference_coating = 1;
int ps_r__svp_reference_native_compare = 0;
int ps_r__svp_report = 0; // svp one-shot report, 1 re-dumps [SVP-CFG] + [SVP-FILES] on the next scoped frame then clears itself
extern int ps_scope_vslr;
extern int ps_scope_vslr_debug;
extern int ps_scope_vslr_smooth;
extern int ps_scope_vslr_move_interval;
extern int ps_scope_vslr_cost;
extern float ps_scope_vslr_indirect;
int ps_r__scope_glass = 1; // DrawShader routes glass meshes to the glass material while on; read at draw time
int ps_r__scope_glass_debug = 0; // log each configured scope-glass material route during resource creation
float ps_r__svp_lens_environment = 1.f;
float ps_r__svp_lens_environment_ads = .25f;
float ps_r__svp_lens_edge_width = 0.f; // scales the inked lens edge band and bevel (scope_glass_edge.h), 0 = none
float ps_r__svp_tube_illumination = 0.005f;
float ps_r__svp_lens_direct = 1.f;
float ps_r__svp_lens_ghosts = 1.f;
float ps_r__svp_lens_opacity = 1.f;
int ps_r__svp_lens_debug = 0;
int ps_r__svp_lens_diagnostics = 0;
int ps_r__svp_frame_burst = 0;
int ps_r__svp_frame_burst_scale = 4;
int ps_r__svp_lens_env_convention = 0; // lens environment cube convention: 0 auto, 1 sky-only, 2 full sphere
// PiP lens look adjustments (pip_imgui Lens tab)
float ps_r__svp_lens_hue = 0.f; // coating hue shift in turns
float ps_r__svp_lens_saturation = .64f; // coating saturation scale
float ps_r__svp_lens_blur = .1f; // extra reflection blur, -1 sharper .. 1 fully rough
float ps_r__svp_lens_dirt = 1.f; // glass dirt scale
float ps_r__svp_lens_head = .09f; // radius in metres of the player figure's head in the lens reflection, 0 off
int ps_r__svp_lens_shooter = 1; // the player's own body in the lens reflection, 0 off
int ps_r__svp_lens_shooter_hip = 0; // also while not aiming
float ps_r__svp_lens_shooter_ads = 0.f; // how far the player's silhouette dims the scope image, 0 physical
// metres the player's reflected body is moved from the eye: x right, y up, z forward
float ps_r__svp_lens_shooter_x = -.042f;
float ps_r__svp_lens_shooter_y = .004f;
float ps_r__svp_lens_shooter_z = -.012f;
float ps_r__svp_lens_head_albedo = .2f; // brightness of that head's lit face
// session-lifetime ever-fired ledger latches, one per instrumented gated path, never per-frame
// reset, the [SVP-LEDGER] sweep flags any still zero while its gate cvar is on
u32 svp_ledger_cull_reject = 0;
u32 svp_ledger_ssa_culled = 0;
u32 svp_ledger_cull_reject_ident = 0;
u32 svp_ledger_lights_mirrored = 0;
u32 svp_ledger_lights_skipped = 0;
u32 svp_ledger_lod_scale = 0;
u32 svp_ledger_distort_guard = 0;
u32 svp_ledger_disc_latch = 0;
u32 svp_ledger_fwd_keep = 0;
u32 svp_ledger_grass_cull = 0;
// 3db ballistics overlay, 1 = bone markers + fire axis + crosshair ray + sight line + mrad log, 2 = adds the zeroed ray, 3 = adds fading
// shot tracers
int ps_r__3db_debug = 0;
// adaptive SVP resolution: size the SVP render to the on-screen eyepiece disc * this margin. 0 = off (full svp_height), 1.0 = render
// exactly at the disc (sharpest, mild pan shimmer), 1.2 = keep ~1.2x SSAA. big oculars clamp to no-op
float ps_r__svp_adaptive_res = 1.2f;
// SVP LOD reduction strength [0..1]: scale the scope's LOD selection to its true pixel coverage (coarser at low mag, capped at the main
// view so zoomed detail is never worse). 0 = off
float ps_r__svp_lod = 1.0f;
// SVP small-object cull strength: skip scope geometry below this * the LOD-out ssa, scaled by magnification (tiny distant clutter at low
// mag). 0 = off, higher = more aggressive
float ps_r__svp_cull_ssa = 4.0f;
// svpscope 2 geometric objective (single-lens scopes have no distinct front lens to capture, derive it
// along the optical axis from the eyepiece), lengths are in eyepiece radii (the only mesh-scale-robust
// unit), refined per scope from real objective_mm later
float ps_r__svp_near = 0.0f; // objective near plane, 0 = auto from the nearest drawn weapon, positive meters = manual override
int ps_r__svp_roll_stabilize = 0; // svp scope tilt stabilization (0 = weapon-relative image, 1 = view-level image)
// svp stamp the taa mask over the composited lens so the main resolve keeps the svp viewport taa there (0 = let the main taa re-resolve
// the lens)
int ps_r__svp_taa_mask = 1;
int ps_r__svp_bloom = 1; // svp bloom on the scope pass so magnified bright sources flare (0 = off)
// svp scope-local eye adaptation, the image grades by the scope's own measured exposure (0 = main exposure)
int ps_r__svp_local_exposure = 1;
int ps_r__svp_light_capture = 1; // svp capture lights for the scope cone past the main frustum/fog cull (0 = main-view lights only)
// svp keep dynamic parts the main view discards as subpixel (distant NPC heads), the scope resolves them (0 = stock discard)
int ps_r__svp_npc_detail = 1;
int ps_r__svp_thermal_sim = 1; // svp digital-sensor sim on thermal displays: sensor cell grid + per-cell noise (0 = clean optical image)
// svp exit-pupil twilight dimming: zooming shrinks the exit pupil below the dark-adapted eye and the image dims, day scenes unaffected (0
// = off)
float ps_r__svp_twilight = 1.0f;
float ps_r__svp_parallax = 0.0f; // svp reticle parallax, 0 = pinned center (default), 1 = the real eye deflection response
float ps_r__svp_near_blur = 1.0f; // svp near-field defocus strength on the scope image (svpscope 2, 0 = off)
int ps_r__svp_nearblur_scatter = 0; // svp near-blur composite, 0 = gather default look, 1 = scatter accumulator
// svp use the authored per-scope scope_objective_lens_offset for the front plane + defocus aperture (0 = measured geometry only)
int ps_r__svp_authored_optics = 1;
int ps_r__svp_measured_optics = 1; // svp fill the objective offset + mm from mesh detection when authored ltx is absent
int ps_r__svp_reflex_capture = 1; // svp hybrid reflex through the objective camera, 0 keeps the 1x fallback
// svp keep the authored per-scope chromatic aberration on glass under true PiP, scaled by zoom (0 = stripped with clean optics)
int ps_r__svp_chroma = 1;
float ps_r__svp_field_curve = 1.0f; // svp field curvature edge softness, outer field blurs like a real non-flat-field scope (0 = flat)
float ps_svp_vignette_strength = 0.8f;
float ps_svp_vignette_low = 0.06f;
float ps_svp_vignette_high = 0.23f;
int ps_r__svp_field_stop = 1; // svp ocular field stop rim vignette from the capped pupil penumbra (0 = off)
float ps_r__svp_rain_optic = 1.0f; // svp rain droplets on the objective glass, scaled by rain density (0 = off)
// svp forces the scope rain regardless of weather, the value stands in for rain density (0 = live weather)
float ps_r__svp_rain_debug = 0.0f;
int ps_r__svp_uv_debug = 0; // svp sample coordinate display 0 off 1 V 2 U
float ps_r__svp_sharpen = 0.35f; // svp contrast-adaptive sharpen on the scope image (0 = off, 1 = max)
int ps_r__svp_nvg_objective = 1; // svp lens draws the centered tube class so wearer mask furniture stays off the glass
int ps_r__svp_clipon = 1; // svp a clip-on ahead of the objective owns the entrance (0 = lens pair front)
// svp cull the scope geometry to the scope frustum, the SVP re-submits the whole main-frustum world otherwise (1 = on)
int ps_r__svp_cull = 1;
int ps_r__svp_skip_motionblur = 0; // svp skip motion blur on the scope pass, magnified blur is an artifact and a small cost (0 = keep)
// svp skip hud-layer distortion on the scope pass, the muzzle heat billboard sits on the entrance pupil and warps the image (1 = skip)
int ps_r__svp_skip_hud_distort = 1;
// note the distort guard always keeps the lens footprint unwarped in the main view, this only covers the scope pass
int ps_r__svp_wpn_dof = 1; // svp pass the sss weapon dof constants through while scoped (0 = zeroed)
int ps_r__svp_emissive = 1; // svp replay self-illum geometry into the scope image so lamps glow through the scope (0 = main-only emissive)
int ps_r__svp_skip_ssr = 0; // svp scope reflections, 0 reflective water + SSR (default), 1 flat water + SSR, 2 flat water + no SSR
int ps_r__svp_skip_volumetric = 0; // svp skip volumetric lights on the scope pass, subtle at magnification (0 = keep)
int ps_r__svp_skip_grass = 0; // svp skip grass/details on the scope pass, near grass is mostly off a zoomed cone (0 = keep)
int ps_r__svp_grass_cull = 1; // svp draw only the grass slot spans the scope view keeps (0 = draw every main-view span)
int ps_r__svp_sss_sun = 0; // svp compute the scope SSS pass and keep the sun contact shadow term on the scope, expensive (0 = off)
// svp cone-cull the mirrored light blends, skip a light whose sphere never meets the scope cone (1 = on, 0 = mirror everything)
int ps_r__svp_light_cull = 1;

int scope_debug = 0;

class CCC_SvpScopeMode final : public CCC_Integer
{
public:
	CCC_SvpScopeMode(LPCSTR name, int* value, int minimum, int maximum) : CCC_Integer(name, value, minimum, maximum) {}

	void Execute(LPCSTR args) override
	{
		const int requested = atoi(args);
		if (requested < min || requested > max)
		{
			InvalidSyntax();
			return;
		}

		const int canonical = requested ? 2 : 0;
		if (canonical && !svp_lens_shaders_installed)
			Msg("* [SVP] PiP lens shaders not installed, true PiP stays off");
		if (canonical == svp_scope_requested)
		{
			if (requested != canonical)
				Msg("[SVP-CONFIG] requested=%d mode=%d state=unchanged", requested, *value);
			return;
		}

		svp_scope_requested = canonical;
		svp_scope_mode_apply();
		Msg("[SVP-CONFIG] requested=%d mode=%d state=invalidated", requested, *value);
	}

	// keep the chosen mode when the lens shaders are missing for a session
	void Save(IWriter* F) override { F->w_printf("%s %d\r\n", cName, svp_scope_requested); }
};

void svp_console_init()
{
#if defined(USE_DX11)
	// Keep the shared default off for other renderers
	// DX11 starts in objective true PiP unless user config disables it
	svp_scope_requested = 2;
	svp_scope_mode_apply();
	CMD4(CCC_SvpScopeMode, "r__svpscope", &scope_svp_enabled, 0, 2);
	CMD4(CCC_Integer, "r__svp_diag", &ps_r__svp_diag, 0, 1); // SVP perf diagnostics log (0 = off)
	CMD4(CCC_Integer, "r__svp_reference_native_compare", &ps_r__svp_reference_native_compare, 0, 1);
	CMD4(CCC_Integer, "r__svp_reference_coating", &ps_r__svp_reference_coating, 0, 1);
	CMD4(CCC_Float, "r__svp_reference_ghosts", &ps_r__svp_reference_ghosts, 0.f, 1.f);
	CMD4(CCC_Float, "r__scope_fisheye", &ps_r__scope_fisheye, -0.2f, 0.2f);
	CMD4(CCC_Float, "r__scope_edge_warp", &ps_r__scope_edge_warp, -0.2f, 0.2f);
	CMD4(CCC_Float, "r__scope_distortion", &ps_r__scope_distortion, 0.f, 1.f);
	CMD4(CCC_Float, "r__scope_edge_radius", &ps_r__scope_edge_radius, 0.f, 0.95f);
	CMD4(CCC_Float, "r__scope_edge_falloff", &ps_r__scope_edge_falloff, 1.f, 8.f);
	CMD4(CCC_Integer, "r__svp_cop_diag", &ps_r__svp_cop_diag, 0, 2); // svp optics log (1 = throttled, 2 = + per-frame [SVP-AIM])
	CMD4(CCC_Integer, "r__svp_report", &ps_r__svp_report, 0, 1); // svp one-shot [SVP-CFG]+[SVP-FILES] re-dump, self-clearing
	CMD4(CCC_Integer, "r__svp_stats", &ps_r__svp_stats, 0,
		3); // per-viewport render stats overlay (1 = compact, 2 = per-section breakdown, 3 = lean main view)
	CMD4(CCC_Integer, "r__scope_vslr", &ps_scope_vslr, 0, 1); // scope glass reflects the captured scene
	CMD4(CCC_Integer, "r__scope_vslr_debug", &ps_scope_vslr_debug, 0,
		5); // 1 debug sphere, 2 sphere and [VSLR-COST], 3-5 capture lit by sun shadow, ambient or sun alone
	CMD4(CCC_Integer, "r__scope_vslr_smooth", &ps_scope_vslr_smooth, 0, 1); // capture while moving, blend between captures
	CMD4(CCC_Integer, "r__scope_vslr_move_interval", &ps_scope_vslr_move_interval, 0, 250); // least ms between captures while moving
	CMD4(CCC_Integer, "r__scope_vslr_cost", &ps_scope_vslr_cost, 0, 1); // [VSLR-COST] once a second, no debug sphere
	CMD4(CCC_Float, "r__scope_vslr_indirect", &ps_scope_vslr_indirect, 0.f, 16.f); // bounced light in the capture
	CMD4(CCC_Integer, "r__scope_glass", &ps_r__scope_glass, 0, 1);
	CMD4(CCC_Integer, "r__scope_glass_debug", &ps_r__scope_glass_debug, 0, 1);
	CMD4(CCC_Float, "r__svp_lens_environment", &ps_r__svp_lens_environment, 0.f, 4.f);
	CMD4(CCC_Float, "r__svp_tube_illumination", &ps_r__svp_tube_illumination, 0.f, 4.f);
	CMD4(CCC_Float, "r__svp_lens_environment_ads", &ps_r__svp_lens_environment_ads, 0.f, 1.f);
	CMD4(CCC_Float, "r__svp_lens_edge_width", &ps_r__svp_lens_edge_width, 0.f, 4.f);
	CMD4(CCC_Float, "r__svp_lens_direct", &ps_r__svp_lens_direct, 0.f, 4.f);
	CMD4(CCC_Float, "r__svp_lens_ghosts", &ps_r__svp_lens_ghosts, 0.f, 4.f);
	CMD4(CCC_Float, "r__svp_lens_opacity", &ps_r__svp_lens_opacity, 0.f, 4.f);
	CMD4(CCC_Integer, "r__svp_lens_debug", &ps_r__svp_lens_debug, 0,
		13); // 10: the scope reflection capture seen straight through the glass, 11: the viewer's mirror image in the reflection,
			// 12: the eyepiece's inner-surface reflections alone, 13: the lens edge and the dirt's scattered light alone
	CMD4(CCC_Integer, "r__svp_lens_diagnostics", &ps_r__svp_lens_diagnostics, 0, 1);
	CMD4(CCC_Integer, "r__svp_frame_burst", &ps_r__svp_frame_burst, 0, 600); // saves the next N frames to logs/burst (debug)
	CMD4(CCC_Integer, "r__svp_frame_burst_scale", &ps_r__svp_frame_burst_scale, 1, 8); // burst frames scaled down by this
	CMD4(CCC_Integer, "r__svp_lens_env_convention", &ps_r__svp_lens_env_convention, 0, 2);
	CMD4(CCC_Float, "r__svp_lens_hue", &ps_r__svp_lens_hue, -0.5f, 0.5f);
	CMD4(CCC_Float, "r__svp_lens_saturation", &ps_r__svp_lens_saturation, 0.f, 3.f);
	CMD4(CCC_Float, "r__svp_lens_blur", &ps_r__svp_lens_blur, -1.f, 1.f);
	CMD4(CCC_Float, "r__svp_lens_dirt", &ps_r__svp_lens_dirt, 0.f, 4.f);
	CMD4(CCC_Float, "r__svp_lens_head", &ps_r__svp_lens_head, 0.f, .2f);
	CMD4(CCC_Integer, "r__svp_lens_shooter", &ps_r__svp_lens_shooter, 0, 1);
	CMD4(CCC_Integer, "r__svp_lens_shooter_hip", &ps_r__svp_lens_shooter_hip, 0, 1);
	CMD4(CCC_Float, "r__svp_lens_shooter_ads", &ps_r__svp_lens_shooter_ads, 0.f, 1.f);
	CMD4(CCC_Float, "r__svp_lens_shooter_x", &ps_r__svp_lens_shooter_x, -.3f, .3f);
	CMD4(CCC_Float, "r__svp_lens_shooter_y", &ps_r__svp_lens_shooter_y, -.3f, .3f);
	CMD4(CCC_Float, "r__svp_lens_shooter_z", &ps_r__svp_lens_shooter_z, -.3f, .3f);
	CMD4(CCC_Float, "r__svp_lens_head_albedo", &ps_r__svp_lens_head_albedo, 0.f, 1.f);
	CMD4(CCC_Integer, "r__3db_debug", &ps_r__3db_debug, 0, 3); // 3db overlay (1 = markers + axes, 2 = + zeroed ray, 3 = + tracers)
	CMD4(CCC_Float, "r__svp_adaptive_res", &ps_r__svp_adaptive_res, 0.0f,
		2.0f); // size the scope image to the eyepiece disc * margin (0 = half the display height, 1.2 recommended)
	CMD4(CCC_Float, "r__svp_lod", &ps_r__svp_lod, 0.0f, 1.0f); // SVP LOD reduction strength (0 = off)
	CMD4(CCC_Float, "r__svp_cull_ssa", &ps_r__svp_cull_ssa, 0.0f, 8.0f); // SVP small-object cull strength (0 = off)
	CMD4(CCC_SvpVolatileFloat, "r__svp_near", &ps_r__svp_near, 0.0f, 0.5f); // objective near plane (0 = auto), session only
	CMD4(CCC_Integer, "r__svp_roll_stabilize", &ps_r__svp_roll_stabilize, 0,
		1); // svp keep the scope world level on lean/cant (0 = realistic image-tilts-with-cant)
	CMD4(CCC_Integer, "r__svp_taa_mask", &ps_r__svp_taa_mask, 0, 1);
	CMD4(CCC_Integer, "r__svp_bloom", &ps_r__svp_bloom, 0, 1); // svp bloom on the scope pass
	CMD4(CCC_Integer, "r__svp_local_exposure", &ps_r__svp_local_exposure, 0, 1); // svp scope-local eye adaptation
	CMD4(CCC_Integer, "r__svp_light_capture", &ps_r__svp_light_capture, 0, 1); // svp scope-cone light capture
	CMD4(CCC_Integer, "r__svp_npc_detail", &ps_r__svp_npc_detail, 0, 1);
	CMD4(CCC_Integer, "r__svp_thermal_sim", &ps_r__svp_thermal_sim, 0, 1); // svp thermal digital-sensor sim (0 = clean)
	CMD4(CCC_Float, "r__svp_twilight", &ps_r__svp_twilight, 0.0f, 1.0f); // svp exit-pupil twilight dimming strength (0 = off)
	CMD4(CCC_Float, "r__svp_parallax", &ps_r__svp_parallax, 0.0f, 10.0f);
	CMD4(CCC_Float, "r__svp_near_blur", &ps_r__svp_near_blur, 0.0f, 3.0f); // svp near-field defocus strength (0 = off)
	CMD4(CCC_Integer, "r__svp_nearblur_scatter", &ps_r__svp_nearblur_scatter, 0, 1);
	CMD4(CCC_Integer, "r__svp_authored_optics", &ps_r__svp_authored_optics, 0, 1);
	CMD4(CCC_Integer, "r__svp_measured_optics", &ps_r__svp_measured_optics, 0, 1);
	CMD4(CCC_Integer, "r__svp_reflex_capture", &ps_r__svp_reflex_capture, 0, 1); // svp hybrid reflex through the objective camera
	CMD4(CCC_Integer, "r__svp_chroma", &ps_r__svp_chroma, 0,
		1); // svp keep authored chromatic aberration on glass, zoom scaled (0 = stripped)
	// user knob, the workbench global lens slider writes it live
	CMD4(CCC_Float, "r__svp_field_curve", &ps_r__svp_field_curve, 0.0f, 3.0f);
	CMD4(CCC_Float, "r__svp_vignette_strength", &ps_svp_vignette_strength, 0.f, 1.f);
	CMD4(CCC_Float, "r__svp_vignette_low", &ps_svp_vignette_low, 0.f, 0.9f);
	CMD4(CCC_Float, "r__svp_vignette_high", &ps_svp_vignette_high, 0.f, 0.9f);
	CMD4(CCC_Integer, "r__svp_field_stop", &ps_r__svp_field_stop, 0, 1); // svp ocular field stop rim vignette (0 = off)
	CMD4(CCC_Float, "r__svp_rain_optic", &ps_r__svp_rain_optic, 0.0f, 3.0f); // svp rain droplets on the objective (0 = off)
	CMD4(CCC_Float, "r__svp_rain_debug", &ps_r__svp_rain_debug, 0.0f,
		3.0f); // svp force scope rain, value = density stand-in (0 = live weather)
	CMD4(CCC_Integer, "r__svp_uv_debug", &ps_r__svp_uv_debug, 0, 2); // svp sample coordinate display
	CMD4(CCC_Float, "r__svp_sharpen", &ps_r__svp_sharpen, 0.0f, 1.0f); // svp contrast-adaptive sharpen (0 = off)
	CMD4(CCC_Integer, "r__svp_nvg_objective", &ps_r__svp_nvg_objective, 0, 1);
	CMD4(CCC_Integer, "r__svp_clipon", &ps_r__svp_clipon, 0, 1);
	CMD4(CCC_Integer, "r__svp_cull", &ps_r__svp_cull, 0, 1); // svp frustum cull the scope geometry (1 = on)
	CMD4(CCC_Integer, "r__svp_skip_motionblur", &ps_r__svp_skip_motionblur, 0, 1); // svp skip motion blur on the scope
	CMD4(CCC_Integer, "r__svp_skip_hud_distort", &ps_r__svp_skip_hud_distort, 0, 1); // svp skip hud-layer distortion on the scope
	CMD4(CCC_Integer, "r__svp_wpn_dof", &ps_r__svp_wpn_dof, 0, 1); // svp sss weapon dof while scoped
	CMD4(CCC_Integer, "r__svp_emissive", &ps_r__svp_emissive, 0, 1); // svp self-illum in the scope image
	CMD4(CCC_Integer, "r__svp_skip_ssr", &ps_r__svp_skip_ssr, 0, 2); // svp scope reflections level (0 expensive, 1 regular, 2 cheapest)
	CMD4(CCC_Integer, "r__svp_skip_volumetric", &ps_r__svp_skip_volumetric, 0, 1); // svp skip volumetric lights on the scope
	CMD4(CCC_Integer, "r__svp_skip_grass", &ps_r__svp_skip_grass, 0, 1); // svp skip grass/details on the scope
	CMD4(CCC_Integer, "r__svp_grass_cull", &ps_r__svp_grass_cull, 0, 1); // svp cone-cull the scope grass slot ranges
	CMD4(CCC_Integer, "r__svp_sss_sun", &ps_r__svp_sss_sun, 0, 1); // svp SSS sun contact shadows on the scope
	CMD4(CCC_Integer, "r__svp_light_cull", &ps_r__svp_light_cull, 0, 1); // svp cone-cull the mirrored light blends (1 = on)
	CMD4(CCC_Integer, "r__scope_debug", &scope_debug, 0, 4);
#endif
}

// Tracks paths expected during ordinary scoped play
namespace
{
struct svp_ledger_row
{
	const char* name;
	const u32* counter; // session latch
	const int* gate_i; // int cvar gate, nonzero = on (null skips this test)
	const float* gate_f; // float cvar gate, > thr = on (null skips this test)
	float gate_thr;
	const int* skip_i; // int cvar that bypasses the path, nonzero = off (null skips this test)
};
static const svp_ledger_row s_svp_ledger[] = {
	{ "cull_reject", &svp_ledger_cull_reject, &ps_r__svp_cull, nullptr, 0.f, nullptr },
	{ "ssa_culled", &svp_ledger_ssa_culled, nullptr, &ps_r__svp_cull_ssa, 0.f, nullptr },
	{ "cull_reject_ident", &svp_ledger_cull_reject_ident, &ps_r__svp_cull, nullptr, 0.f, nullptr },
	{ "lights_mirrored", &svp_ledger_lights_mirrored, &ps_r__svp_light_cull, nullptr, 0.f, nullptr },
	{ "lights_skipped", &svp_ledger_lights_skipped, &ps_r__svp_light_cull, nullptr, 0.f, nullptr },
	{ "lod_scale", &svp_ledger_lod_scale, nullptr, &ps_r__svp_lod, 0.f, nullptr },
	{ "distort_guard", &svp_ledger_distort_guard, nullptr, nullptr, 0.f, nullptr },
	{ "disc_latch", &svp_ledger_disc_latch, nullptr, &ps_r__svp_adaptive_res, 0.f, nullptr },
	{ "fwd_keep", &svp_ledger_fwd_keep, nullptr, nullptr, 0.f, nullptr },
	{ "grass_cull", &svp_ledger_grass_cull, &ps_r__svp_grass_cull, nullptr, 0.f, &ps_r__svp_skip_grass },
};
}

// prints [SVP-LEDGER] once per session, a gate on with its latch still zero is a maybe-inert path
void svp_ledger_sweep()
{
	u32 checked = 0;
	u32 inert = 0;
	for (const svp_ledger_row& r : s_svp_ledger)
	{
		const bool on =
			(r.gate_i ? (*r.gate_i != 0) : true) && (r.gate_f ? (*r.gate_f > r.gate_thr) : true) && (r.skip_i ? (*r.skip_i == 0) : true);
		if (!on)
			continue;
		++checked;
		if (*r.counter == 0)
		{
			PipMsg("[SVP-LEDGER] INERT? %s gate on counter zero", r.name);
			++inert;
		}
	}
	if (inert == 0)
		PipMsg("[SVP-LEDGER] ledger ok (%u checked)", checked);
	else
		PipMsg("[SVP-LEDGER] %u inert of %u checked", inert, checked);
}
