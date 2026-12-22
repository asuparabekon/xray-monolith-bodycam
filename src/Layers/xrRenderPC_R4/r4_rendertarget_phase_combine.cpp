#include "stdafx.h"
#include "svp_eye_adaptation.h"
#include "../../xrEngine/customhud.h"
#include "../../xrCore/perf_slow_event.h"
#include "scope_vslr_renderer.h"
#include "../../xrEngine/igame_persistent.h"
#include "../../xrEngine/environment.h"

#include "../xrRender/dxEnvironmentRender.h"
#include "svp_lens_lighting.h"
#include "svp_combine_timers.h" // pip combine sub timers for the breakdown panel
#include "lut_identity.h"
#include "../xrRender/SkeletonX.h"
void bus_readback_capture(u32 source, ID3D11Resource* res);

#include "NGXWrapper.h"

#define STENCIL_CULL 0

void CRenderTarget::DoAsyncScreenshot()
{
	//	Igor: screenshot will not have postprocess applied.
	//	TODO: fox that later
	if (RImplementation.m_bMakeAsyncSS)
	{
		PIX_EVENT(async_screenshot);
		HRESULT hr;

		//	HACK: unbind RT. CopyResourcess needs src and targetr to be unbound.
		//u_setrt				( Device.dwWidth,Device.dwHeight,HW.pBaseRT,NULL,NULL,HW.pBaseZB);

		//ID3DTexture2D *pTex = 0;
		//if (RImplementation.o.dx10_msaa)
		//	pTex = rt_Generic->pSurface;
		//else
		//	pTex = rt_Color->pSurface;


		//HW.pDevice->CopyResource( t_ss_async, pTex );
		ID3DTexture2D* pBuffer;
		hr = HW.m_pSwapChain->GetBuffer(0, __uuidof( ID3D10Texture2D), (LPVOID*)&pBuffer);
		// TODO: this won't work in DX11 with HDR due to texture format incompat
		HW.pContext->CopyResource(t_ss_async, pBuffer);


		RImplementation.m_bMakeAsyncSS = false;
	}
}

float hclip(float v, float dim) { return 2.f * v / dim - 1.f; }

// exposure-pipeline-clear: this frame's adapted luminance becomes the next frame's source
void CRenderTarget::rotate_luminance()
{
	std::swap(rt_LUM_pool[0], rt_LUM_pool[1]);
	if (this == RImplementation.TargetMain) // svp: the eye adaptation for the pupil model (svp_eye_adaptation.h)
		SvpEyeAdaptation::Capture(rt_LUM_pool[0]->pSurface);
	t_LUM_src->surface_set(NULL);
	t_LUM_dest->surface_set(NULL);
}

