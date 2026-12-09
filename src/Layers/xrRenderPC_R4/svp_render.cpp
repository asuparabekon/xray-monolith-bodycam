#include "stdafx.h"
#include "../../xrEngine/igame_persistent.h"
#include "svp_camera.h"
#include "svp_optics.h"
#include "svp_stats.h"
#include "svp_target.h"
#include "../xrRender/SkeletonX.h"
#include "upscaler/upscaler.h"

namespace
{
struct ViewportHistory
{
	bool active = false;
	u32 opticGeneration = 0;
};
}

// The main pass kept its graph for an SVP pass that no longer runs this frame: drop what the SVP
// pass would have drained so it never replays into the next frame.
void CRender::drainKeptGraph()
{
	auto& graph = GMBase.RGraph;
	graph.clear_graph<false>(graph.mapStaticPasses, 0);
	graph.clear_graph<false>(graph.mapDynamicPasses, 0);
	graph.mapHUD.clear();
	graph.mapLOD.clear();
	graph.mapStaticSorted.Wmark.clear(); // wallmarks drain main first, the SVP pass clears them
	graph.mapDynamicSorted.Wmark.clear();
	graph.mapHUDSorted.Wmark.clear();
	// the grass set is kept only when the draw clears it (grass shadows clear it at frame end)
	if (Details && ps_ssfx_grass_shadows.x <= 0)
	{
		for (auto& list : Details->m_visibles)
			for (auto& vis : list)
				vis.clear_not_free();
	}
}

