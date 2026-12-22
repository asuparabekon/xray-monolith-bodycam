#include "stdafx.h"
#include "../../xrEngine/igame_persistent.h"
#include "../../xrEngine/irenderable.h"
#include "FBasicVisual.h"

#include "R_sun_support.h"
#include "render_recorder.h"

extern int ps_r__sun_record;
#if defined(USE_DX11)
#include "../xrRenderPC_R4/scope_vslr_renderer.h"
#endif

constexpr float tweak_COP_initial_offs = 1200.f;

float OLES_SUN_LIMIT_27_01_07 = 100.f;

//////////////////////////////////////////////////////////////////////////
// tables to calculate view-frustum bounds in world space
// note: D3D uses [0..1] range for Z
static Fvector3 corners[8] = {
	{-1, -1, 0}, {-1, -1, +1},
	{-1, +1, +1}, {-1, +1, 0},
	{+1, +1, +1}, {+1, +1, 0},
	{+1, -1, +1}, {+1, -1, 0}
};
static int facetable[6][4] = {
	{6, 7, 5, 4}, {1, 0, 7, 6},
	{1, 2, 3, 0}, {3, 2, 4, 5},
	// near and far planes
	{0, 3, 5, 7}, {1, 6, 4, 2},
};

//////////////////////////////////////////////////////////////////////////
Fvector3 wform(Fmatrix& m, Fvector3 const& v)
{
	Fvector4 r;
	r.x = v.x * m._11 + v.y * m._21 + v.z * m._31 + m._41;
	r.y = v.x * m._12 + v.y * m._22 + v.z * m._32 + m._42;
	r.z = v.x * m._13 + v.y * m._23 + v.z * m._33 + m._43;
	r.w = v.x * m._14 + v.y * m._24 + v.z * m._34 + m._44;
	// VERIFY		(r.w>0.f);
	float invW = 1.0f / r.w;
	Fvector3 r3 = { r.x * invW, r.y * invW, r.z * invW };
	return r3;
}

void CRender::init_cacades()
{
	u32 cascade_count = 3;
	m_sun_cascades.resize(cascade_count);

	float fBias = -0.0000025f;
	//	float size = MAP_SIZE_START;
	m_sun_cascades[0].reset_chain = true;
	m_sun_cascades[0].size = ps_ssfx_shadow_cascades.x; //20
	m_sun_cascades[0].bias = m_sun_cascades[0].size * fBias;

	m_sun_cascades[1].size = ps_ssfx_shadow_cascades.y; //40
	m_sun_cascades[1].bias = m_sun_cascades[1].size * fBias;

	m_sun_cascades[2].size = ps_ssfx_shadow_cascades.z; //160
	m_sun_cascades[2].bias = m_sun_cascades[2].size * fBias;

	// 	for( u32 i = 0; i < cascade_count; ++i )
	// 	{
	// 		m_sun_cascades[i].size = size;
	// 		size *= MAP_GROW_FACTOR;
	// 	}
	/// 	m_sun_cascades[m_sun_cascades.size()-1].size = 80;
}

#if RENDER == R_R4
// sun sub timer brackets, only the r4 stats module defines the wrappers
static void sun_sub_begin(u32 s) { svp_stats_sun_sub_begin(s); }
static void sun_sub_end(u32 s) { svp_stats_sun_sub_end(s); }
#else
static void sun_sub_begin(u32) {}
static void sun_sub_end(u32) {}
#endif

#if defined(USE_DX10) || defined(USE_DX11)
// depth only caster raster arming, the dx9 backend has no null shader path
static void smap_null_arm(bool on) { RCache.arm_smap_null_ps(on); }
#else
static void smap_null_arm(bool) {}
#endif

#if defined(USE_DX11)
namespace
{
// r__sun_record 3/4: the cascades are prepared before the gbuffer and a worker records their casters meanwhile
struct
{
	bool active = false; // this frame's cascades were prepared and their lists recorded
	bool verify = false;
	CRenderTarget* target = nullptr;
	u32 list[render_recorder::MAX_LISTS] = {};
	bool deferred[render_recorder::MAX_LISTS] = {};
	bool forward[render_recorder::MAX_LISTS] = {};
} s_sun_async;
}
#endif

