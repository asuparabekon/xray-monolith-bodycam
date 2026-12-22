#include "stdafx.h"


void CRenderTarget::phase_smaa()
{
	//Constants
	u32 Offset = 0;
	u32 C = color_rgba(0, 0, 0, 255);
	FLOAT ColorRGBA[4] = {0.0f, 0.0f, 0.0f, 0.0f};

	float d_Z = EPS_S;
	float d_W = 1.0f;
	float w = float(Device.dwWidth);
	float h = float(Device.dwHeight);

	Fvector2 p0, p1;
#if defined(USE_DX10) || defined(USE_DX11)	
	p0.set(0.0f, 0.0f);
	p1.set(1.0f, 1.0f);
#else
	p0.set(0.5f / w, 0.5f / h);
	p1.set((w + 0.5f) / w, (h + 0.5f) / h);
#endif

	//////////////////////////////////////////////////////////////////////////
	//Edge detection
	u_setrt(rt_smaa_edgetex, nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, 0x1, 0, 0, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP);
#if defined(USE_DX10) || defined(USE_DX11)	
	HW.pContext->ClearRenderTargetView(rt_smaa_edgetex->pRT, ColorRGBA);
#else
	CHK_DX( HW.pDevice->Clear(0L, NULL, D3DCLEAR_TARGET, D3DCOLOR_ARGB(0, 0, 0, 0), 1.0f, 0L) );
#endif

	// Fill vertex buffer
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element(s_smaa->E[0]);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	//////////////////////////////////////////////////////////////////////////
	//Blending
	u_setrt(rt_smaa_blendtex, nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(TRUE, D3DCMP_EQUAL, 0x1, 0, 0, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP);
#if defined(USE_DX10) || defined(USE_DX11)	
	HW.pContext->ClearRenderTargetView(rt_smaa_blendtex->pRT, ColorRGBA);
#else
	CHK_DX( HW.pDevice->Clear(0L, NULL, D3DCLEAR_TARGET, D3DCOLOR_ARGB(0, 0, 0, 0), 1.0f, 0L) );	
#endif

	// Fill vertex buffer
	pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element(s_smaa->E[1]);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	//////////////////////////////////////////////////////////////////////////
	//Set MSAA/NonMSAA rendertarget
#if defined(USE_DX10) || defined(USE_DX11)
	ref_rt& dest_rt = RImplementation.o.dx10_msaa ? rt_Generic : rt_Color;
	u_setrt(dest_rt, nullptr, nullptr, nullptr);
#else
	u_setrt(rt_Generic_0, nullptr, nullptr, nullptr);
#endif	

	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	// Fill vertex buffer
	pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element(s_smaa->E[2]);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

#if defined(USE_DX10) || defined(USE_DX11)
	svp_copy_begin(SVP_CP_TAIL, rt_copy_bytes(rt_Generic_0));
	HW.pContext->CopyResource(rt_Generic_0->pSurface, dest_rt->pSurface);
	svp_copy_end(SVP_CP_TAIL);
#endif
}

#if defined(USE_DX11)

void CRenderTarget::phase_ssfx_taa()
{
	// a scope edge swaps the content source under the resolve, seed the history with the current
	// frame so a stale scene never ghosts through
	if (m_taa_seed_history)
	{
		m_taa_seed_history = false;
		svp_copy_begin(SVP_CP_HIST, rt_copy_bytes(rt_ssfx_taa_pv_frame));
		HW.pContext->CopyResource(rt_ssfx_taa_pv_frame->pSurface, rt_Generic_0->pSurface);
		svp_copy_end(SVP_CP_HIST);
	}

	u32 Offset = 0;
	Fvector2 p0, p1;

	u32 C = color_rgba(255, 255, 255, 255);
	float w = float(Device.dwWidth);
	float h = float(Device.dwHeight);
	float d_Z = EPS_S;
	float d_W = 1.f;

	p0.set(0.0f, 0.0f);
	p1.set(1.0f, 1.0f);

	// Temp motion vectors
	u_setrt(rt_ssfx_accum, nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element(s_ssfx_taa->E[0]);

	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
	
	// Update MV len history for next frame
	svp_copy_begin(SVP_CP_HIST, rt_copy_bytes(rt_ssfx_taa_data));
	HW.pContext->CopyResource(rt_ssfx_taa_data->pSurface, rt_ssfx_accum->pSurface);
	svp_copy_end(SVP_CP_HIST);

	// stamp the raw TAA skip mask over the lens after prepare
	// the main resolve then keeps the SVP resolved image
	bool restore_glass_tags = false;
	if (ps_r__svp_taa_mask && Device.true_pip_on && !Device.m_SecondViewport.m_render_pass_is_svp && this == RImplementation.TargetMain &&
		Device.m_SecondViewport.IsSVPActive() && !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty())
	{
		PIX_EVENT(SVP_TAA_HARD_MASK);
		EnsureScopeShaders();
		// The mask only serves the resolve below, the late passes still read the G-buffer glass tags in motion.w:
		// the prepared vectors are already copied, so the scratch target keeps them until the resolve is done.
		HW.pContext->CopyResource(rt_ssfx_accum->pSurface, rt_ssfx_motion_vectors->pSurface);
		u_setrt(rt_ssfx_motion_vectors, nullptr, nullptr, nullptr);
		const u32 calls_before = RCache.stat.calls;
		draw_scope(s_svp_taa_stamp,
			[]()
			{
				RCache.set_c("scope_phase", 0);
				RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_ALPHA);
			});
		RCache.set_ColorWriteEnable();
		const u32 draws = RCache.stat.calls - calls_before;
		restore_glass_tags = draws > 0;
		if (draws && ps_r__svp_stats)
			++svp_counters.taa_stamp;
		if (draws && ps_r__svp_diag)
		{
			static u32 s_taa_mask_ms = 0;
			if (Device.dwTimeGlobal - s_taa_mask_ms > 1000)
			{
				s_taa_mask_ms = Device.dwTimeGlobal;
				auto& vp = Device.m_SecondViewport;
				const bool hybrid = vp.svp_reflex_capture_ok && vp.svp_reflex_capture_session == vp.GetSVPSession();
				PipMsg("[SVP-TAA] hard-mask target=motion-vectors draws=%u hybrid=%d frame=%u session=%u", draws, hybrid ? 1 : 0,
					Device.dwFrame, vp.GetSVPSession());
			}
		}
	}

	// TAA
	ref_rt& dest_rt = RImplementation.o.dx10_msaa ? rt_Generic : rt_Color;

	u_setrt(dest_rt, nullptr, nullptr, nullptr); // rt_ssfx_taa
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element(s_ssfx_taa->E[1]);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	if (restore_glass_tags)
		HW.pContext->CopyResource(rt_ssfx_motion_vectors->pSurface, rt_ssfx_accum->pSurface);

	// Accumulate
	svp_copy_begin(SVP_CP_HIST, rt_copy_bytes(rt_ssfx_taa_pv_frame));
	HW.pContext->CopyResource(rt_ssfx_taa_pv_frame->pSurface, dest_rt->pSurface);
	svp_copy_end(SVP_CP_HIST);

	// Sharpening phase
	u_setrt(rt_sceneAA, nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element(s_ssfx_taa->E[2]);
	
	RCache.set_c("taa_setup", ps_ssfx_taa);

	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

static u32 HVFrameLimit;

void CRenderTarget::phase_ssfx_upscale_pos()
{
    extern int heat_vision_hertz;
    //if (Device.dwTimeGlobal > HVFrameLimit)
    {
        //Constants
        u32 Offset = 0;
        u32 C = color_rgba(0, 0, 0, 255);

        float w = float(Device.dwWidth);
        float h = float(Device.dwHeight);

      //  HVFrameLimit = Device.dwTimeGlobal + (heat_vision_hertz > 0 ? (1000 / heat_vision_hertz) : 0);

        // Build --
        u_setrt(rt_upscaled_pos, rt_upscaled_heat, nullptr, nullptr);

        RCache.set_CullMode(CULL_NONE);
        RCache.set_Stencil(FALSE);

        //Fill vertex buffer
        FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
        pv->set(0, h, EPS_S, 1.0f, C, 0.0f, 1.0f); pv++;
        pv->set(0, 0, EPS_S, 1.0f, C, 0.0f, 0.0f); pv++;
        pv->set(w, h, EPS_S, 1.0f, C, 1.0f, 1.0f); pv++;
        pv->set(w, 0, EPS_S, 1.0f, C, 1.0f, 0.0f); pv++;
        RCache.Vertex.Unlock(4, g_combine->vb_stride);

        //Set pass
        RCache.set_Element(s_ssfx_dlss->E[3]);

        //Set geometry
        RCache.set_Geometry(g_combine);
        RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);


        // Save and Pack temporal data --
        u_setrt(rt_upscaled_pos_pv, rt_upscaled_data_pv, nullptr, nullptr);

	    RCache.set_CullMode(CULL_NONE);
	    RCache.set_Stencil(FALSE);

        //Fill vertex buffer
        pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
        pv->set(0, h, EPS_S, 1.0f, C, 0.0f, 1.0f); pv++;
        pv->set(0, 0, EPS_S, 1.0f, C, 0.0f, 0.0f); pv++;
        pv->set(w, h, EPS_S, 1.0f, C, 1.0f, 1.0f); pv++;
        pv->set(w, 0, EPS_S, 1.0f, C, 1.0f, 0.0f); pv++;
        RCache.Vertex.Unlock(4, g_combine->vb_stride);

        //Set pass
        RCache.set_Element(s_ssfx_dlss->E[4]);

        //Set geometry
        RCache.set_Geometry(g_combine);
        RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

    }
}
#endif