// PiP viewport scheduling. Keep the main graph until its scope replay has finished;
// lighting shares shadow maps, then captures the scope before the main combine.
void CRender::renderViewports(BOOL bSUN)
{
	// pip a stale hook must never survive into this frame (it captures this + TargetSVP)
	Device.m_SecondViewport.dual_accum = nullptr;
	// pip double-pass, the captured graph renders once for the main viewport and, when a scope drives
	// the SVP, a second time into TargetSVP, true_pip off keeps the single stock main pass
	bool svp = Device.true_pip_on && Device.m_SecondViewport.IsSVPActive();
	// pip lock the adaptive SVP size at ADS-in (svp false -> true) from the disc learned on the last aim, so the
	// target is sized once per aim and never resized mid-ADS (the live disc keeps learning for next time)
	// Retain the existing process lifetime, including across renderer resets.
	static ViewportHistory history;
	// an optic swap while aimed re-locks once the disc is re-learned for the new optic so the target
	// resizes once for it, the ads-in edge still owns the first lock
	const u32 optic = Device.m_SecondViewport.RenderOpticConfig().generation;
	const bool disc_swap = svp && optic != history.opticGeneration && svp_disc_epoch() == optic;
	if ((svp && !history.active) || disc_swap)
		Device.m_SecondViewport.svp_disc_applied = Device.m_SecondViewport.svp_disc_px;
	if (!svp || disc_swap)
		history.opticGeneration = optic;
	const bool svp_edge = (svp != history.active);
	history.active = svp;
	// pip allocate the SVP target before the main pass derives the camera into it (lazy, while a PiP scope
	// is active or any weapon reports a zoom factor, never when off)
	svp_stats::cpu_begin(svp_stats::CPU_MISC);
	if (Device.true_pip_on && (svp || (g_pGamePersistent && g_pGamePersistent->m_pGShaderConstants->hud_params.y > 0.005f)))
		EnsureTargetSVP();
	// pip the lens content swaps at the scope edges, both taa histories seed from the current
	// frame so the stale scene never ghosts through the resolve
	if (svp_edge)
		ResetSVPHistory();
	svp_stats::cpu_end(svp_stats::CPU_MISC);
	// creation can fail at VRAM exhaustion, fall back to the single stock pass this frame
	if (svp && !TargetSVP)
		svp = false;
	// pip diag, an aimed weapon without an svp pass (y is nonzero even at hip, gate on x)
	{
		if (ps_r__svp_diag && Device.true_pip_on && !svp && g_pGamePersistent &&
			g_pGamePersistent->m_pGShaderConstants->hud_params.x > 0.05f)
		{
			static u32 s_ns_ms = 0;
			if (Device.dwTimeGlobal - s_ns_ms > 500)
			{
				s_ns_ms = Device.dwTimeGlobal;
				PipMsg("[SVP-STATE] zoomed hud without an svp pass, active=%d target=%d", (int)Device.m_SecondViewport.IsSVPActive(),
					TargetSVP ? 1 : 0);
			}
		}
	}
	// pip [SVP-NVG] tuning diag, edge on generation change plus a slow heartbeat while active
	{
		extern Fvector4 ps_dev_param_7;
		extern Fvector4 ps_dev_param_8;
		static float s_nvg_gen = -1.f;
		static u32 s_nvg_ms = 0;
		const float genf = floorf(ps_dev_param_8.x);
		const bool edge = _abs(ps_dev_param_8.x - s_nvg_gen) > 0.001f;
		if (ps_r__svp_diag && (edge || (genf >= 1.f && Device.dwTimeGlobal - s_nvg_ms > 2000)))
		{
			s_nvg_gen = ps_dev_param_8.x;
			s_nvg_ms = Device.dwTimeGlobal;
			const float gain_off = floorf(ps_dev_param_8.w) / 10.f;
			PipMsg("[SVP-NVG] gen=%.0f tubes=%.1f gain_cur=%.2f gain_off=%.2f tm_scale=%.1f vig=%.2f r2nv=%d "
				   "scoped=%d aim=%.2f p7=%.2f/%.2f/%.2f/%.2f",
				genf, (ps_dev_param_8.x - genf) * 10.f, floorf(ps_dev_param_8.y) / 10.f, gain_off, 10.f * gain_off,
				floorf(ps_dev_param_8.z) / 100.f, ps_r2_nightvision, (int)(Device.true_pip_on && Device.m_SecondViewport.IsSVPActive()),
				g_pGamePersistent ? g_pGamePersistent->m_pGShaderConstants->hud_params.x : 0.f, ps_dev_param_7.x, ps_dev_param_7.y,
				ps_dev_param_7.z, ps_dev_param_7.w);
		}
	}
	if (Device.true_pip_on || Upscaler::Enabled())
		TargetMain->SetActive(Upscaler::Enabled()); // UPSCALER: the last frame ended in the display-size post stage
	svp_stats::section_begin(svp_stats::SEC_MAIN_GBUFFER);
	const u32 gbuffer_frame = Device.dwFrame; // grass builds its instance spans once per frame for both gbuffers
	const bool main_kept_graph = svp;
	sun_cascades_record_async(bSUN); // r__sun_record 3/4: cascade casters recorded on a worker during the gbuffer
	renderGBuffer(!svp); // keep the priority-0 graph when an SVP pass follows
	svp_stats::section_end(svp_stats::SEC_MAIN_GBUFFER);
	if (svp)
	{
		// the scope pass needs this frame's camera, a stale one would replay the last aim's view
		auto& vp = Device.m_SecondViewport;
		if (vp.svp_camera_frame != Device.dwFrame || vp.svp_camera_session != vp.GetSVPSession())
			svp = false;
	}
	if (svp)
	{
		svp_stats::cpu_begin(svp_stats::CPU_REPLAY);
		EnsureTargetSVP();
		svp_stats::cpu_end(svp_stats::CPU_REPLAY);
		// a resize here can fail at VRAM exhaustion too
		if (!TargetSVP)
			svp = false;
	}
	if (main_kept_graph && !svp)
		drainKeptGraph();
	Device.m_SecondViewport.svp_panel_vcrop = svp_panel_vcrop(); // the binocular brackets read this frame's target
	svp_stats::cpu_begin(svp_stats::CPU_HUD);
	TargetMain->svp_objective_hud_prepare(svp);
	svp_stats::cpu_end(svp_stats::CPU_HUD);
	if (svp)
	{
		// pip CPU-side cost probe for the SVP gbuffer, throttled log while r__svp_diag is on
		CTimer svp_t;
		svp_t.Start();
		const u32 calls0 = RCache.stat.calls;
		const u32 verts0 = RCache.stat.verts;
		svp_stats::cpu_begin(svp_stats::CPU_REPLAY);
		TargetSVP->SetActive();
		svp_stats::cpu_end(svp_stats::CPU_REPLAY);
		R_ASSERT2(Device.dwFrame == gbuffer_frame, "svp gbuffer runs on a new frame, the grass instance spans are stale");
		svp_stats::section_begin(svp_stats::SEC_SVP_GBUFFER);
		renderGBuffer(true);
		svp_stats::section_end(svp_stats::SEC_SVP_GBUFFER);
		if (ps_r__svp_diag)
		{
			static u32 s_perf_ms = 0;
			if (Device.dwTimeGlobal - s_perf_ms > 1000)
			{
				s_perf_ms = Device.dwTimeGlobal;
				PipMsg("[SVP-PERF] gbuffer %.2fms calls %u verts %uk", svp_t.GetElapsed_sec() * 1000.f, RCache.stat.calls - calls0,
					(RCache.stat.verts - verts0) / 1000);
			}
		}
		svp_stats::cpu_begin(svp_stats::CPU_HUD);
		TargetMain->svp_objective_hud_report();
		svp_stats::cpu_end(svp_stats::CPU_HUD);
		svp_stats::cpu_begin(svp_stats::CPU_REPLAY);
		// pip stencil the dead corners after the native scope draw
		if (!RImplementation.o.dx10_msaa && TargetSVP)
			TargetSVP->stamp_svp_corner_mask();
		TargetMain->SetActive(); // shadow generation + main accumulation run on the main target
		svp_stats::cpu_end(svp_stats::CPU_REPLAY);

		// pip install the dual-accumulate hook, each shadow unit builds its map once on the main atlas
		// then this re-accumulates it into the SVP with no second shadow render
		Device.m_SecondViewport.dual_accum = [this](const std::function<void()>& accum)
		{
			svp_stats::cpu_begin(svp_stats::CPU_LIGHTS);
			TargetSVP->SetActive(); // SVP gbuffer + accumulator, the shadow maps are the main ones by name
			Device.m_SecondViewport.force_svp_sss = (ps_r__svp_sss_sun != 0); // sun keeps the SSS contact term
			svp_stats::note_svp_blend();
			svp_stats::cpu_end(svp_stats::CPU_LIGHTS);
			svp_stats::section_begin(svp_stats::SEC_SVP_LIGHTS);
			{
				// SVP marginal lighting cost: accumulate this unit into the SVP (shared maps)
				PIX_EVENT(SVP_ACCUM);
				accum();
			}
			svp_stats::section_end(svp_stats::SEC_SVP_LIGHTS);
			svp_stats::cpu_begin(svp_stats::CPU_LIGHTS);
			Device.m_SecondViewport.force_svp_sss = false;
			TargetMain->SetActive(); // restore for the next unit's generation on the main atlas
			svp_stats::cpu_end(svp_stats::CPU_LIGHTS);
		};
	}

	// single shared lighting pass, when svp the render_sun_cascades/render_lights dual-accumulate via
	// the hook and the SVP is combined + captured before the main combine composites it into the lens
	renderSceneLighting(bSUN, svp);
	Device.m_SecondViewport.dual_accum = nullptr;

	// pip close the whole-frame window then draw the stats panel over the finished image
	svp_stats::section_end(svp_stats::SEC_FRAME);
	svp_stats::frame_end(svp);
	svp_stats::draw_overlay();
}