static void sun_cascade_has_casters(sun::cascade& cascade, bool& deferred_shadows, bool& forward_shadows)
{
	const auto& G = cascade.GMCascade.RGraph;
	deferred_shadows = G.mapStaticPasses[0][0].size() || G.mapDynamicPasses[0][0].size();
	forward_shadows = G.mapStaticPasses[1][0].size() || G.mapDynamicPasses[1][0].size() || G.mapStaticSorted.Sorted.size() ||
		G.mapDynamicSorted.Sorted.size();
}

void CRender::render_sun_cascades()
{
#if defined(USE_DX11)
	const bool prepared = s_sun_async.active;
	if (prepared)
		sun_cascades_task.wait(); // the worker's lists for this frame's cascades
#else
	const bool prepared = false;
#endif
	bool b_need_to_render_sunshafts = !prepared && Target->need_to_render_sunshafts();
	bool last_cascade_chain_mode = m_sun_cascades.back().reset_chain;
	if (b_need_to_render_sunshafts)
		m_sun_cascades[m_sun_cascades.size() - 1].reset_chain = true;

	for (u32 i = 0; i < m_sun_cascades.size(); ++i)
	{
#if RENDER == R_R4
		// pip per-cascade gpu cost, read by the fps audit overlay
		extern void svp_stats_sun_cascade_begin(u32 idx);
		extern void svp_stats_sun_cascade_end(u32 idx);
		svp_stats_sun_cascade_begin(i);
		if (prepared)
			sun_cascade_draw(i);
		else
			render_sun_cascade(i);
		svp_stats_sun_cascade_end(i);
#else
		render_sun_cascade(i);
#endif
	}
#if defined(USE_DX11)
	s_sun_async.active = false;
#endif

	if (b_need_to_render_sunshafts)
		m_sun_cascades[m_sun_cascades.size() - 1].reset_chain = last_cascade_chain_mode;
}

void CRender::render_sun_cascade(u32 cascade_ind)
{
	sun_cascade_prepare(cascade_ind);
	sun_cascade_draw(cascade_ind);
}

#if defined(USE_DX11)
void CRender::sun_cascades_record_async(BOOL bSUN)
{
	sun_cascades_task.wait();
	lamp_shadows_task.wait();
	s_sun_async.active = false;
	if (!bSUN || ps_r__sun_record < 3 || !g_render_recorder.ready() || m_sun_cascades.size() > render_recorder::MAX_LISTS)
		return;
	// the chain mode render_sun_cascades prepares with
	const bool b_need_to_render_sunshafts = Target->need_to_render_sunshafts();
	const bool last_cascade_chain_mode = m_sun_cascades.back().reset_chain;
	if (b_need_to_render_sunshafts)
		m_sun_cascades.back().reset_chain = true;
	const u32 saved_phase = phase;
	for (u32 i = 0; i < m_sun_cascades.size(); ++i)
	{
		sun_cascade_prepare(i);
		sun::cascade& cascade = m_sun_cascades[i];
		sun_cascade_has_casters(cascade, s_sun_async.deferred[i], s_sun_async.forward[i]);
		if (m_sun_skip[i])
			s_sun_async.deferred[i] = s_sun_async.forward[i] = false; // delayed: its graph was not traversed
		// lighting smoothing runs once per object per frame and ray casts on the first call: here, not on the worker
		for (auto& queue : cascade.GMCascade.RGraph.mapDynamicPasses[0])
			for (auto& packet : queue)
				if (IRenderable* O = packet.item.pObject)
					if (O->renderable_ROS())
						((CROS_impl*)O->renderable_ROS())->update_smooth(O);
	}
	phase = saved_phase;
	if (b_need_to_render_sunshafts)
		m_sun_cascades.back().reset_chain = last_cascade_chain_mode;

	s_sun_async.target = (CRenderTarget*)Target;
	s_sun_async.verify = ps_r__sun_record == 4 && Device.dwFrame % 30 == 0;
	g_render_recorder.fork();
	s_sun_async.active = true;
	sun_cascades_task.run([this]
	{
		for (u32 i = 0; i < m_sun_cascades.size(); ++i)
			if (s_sun_async.deferred[i] || s_sun_async.forward[i])
			{
				g_render_recorder.begin(PHASE_SMAP);
				sun_cascade_casters(i, !s_sun_async.verify, s_sun_async.target);
				s_sun_async.list[i] = g_render_recorder.end();
			}
	});
}
#endif

