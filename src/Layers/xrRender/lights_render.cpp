#include "stdafx.h"
#ifdef USE_DX11
#include "../../xrEngine/peak_volumetric_debug.h"
#endif
#include "../../xrEngine/xr_object.h"
#include "FBasicVisual.h"
#include "SkeletonCustom.h"
#include "../../Include/xrAPI/xrAPI.h"          // pip DRender, debug-line backend for r__scope_debug 3+
#include "../../Include/xrRender/DebugRender.h" // pip IDebugRender::add_lines
#include "xrRender_console.h"                   // pip scope_debug
#include "light_smap_layout.h"
#include "light_shadow_stats.h" // perf trace only
#include "dxRenderDeviceRender.h" // DEV: the shader reload epoch
#include "ResourceManager.h"
#include <optional>

extern int ps_r2_shadow_omnipart_vischeck;

bool check_grass_shadow(light* L, CFrustum VB)
{
	// A zero cascade count also disables local-light grass shadows.
	if (ps_ssfx_grass_shadows.x < 1)
		return false;
	if (!psDeviceFlags2.test(rsGrassShadow) ||
		!ps_r2_ls_flags.test(R2FLAG_LIGHTS_DETAILS))
		return false;

	// Inside the range?
	if (L->vis.distance > ps_ssfx_grass_shadows.z)
		return false;

	// Is in view? L->vis.visible?
	u32 mask = 0xff;
	if (!VB.testSphere(L->position, L->range * 0.6f, mask))
		return false;

	return true;
}

// a lamp's casters into its graph (spatial queries, decor renderables: main thread); true for a decorative light
static bool lamp_capture(light* L)
{
	bool decorative_light = false;
	if ((L->decor_object[0] && !L->decor_object[0]->getDestroy()) || (L->decor_object[1] && !L->decor_object[1]->getDestroy()) || (L->decor_object[2] && !L->decor_object[2]->getDestroy()) || (L->decor_object[3] && !L->decor_object[3]->getDestroy()) || (L->decor_object[4] && !L->decor_object[4]->getDestroy()) || (L->decor_object[5] && !L->decor_object[5]->getDestroy()))
	{
		for (int f = 0; f < 6; f++)
		{
			if (L->decor_object[f] && !L->decor_object[f]->getDestroy())
			{
				L->decor_object[f]->renderable_Render(&L->GMLight);
				decorative_light = true;
			}
		}
	}
	else
	{
		const u32 epoch = DEV->shader_reload_epoch;
		if (L->m_moving_frames<32u || L->m_static_epoch != epoch)
		{
			L->m_static_epoch = epoch;
			L->GMLight.RGraph.clear_static<false>();
			L->GMLight.traverse((CSector*)L->SpatialComponent->spatial.sector, L->X.S.frustum, L->position, L->X.S.combine);
			L->GMLight.r_dsgraph_capture_static();
			if (L->m_moving_frames < 32u)
				L->m_moving_frames++;
		}
		L->GMLight.r_dsgraph_capture_dynamic(L->ignore_object);
	}

	return decorative_light;
}

static void lamp_has_casters(light* L, bool& deferred_shadows, bool& forward_shadows)
{
	const auto& G = L->GMLight.RGraph;
	deferred_shadows = G.mapStaticPasses[0][0].size() || G.mapDynamicPasses[0][0].size();
	forward_shadows = G.mapStaticPasses[1][0].size() || G.mapDynamicPasses[1][0].size() || G.mapStaticSorted.Sorted.size() ||
		G.mapDynamicSorted.Sorted.size();
}

