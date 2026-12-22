#include "stdafx.h"
#include "../../xrCore/perf_slow_event.h"
#include "r4.h"
#include "svp_target.h"
#include "svp_target_size.h"
#include "svp_stats.h"
#include "svp_optics.h"
#include "NGXWrapper.h"
#include "../../xrEngine/igame_persistent.h"

extern float ps_r__svp_adaptive_res;

namespace
{
svp::TargetSettings target_settings()
{
	return { svp_flat_window(), ps_r__svp_adaptive_res };
}

// half the main view's display height per side
svp::TargetFrame target_frame()
{
	const u32 display = RImplementation.TargetMain->PostHeight;
	return { display >> 1, display, Device.m_SecondViewport.svp_disc_applied, Device.m_SecondViewport.svp_panel_aspect };
}
}

// pip the scope target: created with the renderer while PiP is on (r4.cpp), or at the first scope frame after PiP is
// switched on; a new lens resizes it. With PiP off it is never created.
void CRender::EnsureTargetSVP()
{
	PERF_SCOPE("svp_target_prepare", "EnsureTargetSVP", Device.dwFrame);
	if (TargetMain)
		TargetMain->EnsureScopeShaders(); // pip load the lens glue shaders on first aim (idempotent)
	// the lens's image size
	const auto lens = svp::Size(target_settings(), target_frame());
	const u32 image_w = lens.width, image_h = lens.height;
	// with the main view on DLSS the scope view gets its own instance and renders at the same scale; when DLSS
	// cannot take this image size the scope view renders at it natively
	bool upscaled = o.ssfx_core && !o.dx10_msaa && ps_ssfx_upscaler == Device.Upscalers::DLSS &&
		g_SLWrapper.SL_DLSS_Available() && svp_lens_shaders_present();
	g_SLWrapper.SL_DLSS_ConfigureScope(upscaled ? image_w : 0, upscaled ? image_h : 0);
	upscaled = upscaled && g_SLWrapper.SL_DLSS_ScopeConfigured(image_w, image_h);
	const float scale = upscaled ? Device.Current_RenderScale : 1.f;
	const u32 svp_w = _max(1u, u32(image_w * scale)), svp_h = _max(1u, u32(image_h * scale));
	g_svp_scope_upscaled = upscaled;
	if (TargetSVP && TargetSVP->Width == svp_w && TargetSVP->Height == svp_h && TargetSVP->PostWidth == image_w &&
		TargetSVP->PostHeight == image_h)
		return;
	const u32 old_width = TargetSVP ? TargetSVP->PostWidth : 0;
	const u32 old_height = TargetSVP ? TargetSVP->PostHeight : 0;
	const bool resized = TargetSVP != nullptr;
	{
		PERF_SCOPE("svp_target_allocate", "EnsureTargetSVP", Device.dwFrame);
		if (resized)
			TargetSVP->resize(svp_w, svp_h, image_w, image_h);
		else
			TargetSVP = xr_new<CRenderTarget>("svp", svp_w, svp_h, image_w, image_h);
	}
	if (perf_capture::enabled())
	{
		static unsigned allocation_records = 0;
		if (allocation_records++ < 128)
			Msg("[PERF-SVP-TARGET] frame=%u old=%ux%u new=%ux%u scene=%ux%u", Device.dwFrame, old_width, old_height, image_w, image_h,
				svp_w, svp_h);
	}
	// CHK_DX is a no-op so a VRAM-exhausted creation fails silently, never keep a half-built target
	const bool svp_rt_ok = TargetSVP->rt_secondVP && TargetSVP->rt_secondVP->pSurface && TargetSVP->rt_baseRT &&
		TargetSVP->rt_baseRT->pRT && TargetSVP->rt_baseZB && TargetSVP->rt_baseZB->pZRT && TargetSVP->rt_Color &&
		TargetSVP->rt_Color->pRT && TargetSVP->rt_Position && TargetSVP->rt_Position->pRT;
	if (!svp_rt_ok)
	{
		Msg("! [SVP-ALLOC] SVP target creation FAILED (out of VRAM?), scope pass disabled");
		xr_delete(TargetSVP);
		g_SLWrapper.SL_DLSS_ConfigureScope(0, 0);
		g_svp_scope_upscaled = false;
		return;
	}
	// the resized targets hold no image yet: the temporal passes start over as after a new target
	if (resized)
		ResetSVPHistory();
	if (ps_r__svp_diag)
		PipMsg("[SVP-ALLOC] svp=%ux%u image=%ux%u (svp_height=%u aspect=%.2f)", TargetSVP->Width, TargetSVP->Height, image_w,
			image_h, target_frame().baseHeight, Device.m_SecondViewport.svp_panel_aspect);
}