// the cascade's casters into the shadow map; recording_target: drawn on a recorder, which must not touch the
// active target or its shared size
void CRender::sun_cascade_casters(u32 cascade_ind, bool clear_graph, CRenderTarget* recording_target)
{
	sun::cascade& cascade = m_sun_cascades[cascade_ind];
	if (recording_target)
		recording_target->phase_smap_direct_record(cascade_ind);
	else
		Target->phase_smap_direct((light*)Lights.sun_adapted._get(), cascade_ind);
	RCache.set_xform_world(Fidentity);
	RCache.set_xform_view(Fidentity);
	RCache.set_xform_project(cascade.xform);
	smap_null_arm(ps_r__smap_null_ps != 0);
	cascade.GMCascade.r_dsgraph_render_graph(0, clear_graph);
	smap_null_arm(false);
}

// r__sun_record 0 draws the casters directly; 1/2 record and execute them in place; 3/4 execute what the worker
// recorded during the gbuffer. 2 and 4 also draw them directly every 30 frames and compare the shadow depth.
void CRender::sun_cascade_smap(u32 cascade_ind)
{
#if defined(USE_DX11)
	const int mode = g_render_recorder.ready() ? ps_r__sun_record : 0;
	bool verify = false;
	if (s_sun_async.active)
	{
		verify = s_sun_async.verify;
		g_render_recorder.execute(s_sun_async.list[cascade_ind]);
	}
	else if (mode == 1 || mode == 2)
	{
		verify = mode == 2 && Device.dwFrame % 30 == 0;
		g_render_recorder.fork();
		g_render_recorder.begin(PHASE_SMAP);
		sun_cascade_casters(cascade_ind, !verify, (CRenderTarget*)Target);
		g_render_recorder.execute(g_render_recorder.end());
	}
	else
	{
		sun_cascade_casters(cascade_ind, true, nullptr);
		return;
	}
	// the size and targets phase_smap_direct leaves on the active target, which the passes that follow read
	const ref_rt& smap = Target->sun_smap(cascade_ind);
	Target->u_setrt(Target->rt_smap_surf, NULL, NULL, smap->pZRT);
	if (verify)
	{
		ID3D11Texture2D* depth = (ID3D11Texture2D*)smap->pSurface;
		recorder_verify_depth(depth, 0, cascade_ind);
		sun_cascade_casters(cascade_ind, true, nullptr);
		recorder_verify_depth(depth, 1, cascade_ind);
	}
#else
	sun_cascade_casters(cascade_ind, true, nullptr);
#endif
}