#ifdef USE_DX11
#include "render_recorder.h"
#include "LightTrack.h"
extern int ps_r__lamp_record;
namespace
{
// r__lamp_record 1/2: LP_normal's shadowed lamps laid out and captured after the light capture, their atlas packs recorded
// on a worker while the rest of the gbuffer draws
constexpr u32 NO_LIST = u32(-1); // a pack with no free recorder list: drawn directly
struct lamp_async_light
{
	light* L;
	bool deferred, forward, decorative;
};
struct lamp_async_pack
{
	u32 first, count, list;
};
struct
{
	u32 frame = u32(-1); // the frame the packs were prepared for
	light_Package* LP = nullptr;
	bool verify = false;
	xr_vector<lamp_async_light> lights;
	xr_vector<lamp_async_pack> packs;
} s_lamp_async;
}

// a lamp's pass-0 casters into its shadow map rect; recording: on a recorder
static void lamp_casters(CRenderTarget* T, light* L, bool recording, bool clear_dynamic)
{
	if (recording)
		T->phase_smap_spot_record(L);
	else
		T->phase_smap_spot(L);
	RCache.set_xform_world(Fidentity);
	RCache.set_xform_view(L->X.S.view);
	RCache.set_xform_project(L->X.S.project);
	L->GMLight.r_dsgraph_render_static(0, false);
	L->GMLight.r_dsgraph_render_dynamic(0, clear_dynamic);
}
#endif

void CRender::lamp_shadows_layout(xr_vector<light*>& source, light_shadow_stats* shadow_stats)
{
	{
#if defined(USE_DX10) || defined(USE_DX11)
		PIX_EVENT(PHASE_VIS_UPDATE);
#endif
		source.erase(std::remove_if(source.begin(), source.end(), [](light* L)
		{
			if(L->m_parent)
			{
				if (ps_r2_shadow_omnipart_vischeck)
				{
					L->vis_update();
				}
				else if(L->m_parent->omnipart[0] == L)
				{
					L->m_parent->vis_update();
					for (int f = 0; f < 6; f++)
					{
						L->m_parent->omnipart[f]->vis.pending = L->m_parent->vis.pending;
						L->m_parent->omnipart[f]->vis.visible = L->m_parent->vis.visible;
					}
				}
			}
			else
				L->vis_update();
			if (!L->vis.visible)
			{
				RImplementation.stats.ls_shadowed_invisible_skipped++;
				if (scope_debug >= 3)
				{
					// pip grey world direction/range vector for each culled shadowed light (r__scope_debug 3+)
					Fvector v[2] = { L->position, Fvector(L->direction).mul(L->range).add(L->position) };
					u16 idx[2] = { 0, 1 };
					DRender->add_lines(v, 2, idx, 1, 0xff999999, false);
				}
				return true;
			}

			L->optimize_smap_size();

			return false;
		}), source.end());
		stats.ls_shadowed_after_vis += (u32)source.size();
		stats.ls_shadowed_peak_after_vis = _max(stats.ls_shadowed_peak_after_vis, (u32)source.size());
	}

	{
#if defined(USE_DX10) || defined(USE_DX11)
		PIX_EVENT(PHASE_CALC_POOLS);
#endif
		if (shadow_stats)
			shadow_stats->lap(light_shadow_stats::VIS);
		static xr_vector<light*> refactored;
		refactored.clear();
		layout_shadow_atlases(source, refactored, LP_smap_pool, o.smapsize);

		std::reverse(refactored.begin(), refactored.end());
		source = refactored;
	}
}