// pip reset the per-frame lens, it is re-derived each frame so an un-scoped frame leaves radius 0
// the debug overlays hold the last radii while the svp stays active so a culled weapon keeps its lines
void CRender::resetScopeLens()
{
	auto& vp = Device.m_SecondViewport;
	if (vp.eyepiece.radius > EPS)
	{
		vp.dbg_eyepiece_r = vp.eyepiece.radius;
		vp.dbg_objective_r = vp.objective.radius;
	}
	if (!(Device.true_pip_on && vp.IsSVPActive()))
	{
		vp.dbg_eyepiece_r = 0.f;
		vp.dbg_objective_r = 0.f;
	}
	vp.eyepiece.radius = 0;
	vp.objective.radius = 0;
}

void CRender::beginScopeCulls(bool svp_pass, bool svp_cull, Fmatrix& svp_full)
{
	if (svp_cull)
		CDSGraphManager::svp_cull_begin(svp_full, svp_cull);
	// pip SVP coverage = (mag * svp_side / main_height)^2, capped at 1: the fraction of the main view's
	// pixel area an object covers in the scope. feeds the LOD scale and the small-object cull threshold
	if (svp_pass && TargetSVP && (ps_r__svp_lod > 0.f || ps_r__svp_cull_ssa > 0.f))
	{
		extern float g_pip_scope_magnification;
		const float mh = (float)TargetMain->Height;
		const float svp_eff = sqrtf((float)TargetSVP->Width * (float)TargetSVP->Height); // geometric-mean side (== Width when square)
		float cov = (mh > 1.f) ? (g_pip_scope_magnification * svp_eff / mh) : 1.f;
		cov *= cov;
		if (cov > 1.f) cov = 1.f;
		if (ps_r__svp_lod > 0.f)
			CDSGraphManager::svp_set_lod_scale(1.f + (cov - 1.f) * ps_r__svp_lod);
		if (ps_r__svp_cull_ssa > 0.f)
			CDSGraphManager::svp_set_ssa_cull(ps_r__svp_cull_ssa, cov);
	}
}