void CRender::sun_cascade_prepare(u32 cascade_ind)
{
	PROF_EVENT("Render Cascade", PROF_CAT(Rendering));
	if (ps_r__svp_stats) ++svp_counters.shadow; // overlay tally of cascade shadow-map renders
	light* fuckingsun = (light*)Lights.sun_adapted._get();
	sun::cascade& cascade = m_sun_cascades[cascade_ind];

	CFrustum& cull_frustum = cascade.cull_frustum;
	xr_vector<Fplane> cull_planes;
	Fvector3& cull_COP = cascade.cull_COP;
	Fmatrix& cull_xform = cascade.cull_xform;

    float smapsize = float(o.smapsize);

#if defined(USE_DX11)
    if (RImplementation.o.ssfx_core)
        smapsize = Target->rt_sun_smap_depth[cascade_ind]->dwWidth;
#endif

	{
		PROF_EVENT("Render Cascade: Prepass", PROF_CAT(Rendering));

		// calculate view-frustum bounds in world space
		Fmatrix ex_project, ex_full, ex_full_inverse;
		{
			ex_project = Device.mProject;
			ex_full.mul(ex_project, Device.mView);
			D3DXMatrixInverse((D3DXMATRIX*)&ex_full_inverse, 0, (D3DXMATRIX*)&ex_full);
		}

		// Compute volume(s) - something like a frustum for infinite directional light
		// Also compute virtual light position and sector it is inside
		{
			FPU::m64r();
			// Lets begin from base frustum
			Fmatrix fullxform_inv = ex_full_inverse;
			//******************************* Need to be placed after cuboid built **************************

			// COP - 100 km away
			cull_COP.mad(Device.vCameraPosition, fuckingsun->direction, -tweak_COP_initial_offs);			

			// Create approximate ortho-xform
			// view: auto find 'up' and 'right' vectors
			Fmatrix mdir_View, mdir_Project;
			Fvector L_dir, L_up, L_right, L_pos;
			L_pos.set(fuckingsun->position);
			L_dir.set(fuckingsun->direction).normalize();
			L_right.set(1, 0, 0);
			if (_abs(L_right.dotproduct(L_dir)) > .99f) L_right.set(0, 0, 1);
			L_up.crossproduct(L_dir, L_right).normalize();
			L_right.crossproduct(L_up, L_dir).normalize();
			mdir_View.build_camera_dir(L_pos, L_dir, L_up);


			//////////////////////////////////////////////////////////////////////////
	#ifdef	_DEBUG
			typedef FixedConvexVolume<true> t_cuboid;
	#else
			typedef FixedConvexVolume<false> t_cuboid;
	#endif

			static t_cuboid light_cuboid;
			light_cuboid.view_frustum_rays.clear();
			{
				// Initialize the first cascade rays, then each cascade will initialize rays for next one.
				if (cascade_ind == 0 || cascade.reset_chain)
				{
					Fvector3 near_p, edge_vec;
					for (int p = 0; p < 4; p++)
					{
						// 					Fvector asd = Device.vCameraDirection;
						// 					asd.mul(-2);
						// 					asd.add(Device.vCameraPosition);
						// 					near_p		= Device.vCameraPosition;//wform		(fullxform_inv,asd); //
						near_p = wform(fullxform_inv, corners[facetable[4][p]]);

						edge_vec = wform(fullxform_inv, corners[facetable[5][p]]);
						edge_vec.sub(near_p);
						edge_vec.normalize();

						light_cuboid.view_frustum_rays.push_back(sun::ray(near_p, edge_vec));
					}
				}
				else
					light_cuboid.view_frustum_rays = cascade.rays;

				light_cuboid.view_ray.P = Device.vCameraPosition;
				light_cuboid.view_ray.D = Device.vCameraDirection;
				light_cuboid.light_ray.P = L_pos;
				light_cuboid.light_ray.D = L_dir;
			}

			// THIS NEED TO BE A CONSTATNT
			Fplane light_top_plane;
			light_top_plane.build_unit_normal(L_pos, L_dir);
			float dist = light_top_plane.classify(Device.vCameraPosition);

			float map_size = cascade.size;
			D3DXMatrixOrthoOffCenterLH((D3DXMATRIX*)&mdir_Project, -map_size * 0.5f, map_size * 0.5f, -map_size * 0.5f,
																map_size * 0.5f, 0.1, dist + map_size);

			// build viewport xform
            float view_dim = smapsize;
			Fmatrix m_viewport = {
				view_dim / 2.f, 0.0f, 0.0f, 0.0f,
				0.0f, -view_dim / 2.f, 0.0f, 0.0f,
				0.0f, 0.0f, 1.0f, 0.0f,
				view_dim / 2.f, view_dim / 2.f, 0.0f, 1.0f
			};
			Fmatrix m_viewport_inv;
			D3DXMatrixInverse((D3DXMATRIX*)&m_viewport_inv, 0, (D3DXMATRIX*)&m_viewport);

			// snap view-position to pixel
			cull_xform.mul(mdir_Project, mdir_View);
			Fmatrix cull_xform_inv;
			cull_xform_inv.invert(cull_xform);


			//		light_cuboid.light_cuboid_points.reserve		(9);
			for (int p = 0; p < 8; p++)
				light_cuboid.light_cuboid_points[p] = wform(cull_xform_inv, corners[p]);

			// only side planes
			for (int plane = 0; plane < 4; plane++)
			{
				for (int pt = 0; pt < 4; pt++)
					light_cuboid.light_cuboid_polys[plane].points[pt] = facetable[plane][pt];
			}


			Fvector lightXZshift;
			light_cuboid.compute_caster_model_fixed(cull_planes, lightXZshift, cascade.size, cascade.reset_chain);
			Fvector proj_view = Device.vCameraDirection;
			proj_view.y = 0;
			proj_view.normalize();
			//			lightXZshift.mad(proj_view, 20);

			// Initialize rays for the next cascade
			if (cascade_ind < m_sun_cascades.size() - 1)
				m_sun_cascades[cascade_ind + 1].rays = light_cuboid.view_frustum_rays;

#ifdef _DEBUG
			static bool draw_debug = false;
			if (draw_debug && cascade_ind == 0)
				for (u32 it = 0; it < cull_planes.size(); it++)
					Target->dbg_addplane(cull_planes[it], it * 0xFFF);
#endif

			Fvector cam_shifted = L_pos;
			cam_shifted.add(lightXZshift);

			// rebuild the view transform with the shift.
			mdir_View.identity();
			mdir_View.build_camera_dir(cam_shifted, L_dir, L_up);
			cull_xform.identity();
			cull_xform.mul(mdir_Project, mdir_View);
			cull_xform_inv.invert(cull_xform);


			// Create frustum for query
			cull_frustum._clear();
			for (u32 p = 0; p < cull_planes.size(); p++)
				cull_frustum._add(cull_planes[p]);

			{
				Fvector cam_proj = Device.vCameraPosition;
				const float align_aim_step_coef = 4.f;
				cam_proj.set(floorf(cam_proj.x / align_aim_step_coef) + align_aim_step_coef / 2,
										floorf(cam_proj.y / align_aim_step_coef) + align_aim_step_coef / 2,
										floorf(cam_proj.z / align_aim_step_coef) + align_aim_step_coef / 2);
				cam_proj.mul(align_aim_step_coef);
				Fvector cam_pixel = wform(cull_xform, cam_proj);
				cam_pixel = wform(m_viewport, cam_pixel);
				Fvector shift_proj = lightXZshift;
				cull_xform.transform_dir(shift_proj);
				m_viewport.transform_dir(shift_proj);

				const float align_granularity = 4.f;
				shift_proj.x = shift_proj.x > 0 ? align_granularity : -align_granularity;
				shift_proj.y = shift_proj.y > 0 ? align_granularity : -align_granularity;
				shift_proj.z = 0;

				cam_pixel.x = cam_pixel.x / align_granularity - floorf(cam_pixel.x / align_granularity);
				cam_pixel.y = cam_pixel.y / align_granularity - floorf(cam_pixel.y / align_granularity);
				cam_pixel.x *= align_granularity;
				cam_pixel.y *= align_granularity;
				cam_pixel.z = 0;

				cam_pixel.sub(shift_proj);

				m_viewport_inv.transform_dir(cam_pixel);
				cull_xform_inv.transform_dir(cam_pixel);
				Fvector diff = cam_pixel;
				static float sign_test = -1.f;
				diff.mul(sign_test);
				Fmatrix adjust;
				adjust.translate(diff);
				cull_xform.mulB_44(adjust);
			}

			cascade.xform = cull_xform;

			s32 limit = smapsize - 1;
			fuckingsun->X.D.minX = 0;
			fuckingsun->X.D.maxX = limit;
			fuckingsun->X.D.minY = 0;
			fuckingsun->X.D.maxY = limit;

			// full-xform
			FPU::m24r();
		}
	}

#if defined(USE_DX11)
	// ssfx_cascades_delay: a delayed cascade keeps its map and is sampled with the matrix it was drawn with
	m_sun_skip[cascade_ind] = false;
	if (RImplementation.o.ssfx_core)
	{
		if (Device.dwFrame <= m_sun_frame[cascade_ind])
			m_sun_skip[cascade_ind] = true;
		else
		{
			m_sun_frame[cascade_ind] = Device.dwFrame + ps_ssfx_sun_delay[cascade_ind];
			m_sun_savematrix[cascade_ind] = cull_xform;
		}
	}
	if (m_sun_skip[cascade_ind])
		return;
#endif

	// Begin SMAP-render
    {
        PROF_EVENT("Render Cascade: SMAP traverse", PROF_CAT(Rendering));
        phase = PHASE_SMAP;
        // pip cpu cost of this cascade's traverse plus capture, read by the fps audit overlay
        const bool timed = ps_r__svp_stats != 0 && cascade_ind < 3;
        CTimer capture_timer;
        if (timed) capture_timer.Start();
        cascade.GMCascade.stat_slot = cascade_ind < 3 ? int(cascade_ind) + 1 : -1; // static-draw stats row
        cascade.GMCascade.traverse(pOutdoorSector, cascade.cull_frustum, cascade.cull_COP, cascade.cull_xform);
        cascade.GMCascade.r_dsgraph_capture(false, true);
        if (timed) svp_counters.capture_cascade_ms[cascade_ind] = capture_timer.GetElapsed_ms_f();
    }

}