void CRender::lamp_shadows_record_async(light_Package& LP)
{
#ifdef USE_DX11
	extern int ps_r__sun_record;
	lamp_shadows_task.wait();
	s_lamp_async.frame = u32(-1);
	if (!ps_r__lamp_record || ps_r__sun_record == 1 || ps_r__sun_record == 2 || !g_render_recorder.ready() || LP.v_shadowed.empty())
		return;
	static xr_vector<light*> source;
	source = LP.v_shadowed; // the package stays whole: phase_ssfx_sss_ext reads it before the lights phase
	lamp_shadows_layout(source, nullptr);
	s_lamp_async.lights.clear();
	s_lamp_async.packs.clear();
	const u32 saved_phase = phase;
	phase = PHASE_SMAP;
	while (!source.empty())
	{
		lamp_async_pack pack = {u32(s_lamp_async.lights.size()), 0, NO_LIST};
		const u16 sid = source.back()->vis.smap_ID;
		while (!source.empty() && source.back()->vis.smap_ID == sid)
		{
			lamp_async_light a = {source.back()};
			source.pop_back();
			a.decorative = lamp_capture(a.L);
			lamp_has_casters(a.L, a.deferred, a.forward);
			// lighting smoothing runs once per object per frame and ray casts on the first call: here, not on the worker
			if (a.deferred || a.forward)
				for (auto& queue : a.L->GMLight.RGraph.mapDynamicPasses[0])
					for (auto& packet : queue)
						if (IRenderable* O = packet.item.pObject)
							if (O->renderable_ROS())
								((CROS_impl*)O->renderable_ROS())->update_smooth(O);
			s_lamp_async.lights.push_back(a);
			++pack.count;
		}
		s_lamp_async.packs.push_back(pack);
	}
	phase = saved_phase;

	sun_cascades_task.wait(); // one recorder: the sun cascades record first
	g_render_recorder.fork();
	const u32 recorded = _min(u32(s_lamp_async.packs.size()), g_render_recorder.free_lists());
	s_lamp_async.verify = ps_r__lamp_record == 2 && Device.dwFrame % 30 == 0;
	s_lamp_async.LP = &LP;
	s_lamp_async.frame = Device.dwFrame;
	CRenderTarget* T = Target;
	lamp_shadows_task.run([T, recorded]
	{
		for (u32 i = 0; i < recorded; ++i)
		{
			lamp_async_pack& pack = s_lamp_async.packs[i];
			g_render_recorder.begin(PHASE_SMAP);
			T->phase_smap_spot_clear();
			for (u32 j = pack.first; j < pack.first + pack.count; ++j)
			{
				const lamp_async_light& a = s_lamp_async.lights[j];
				if (a.deferred || a.forward)
					lamp_casters(T, a.L, true, !s_lamp_async.verify);
			}
			pack.list = g_render_recorder.end();
		}
	});
#endif
}