// The main view's weapon HUD; while a PiP scope is aimed its lens and the scope camera come from it.
void CRender::renderMainHud(bool clearGraph)
{
	GMBase.r_dsgraph_capture_hud();
	svp_stats::cpu_begin(svp_stats::CPU_HUD);
	const bool svp_scope_aimed = g_pGamePersistent
		&& (g_pGamePersistent->m_pGShaderConstants->hud_params.y > 0.005f
			|| (g_pGamePersistent->m_pGShaderConstants->hud_params.x > 0.05f
				&& !GMBase.RGraph.mapScopeHUDSorted.empty()));
	if (Device.true_pip_on
		&& (Device.m_SecondViewport.IsSVPActive() || svp_scope_aimed))
		GMBase.svp_latch_hud_poses();
	// pip snapshot HUD geometry centers before render_hud clears the lists, so the geomscan (in
	// deriveScopeLens, after the clear) can auto-derive the objective distance against the optical axis
	if ((scope_svp_enabled && svp_scope_aimed) || scope_debug >= 2)
		svp_snapshot_hud_geom();
	svp_stats::cpu_end(svp_stats::CPU_HUD);
	// keep the weapon list when an SVP pass follows, the scope image drains it second
	{
		const bool exact_pose = !clearGraph && scope_svp_enabled >= 2 && Device.true_pip_on;
		SvpHudPoseScope pose(exact_pose ? ESvpHudPose::frozen_history : ESvpHudPose::live);
		if (Target == TargetMain) svp_stats::section_begin(svp_stats::SEC_G_HUD);
		GMBase.r_dsgraph_render_hud(clearGraph);
		if (Target == TargetMain) svp_stats::section_end(svp_stats::SEC_G_HUD);
	}

	// pip derive the scope lens then build the SVP camera (matrices[1]) while a PiP scope
	// is aimed, zoom-0 tube sights have no zoom fov so ADS + a captured lens also qualifies
	svp_stats::cpu_begin(svp_stats::CPU_HUD);
	if (scope_svp_enabled && svp_scope_aimed)
	{
		deriveScopeLens();
		// a culled weapon mid-aim re-arms the stale lens radius, m_W persists on its own
		{
			auto& vp = Device.m_SecondViewport;
			if (vp.eyepiece.radius <= EPS && vp.dbg_eyepiece_r > EPS)
			{
				vp.eyepiece.radius = vp.dbg_eyepiece_r;
				vp.objective.radius = vp.dbg_objective_r;
			}
		}
		if (Device.m_SecondViewport.eyepiece.radius > EPS && TargetSVP
			&& svpCamera())
			ResetSVPHistory();
	}
	svp_stats::cpu_end(svp_stats::CPU_HUD);
	// pip [3DB] for aimed sights without a captured lens, reflex and irons keep 3d
	// ballistics so the sight independent markers draw, the pip overlay owns the rest
	{
		extern int ps_r__3db_debug;
		extern void ballistics_debug_overlay();
		if (ps_r__3db_debug > 0 && scope_svp_enabled && g_pGamePersistent
			&& g_pGamePersistent->m_pGShaderConstants->hud_params.x > 0.05f
			&& !(Device.m_SecondViewport.eyepiece.radius > EPS && TargetSVP))
			ballistics_debug_overlay();
	}
}

void CRender::renderScopeHud()
{
	auto& vp = Device.m_SecondViewport;
	// the weapon drains through the same scope camera as the world
	// the near plane hides everything behind the front lens
	svp_stats::cpu_begin(svp_stats::CPU_HUD);
	// A fixed sensor display captures the world, not the main-view HUD weapon.
	if (scope_svp_enabled >= 2 && vp.eyepiece.radius > EPS
		&& vp.svp_front_use_m > EPS && svp_optic_eye_coupled())
	{
		RCache.set_xform_view(Device.matrices[1].mView);
		RCache.set_xform_project(Device.matrices[1].mProject);
		extern bool svp_objective_hud_current();
		SvpHudPoseScope pose(svp_objective_hud_current() ? ESvpHudPose::frozen_history : ESvpHudPose::live);
		GMBase.r_dsgraph_render_hud_svp();
	}
	else
		GMBase.RGraph.mapHUD.clear(); // consume the deferred main-pass clear
	svp_stats::cpu_end(svp_stats::CPU_HUD);
}