// flat-panel V-crop: (svp W/H) / panel aspect. 1 when the SVP already matches the panel (non-square path,
// no crop needed); 1/aspect when the SVP is square (fallback)
float svp_panel_vcrop()
{
	const CRenderTarget* T = RImplementation.TargetSVP;
	const float aspect = Device.m_SecondViewport.svp_panel_aspect;
	return (T && T->Height > 0 && aspect > 0.01f) ? ((float)T->Width / (float)T->Height) / aspect : 1.f;
}

// optic generation of the last settled disc learn, svp_disc_px belongs to this optic
static u32 s_disc_px_epoch = 0;
u32 svp_disc_epoch()
{
	return s_disc_px_epoch;
}

// Shared by stock PiP and the Reference optical image.
void svp_track_disc(u32 width, u32 height)
{
	// latch the on-screen eyepiece disc px for adaptive SVP resolution, learn only the
	// settled aimed disc so a raise transient or quick peek never freezes a partial value
	if (RImplementation.TargetSVP && Device.m_SecondViewport.eyepiece.radius > EPS)
	{
		auto& vpd = Device.m_SecondViewport;
		const Fmatrix& MH = Device.mFullTransformHud;
		auto toPx = [&](const Fvector& wp, float& sx, float& sy)
		{
			const float x = wp.x * MH._11 + wp.y * MH._21 + wp.z * MH._31 + MH._41;
			const float y = wp.x * MH._12 + wp.y * MH._22 + wp.z * MH._32 + MH._42;
			const float w = wp.x * MH._14 + wp.y * MH._24 + wp.z * MH._34 + MH._44;
			const float iw = (fabsf(w) > 1e-6f) ? 1.0f / w : 0.0f;
			sx = (x * iw * 0.5f + 0.5f) * (float)width;
			sy = (1.0f - (y * iw * 0.5f + 0.5f)) * (float)height;
		};
		Fvector ei, li;
		li.set(vpd.eyepiece.radius, 0.f, 0.f);
		vpd.eyepiece.m_W.transform_tiny(ei, li);
		float cx, cy, ix, iy;
		toPx(vpd.eyepiece.m_W.c, cx, cy);
		toPx(ei, ix, iy);
		const float disc = 2.0f * sqrtf((ix - cx) * (ix - cx) + (iy - cy) * (iy - cy)); // on-screen disc diameter px
		// weapon raise factor, 1 only when fully aimed, gates learning to the settled pose
		const float rot =
			(g_pGamePersistent && g_pGamePersistent->m_pGShaderConstants) ? g_pGamePersistent->m_pGShaderConstants->hud_params.x : 0.f;
		// the settled disc of the current optic, the epoch is consumed by the settled learn; the target
		// applies it only at ADS-in or an optic swap, so following every settled frame never resizes mid-ADS
		if (disc > 1.f && disc == disc && rot > 0.999f) // settled, ignore NaN / degenerate
		{
			float& latched = vpd.svp_disc_px;
			const u32 optic = vpd.RenderOpticConfig().generation;
			const bool relearn = latched <= 0.f || optic != s_disc_px_epoch; // first settle or a new optic
			latched = disc;
			if (relearn)
			{
				if (ps_r__svp_stats)
					++svp_counters.disc_latch;
				svp_ledger_disc_latch = 1;
			} // overlay + ledger proof the latch moved
			s_disc_px_epoch = optic;
		}
		static u32 s_svpres_t = 0;
		if (ps_r__svp_diag && disc > 1.f && Device.dwTimeGlobal - s_svpres_t > 700)
		{
			s_svpres_t = Device.dwTimeGlobal;
			const u32 sres = RImplementation.TargetSVP->Width;
			extern float g_pip_scope_magnification;
			const float lin = (float)sres / disc;
			PipMsg("[SVP-RES] mag=%.1f svp=%ux%u disc=%.0fpx latch=%.0f adapt=%.2f overrender=%.2fx_linear %.2fx_area",
				g_pip_scope_magnification, sres, sres, disc, vpd.svp_disc_px, ps_r__svp_adaptive_res, lin, lin * lin);
		}
	}
}