void CRender::render_lights(light_Package& LP)
{
	std::optional<light_shadow_stats> shadow_stats; // perf trace only
	if (light_shadow_stats::on())
		shadow_stats.emplace();
	stats.ls_shadowed_in += (u32)LP.v_shadowed.size();
	stats.ls_unshadowed_point_in += (u32)LP.v_point.size();
	stats.ls_unshadowed_spot_in += (u32)LP.v_spot.size();
	stats.ls_shadowed_peak_in = _max(stats.ls_shadowed_peak_in, (u32)LP.v_shadowed.size());
	//////////////////////////////////////////////////////////////////////////

	// pip build the scope cone once so the mirrored svp blends can drop a light whose sphere never
	// meets it, main accumulation below always runs the full list, only the svp mirror is filtered
	CFrustum svp_cone;
	const bool svp_cull_lights = Device.m_SecondViewport.dual_accum && ps_r__svp_light_cull;
	if (svp_cull_lights)
	{
		Fmatrix svp_full;
		svp_full.mul(Device.matrices[1].mProject, Device.matrices[1].mView);
		svp_cone.CreateFromMatrix(svp_full, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);
	}
	static xr_vector<light*> svp_mirror_subset;
	// returns the batch subset inside the cone (cull off returns the whole batch), empty = skip the mirror
	auto svp_cone_subset = [&](xr_vector<light*>& src, bool volumetricCandidates = false) -> xr_vector<light*>&
	{
		if (!svp_cull_lights)
			return src;
		svp_mirror_subset.clear();
		for (light* L : src)
		{
			Fvector wc = L->position;
			if (svp_cone.testSphere_dirty(wc, L->range))
			{
				svp_mirror_subset.push_back(L);
				if (ps_r__svp_stats)
					++svp_counters.lights_mirrored; // overlay cone-cull tally
				if (!svp_ledger_lights_mirrored)
					svp_ledger_lights_mirrored = 1;
			}
			else
			{
				if (ps_r__svp_stats)
					++svp_counters.lights_skipped;
#ifdef USE_DX11
				if (volumetricCandidates && ps_pfx_volumetric_debug)
				{
					auto& v = g_peak_volumetric_debug.For(Device.dwFrame, true);
					++v.candidates;
					++v.skipped[unsigned(PeakVolumetricDebug::Skip::ScopeCone)];
				}
#endif
				if (!svp_ledger_lights_skipped)
					svp_ledger_lights_skipped = 1;
			}
		}
		return svp_mirror_subset;
	};

	{
#if defined(USE_DX10) || defined(USE_DX11)
		PIX_EVENT(SHADOWED_LIGHTS);
#endif
		static xr_vector<light*> L_spot_s;
		// grass and translucent shadows of a lamp whose casters are drawn (its targets, viewport and transforms set)
		auto grass_shadow = [&](light* L, bool decorative_light)
		{
			return Details && Details->dtSlots && check_grass_shadow(L, ViewBase) && L->flags.bShadow && !decorative_light;
		};
		auto grass_and_translucent = [&](light* L, bool bForward_Shadows, bool decorative_light, u32 calls)
		{
			if (grass_shadow(L, decorative_light))
			{
				Details->fade_distance = -1; // Use light position to calc "fade"
				Details->light_position.set(L->position);
				Details->hw_Render(L);
				if (shadow_stats)
					shadow_stats->drew_grass(RCache.stat.calls - calls);
			}

			L->X.S.transluent = FALSE;
			if (bForward_Shadows)
			{
				L->X.S.transluent = TRUE;
				Target->phase_smap_spot_tsh(L);

				L->GMLight.r_dsgraph_render_static(1, false);
				L->GMLight.r_dsgraph_render_dynamic(1, true);

				L->GMLight.r_dsgraph_render_sorted();			// strict-sorted geoms
			}
		};
		auto accum_shadowed = [&]
		{
			//		if (was_spot_shadowed)		->	accum spot shadowed
			if (!L_spot_s.empty())
			{
				PROF_EVENT("ACCUM_SPOT", PROF_CAT(Rendering));
#if defined(USE_DX10) || defined(USE_DX11)
				PIX_EVENT(SPOT_LIGHTS_ACCUM_SH);
#endif
				stats.ls_shadowed_rendered += (u32)L_spot_s.size();
				// pip shared-shadow, this group's smaps are built on the main atlas, accumulate the
				// group into the main viewport then replay it into the SVP (the svp target shares the
				// main maps, no second smap render)
				auto accum_group = [&](xr_vector<light*>& list)
				{
					for (light* L : list)
					{
						Target->accum_spot(L);
						render_indirect(L);
#ifdef USE_DX11
	                        if(ps_pfx_volumetric_debug){
	                            auto& v=g_peak_volumetric_debug.For(Device.dwFrame,Device.m_SecondViewport.IsSVPFrame());
	                            ++v.candidates;
	                            using PeakVolumetricDebug::Skip;
	                            if(!L->flags.bVolumetric)++v.skipped[unsigned(Skip::NotVolumetric)];
	                            else if(!RImplementation.o.advancedpp)++v.skipped[unsigned(Skip::AdvancedPpOff)];
	                            else if(!ps_r2_ls_flags.is(R2FLAG_VOLUMETRIC_LIGHTS))++v.skipped[unsigned(Skip::VolumetricOff)];
	                            else if(ps_pfx_volumetric_mode!=1)++v.skipped[unsigned(Skip::OtherMode)];
	                        }
#endif
						if (L->flags.bVolumetric && RImplementation.o.advancedpp && ps_r2_ls_flags.is(R2FLAG_VOLUMETRIC_LIGHTS))
						{
#if defined(USE_DX10) || defined(USE_DX11)
							PIX_EVENT(ACCUM_VOLUMETRIC);
#endif
#ifdef USE_DX11
							float w = float(Device.dwWidth);
							float h = float(Device.dwHeight);

							if (RImplementation.o.ssfx_volumetric)
								Target->set_viewport_size(HW.pContext, w / RImplementation.o.volsize, h / RImplementation.o.volsize);
#endif

							if (ps_pfx_volumetric_mode == 1)
								Target->accum_volumetric_lv(L);
							else
								Target->accum_volumetric(L);

#ifdef USE_DX11
							// Restore resolution
							if (RImplementation.o.ssfx_volumetric)
								Target->set_viewport_size(HW.pContext, w, h);
#endif
						}
					}
				};
				accum_group(L_spot_s);
				if (Device.m_SecondViewport.dual_accum)
				{
					xr_vector<light*>& mlist = svp_cone_subset(L_spot_s,true);
					if (!mlist.empty())
						Device.m_SecondViewport.dual_accum([&] { accum_group(mlist); });
				}

				L_spot_s.clear();
			}
		};
#if defined(USE_DX11)
		const bool prepared = &LP == s_lamp_async.LP && s_lamp_async.frame == Device.dwFrame;
#else
		const bool prepared = false;
#endif
		if (!prepared)
		{
		lamp_shadows_layout(LP.v_shadowed, shadow_stats ? &*shadow_stats : nullptr);
		//////////////////////////////////////////////////////////////////////////
		// sort lights by importance???
		// while (has_any_lights_that_cast_shadows) {
		//		if (has_point_shadowed)		->	generate point shadowmap
		//		if (has_spot_shadowed)		->	generate spot shadowmap
		//		switch-to-accumulator
		//		if (has_point_unshadowed)	-> 	accum point unshadowed
		//		if (has_spot_unshadowed)	-> 	accum spot unshadowed
		//		if (was_point_shadowed)		->	accum point shadowed
		//		if (was_spot_shadowed)		->	accum spot shadowed
		//	}
		//	if (left_some_lights_that_doesn't cast shadows)
		//		accumulate them
		if (shadow_stats)
			shadow_stats->lap(light_shadow_stats::LAYOUT);
		while (!LP.v_shadowed.empty())
		{
			// if (has_spot_shadowed)
			{
#if defined(USE_DX10) || defined(USE_DX11)
				PIX_EVENT(GENERATE_SHMAPS);
#endif
				// generate spot shadowmap
				Target->phase_smap_spot_clear();
				xr_vector<light*>& source = LP.v_shadowed;
				light* L = source.back();
				u16			sid = L->vis.smap_ID;
				while (!source.empty())
				{
					if (source.empty())		break;
					L = source.back();
					if (L->vis.smap_ID != sid)	break;
					source.pop_back();
					// render
					phase = PHASE_SMAP;
#if defined(USE_DX10) || defined(USE_DX11)
					PIX_EVENT(RENDER_SHADOWS);
#endif
					if (shadow_stats)
						shadow_stats->face_lap(light_shadow_stats::F_OTHER);
					const bool decorative_light = lamp_capture(L);
					if (shadow_stats)
						shadow_stats->face_lap(light_shadow_stats::F_CAPTURE);
					bool bDeffered_Shadows, bForward_Shadows;
					lamp_has_casters(L, bDeffered_Shadows, bForward_Shadows);
#if RENDER==R_R2
					if (bDeffered_Shadows || bForward_Shadows || grass_shadow(L, decorative_light))
#else
					if (bDeffered_Shadows || bForward_Shadows)
#endif
					{
						L_spot_s.push_back(L);
						Target->phase_smap_spot(L);
						RCache.set_xform_world(Fidentity);
						RCache.set_xform_view(L->X.S.view);
						RCache.set_xform_project(L->X.S.project);
						if (shadow_stats)
							shadow_stats->face_lap(light_shadow_stats::F_SETUP), shadow_stats->face(L), shadow_stats->face_lap(light_shadow_stats::F_OTHER);
						u32 calls = RCache.stat.calls;
						L->GMLight.r_dsgraph_render_static(0, false);
						if (shadow_stats)
							shadow_stats->face_lap(light_shadow_stats::F_STATIC);
						if (shadow_stats)
							shadow_stats->drew_static(RCache.stat.calls - calls), calls = RCache.stat.calls;
						L->GMLight.r_dsgraph_render_dynamic(0, true);
						if (shadow_stats)
							shadow_stats->drew_dynamic(RCache.stat.calls - calls), calls = RCache.stat.calls,
								shadow_stats->face_lap(light_shadow_stats::F_DYNAMIC);
						grass_and_translucent(L, bForward_Shadows, decorative_light, calls);
					}
					else if (L->flags.bVolumetric && ps_r2_ls_flags.test(R2FLAG_VOLUMETRIC_LIGHTS))
					{
						L_spot_s.push_back(L);
					}
				}
			}
			if (shadow_stats)
				shadow_stats->lap(light_shadow_stats::SMAP);
			accum_shadowed();
			if (shadow_stats)
				shadow_stats->lap(light_shadow_stats::ACCUM);
		}
		}
#if defined(USE_DX11)
		else
		{
			lamp_shadows_task.wait();
			LP.v_shadowed.clear();
			for (const lamp_async_pack& pack : s_lamp_async.packs)
			{
				phase = PHASE_SMAP;
				auto draw_directly = [&]
				{
					Target->phase_smap_spot_clear();
					for (u32 j = pack.first; j < pack.first + pack.count; ++j)
						if (s_lamp_async.lights[j].deferred || s_lamp_async.lights[j].forward)
							lamp_casters(Target, s_lamp_async.lights[j].L, false, true);
				};
				if (pack.list != NO_LIST)
				{
					g_render_recorder.execute(pack.list);
					// the size phase_smap_spot leaves on the active target, which the passes that follow read
					Target->u_setrt(Target->rt_smap_surf, NULL, NULL, Target->rt_smap_depth->pZRT);
					if (s_lamp_async.verify)
					{
						ID3D11Texture2D* depth = (ID3D11Texture2D*)Target->rt_smap_depth->pSurface;
						const u32 label = 100 + u32(&pack - s_lamp_async.packs.data());
						recorder_verify_depth(depth, 0, label);
						draw_directly();
						recorder_verify_depth(depth, 1, label);
					}
				}
				else
					draw_directly();
				for (u32 j = pack.first; j < pack.first + pack.count; ++j)
				{
					const lamp_async_light& a = s_lamp_async.lights[j];
					light* L = a.L;
					if (a.deferred || a.forward)
					{
						L_spot_s.push_back(L);
						if (a.forward || grass_shadow(L, a.decorative))
						{
							Target->phase_smap_spot(L);
							RCache.set_xform_world(Fidentity);
							RCache.set_xform_view(L->X.S.view);
							RCache.set_xform_project(L->X.S.project);
							grass_and_translucent(L, a.forward, a.decorative, RCache.stat.calls);
						}
						else
							L->X.S.transluent = FALSE;
					}
					else if (L->flags.bVolumetric && ps_r2_ls_flags.test(R2FLAG_VOLUMETRIC_LIGHTS))
						L_spot_s.push_back(L);
				}
				if (shadow_stats)
					shadow_stats->lap(light_shadow_stats::SMAP);
				accum_shadowed();
				if (shadow_stats)
					shadow_stats->lap(light_shadow_stats::ACCUM);
			}
		}
#endif
	}

	{
#if defined(USE_DX10) || defined(USE_DX11)
		PIX_EVENT(UNSHADOWED_LIGHTS);
#else
        PROF_EVENT("UNSHADOWED_LIGHTS");
#endif
		{
#if defined(USE_DX10) || defined(USE_DX11)
			PIX_EVENT(POINT_LIGHTS_ACCUM_UNSH);
#endif
			// Point lighting (unshadowed, if left), pip accumulate into both viewports (no smap)
			if (!LP.v_point.empty())
			{
				// the svp mirror reuses the main pass's visibility result and stats count
				auto accum_point = [&](xr_vector<light*>& list, bool mirror)
				{
					for (light* L : list)
					{
						if (!mirror)
							L->vis_update();
						if (!L->vis.visible)
							continue;

						Target->accum_point(L);
						if (!mirror)
							++stats.ls_unshadowed_point_rendered;
						render_indirect(L);
					}
				};
				accum_point(LP.v_point, false);
				if (Device.m_SecondViewport.dual_accum)
				{
					xr_vector<light*>& mlist = svp_cone_subset(LP.v_point);
					if (!mlist.empty())
						Device.m_SecondViewport.dual_accum([&] { accum_point(mlist, true); });
				}
				LP.v_point.clear();
			}
		}
		{
#if defined(USE_DX10) || defined(USE_DX11)
			PIX_EVENT(SPOT_LIGHTS_ACCUM_UNSH);
#endif
			// Spot lighting (unshadowed, if left), pip accumulate into both viewports (no smap)
			if (!LP.v_spot.empty())
			{
				auto accum_spot = [&](xr_vector<light*>& list, bool mirror)
				{
					for (light* L : list)
					{
						if (!mirror)
							L->vis_update();
						if (!L->vis.visible)
							continue;

						Target->accum_spot(L);
						if (!mirror)
							++stats.ls_unshadowed_spot_rendered;
						render_indirect(L);
					}
				};
				accum_spot(LP.v_spot, false);
				if (Device.m_SecondViewport.dual_accum)
				{
					xr_vector<light*>& mlist = svp_cone_subset(LP.v_spot);
					if (!mlist.empty())
						Device.m_SecondViewport.dual_accum([&] { accum_spot(mlist, true); });
				}
				LP.v_spot.clear();
			}
		}
	}

	if (shadow_stats)
		shadow_stats->lap(light_shadow_stats::UNSHADOWED), shadow_stats->write();
}