void CRenderTarget::phase_combine()
{
    PERF_SCOPE(Device.m_SecondViewport.m_render_pass_is_svp ? "pip_combine" : "main_combine", "phase_combine");
    // With deferred glass the glass shading samples the optical image, so the image is drawn first.
    if (this == RImplementation.TargetMain && scope_glass_deferred_current())
    {
        svp_stats::section_begin(svp_stats::SEC_D_OCULAR);
        phase_scope_reference_ocular();
        svp_stats::section_end(svp_stats::SEC_D_OCULAR);
    }
	PIX_EVENT_C(phase_combine, dx10_marker_combine);
    PROF_EVENT("phase_combine");

	svp_stats::combine_timers timers;
	bool ssfx_PrevPos_Requiered = false;

	//	TODO: DX10: Remove half poxel offset
	bool _menu_pp = g_pGamePersistent ? g_pGamePersistent->OnRenderPPUI_query() : false;
	bus_readback_capture(ShaderBus::readback_light, rt_Accumulator->pSurface);
	phase_bus(ShaderBus::stage_lighting);

	u32 Offset = 0;
	Fvector2 p0, p1;

	//*** exposure-pipeline
	if (t_LUM_src != rt_LUM_pool[0]->pTexture)
		t_LUM_src->surface_set(rt_LUM_pool[0]->pSurface);
	if (t_LUM_dest != rt_LUM_pool[1]->pTexture)
		t_LUM_dest->surface_set(rt_LUM_pool[1]->pSurface);

	if (RImplementation.o.ssao_hdao && RImplementation.o.ssao_ultra)
	{
		if (ps_r_ssao > 0)
		{
			PROF_EVENT("PHASE_AMBIENT_OCCLUSION", PROF_CAT(Rendering));
			PIX_EVENT(phase_hdao);
			phase_hdao();
		}
	}
	else
	{
		if (RImplementation.o.ssao_opt_data)
		{
			PIX_EVENT(phase_downsamp);
			phase_downsamp();
			//phase_ssao();
		}
		else if (RImplementation.o.ssao_blur_on)
		{
			PIX_EVENT(phase_ssao);
			phase_ssao();
		}
	}

	// Save previus and current matrices
	Fvector2 m_blur_scale;
	{
		static Fmatrix m_saved_viewproj;

		if (!Device.m_SecondViewport.IsSVPFrame())
		{
			static Fvector3 saved_position;
			Position_previous.set(saved_position);
			saved_position.set(Device.vCameraPosition);

			Fmatrix unjittered_full;
			unjittered_full.mul(Device.matrices[0].mProject, Device.matrices[0].mView);
			Matrix_previous.mul(m_saved_viewproj, Device.mInvView);
			Matrix_current.set(Device.matrices[0].mProject);
			m_saved_viewproj.set(unjittered_full);
		}
		float scale = ps_r2_mblur / 2.f;
		m_blur_scale.set(scale, -scale).div(12.f);
	}

	{
		// pip AO + IL must run for the true-PiP SVP or its shadows go near-black (no ambient/indirect
		// fill), the legacy fake-SVP frame still skips them (stock !IsSVPFrame) so off is unchanged
		if (Device.true_pip_on || !Device.m_SecondViewport.IsSVPFrame())
		{
			// Clear RT
			{
				PIX_EVENT(combine_clear_ssfx);
				FLOAT ColorRGBA[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
				HW.pContext->ClearRenderTargetView(rt_ssfx_temp->pRT, ColorRGBA);
				HW.pContext->ClearRenderTargetView(rt_ssfx_temp2->pRT, ColorRGBA);
			}

			if (RImplementation.o.ssfx_ao && ps_ssfx_ao.y > 0)
			{
				ssfx_PrevPos_Requiered = true;
				timers.begin(svp_stats::SEC_C_AO);
				phase_ssfx_ao(); // [SSFX] - New AO Phase
				timers.end(svp_stats::SEC_C_AO);
			}

			if (RImplementation.o.ssfx_il && ps_ssfx_il.y > 0)
			{
				PIX_EVENT(phase_ssfx_il);
				ssfx_PrevPos_Requiered = true;
				timers.begin(svp_stats::SEC_C_IL);
				phase_ssfx_il(); // [SSFX] - New IL Phase
				timers.end(svp_stats::SEC_C_IL);
			}
		}
	}

	FLOAT ColorRGBA[4] = {0.0f, 0.0f, 0.0f, 0.0f};
	// low/hi RTs
	if (!RImplementation.o.dx10_msaa)
	{
		PIX_EVENT(combine_clear_generic);
		HW.pContext->ClearRenderTargetView(rt_Generic_0->pRT, ColorRGBA);
		HW.pContext->ClearRenderTargetView(rt_Generic_1->pRT, ColorRGBA);
		u_setrt(rt_Generic_0, rt_Generic_1, rt_Heat, HW.pBaseZB);	//--DSR-- HeatVision
	}
	else
	{
		PIX_EVENT(combine_clear_generic_msaa);
		HW.pContext->ClearRenderTargetView(rt_Generic_0_r->pRT, ColorRGBA);
		HW.pContext->ClearRenderTargetView(rt_Generic_1_r->pRT, ColorRGBA);
		u_setrt(rt_Generic_0_r, rt_Generic_1_r, rt_Heat, RImplementation.Target->rt_MSAADepth->pZRT);	//--DSR-- HeatVision
	}
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	BOOL split_the_scene_to_minimize_wait = FALSE;
	if (ps_r2_ls_flags.test(R2FLAG_EXP_SPLIT_SCENE)) split_the_scene_to_minimize_wait = TRUE;

	// draw skybox
	if (1)
	{
		PIX_EVENT(combine_sky);
		//	Moved to shader!
		//RCache.set_ColorWriteEnable					();
		//	Moved to shader!
		//RCache.set_Z(FALSE);

		// nvg clouds prescale by s_tonemap in the vs and the svp meter mismeasures packed channels,
		// pin the svp sky pass to the main view adaptation so the scope clouds match the eye view
		extern Fvector4 ps_dev_param_8;
		const bool svp_nvg_sky = Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp
			&& ps_dev_param_8.x >= 1.f && RImplementation.TargetMain && this != RImplementation.TargetMain;
		if (svp_nvg_sky && ps_r__svp_stats)
			++svp_counters.nvg_sky;
		if (svp_nvg_sky)
			t_LUM_dest->surface_set(RImplementation.TargetMain->rt_LUM_pool[0]->pSurface);

		timers.begin(svp_stats::SEC_C_SKY);
		g_pGamePersistent->Environment().RenderSky();

		//	Igor: Render clouds before compine without Z-test
		//	to avoid siluets. HOwever, it's a bit slower process.
		g_pGamePersistent->Environment().RenderClouds();
		timers.end(svp_stats::SEC_C_SKY);

		if (svp_nvg_sky)
			t_LUM_dest->surface_set(rt_LUM_pool[1]->pSurface);

		//	Moved to shader!
		//RCache.set_Z(TRUE);
	}

	// 
	//if (RImplementation.o.bug)	{
	RCache.set_Stencil(TRUE, D3DCMP_LESSEQUAL, 0x01, 0xff, 0x00); // stencil should be >= 1
	if (RImplementation.o.nvstencil)
	{
		u_stencil_optimize(CRenderTarget::SO_Combine);
		RCache.set_ColorWriteEnable();
	}
	//}

	// calc m-blur matrices
	/*Fmatrix m_previous, m_current;
	Fvector2 m_blur_scale;
	{
		static Fmatrix m_saved_viewproj;

		// (new-camera) -> (world) -> (old_viewproj)
		m_previous.mul(m_saved_viewproj, Device.mInvView);
		m_current.set(Device.mProject);
		m_saved_viewproj.set(Device.mFullTransform);
		float scale = ps_r2_mblur / 2.f;
		m_blur_scale.set(scale, -scale).div(12.f);
	}*/

	// Draw full-screen quad textured with our scene image
	timers.begin(svp_stats::SEC_C_COMBINE1);
	if (!_menu_pp)
	{
		PIX_EVENT_C(combine_1, dx10_marker_combine);
		CEnvDescriptorMixer& envdesc = *g_pGamePersistent->Environment().CurrentEnv;

		/*
		// Fill VB
		//float	_w					= float(Device.dwWidth);
		//float	_h					= float(Device.dwHeight);
		//p0.set						(.5f/_w, .5f/_h);
		//p1.set						((_w+.5f)/_w, (_h+.5f)/_h );
		//p0.set						(.5f/_w, .5f/_h);
		//p1.set						((_w+.5f)/_w, (_h+.5f)/_h );

		// Fill vertex buffer
		Fvector4* pv				= (Fvector4*)	RCache.Vertex.Lock	(4,g_combine_VP->vb_stride,Offset);
		//pv->set						(hclip(EPS,		_w),	hclip(_h+EPS,	_h),	p0.x, p1.y);	pv++;
		//pv->set						(hclip(EPS,		_w),	hclip(EPS,		_h),	p0.x, p0.y);	pv++;
		//pv->set						(hclip(_w+EPS,	_w),	hclip(_h+EPS,	_h),	p1.x, p1.y);	pv++;
		//pv->set						(hclip(_w+EPS,	_w),	hclip(EPS,		_h),	p1.x, p0.y);	pv++;
		pv->set						(-1,	1,	0, 1);	pv++;
		pv->set						(-1,	-1,	0, 0);	pv++;
		pv->set						(1,		1,	1, 1);	pv++;
		pv->set						(1,		-1,	1, 0);	pv++;
		RCache.Vertex.Unlock		(4,g_combine_VP->vb_stride);
		*/

		Offset = combine_quad();

		dxEnvDescriptorMixerRender& envdescren = *(dxEnvDescriptorMixerRender*)(&*envdesc.m_pDescriptorMixer);

		// Setup textures
		ID3DBaseTexture* e0 = _menu_pp ? 0 : envdescren.sky_r_textures_env[0].second->surface_get();
		ID3DBaseTexture* e1 = _menu_pp ? 0 : envdescren.sky_r_textures_env[1].second->surface_get();
		t_envmap_0->surface_set(e0);
		_RELEASE(e0);
		t_envmap_1->surface_set(e1);
		_RELEASE(e1);

		// Draw
		auto bind_combine = [this](const ref_shader& shader) { combine_bind(shader); };

		// The Reference capture runs the combine once more, into its FP16 target,
		// to take the colour before tone mapping.
		const bool reference_capture = scope_reference_capture_begin();
		if (reference_capture)
		{
			bind_combine(s_scope_reference_capture);
			RCache.set_c("scope_reference_transfer",
				RImplementation.TargetMain->scope_reference_packet.toneMapInputGamma, 0.f, 0.f, 0.f);
			RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
			u_setrt(rt_Generic_0, rt_Generic_1, rt_Heat, baseZB);
		}
		// Lens glass under night vision: its own light, before the combine encodes the lens.
		phase_scope_glass_shade(true);
		bind_combine(s_combine);

		if (!RImplementation.o.dx10_msaa)
			RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
		else
		{
			RCache.set_Stencil(TRUE, D3DCMP_EQUAL, 0x01, 0x81, 0);
			RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
			if (RImplementation.o.dx10_msaa_opt)
			{
				RCache.set_Element(s_combine_msaa[0]->E[0]);
				RCache.set_Stencil(TRUE, D3DCMP_EQUAL, 0x81, 0x81, 0);
				RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
			}
			else
			{
				for (u32 i = 0; i < RImplementation.o.dx10_msaa_samples; ++i)
				{
					RCache.set_Element(s_combine_msaa[i]->E[0]);
					StateManager.SetSampleMask(u32(1) << i);
					RCache.set_Stencil(TRUE, D3DCMP_EQUAL, 0x81, 0x81, 0);
					RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
				}
				StateManager.SetSampleMask(0xffffffff);
			}
			RCache.set_Stencil(FALSE, D3DCMP_EQUAL, 0x01, 0xff, 0);
		}
		// Lens glass: its own radiance at glass pixels, through the combine's display transfer.
		timers.begin(svp_stats::SEC_D_GLASSC);
		phase_scope_glass_shade(false);
		timers.end(svp_stats::SEC_D_GLASSC);
		if (reference_capture)
			scope_reference_capture_baseline();
	}
	timers.end(svp_stats::SEC_C_COMBINE1);

	// Without deferred glass the optical image is drawn here, before the forward
	// glass and the scene post-process.
	if (this == RImplementation.TargetMain && !scope_glass_deferred_current())
	{
		svp_stats::section_begin(svp_stats::SEC_D_OCULAR);
		phase_scope_reference_ocular();
		svp_stats::section_end(svp_stats::SEC_D_OCULAR);
	}

	//Copy previous rt
	{
		PIX_EVENT(copy_generic_temp);
		svp_copy_begin(SVP_CP_SCENE, rt_copy_bytes(rt_Generic_temp));
		if (!RImplementation.o.dx10_msaa)
			HW.pContext->CopyResource(rt_Generic_temp->pSurface, rt_Generic_0->pSurface);
		else
			HW.pContext->CopyResource(rt_Generic_temp->pSurface, rt_Generic_0_r->pSurface);
		svp_copy_end(SVP_CP_SCENE);
	}

	// rt_Generic_temp now mirrors rt_Generic_0, every writer below flags it so the refresh copy can drop
	bool gen0_dirty = false;

	// pip the SVP runs SSR + water like the main view, off and legacy fake SVP keep the stock skip
	const bool svp_pass = Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp;
	// pip the deferred SSR runs on the scope at levels 0/1 (reflective surfaces), skipped at 2 (matte)
	// r__ssfx_ssr_enable is the only off switch, the o.ssfx_ssr flag is shader presence and never clears
	if (RImplementation.o.ssfx_ssr && ps_r__ssfx_ssr_enable
		&& ((svp_pass && ps_r__svp_skip_ssr < 2) || !Device.m_SecondViewport.IsSVPFrame()))
	{
		PIX_EVENT(phase_ssfx_ssr);
		ssfx_PrevPos_Requiered = true;
		timers.begin(svp_stats::SEC_C_SSR);
		phase_ssfx_ssr(); // [SSFX] - New SSR Phase
		timers.end(svp_stats::SEC_C_SSR);
		gen0_dirty = true; // the ssr combine pass composites straight into rt_Generic_0
	}

	// pip water SSR only at level 0 (the reflective water below needs it, the SSS shader discards it
	// otherwise), always on the main
	const bool water_chain = RImplementation.o.ssfx_water
		&& ((svp_pass && ps_r__svp_skip_ssr == 0) || !Device.m_SecondViewport.IsSVPFrame());
	// lean drops the whole chain with no water in the graph, one clear on the way in kills the stale reflection
	const bool lean_water = (ps_r__pp_lean != 0) && RImplementation.GMBase.RGraph.mapWater.empty();
	if (water_chain && lean_water)
	{
		if (!m_lean_water_cleared)
		{
			FLOAT ClearWater[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
			HW.pContext->ClearRenderTargetView(rt_ssfx_water->pRT, ClearWater);
			m_lean_water_cleared = true;
		}
		svp_counters.lean_flags |= svp_stats::LEAN_WATER;
	}
	timers.begin(svp_stats::SEC_C_WATER);
	const bool water_cone = CDSGraphManager::svp_cull_scope_pass();
	if (water_chain && !lean_water)
	{
		PIX_EVENT(phase_ssfx_water);
		m_lean_water_cleared = false;
		FLOAT ColorRGBA[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
		HW.pContext->ClearRenderTargetView(rt_ssfx_temp->pRT, ColorRGBA);
		HW.pContext->ClearRenderTargetView(rt_ssfx_temp2->pRT, ColorRGBA);

		if (!RImplementation.o.dx10_msaa)
			u_setrt(rt_ssfx_temp, 0, 0, 0);
		else
			u_setrt(rt_ssfx_temp, 0, 0, 0);

		float w = float(Device.dwWidth);
		float h = float(Device.dwHeight);

		// Render Scale
		set_viewport_size(HW.pContext, w / ps_ssfx_water.x, h / ps_ssfx_water.x);

		// Render Water SSR
		RCache.set_xform_world(Fidentity);
		RImplementation.GMBase.r_dsgraph_render_water_ssr();

		// Restore Viewport
		set_viewport_size(HW.pContext, w, h);

		// Save Frame
		svp_copy_begin(SVP_CP_SCENE, rt_copy_bytes(rt_ssfx_water));
		HW.pContext->CopyResource(rt_ssfx_water->pSurface, rt_ssfx_temp->pSurface);
		svp_copy_end(SVP_CP_SCENE);

        if (this == RImplementation.TargetMain) // one ripple step per frame
            phase_ssfx_rain_ripples();

        if (!RImplementation.o.ssfx_ice) // Disable waves phase
        {
            if (RImplementation.GMBase.RGraph.mapWater.size() > 0)
            {
                // Water SSR Blur
                {
                    PIX_EVENT(phase_ssfx_water_blur);
                    phase_ssfx_water_blur();
                }

                // Water waves
                {
                    PIX_EVENT(phase_ssfx_water_waves);
                    phase_ssfx_water_waves();
                }
            }
        }
	}

	if (!RImplementation.o.dx10_msaa)
        u_setrt(rt_Generic_0, 0, rt_ssfx_motion_vectors, HW.pBaseZB);
    else
        u_setrt(rt_Generic_0_r, 0, rt_ssfx_motion_vectors, rt_MSAADepth->pZRT);

	// Final water rendering ( All the code above can be omitted if the Water module isn't installed )
	// pip the SSS water shader flattens the scope water (ssfx_issvp), force_water_reflect turns the
	// reflection back on for the SVP draw at level 0, do not clear the shared mapWater (main pass needs it)
	{
		PIX_EVENT(render_water);
		Device.m_SecondViewport.force_water_reflect = svp_pass && (ps_r__svp_skip_ssr == 0);
		RCache.set_xform_world(Fidentity);
		const u32 water_calls0 = RCache.stat.calls;
		RImplementation.GMBase.r_dsgraph_render_water(!svp_pass);
		if (RCache.stat.calls != water_calls0)
			gen0_dirty = true;
		Device.m_SecondViewport.force_water_reflect = false;
	}
	if (water_cone)
		CDSGraphManager::svp_cull_end();
	timers.end(svp_stats::SEC_C_WATER);

	timers.begin(svp_stats::SEC_C_RAIN);
	{
		if (RImplementation.o.ssfx_rain)
		{
			{
				PIX_EVENT(phase_ssfx_rain);
				phase_ssfx_rain(); // Render a small color buffer to do the refraction and more
			}

			if (!RImplementation.o.dx10_msaa)
				u_setrt(rt_Generic_0, 0, rt_ssfx_motion_vectors, HW.pBaseZB);
			else
				u_setrt(rt_Generic_0_r, 0, rt_ssfx_motion_vectors, rt_MSAADepth->pZRT);
		}

		// covers rain particles and dry-weather thunderbolts alike, both draw into rt_Generic_0
		PIX_EVENT(render_last);
		const u32 last_calls0 = RCache.stat.calls;
		g_pGamePersistent->Environment().RenderLast(); // rain/thunder-bolts
		if (RCache.stat.calls != last_calls0)
			gen0_dirty = true;
	}
	timers.end(svp_stats::SEC_C_RAIN);

	/*if (ssfx_PrevPos_Requiered)
		HW.pContext->CopyResource(rt_ssfx_prevPos->pSurface, rt_Position->pSurface);*/

	// Update rt_Generic_temp ( rain and water )

	// lean drops the refresh only when no writer touched rt_Generic_0 since the copy above
	const bool lean_glass = (ps_r__pp_lean != 0) && !gen0_dirty;
	if (RImplementation.o.ssfx_glass && lean_glass)
		svp_counters.lean_flags |= svp_stats::LEAN_GLASS;
	if (RImplementation.o.ssfx_glass && !lean_glass)
	{
		PIX_EVENT(copy_glass);
		svp_copy_begin(SVP_CP_SCENE, rt_copy_bytes(rt_Generic_temp));
		if (!RImplementation.o.dx10_msaa)
			HW.pContext->CopyResource(rt_Generic_temp->pSurface, rt_Generic_0->pSurface);
		else
			HW.pContext->CopyResource(rt_Generic_temp->pSurface, rt_Generic_0_r->pSurface);
		svp_copy_end(SVP_CP_SCENE);
	}

	// Forward rendering
	timers.begin(svp_stats::SEC_C_FWD);
	{
		PIX_EVENT(Forward_rendering);

		//--DSR-- HeatVision_start
		if (!RImplementation.o.dx10_msaa)
			u_setrt(rt_Generic_0, rt_Heat, rt_ssfx_motion_vectors, HW.pBaseZB); // LDR RT
		else
			u_setrt(rt_Generic_0_r, rt_Heat, rt_ssfx_motion_vectors, RImplementation.Target->rt_MSAADepth->pZRT); // LDR RT
		//--DSR-- HeatVision_end

		RCache.set_CullMode(CULL_CCW);
		RCache.set_Stencil(FALSE);
		RCache.set_ColorWriteEnable();
		//	TODO: DX10: CHeck this!
		//g_pGamePersistent->Environment().RenderClouds	();
		if (this == RImplementation.TargetMain) scope_reference_refresh();
		reticle_glow_begin(); // 3DSS reticle glow targets, cleared before the HUD and lens passes
		RImplementation.render_forward();

		// The physical PiP lens belongs to the forward object stage. Its world-space
		// mesh, lighting and optical layers are resolved before later scene effects.
		if (this == RImplementation.TargetMain && Device.true_pip_on
			&& (Device.m_SecondViewport.IsSVPActive()
				|| !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty()))
		{
			svp_stats::section_begin(svp_stats::SEC_D_RET3D);
			phase_scope_object_lens();
			svp_stats::section_end(svp_stats::SEC_D_RET3D);
		}

		if (g_pGamePersistent) g_pGamePersistent->OnRenderPPUI_main(); // PP-UI
	}
	timers.end(svp_stats::SEC_C_FWD);

	//	Igor: for volumetric lights
	//	combine light volume here
	// pip r__svp_skip_volumetric drops god rays on the scope pass (subtle at magnification)
	timers.begin(svp_stats::SEC_D_VOLCOMB);
	if (!(svp_pass && ps_r__svp_skip_volumetric))
	{
		if (RImplementation.o.ssfx_volumetric)
		{
			if (m_bHasActiveVolumetric || m_bHasActiveVolumetric_spot)
				phase_combine_volumetric();
		}
		else
		{
			if (m_bHasActiveVolumetric)
				phase_combine_volumetric();
		}
	}
	timers.end(svp_stats::SEC_D_VOLCOMB);

	// Perform blooming filter and distortion if needed
	RCache.set_Stencil(FALSE);

	if (RImplementation.o.dx10_msaa)
	{
		PIX_EVENT(resolve_msaa);
		// we need to resolve rt_Generic_1 into rt_Generic_1_r
		HW.pContext->ResolveSubresource(rt_Generic_1->pSurface, 0,
		                                rt_Generic_1_r->pSurface, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
		HW.pContext->ResolveSubresource(rt_Generic_0->pSurface, 0,
		                                rt_Generic_0_r->pSurface, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
	}

	phase_bus(ShaderBus::stage_scene);

	bus_readback_capture(ShaderBus::readback_scene, rt_Generic_0->pSurface);
	// for msaa we need a resolved color buffer - Holger
	timers.begin(svp_stats::SEC_C_BLOOM);
	phase_bloom(); // HDR RT invalidated here
	timers.end(svp_stats::SEC_C_BLOOM);

	//RImplementation.rmNormal();
	//u_setrt(rt_Generic_1,0,0,HW.pBaseZB);

	timers.begin(svp_stats::SEC_D_DISTORT);
	// Distortion filter
	BOOL bDistort = RImplementation.o.distortion_enabled; // This can be modified
	{
		if ((
			0 == RImplementation.GMBase.RGraph.mapStaticSorted.Distort.size() &&
			0 == RImplementation.GMBase.RGraph.mapDynamicSorted.Distort.size() &&
			0 == RImplementation.GMBase.RGraph.mapHUDSorted.Distort.size()
			) && !_menu_pp
		)		
			bDistort = FALSE;
		if (bDistort)
		{
			PIX_EVENT(render_distort_objects);
			FLOAT ColorRGBA[4] = {127.0f / 255.0f, 127.0f / 255.0f, 0.0f, 127.0f / 255.0f};
			if (!RImplementation.o.dx10_msaa)
			{
				u_setrt(rt_Generic_1, 0, 0, HW.pBaseZB); // Now RT is a distortion mask
				HW.pContext->ClearRenderTargetView(rt_Generic_1->pRT, ColorRGBA);
			}
			else
			{
				u_setrt(rt_Generic_1_r, 0, 0, RImplementation.Target->rt_MSAADepth->pZRT);
				// Now RT is a distortion mask
				HW.pContext->ClearRenderTargetView(rt_Generic_1_r->pRT, ColorRGBA);
			}
			RCache.set_CullMode(CULL_CCW);
			RCache.set_Stencil(FALSE);
			RCache.set_ColorWriteEnable();
			//CHK_DX(HW.pDevice->Clear	( 0L, NULL, D3DCLEAR_TARGET, color_rgba(127,127,0,127), 1.0f, 0L));
			RImplementation.GMBase.r_dsgraph_render_distort();
			if (g_pGamePersistent) g_pGamePersistent->OnRenderPPUI_PP(); // PP-UI
			// pip the composited lens must not warp, stamp the mask neutral over its footprint
			if (Device.true_pip_on && this == RImplementation.TargetMain
				&& Device.m_SecondViewport.IsSVPActive()
				&& !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty())
			{
				if (ps_r__svp_stats) ++svp_counters.distort_guard; // overlay proof the distort guard stamped
				svp_ledger_distort_guard = 1;
				EnsureScopeShaders();
				draw_scope(s_svp_distort_stamp, []() { RCache.set_c("scope_phase", 0); });
			}
		}
	}

	/*
	   if( RImplementation.o.dx10_msaa )
	   {
	      // we need to resolve rt_Generic_1 into rt_Generic_1_r
	      if( bDistort )
	         HW.pDevice->ResolveSubresource( rt_Generic_1_r->pSurface, 0, rt_Generic_1->pSurface, 0, DXGI_FORMAT_R8G8B8A8_UNORM );
	   }
	   */
	RCache.set_Stencil(FALSE);




	timers.end(svp_stats::SEC_D_DISTORT);
	if (!_menu_pp)
	{
		if (ps_sunshafts_mode == R2SS_SCREEN_SPACE || ps_sunshafts_mode == R2SS_COMBINE_SUNSHAFTS)
		{
			PIX_EVENT(phase_sunshafts);
			timers.begin(svp_stats::SEC_C_SUNSHAFT);
			phase_sunshafts();
			timers.end(svp_stats::SEC_C_SUNSHAFT);
		}
	}

	// fog and distortion have their own capture passes, which need the rest of the scene in the raw image
	svp_stats::section_begin(svp_stats::SEC_D_REFSCENE);
	scope_reference_capture_scene();
	svp_stats::section_end(svp_stats::SEC_D_REFSCENE);

	if (RImplementation.o.ssfx_fog && ps_ssfx_fog_scattering > 0)
	{
		PIX_EVENT(phase_ssfx_fog_scattering);
		timers.begin(svp_stats::SEC_C_FOG);
		phase_ssfx_fog_scattering();
		timers.end(svp_stats::SEC_C_FOG);
	}

    svp_stats::section_begin(svp_stats::SEC_D_REFCAP);
    if (bDistort) scope_reference_capture_distortion();
    if (scope_reference_capture_begin())
        scope_reference_capture_end();
    svp_stats::section_end(svp_stats::SEC_D_REFCAP);

	// pip the SVP runs TAA before motion blur + the lens paint so it reprojects with the SVP's own
	// motion vectors, the main view keeps its TAA at the end (below)
	timers.begin(svp_stats::SEC_D_AAMB);
	if (!RImplementation.o.ssfx_core && RImplementation.o.ssfx_taa && ps_ssfx_taa.x > 0 &&
		Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp)
	{
		phase_ssfx_taa();
	}

	// pip r__svp_skip_motionblur drops motion blur on the scope pass, magnified blur is an artifact
	if (RImplementation.o.ssfx_motionblur && ps_ssfx_motionblur.y > 0
		&& !(svp_pass && ps_r__svp_skip_motionblur))
	{
		PIX_EVENT(phase_ssfx_motion_blur);
		phase_ssfx_motion_blur();
	}
	timers.end(svp_stats::SEC_D_AAMB);

    // Vanilla Path -------------------------------------------
    if (!RImplementation.o.ssfx_core)
    {
	// pip composite the lens once on the MAIN view only, whenever a 3DSS scope is aimed under true_pip
	// (magnified or a 1x reflex/eyepiece was captured), true_pip off keeps the stock scope_3D_fake_enabled gate
	if (this == RImplementation.TargetMain
		&& (scope_3D_fake_enabled
			|| (Device.true_pip_on
				&& (Device.m_SecondViewport.IsSVPActive()
					|| !RImplementation.GMBase.RGraph.mapReflexHUDSorted.empty()
					|| !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty()
					|| !RImplementation.GMBase.RGraph.mapScopeHUDOverlay.empty()))))
	{
		PIX_EVENT(phase_3DSSReticle);
		svp_stats::cpu_begin(svp_stats::CPU_LENS);
		svp_stats::section_begin(svp_stats::SEC_D_RETICLE);
		phase_3DSSReticle(); // PiP reticle/depth overlays and legacy 3DSS
		svp_stats::section_end(svp_stats::SEC_D_RETICLE);
		svp_stats::cpu_end(svp_stats::CPU_LENS);
	}

    // Real HUD glass follows opaque optical composition, before bloom/NVG/scene effects
    // (only without deferred glass, scope_glass_forward_layer_allowed).
    if (this == RImplementation.TargetMain && scope_glass_forward_layer_allowed() && prepare_scope_physical_glass()) {
        u_setrt(rt_Generic_0, nullptr, rt_Position, baseZB);
        RCache.set_Stencil(FALSE);
        RCache.set_ColorWriteEnable();
        svp_stats::section_begin(svp_stats::SEC_D_PHYSGLASS);
        RImplementation.GMBase.r_dsgraph_render_physical_glass(ScopeGlassPass::forward);
        svp_stats::section_end(svp_stats::SEC_D_PHYSGLASS);
    }

	// Compute blur textures for the SVP post effects
	// Off keeps the stock IsSVPFrame skip
	if ((Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp) || !Device.m_SecondViewport.IsSVPFrame())
	{
		PIX_EVENT(phase_blur);
		timers.begin(svp_stats::SEC_C_BLUR);
		phase_blur();
		timers.end(svp_stats::SEC_C_BLUR);
	}

	//Compute bloom (new)
	if (RImplementation.o.ssfx_bloom)
	{
		// pip run bloom on the SVP pass too so magnified bright sources flare (per-target buffers)
		if ((Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp && ps_r__svp_bloom)
			|| !Device.m_SecondViewport.IsSVPFrame())
		{
			timers.begin(svp_stats::SEC_C_BLOOM);
			phase_ssfx_bloom();
			timers.end(svp_stats::SEC_C_BLOOM);
		}
		else
			HW.pContext->ClearRenderTargetView(rt_ssfx_bloom1->pRT, ColorRGBA);
	}
	else
	{
		PIX_EVENT(phase_pp_bloom);
		phase_pp_bloom();
	}
	
	// pip dof/lut run in the SVP combine AND again over the composited lens in the main pass
	const bool svp_pass_now = Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp;
	if (ps_r2_ls_flags.test(R2FLAG_DOF))
	{
		PIX_EVENT(phase_dof);
		timers.begin(svp_stats::SEC_C_DOF);
		phase_dof();
		timers.end(svp_stats::SEC_C_DOF);
	}

	// lean drops the lut grade and its copy back, only once the resolved shader verifies as a passthrough
	const bool lean_lut = (ps_r__pp_lean != 0) && lean_lut_identity();
	if (lean_lut)
		svp_counters.lean_flags |= svp_stats::LEAN_LUT;
	else
	{
		PIX_EVENT(phase_lut);
		timers.begin(svp_stats::SEC_C_LUT);
		phase_lut();
		timers.end(svp_stats::SEC_C_LUT);
	}

	timers.begin(svp_stats::SEC_D_POST2);
	// pip the eye side overlays apply once on the main pass
	if(ps_r2_mask_control.x > 0 && !svp_pass_now)
	{
		{
			PIX_EVENT(phase_gasmask_dudv);
			phase_gasmask_dudv();
		}
		if (ps_r2_drops_control.x > 0)
		{
			PIX_EVENT(phase_gasmask_drops);
			phase_gasmask_drops();
		}
	}

	if (ps_r2_nightvision > 0 && !svp_pass_now)
	{
		PIX_EVENT(phase_nightvision);
		reticle_glow_compose_before_nightvision(); // 3DSS reticle light through the night vision tube
		if (!svp_nvg_pass())
			phase_nightvision();
	}

	//--DSR-- HeatVision_start
	if (ps_r2_heatvision > 0 && !svp_pass_now)
	{
		PIX_EVENT(phase_heatvision);
		phase_heatvision();
	}
	//--DSR-- HeatVision_end

	// pip the physical scope renders the sight when the true-PiP SVP is live, the 2D shader-scope
	// overlay (crookr fakescope) would paint its own floating reticle over the rigid image
	if (scope_fake_enabled && !(Device.true_pip_on && Device.m_SecondViewport.IsSVPActive()))
	{
		PIX_EVENT(phase_fakescope);
		phase_fakescope(); //crookr
	}
    //SMAA
	if (ps_smaa_quality)
	{
        PIX_EVENT(SMAA);
        phase_smaa();
        RCache.set_Stencil(FALSE);
    }
	
	timers.end(svp_stats::SEC_D_POST2);
	// main + off path TAA at the stock position (the true-PiP SVP ran its TAA early, above)
	if (RImplementation.o.ssfx_taa && ps_ssfx_taa.x > 0 &&
		!(Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp))
	{
		PIX_EVENT(phase_ssfx_taa);
		timers.begin(svp_stats::SEC_C_TAA);
		phase_ssfx_taa();
		timers.end(svp_stats::SEC_C_TAA);
	}

	timers.begin(svp_stats::SEC_D_CLEARS);
	// pip clear the scope capture maps at the main-pass tail after every consumer (lens composite,
	// nvg split, taa mask stamp), unconditional of the taa path, frame-start clear covers staleness
	if (this == RImplementation.TargetMain)
	{
		RImplementation.GMBase.RGraph.mapScopeHUDSorted.clear();
		RImplementation.GMBase.RGraph.mapScopeHUDObjective.clear();
		RImplementation.GMBase.RGraph.mapPhysicalScopeGlass.clear();
		RImplementation.GMBase.RGraph.mapReflexHUDSorted.clear();
		RImplementation.GMBase.RGraph.mapScopeHUDOverlay.clear();
	}

	if (ssfx_PrevPos_Requiered)
	{
		PIX_EVENT(copy_prev_pos);
		svp_copy_begin(SVP_CP_HIST, rt_copy_bytes(rt_ssfx_prevPos));
		HW.pContext->CopyResource(rt_ssfx_prevPos->pSurface, rt_Position->pSurface);
		svp_copy_end(SVP_CP_HIST);
	}
    }
    else // SSS Path -------------------------------------------
    {
        const bool svp_pass_now = Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp;
        // Reset to Target Resolution
        Device.dwWidth = Device.Target_Width;
        Device.dwHeight = Device.Target_Height;
        set_viewport_size(HW.pContext, Device.dwWidth, Device.dwHeight);

        timers.begin(svp_stats::SEC_C_TAA);
        // the scope view upscales only through its own DLSS instance, sized for its image (EnsureTargetSVP)
        const bool upscale = this == RImplementation.TargetMain
            ? ps_ssfx_upscaler > Device.Upscalers::NONE && !RImplementation.o.dx10_msaa
            : g_svp_scope_upscaled;
        if (!upscale)
        {
            if (RImplementation.o.ssfx_taa && ps_ssfx_taa.x > 0)
            {
                PIX_EVENT(phase_ssfx_taa);
                phase_ssfx_taa();
            }
            else
            {
                HW.pContext->CopyResource(rt_sceneAA->pSurface, rt_Generic_0->pSurface);
            }
        }
        else
        {
            // Update rt_tempzb
            if (this == RImplementation.TargetMain)
            {
                ID3D11Resource *zbuffer_res;
                HW.pBaseZB->GetResource(&zbuffer_res);
                HW.pContext->CopyResource(rt_tempzb->pSurface, zbuffer_res);
                _RELEASE(zbuffer_res);
            }

            switch (this == RImplementation.TargetMain ? ps_ssfx_upscaler : int(Device.Upscalers::DLSS))
            {
            case Device.Upscalers::FSR:
                phase_ssfx_fsr();
                phase_ssfx_dlss_sharp();
                break;
            case Device.Upscalers::DLSS:
                phase_ssfx_dlss();
                phase_ssfx_dlss_sharp();
                break;
            }
        }
        timers.end(svp_stats::SEC_C_TAA);

        // :: SceneAA is the output --->

        {
            // Full res HUD stencil & Depth without jitter ( Useful for multiple effects )
            PIX_EVENT(SSFX_FULLRES_STENCIL);
            FLOAT ColorRGBA[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            HW.pContext->ClearRenderTargetView(rt_ssfx_taa_data->pRT, ColorRGBA); // Repurpose the 16b TAA data buffer

            // The stencil too: without an upscaler nothing else resets it, and the 3DSS late meshes skip the lens stamps in it
            HW.pContext->ClearDepthStencilView(rt_tempzb->pZRT, D3D_CLEAR_DEPTH | D3D_CLEAR_STENCIL, 1.0f, 0);
            u_setrt(rt_ssfx_taa_data, NULL, NULL, NULL, rt_tempzb->pZRT);
            if (this == RImplementation.TargetMain) // the HUD lists are the main view's
            {
                RImplementation.GMBase.r_dsgraph_render_hudfull();

                if (scope_3D_fake_enabled)
                    RImplementation.GMBase.r_dsgraph_render_ScopeSorted_fix(0); // 3DSS Scope
            }
        }

        // Upscale position buffer & heat buffer ( Compatibility for 3DSS, NV and HV )
        {
            PIX_EVENT(SSFX_POS_UPSCALE);
            phase_ssfx_upscale_pos();
        }

        if (this == RImplementation.TargetMain && scope_3D_fake_enabled && !RImplementation.GMBase.RGraph.mapScopeHUDFix.empty())
        {
            // Fix gap
            PIX_EVENT(SCOPE_RENDERING_3DSS);
            // Scope mask
            FLOAT ColorRGBA[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            HW.pContext->ClearRenderTargetView(rt_ssfx_3dssmask->pRT, ColorRGBA);

            u_setrt(rt_ssfx_3dssmask, 0, 0, rt_tempzb->pZRT);
            RImplementation.GMBase.r_dsgraph_render_ScopeSorted_fix(0); // Mask

            // Dilated mask
            u_setrt(rt_sceneAA, 0, 0, 0);
            RImplementation.GMBase.r_dsgraph_render_ScopeSorted_fix(1); // Border fix
        }

        // pip composite the lens once on the MAIN view only, whenever a 3DSS scope is aimed under true_pip
        // (magnified or a 1x reflex/eyepiece was captured), true_pip off keeps the stock 3DSS gate
        if (this == RImplementation.TargetMain
            && ((scope_3D_fake_enabled && !RImplementation.GMBase.RGraph.mapScopeHUDFix.empty())
                || (Device.true_pip_on
                    && (Device.m_SecondViewport.IsSVPActive()
                        || !RImplementation.GMBase.RGraph.mapReflexHUDSorted.empty()
                        || !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty()
                        || !RImplementation.GMBase.RGraph.mapScopeHUDOverlay.empty()))))
        {
            PIX_EVENT(phase_3DSSReticle);
            svp_stats::cpu_begin(svp_stats::CPU_LENS);
            svp_stats::section_begin(svp_stats::SEC_D_RETICLE);
            phase_3DSSReticle(); // PiP reticle/depth overlays and Redotix99's 3D Shader Based Scopes
            svp_stats::section_end(svp_stats::SEC_D_RETICLE);
            svp_stats::cpu_end(svp_stats::CPU_LENS);
        }

        // Real HUD glass follows opaque optical composition, before bloom/NVG/scene effects
        // (only without deferred glass, scope_glass_forward_layer_allowed).
        if (this == RImplementation.TargetMain && scope_glass_forward_layer_allowed() && prepare_scope_physical_glass()) {
            u_setrt(late_image(), nullptr, late_position(), late_depth());
            RCache.set_Stencil(FALSE);
            RCache.set_ColorWriteEnable();
            svp_stats::section_begin(svp_stats::SEC_D_PHYSGLASS);
            RImplementation.GMBase.r_dsgraph_render_physical_glass(ScopeGlassPass::forward);
            svp_stats::section_end(svp_stats::SEC_D_PHYSGLASS);
        }

        // Always clear, after the main view drew them
        if (this == RImplementation.TargetMain)
        {
            RImplementation.GMBase.RGraph.HUDMask.clear();        // r_dsgraph_render_hudfull()
            RImplementation.GMBase.RGraph.mapScopeHUDFix.clear(); // r_dsgraph_render_ScopeSorted_fix()
        }

        ///////////////////////////////////////////////////////////////////
        if (ssfx_PrevPos_Requiered)
        {
            PIX_EVENT(copy_prev_pos);
            svp_copy_begin(SVP_CP_HIST, rt_copy_bytes(rt_ssfx_prevPos));
            HW.pContext->CopyResource(rt_ssfx_prevPos->pSurface, rt_Position->pSurface);
            svp_copy_end(SVP_CP_HIST);
        }

        // Render stuff after upscaling
        if (this == RImplementation.TargetMain && !RImplementation.GMBase.RGraph.afterUpscaling.empty())
        {
            u_setrt(rt_sceneAA, 0, 0, rt_tempzb->pZRT);
            RImplementation.GMBase.r_dsgraph_render_afterupscaling();
        }

        // Off keeps the stock IsSVPFrame skip; the true-PiP SVP pass blurs and blooms its own buffers
        if (svp_pass_now || !Device.m_SecondViewport.IsSVPFrame())
        {
            Device.dwWidth = Device.Real_Width;
            Device.dwHeight = Device.Real_Height;
            set_viewport_size(HW.pContext, Device.Real_Width, Device.Real_Height);

            timers.begin(svp_stats::SEC_C_BLUR);
            phase_blur();
            timers.end(svp_stats::SEC_C_BLUR);

            if (RImplementation.o.ssfx_bloom)
            {
                if (!svp_pass_now || ps_r__svp_bloom)
                {
                    PIX_EVENT(SSFX_BLOOM);
                    timers.begin(svp_stats::SEC_C_BLOOM);
                    phase_ssfx_bloom();
                    timers.end(svp_stats::SEC_C_BLOOM);
                }
                else
                    HW.pContext->ClearRenderTargetView(rt_ssfx_bloom1->pRT, ColorRGBA);
            }

            Device.dwWidth = Device.Target_Width;
            Device.dwHeight = Device.Target_Height;
            set_viewport_size(HW.pContext, Device.dwWidth, Device.dwHeight);

            if (!RImplementation.o.ssfx_bloom) // Vanilla Bloom after resolution restore
                phase_pp_bloom();
        }

        // pip dof/lut run in the SVP combine AND again over the composited lens in the main pass
        if (ps_r2_ls_flags.test(R2FLAG_DOF))
        {
            timers.begin(svp_stats::SEC_C_DOF);
            phase_dof();
            timers.end(svp_stats::SEC_C_DOF);
        }

        // lean drops the lut grade and its copy back, only once the resolved shader verifies as a passthrough
        const bool lean_lut = (ps_r__pp_lean != 0) && lean_lut_identity();
        if (lean_lut)
            svp_counters.lean_flags |= svp_stats::LEAN_LUT;
        else
        {
            timers.begin(svp_stats::SEC_C_LUT);
            phase_lut();
            timers.end(svp_stats::SEC_C_LUT);
        }

        timers.begin(svp_stats::SEC_D_POST2);
        // pip the eye side overlays apply once on the main pass
        if (ps_r2_mask_control.x > 0 && !svp_pass_now)
        {
            phase_gasmask_dudv();

            if (ps_r2_drops_control.x > 0)
                phase_gasmask_drops();
        }

        if (ps_r2_nightvision > 0 && !svp_pass_now)
        {
            reticle_glow_compose_before_nightvision(); // 3DSS reticle light through the night vision tube
            if (!svp_nvg_pass())
                phase_nightvision();
        }

        if (ps_r2_heatvision > 0 && !svp_pass_now)
            phase_heatvision();

        // pip the physical scope renders the sight when the true-PiP SVP is live, the 2D shader-scope
        // overlay (crookr fakescope) would paint its own floating reticle over the rigid image
        if (scope_fake_enabled && !(Device.true_pip_on && Device.m_SecondViewport.IsSVPActive()))
            phase_fakescope(); //crookr
        timers.end(svp_stats::SEC_D_POST2);

        timers.begin(svp_stats::SEC_D_CLEARS);
        // pip clear the scope capture maps at the main-pass tail after every consumer
        if (this == RImplementation.TargetMain)
        {
            RImplementation.GMBase.RGraph.mapScopeHUDSorted.clear();
            RImplementation.GMBase.RGraph.mapScopeHUDObjective.clear();
            RImplementation.GMBase.RGraph.mapPhysicalScopeGlass.clear();
            RImplementation.GMBase.RGraph.mapReflexHUDSorted.clear();
            RImplementation.GMBase.RGraph.mapScopeHUDOverlay.clear();
        }
    }

	// PP enabled ?
	//	Render to RT texture to be able to copy RT even in windowed mode.
	BOOL PP_Complex = u_need_PP() | (BOOL)RImplementation.m_bMakeAsyncSS;
	if (_menu_pp) PP_Complex = FALSE;

	// HOLGER - HACK
	PP_Complex = TRUE;

	// Combine everything + perform AA
	if (RImplementation.o.dx10_msaa)
	{
        if (PP_Complex) u_setrt(RImplementation.o.ssfx_core ? rt_sceneFinal : rt_Generic, 0, 0, HW.pBaseZB); // LDR RT
		else u_setrt(Device.dwWidth, Device.dwHeight, HW.pBaseRT,NULL,NULL, HW.pBaseZB);
	}
	else
	{
        if (PP_Complex) u_setrt(RImplementation.o.ssfx_core ? rt_sceneFinal : rt_Color, 0, 0, HW.pBaseZB); // LDR RT
		else u_setrt(Device.dwWidth, Device.dwHeight, HW.pBaseRT,NULL,NULL, HW.pBaseZB);
	}
	//. u_setrt				( Device.dwWidth,Device.dwHeight,HW.pBaseRT,NULL,NULL,HW.pBaseZB);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);


	timers.end(svp_stats::SEC_D_CLEARS);
	timers.begin(svp_stats::SEC_C_COMBINE2);
	if (1)
	{
		PIX_EVENT_C(combine_2, dx10_marker_combine);
		//
		struct v_aa
		{
			Fvector4 p;
			Fvector2 uv0;
			Fvector2 uv1;
			Fvector2 uv2;
			Fvector2 uv3;
			Fvector2 uv4;
			Fvector4 uv5;
			Fvector4 uv6;
		};

		float _w = float(Device.dwWidth);
		float _h = float(Device.dwHeight);
		float ddw = 1.f / _w;
		float ddh = 1.f / _h;
		p0.set(.5f / _w, .5f / _h);
		p1.set((_w + .5f) / _w, (_h + .5f) / _h);

		// Fill vertex buffer
		v_aa* pv = (v_aa*)RCache.Vertex.Lock(4, g_aa_AA->vb_stride, Offset);
		pv->p.set(EPS, float(_h + EPS), EPS, 1.f);
		pv->uv0.set(p0.x, p1.y);
		pv->uv1.set(p0.x - ddw, p1.y - ddh);
		pv->uv2.set(p0.x + ddw, p1.y + ddh);
		pv->uv3.set(p0.x + ddw, p1.y - ddh);
		pv->uv4.set(p0.x - ddw, p1.y + ddh);
		pv->uv5.set(p0.x - ddw, p1.y, p1.y, p0.x + ddw);
		pv->uv6.set(p0.x, p1.y - ddh, p1.y + ddh, p0.x);
		pv++;
		pv->p.set(EPS, EPS, EPS, 1.f);
		pv->uv0.set(p0.x, p0.y);
		pv->uv1.set(p0.x - ddw, p0.y - ddh);
		pv->uv2.set(p0.x + ddw, p0.y + ddh);
		pv->uv3.set(p0.x + ddw, p0.y - ddh);
		pv->uv4.set(p0.x - ddw, p0.y + ddh);
		pv->uv5.set(p0.x - ddw, p0.y, p0.y, p0.x + ddw);
		pv->uv6.set(p0.x, p0.y - ddh, p0.y + ddh, p0.x);
		pv++;
		pv->p.set(float(_w + EPS), float(_h + EPS), EPS, 1.f);
		pv->uv0.set(p1.x, p1.y);
		pv->uv1.set(p1.x - ddw, p1.y - ddh);
		pv->uv2.set(p1.x + ddw, p1.y + ddh);
		pv->uv3.set(p1.x + ddw, p1.y - ddh);
		pv->uv4.set(p1.x - ddw, p1.y + ddh);
		pv->uv5.set(p1.x - ddw, p1.y, p1.y, p1.x + ddw);
		pv->uv6.set(p1.x, p1.y - ddh, p1.y + ddh, p1.x);
		pv++;
		pv->p.set(float(_w + EPS), EPS, EPS, 1.f);
		pv->uv0.set(p1.x, p0.y);
		pv->uv1.set(p1.x - ddw, p0.y - ddh);
		pv->uv2.set(p1.x + ddw, p0.y + ddh);
		pv->uv3.set(p1.x + ddw, p0.y - ddh);
		pv->uv4.set(p1.x - ddw, p0.y + ddh);
		pv->uv5.set(p1.x - ddw, p0.y, p0.y, p1.x + ddw);
		pv->uv6.set(p1.x, p0.y - ddh, p0.y + ddh, p1.x);
		pv++;
		RCache.Vertex.Unlock(4, g_aa_AA->vb_stride);

		//	Set up variable


		// Draw COLOR
		if (!RImplementation.o.dx10_msaa)
		{
			if (ps_r2_ls_flags.test(R2FLAG_AA)) RCache.set_Element(s_combine->E[bDistort ? 3 : 1]);
				// look at blender_combine.cpp
			else RCache.set_Element(s_combine->E[bDistort ? 4 : 2]); // look at blender_combine.cpp
		}
		else
		{
			if (ps_r2_ls_flags.test(R2FLAG_AA)) RCache.set_Element(s_combine_msaa[0]->E[bDistort ? 3 : 1]);
				// look at blender_combine.cpp
			else RCache.set_Element(s_combine_msaa[0]->E[bDistort ? 4 : 2]); // look at blender_combine.cpp
		}
		RCache.set_c("e_barrier", ps_r2_aa_barier.x, ps_r2_aa_barier.y, ps_r2_aa_barier.z, 0);
		RCache.set_c("e_weights", ps_r2_aa_weight.x, ps_r2_aa_weight.y, ps_r2_aa_weight.z, 0);
		RCache.set_c("e_kernel", ps_r2_aa_kernel, ps_r2_aa_kernel, ps_r2_aa_kernel, 0);
		RCache.set_c("m_current", Matrix_current);
		RCache.set_c("m_previous", Matrix_previous);
		RCache.set_c("m_blur", m_blur_scale.x, m_blur_scale.y, 0, 0);
		/////lvutner		
		RCache.set_c("mask_control", ps_r2_mask_control.x, ps_r2_mask_control.y, ps_r2_mask_control.z, ps_r2_mask_control.w);

		RCache.set_c("tnmp_a", ps_r2_tnmp_a);
		RCache.set_c("tnmp_b", ps_r2_tnmp_b);
		RCache.set_c("tnmp_c", ps_r2_tnmp_c);
		RCache.set_c("tnmp_d", ps_r2_tnmp_d);
		RCache.set_c("tnmp_e", ps_r2_tnmp_e);
		RCache.set_c("tnmp_f", ps_r2_tnmp_f);
		RCache.set_c("tnmp_w", ps_r2_tnmp_w);

		RCache.set_c("tnmp_exposure", ps_r2_tnmp_exposure);
		RCache.set_c("tnmp_gamma", ps_r2_tnmp_gamma);
		RCache.set_c("tnmp_onoff", ps_r2_tnmp_onoff);

		//////////

		RCache.set_Geometry(g_aa_AA);
		RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
	}
	timers.end(svp_stats::SEC_C_COMBINE2);
	RCache.set_Stencil(FALSE);

	if (RImplementation.o.dx11_hdr10) {
		// TODO: we should be able to avoid a copy if both are enabled
		if (ps_r4_hdr10_bloom_on) {
			PIX_EVENT(phase_hdr10_bloom);
			HW.pContext->CopyResource(rt_Generic_0->pSurface, rt_Color->pSurface);
			phase_hdr10_bloom(); // samples from rt_Generic_0, writes to rt_Color
		}
		if (ps_r4_hdr10_flare_on) {
			PIX_EVENT(phase_hdr10_lens_flare);
			HW.pContext->CopyResource(rt_Generic_0->pSurface, rt_Color->pSurface);
			phase_hdr10_lens_flare(); // samples from rt_Generic_0, writes to rt_Color
		}
	}
	timers.begin(svp_stats::SEC_D_VSLR);
	scope_vslr_render(*this);
	timers.end(svp_stats::SEC_D_VSLR);
	timers.begin(svp_stats::SEC_D_GLOW);
	reticle_glow_compose(); // 3DSS reticle glow, after bloom, the tone curve and the HDR10 bloom
	timers.end(svp_stats::SEC_D_GLOW);

	//	if FP16-BLEND !not! supported - draw flares here, overwise they are already in the bloom target
	/* if (!RImplementation.o.fp16_blend)*/
	if (ps_r2_anomaly_flags.test(R2_AN_FLAG_FLARES) && ps_r2_heatvision == 0) //--DSR-- HeatVision
	{
		PIX_EVENT(render_flares);
		g_pGamePersistent->Environment().RenderFlares(); // lens-flares
	}

	phase_bus(ShaderBus::stage_post);

	//	PP-if required
	// pip the svp pass skips phase_pp, it writes the real backbuffer
	if (PP_Complex && !(Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp))
	{
		PIX_EVENT_C(phase_pp, dx10_marker_post);
		timers.begin(svp_stats::SEC_C_COMBINE2);
		phase_pp();
		timers.end(svp_stats::SEC_C_COMBINE2);
	}

	//	Re-adapt luminance
	RCache.set_Stencil(FALSE);

	rotate_luminance();

#ifdef DEBUG
	RCache.set_CullMode	( CULL_CCW );
	static	xr_vector<Fplane>		saved_dbg_planes;
	if (bDebug)		saved_dbg_planes= dbg_planes;
	else			dbg_planes		= saved_dbg_planes;
	if (1) for (u32 it=0; it<dbg_planes.size(); it++)
	{
		Fplane&		P	=	dbg_planes[it];
		Fvector		zero	;
		zero.mul	(P.n,P.d);
		
		Fvector             L_dir,L_up=P.n,L_right;
		L_dir.set           (0,0,1);                if (_abs(L_up.dotproduct(L_dir))>.99f)  L_dir.set(1,0,0);
		L_right.crossproduct(L_up,L_dir);           L_right.normalize       ();
		L_dir.crossproduct  (L_right,L_up);         L_dir.normalize         ();

		Fvector				p0,p1,p2,p3;
		float				sz	= 100.f;
		p0.mad				(zero,L_right,sz).mad	(L_dir,sz);
		p1.mad				(zero,L_right,sz).mad	(L_dir,-sz);
		p2.mad				(zero,L_right,-sz).mad	(L_dir,-sz);
		p3.mad				(zero,L_right,-sz).mad	(L_dir,+sz);
		RCache.dbg_DrawTRI	(Fidentity,p0,p1,p2,0xffffffff);
		RCache.dbg_DrawTRI	(Fidentity,p2,p3,p0,0xffffffff);
	}

	static	xr_vector<dbg_line_t>	saved_dbg_lines;
	if (bDebug)		saved_dbg_lines	= dbg_lines;
	else			dbg_lines		= saved_dbg_lines;
	if (1) for (u32 it=0; it<dbg_lines.size(); it++)
	{
		RCache.dbg_DrawLINE		(Fidentity,dbg_lines[it].P0,dbg_lines[it].P1,dbg_lines[it].color);
	}
#endif

	// ********************* Debug
	/*
	if (0)		{
		u32		C					= color_rgba	(255,255,255,255);
		float	_w					= float(Device.dwWidth)/3;
		float	_h					= float(Device.dwHeight)/3;

		// draw light-spheres
#ifdef DEBUG
		if (0) for (u32 it=0; it<dbg_spheres.size(); it++)
		{
			Fsphere				S	= dbg_spheres[it].first;
			Fmatrix				M;	
			u32				ccc		= dbg_spheres[it].second.get();
			M.scale					(S.R,S.R,S.R);
			M.translate_over		(S.P);
			RCache.dbg_DrawEllipse	(M,ccc);
			RCache.dbg_DrawAABB		(S.P,.05f,.05f,.05f,ccc);
		}
#endif
		// Draw quater-screen quad textured with our direct-shadow-map-image
		if (1) 
		{
			u32							IX=0,IY=1;
			p0.set						(.5f/_w, .5f/_h);
			p1.set						((_w+.5f)/_w, (_h+.5f)/_h );

			// Fill vertex buffer
			FVF::TL* pv					= (FVF::TL*) RCache.Vertex.Lock	(4,g_combine->vb_stride,Offset);
			pv->set						((IX+0)*_w+EPS,	(IY+1)*_h+EPS,	EPS,	1.f, C, p0.x, p1.y);	pv++;
			pv->set						((IX+0)*_w+EPS,	(IY+0)*_h+EPS,	EPS,	1.f, C, p0.x, p0.y);	pv++;
			pv->set						((IX+1)*_w+EPS,	(IY+1)*_h+EPS,	EPS,	1.f, C, p1.x, p1.y);	pv++;
			pv->set						((IX+1)*_w+EPS,	(IY+0)*_h+EPS,	EPS,	1.f, C, p1.x, p0.y);	pv++;
			RCache.Vertex.Unlock		(4,g_combine->vb_stride);

			// Draw COLOR
			RCache.set_Shader			(s_combine_dbg_0);
			RCache.set_Geometry			(g_combine);
			RCache.Render				(D3DPT_TRIANGLELIST,Offset,0,4,0,2);
		}

		// Draw quater-screen quad textured with our accumulator
		if (0)
		{
			u32							IX=1,IY=1;
			p0.set						(.5f/_w, .5f/_h);
			p1.set						((_w+.5f)/_w, (_h+.5f)/_h );

			// Fill vertex buffer
			FVF::TL* pv					= (FVF::TL*) RCache.Vertex.Lock	(4,g_combine->vb_stride,Offset);
			pv->set						((IX+0)*_w+EPS,	(IY+1)*_h+EPS,	EPS,	1.f, C, p0.x, p1.y);	pv++;
			pv->set						((IX+0)*_w+EPS,	(IY+0)*_h+EPS,	EPS,	1.f, C, p0.x, p0.y);	pv++;
			pv->set						((IX+1)*_w+EPS,	(IY+1)*_h+EPS,	EPS,	1.f, C, p1.x, p1.y);	pv++;
			pv->set						((IX+1)*_w+EPS,	(IY+0)*_h+EPS,	EPS,	1.f, C, p1.x, p0.y);	pv++;
			RCache.Vertex.Unlock		(4,g_combine->vb_stride);

			// Draw COLOR
			RCache.set_Shader			(s_combine_dbg_1);
			RCache.set_Geometry			(g_combine);
			RCache.Render				(D3DPT_TRIANGLELIST,Offset,0,4,0,2);
		}
	}
	*/
#ifdef DEBUG
	dbg_spheres.clear	();
	dbg_lines.clear		();
	dbg_planes.clear	();
#endif
	bus_readback_capture(ShaderBus::readback_backbuffer, nullptr);
}

// The combine's fullscreen quad, its texture coordinates tiling the jitter texture, and its constants.
u32 CRenderTarget::combine_quad()
{
	u32 offset = 0;
	// Fill VB
	float scale_X = float(Device.dwWidth) / float(TEX_jitter);
	float scale_Y = float(Device.dwHeight) / float(TEX_jitter);

	// Fill vertex buffer
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	pv->set(-1, 1, 0, 1, 0, 0, scale_Y);
	pv++;
	pv->set(-1, -1, 0, 0, 0, 0, 0);
	pv++;
	pv->set(1, 1, 1, 1, 0, scale_X, scale_Y);
	pv++;
	pv->set(1, -1, 1, 0, 0, scale_X, 0);
	pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	return offset;
}

void CRenderTarget::combine_bind(const ref_shader& shader)
{
	RCache.set_Element(shader->E[0]);
	RCache.set_Geometry(g_combine);
	combine_constants();
}

// The combine's ambient, sky, sun and fog constants, for the current element.
void CRenderTarget::combine_constants()
{
	const CEnvDescriptorMixer& envdesc = *g_pGamePersistent->Environment().CurrentEnv;
	const float minamb = 0.001f;
	Fvector4 ambclr = {
		_max(envdesc.ambient.x * 2, minamb), _max(envdesc.ambient.y * 2, minamb),
		_max(envdesc.ambient.z * 2, minamb), 0
	};
	ambclr.mul(ps_r2_sun_lumscale_amb + g_pGamePersistent->nv_shader_data.lum_factor);

	Fvector4 envclr = {
		envdesc.hemi_color.x * 2 + EPS, envdesc.hemi_color.y * 2 + EPS, envdesc.hemi_color.z * 2 + EPS,
		envdesc.weight
	};

	Fvector4 fogclr = { envdesc.fog_color.x, envdesc.fog_color.y, envdesc.fog_color.z, 0 };
	envclr.x *= 2 * ps_r2_sun_lumscale_hemi;
	envclr.y *= 2 * ps_r2_sun_lumscale_hemi;
	envclr.z *= 2 * ps_r2_sun_lumscale_hemi;
	Fvector4 sunclr, sundir;

	float fSSAONoise = 2.0f;
	fSSAONoise *= tan(deg2rad(67.5f / 2.0f));
	fSSAONoise /= tan(deg2rad(Device.fFOV / 2.0f));

	float fSSAOKernelSize = 150.0f;
	fSSAOKernelSize *= tan(deg2rad(67.5f / 2.0f));
	fSSAOKernelSize /= tan(deg2rad(Device.fFOV / 2.0f));

	// sun-params
	{
		light* fuckingsun = (light*)RImplementation.Lights.sun_adapted._get();
		Fvector L_dir, L_clr;
		float L_spec;
		L_clr.set(fuckingsun->color.r, fuckingsun->color.g, fuckingsun->color.b);
		L_spec = u_diffuse2s(L_clr);
		Device.mView.transform_dir(L_dir, fuckingsun->direction);
		L_dir.normalize();

		sunclr.set(L_clr.x, L_clr.y, L_clr.z, L_spec);
		sundir.set(L_dir.x, L_dir.y, L_dir.z, 0);
	}

	RCache.set_c("m_v2w", Device.mInvView);
	RCache.set_c("L_ambient", ambclr);

	RCache.set_c("Ldynamic_color", sunclr);
	RCache.set_c("Ldynamic_dir", sundir);

	RCache.set_c("env_color", envclr);
	RCache.set_c("fog_color", fogclr);

	RCache.set_c("ssao_noise_tile_factor", fSSAONoise);
	RCache.set_c("ssao_kernel_size", fSSAOKernelSize);
}

void CRenderTarget::phase_wallmarks()
{
	// Targets
	RCache.set_RT(NULL, 2);
	RCache.set_RT(NULL, 1);
	if (!RImplementation.o.dx10_msaa)
		u_setrt(rt_Color,NULL,NULL, HW.pBaseZB);
	else
		u_setrt(rt_Color,NULL,NULL, rt_MSAADepth->pZRT);
	// Stencil	- draw only where stencil >= 0x1
	RCache.set_Stencil(TRUE, D3DCMP_LESSEQUAL, 0x01, 0xff, 0x00);
	RCache.set_CullMode(CULL_CCW);
	RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
}

void CRenderTarget::phase_combine_volumetric()
{
	PIX_EVENT(phase_combine_volumetric);
	u32 Offset = 0;
	//Fvector2	p0,p1;

	//	TODO: DX10: Remove half pixel offset here

	//u_setrt(rt_Generic_0,0,0,HW.pBaseZB );			// LDR RT
	if (!RImplementation.o.dx10_msaa)
		u_setrt(rt_Generic_0, rt_Generic_1, 0, HW.pBaseZB);
	else
		u_setrt(rt_Generic_0_r, rt_Generic_1_r, 0, RImplementation.Target->rt_MSAADepth->pZRT);
	//	Sets limits to both render targets
	RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
	{
		// Fill VB
		//float scale_X = float(Device.dwWidth) / float(TEX_jitter);
		//float scale_Y = float(Device.dwHeight) / float(TEX_jitter);

		// Fill vertex buffer
		FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
		pv->set(-1, 1, 0, 1, 0, 0, 1); pv++;
		pv->set(-1, -1, 0, 0, 0, 0, 0); pv++;
		pv->set(1, 1, 1, 1, 0, 1, 1); pv++;
		pv->set(1, -1, 1, 0, 0, 1, 0); pv++;
		RCache.Vertex.Unlock(4, g_combine->vb_stride);

		// Draw
		RCache.set_Element(s_combine_volumetric->E[0]);
		//RCache.set_Geometry			(g_combine_VP		);
		RCache.set_Geometry(g_combine);
		RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
	}
	RCache.set_ColorWriteEnable();
}