// set all per-viewport camera globals from an explicit view/proj/proj_hud
// called by SetActive, the main path still uses on_idle
void CRender::SetMatrices(Fmatrix view, Fmatrix projection, Fmatrix projection_hud)
{
	Device.mView.set(view);
	Device.mProject.set(projection);
	Device.mProjectHud.set(projection_hud);
	Device.mFullTransform.mul(Device.mProject, Device.mView);
	Device.mFullTransformHud.mul(Device.mProjectHud, Device.mView);

	Device.mInvView.invert(view);
	Device.mInvProject.invert(projection);
	Device.mInvProjectHud.invert(projection_hud);
	D3DXMatrixInverse((D3DXMATRIX*)&Device.mInvFullTransform, 0, (D3DXMATRIX*)&Device.mFullTransform);

	Device.vCameraPosition = Device.mInvView.c;
	Device.vCameraDirection = Device.mInvView.k;
	Device.vCameraTop = Device.mInvView.j;
	Device.vCameraRight = Device.mInvView.i;

	Device.vCameraPosition_saved.set(Device.vCameraPosition);
	Device.mView_saved.set(Device.mView);
	Device.mProject_saved.set(Device.mProject);
	Device.mFullTransform_saved.set(Device.mFullTransform);

	float fFov, fAspect, _;
	projection.decompose_projection(fFov, fAspect, _, _);
	Device.fFOV = rad2deg(fFov);
	Device.fASPECT = fAspect;

	Device.m_pRender->SetCacheXform(Device.mView, Device.mProject);
	Device.prepare_matrices();
}

void CRender::ResetSVPHistory()
{
	if (TargetMain)
		TargetMain->m_taa_seed_history = true;
	if (TargetSVP)
		TargetSVP->m_taa_seed_history = true;
	g_SLWrapper.SL_DLSS_ResetScope();

	if (TargetSVP)
	{
		Device.matrices_previous[1] = Device.matrices[1];
		TargetSVP->Matrix_current.set(Device.matrices[1].mProject);
		TargetSVP->Matrix_previous.set(Device.matrices[1].mProject);
		TargetSVP->Position_previous.set(Device.m_SecondViewport.svp_cam_pos);

		// invalid depth rejects every old screen space sample
		if (TargetSVP->rt_ssfx_prevPos)
		{
			FLOAT invalid_depth[4] = { 0.f, 0.f, -0.001f, 0.f };
			HW.pContext->ClearRenderTargetView(TargetSVP->rt_ssfx_prevPos->pRT, invalid_depth);
		}
		if (TargetSVP->rt_ssfx_ao)
		{
			FLOAT neutral_ao[4] = { 1.f, 1.f, 1.f, 1.f };
			HW.pContext->ClearRenderTargetView(TargetSVP->rt_ssfx_ao->pRT, neutral_ao);
		}
		if (TargetSVP->rt_ssfx_il)
		{
			FLOAT neutral_il[4] = { 0.f, 0.f, 0.f, 1.f };
			HW.pContext->ClearRenderTargetView(TargetSVP->rt_ssfx_il->pRT, neutral_il);
		}
		if (TargetSVP->rt_ssfx_ssr)
		{
			FLOAT neutral_ssr[4] = { 0.f, 0.f, 0.f, 1.f };
			HW.pContext->ClearRenderTargetView(TargetSVP->rt_ssfx_ssr->pRT, neutral_ssr);
		}

		if (TargetSVP->rt_ssfx_water && g_pGamePersistent && g_pGamePersistent->Environment().CurrentEnv)
		{
			const Fvector3& fc = g_pGamePersistent->Environment().CurrentEnv->fog_color;
			FLOAT neutral_water[4] = { fc.x, fc.y, fc.z, 1.f };
			HW.pContext->ClearRenderTargetView(TargetSVP->rt_ssfx_water->pRT, neutral_water);
		}
	}
}