void CRender::render_indirect(light* L)
{
	if (!ps_r2_ls_flags.test(R2FLAG_GI)) return;

	light LIGEN;
	LIGEN.set_type(IRender_Light::REFLECTED);
	LIGEN.set_shadow(false);
	LIGEN.set_cone(PI_DIV_2 * 2.f);

	xr_vector<light_indirect>& Lvec = L->indirect;
	if (Lvec.empty()) return;
	float LE = L->color.intensity();
	for (u32 it = 0; it < Lvec.size(); it++)
	{
		light_indirect& LI = Lvec[it];

		// energy and color
		float LIE = LE * LI.E;
		if (LIE < ps_r2_GI_clip) continue;
		Fvector T;
		T.set(L->color.r, L->color.g, L->color.b).mul(LI.E);
		LIGEN.set_color(T.x, T.y, T.z);

		// geometric
		Fvector L_up, L_right;
		L_up.set(0, 1, 0);
		if (_abs(L_up.dotproduct(LI.D)) > .99f) L_up.set(0, 0, 1);
		L_right.crossproduct(L_up, LI.D).normalize();
		LIGEN.SpatialComponent->spatial.sector = LI.S;
		LIGEN.set_position(LI.P);
		LIGEN.set_rotation(LI.D, L_right);

		// range
		// dist^2 / range^2 = A - has infinity number of solutions
		// approximate energy by linear fallof Emax / (1 + x) = Emin
		float Emax = LIE;
		float Emin = 1.f / 255.f;
		float x = (Emax - Emin) / Emin;
		if (x < 0.1f) continue;
		LIGEN.set_range(x);

		Target->accum_reflected(&LIGEN);
	}
}