void CRender::sun_cascade_draw(u32 cascade_ind)
{
	light* fuckingsun = (light*)Lights.sun_adapted._get();
	sun::cascade& cascade = m_sun_cascades[cascade_ind];
	Fmatrix& cull_xform = cascade.cull_xform;
	phase = PHASE_SMAP;

    // Finalize & Cleanup
    {
        PROF_EVENT("Render Cascade: SMAP Finalize", PROF_CAT(Rendering));

        fuckingsun->X.D.combine = cull_xform;
        // Render shadow-map; a delayed cascade (ssfx_cascades_delay) keeps its map and the matrix it was drawn with
        //. !!! We should clip based on shrinked frustum (again)
#if defined(USE_DX11)
        if (m_sun_skip[cascade_ind])
            fuckingsun->X.D.combine = m_sun_savematrix[cascade_ind];
        else
#endif
        {
            bool bDeffered_Shadows, bForward_Shadows;
#if defined(USE_DX11)
            if (s_sun_async.active)
                bDeffered_Shadows = s_sun_async.deferred[cascade_ind], bForward_Shadows = s_sun_async.forward[cascade_ind];
            else
#endif
                sun_cascade_has_casters(cascade, bDeffered_Shadows, bForward_Shadows);
            const bool bGrassShadows = Details && Details->dtSlots && psDeviceFlags2.test(rsGrassShadow) && cascade_ind < ps_ssfx_grass_shadows.x;
#if RENDER==R_R2
            if (bDeffered_Shadows || bForward_Shadows || bGrassShadows)
#else
            if (bDeffered_Shadows || bForward_Shadows)
#endif
            {
#if defined(USE_DX10) || defined(USE_DX11)
                PIX_EVENT(SE_SUN_SMAP);
#endif
                sun_sub_begin(SUN_SUB_SMAP);
                sun_cascade_smap(cascade_ind);
                sun_sub_end(SUN_SUB_SMAP);

                if (bGrassShadows)
                {
#if defined(USE_DX10) || defined(USE_DX11)
                    PIX_EVENT(SE_SUN_SMAP_GRASS);
#endif
                    sun_sub_begin(SUN_SUB_GRASS);
                    Details->fade_distance = dm_fade * dm_fade * ps_ssfx_grass_shadows.y;
                    if (ps_r__detail_shadow_cull)
                    {
                        CFrustum sun_cull;
                        sun_cull.CreateFromMatrix(fuckingsun->X.D.combine, FRUSTUM_P_LRTB | FRUSTUM_P_FAR);
                        Details->m_sun_cull = &sun_cull;
                        Details->Render();
                        Details->m_sun_cull = nullptr;
                    }
                    else
                        Details->Render();
                    sun_sub_end(SUN_SUB_GRASS);
                }

                fuckingsun->X.D.transluent = FALSE;
                if (bForward_Shadows)
                {
                    fuckingsun->X.D.transluent = TRUE;
                    Target->phase_smap_direct_tsh(fuckingsun, SE_SUN_FAR);
                    cascade.GMCascade.r_dsgraph_render_graph(1);			// normal level, secondary priority
                    cascade.GMCascade.r_dsgraph_render_sorted();			// strict-sorted geoms
                }
            }
        }

        // End SMAP-render
    }	

	// Accumulate
	PROF_EVENT("Render Cascade: Accumulate", PROF_CAT(Rendering));
	Target->phase_accumulator();

#if defined(USE_DX10) || defined(USE_DX11)
	bool need_minmax_sm = Target->use_minmax_sm_this_frame();
	if (ps_r__sun_minmax_lean)
	{
		const u32 last = m_sun_cascades.size() - 1;
		// both terms read the same source of truth the two minmax consumers read
		need_minmax_sm = (cascade_ind == 0)
			? Target->use_minmax_sm_this_frame()
			: (cascade_ind == last && RImplementation.o.advancedpp
				&& (ps_sunshafts_mode == R2SS_VOLUMETRIC || ps_sunshafts_mode == R2SS_COMBINE_SUNSHAFTS)
				&& Target->use_minmax_sm_this_frame());
	}
	if (need_minmax_sm)
	{
		sun_sub_begin(SUN_SUB_MINMAX);
#if defined(USE_DX10) || defined(USE_DX11)
		PIX_EVENT(SE_SUN_NEAR_MINMAX_GENERATE);
#endif
		Target->create_minmax_SM();
		sun_sub_end(SUN_SUB_MINMAX);
	}
#endif

#if defined(USE_DX10) || defined(USE_DX11)
	PIX_EVENT(SE_SUN_NEAR);
#endif

	const bool far_cascade = cascade_ind != 0 && cascade_ind == m_sun_cascades.size() - 1;
	// Target is re-read per call: the svp replay below runs it with the svp target active
	auto accum_cascade = [&]
	{
		if (cascade_ind == 0)
			Target->accum_direct_cascade(SE_SUN_NEAR, cascade.xform, cascade.xform,
			                             cascade.bias);
		else
			Target->accum_direct_cascade(far_cascade ? SE_SUN_FAR : SE_SUN_MIDDLE, cascade.xform,
			                             m_sun_cascades[cascade_ind - 1].xform, cascade.bias);
	};

	sun_sub_begin(SUN_SUB_ACCUM);
	accum_cascade();
#if defined(USE_DX11)
	if (far_cascade)
		scope_vslr_sun_cascade(cascade.bias); // scope reflections keep the widest sun cascade
#endif
	sun_sub_end(SUN_SUB_ACCUM);

	// pip shared-shadow, the cascade smap was just built on the main atlas, re-accumulate it into the
	// SVP (the svp target never remaps the smap names, so this reads the main maps, no second smap render),
	// the minmax SM above is generation and is skipped, the SVP reads the shared minmax
	sun_sub_begin(SUN_SUB_SVP);
	if (Device.m_SecondViewport.dual_accum)
	{
		auto svp_accum = [&]
		{
			Target->phase_accumulator();
			accum_cascade();
		};
		Device.m_SecondViewport.dual_accum(svp_accum);
	}
	sun_sub_end(SUN_SUB_SVP);

	// Restore XForms
	RCache.set_xform_world(Fidentity);
	RCache.set_xform_view(Device.mView);
	RCache.set_xform_project(Device.mProject);
}