#if USE_DX11
// surface_set recreates the shader view, so an alias that already holds this surface is skipped:
// it keeps a reference, so an equal pointer is the same live resource.
void CRenderTarget::RemapTextures()
{
	for (auto& r : RenderTargetRemaps)
	{
		ID3DBaseTexture* surface = r.rt->pSurface;
		if (r.texture->surface_is(surface))
			continue;
		// The held view keeps its surface alive, so a matching pointer is the same resource.
		if (r.view && r.surface == surface)
		{
			r.texture->view_set(surface, r.view.Get());
			continue;
		}
		r.texture->surface_set(surface);
		r.surface = surface;
		r.view = r.texture->get_SRView();
	}
}

void CRenderTarget::SetActive(bool force)
{
	const bool isMain = this == RImplementation.TargetMain;
	const u32 width = Width;
	const u32 height = Height;
	if (isMain)
	{
		// main restores from the persistent swapchain RTV/DSV, not HW.pBaseRT, which SetActive
		// clobbers per target so re-reading it would capture the SVP RT and freeze the screen
		baseRT = HW.secret_pBaseRT;
		baseZB = HW.secret_pBaseZB;
	}
	HW.pBaseRT = baseRT;
	HW.pBaseZB = baseZB;

	if (!force && RImplementation.Target == this)
	{
		RemapTextures();
		return;
	}

	const u32 view = isMain ? 0 : 1;
	auto m = Device.matrices[view];
	if (g_pGamePersistent)
	{
		g_pGamePersistent->m_pGShaderConstants->hud_params.w = !isMain;
		Device.m_SecondViewport.m_render_pass_is_svp = !isMain;
		RImplementation.SetMatrices(m.mView, m.mProject, m.mProjectHud);
		if (isMain) // F8: the main HUD transform pairs with HUD-frame matrices
			Device.mFullTransformHud.mul(Device.mProjectHud, Device.mViewHud);
	}
	RImplementation.Target = this;

	RImplementation.ViewBase.CreateFromMatrix(Device.mFullTransform, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);

	Device.dwWidth = width;
	Device.dwHeight = height;
	// SSS 24 reads the active view's render (Real) and upscaled (Target) sizes from these globals
	Device.Real_Width = width;
	Device.Real_Height = height;
	Device.Target_Width = PostWidth;
	Device.Target_Height = PostHeight;
	Device.fASPECT = (float)height / (float)width;
	Device.fWidth_2 = width >> 1;
	Device.fHeight_2 = height >> 1;

	// the bind cache keys on STextureList/CTexture identity (R_Backend set_Textures), so the
	// surface_set remap below is invisible to it, a full invalidate forces every RT/texture/
	// matrix/constant to re-bind for this viewport (non-MT calls RCache.Invalidate here too)
	RCache.Invalidate();

	// point the stock-named textures at this viewport's RTs (restore for the main)
	RemapTextures();

	set_viewport_size(HW.pContext, (float)width, (float)height);
	RCache.set_RT(baseRT, 0);
	RCache.set_RT(nullptr, 1);
	RCache.set_RT(nullptr, 2);
	RCache.set_RT(nullptr, 3);
	RCache.set_ZB(baseZB);
}
#endif
