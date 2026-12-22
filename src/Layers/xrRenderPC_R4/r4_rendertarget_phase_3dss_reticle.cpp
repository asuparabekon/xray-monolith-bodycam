#include "stdafx.h"
#include "r4_texture_copy.h"
#if defined(USE_DX11)
#include "../xrRender/FBasicVisual.h"
#include "r4_3dss_reticle.h"
#include "r4_reticle_atlas.h"
#include "r4_reticle_vector.h"
#include "../xrRender/svp_console.h"
#include "r4_tube_illumination.h"
#include "../../../gamedata/shaders/r3/reticle_layout.h" // RETICLE_GLOW_MAX_RADIUS
#include "../xrRenderDX10/StateManager/dx10StateManager.h"

// Lens/reflex shaders write scene-linear core and glow emission to MRT slots 2/3.
// After tone mapping, reticle_glow_compose applies exposure and three blur lobes.
// Keeping emission separate prevents the reticle from feeding the scene bloom.
// Disabled bloom exclusion uses the shaders' inline-lighting path instead.

// the glow passes. Lobes: 0 half-size copy of the glow source, 1 quarter-size copy of half 0, 2..5 a Gaussian
// along one axis over quarter 0, quarter 1, half 0 and half 1. Final: 0 the tight lobe's Gaussian along x over the
// glow source, 1 the composite over the frame.
class CBlender_reticle_glow : public IBlender
{
	bool fibre;
	bool last; // the tight lobe and the composite
public:
	LPCSTR getComment() override { return "3DSS reticle glow"; }
	BOOL canBeDetailed() override { return FALSE; }
	BOOL canBeLMAPped() override { return FALSE; }
	explicit CBlender_reticle_glow(bool last, bool fibre = false) : fibre(fibre), last(last) { description.CLS = 0; }

	void Compile(CBlender_Compile& C) override
	{
		IBlender::Compile(C);
		static const LPCSTR sources[] = { "$user$reticle_emission", "$user$reticle_glow_half0", "$user$reticle_glow_quarter0",
			"$user$reticle_glow_quarter1", "$user$reticle_glow_half0", "$user$reticle_glow_half1" };
		static const LPCSTR fibre_sources[] = { "$user$reticle_glow_source", "$user$reticle_fibre_half0", "$user$reticle_fibre_quarter0",
			"$user$reticle_fibre_quarter1", "$user$reticle_fibre_half0", "$user$reticle_fibre_half1" };
		if (last && C.iElement == 0)
		{
			C.r_Pass("stub_screen_space", "reticle_glow_blur", FALSE, FALSE, FALSE);
			C.r_dx10Texture("s_glow_source", fibre ? "$user$reticle_glow_source" : "$user$reticle_emission");
		}
		else if (!last)
		{
			C.r_Pass("stub_screen_space", C.iElement < 2 ? "reticle_glow_down" : "reticle_glow_blur", FALSE, FALSE, FALSE);
			C.r_dx10Texture("s_glow_source", fibre ? fibre_sources[C.iElement] : sources[C.iElement]);
		}
		else
		{
			C.r_Pass("stub_screen_space", "reticle_emission_combine", FALSE, FALSE, FALSE, TRUE, D3DBLEND_ONE, D3DBLEND_INVSRCALPHA);
			C.r_dx10Texture("s_reticle_emission", "$user$reticle_emission");
			C.r_dx10Texture("s_reticle_fibre", "$user$reticle_glow_source");
			C.r_dx10Texture("s_fibre_tight", "$user$reticle_fibre_full");
			C.r_dx10Texture("s_fibre_mid", "$user$reticle_fibre_half0");
			C.r_dx10Texture("s_fibre_wide", "$user$reticle_fibre_quarter0");
			C.r_dx10Texture("s_glow_tight", "$user$reticle_glow_full");
			C.r_dx10Texture("s_glow_mid", "$user$reticle_glow_half0");
			C.r_dx10Texture("s_glow_wide", "$user$reticle_glow_quarter0");
			C.r_dx10Texture("s_tonemap", "$user$tonemap");
		}
		C.r_dx10Texture("s_glow_mask", "$user$reticle_glow_mask");
		C.r_dx10Sampler("smp_rtlinear");
		C.r_End();
	}
};

// the glow reach mask: element 3 marks 4 px blocks of both glow sources, 0 reduces them to 16 px tiles, 1 dilates
// the mask into its spare, 2 dilates it back
class CBlender_reticle_glow_mask : public IBlender
{
public:
	LPCSTR getComment() override { return "3DSS reticle glow reach mask"; }
	BOOL canBeDetailed() override { return FALSE; }
	BOOL canBeLMAPped() override { return FALSE; }
	CBlender_reticle_glow_mask() { description.CLS = 0; }
	void Compile(CBlender_Compile& C) override
	{
		IBlender::Compile(C);
		if (C.iElement == 3)
		{
			C.r_Pass("stub_screen_space", "reticle_glow_quad", FALSE, FALSE, FALSE);
			C.r_dx10Texture("s_glow_cores", "$user$reticle_emission");
			C.r_dx10Texture("s_glow_fibre", "$user$reticle_glow_source");
		}
		else if (C.iElement == 0)
		{
			C.r_Pass("stub_screen_space", "reticle_glow_tile", FALSE, FALSE, FALSE);
			C.r_dx10Texture("s_glow_quads", "$user$reticle_glow_quad");
		}
		else
		{
			C.r_Pass("stub_screen_space", "reticle_glow_dilate", FALSE, FALSE, FALSE);
			C.r_dx10Texture("s_glow_tiles", C.iElement == 1 ? "$user$reticle_glow_mask" : "$user$reticle_glow_mask_tmp");
		}
		C.r_End();
	}
};

// main view, with the render target: the glow targets and their passes, so the first sight drawn compiles nothing
void CRenderTarget::reticle_glow_create()
{
	static CBlender_reticle_glow lobes(false), composite(true);
	s_reticle_glow.create(&lobes, "reticle_glow");
	s_reticle_glow_final.create(&composite, "reticle_glow_final");
	static CBlender_reticle_glow fibre_lobes(false, true), fibre_final(true, true);
	s_reticle_fibre.create(&fibre_lobes, "reticle_fibre");
	s_reticle_fibre_final.create(&fibre_final, "reticle_fibre_final");
	// one texel per 16 px tile (reticle_glow_tile.ps)
	rt_reticle_glow_mask[0].create("$user$reticle_glow_mask", (PostWidth + 15) / 16, (PostHeight + 15) / 16, D3DFMT_A8R8G8B8);
	rt_reticle_glow_mask[1].create("$user$reticle_glow_mask_tmp", (PostWidth + 15) / 16, (PostHeight + 15) / 16, D3DFMT_A8R8G8B8);
	rt_reticle_glow_quad.create("$user$reticle_glow_quad", (PostWidth + 3) / 4, (PostHeight + 3) / 4, D3DFMT_A8R8G8B8);
	static CBlender_reticle_glow_mask mask;
	s_reticle_glow_mask.create(&mask, "reticle_glow_mask");
	if (!svp_lens_shaders_installed)
		return; // the tube illumination below is PiP-only
	rt_tube_source.create("$user$tube_source", 1, 1, D3DFMT_A16B16G16R16F);
	t_tube_reticle.create("$user$tube_reticle");
	s_tube_illumination.create(&tube_illumination_blender(), "tube_illumination");
}

// Five full-size RGBA16F targets: allocated on the first frame a reticle glows, then retained until the render target
// is destroyed. The shaders above bind them by name, so they pick them up once they exist.
void CRenderTarget::reticle_glow_targets()
{
	if (rt_reticle_glow_full)
		return;
	CTimer allocation;
	allocation.Start();
	rt_reticle_emission.create("$user$reticle_emission", PostWidth, PostHeight, D3DFMT_A16B16G16R16F);
	rt_reticle_glow_source.create("$user$reticle_glow_source", PostWidth, PostHeight, D3DFMT_A16B16G16R16F);
	rt_reticle_image_emission.create("$user$reticle_image_emission", PostWidth, PostHeight, D3DFMT_A16B16G16R16F);
	rt_reticle_image_glow.create("$user$reticle_image_glow", PostWidth, PostHeight, D3DFMT_A16B16G16R16F);
	const u32 hw = _max(PostWidth / 2, 1u);
	const u32 hh = _max(PostHeight / 2, 1u);
	rt_reticle_glow_full.create("$user$reticle_glow_full", PostWidth, PostHeight, D3DFMT_A16B16G16R16F);
	rt_reticle_glow_half[0].create("$user$reticle_glow_half0", hw, hh, D3DFMT_A16B16G16R16F);
	rt_reticle_glow_half[1].create("$user$reticle_glow_half1", hw, hh, D3DFMT_A16B16G16R16F);
	rt_reticle_glow_quarter[0].create("$user$reticle_glow_quarter0", _max(hw / 2, 1u), _max(hh / 2, 1u), D3DFMT_A16B16G16R16F);
	rt_reticle_glow_quarter[1].create("$user$reticle_glow_quarter1", _max(hw / 2, 1u), _max(hh / 2, 1u), D3DFMT_A16B16G16R16F);
	// the reticles add into these two; reticle_glow_begin clears them only from the next frame
	const FLOAT clear[4] = { 0.f, 0.f, 0.f, 0.f };
	HW.pContext->ClearRenderTargetView(rt_reticle_emission->pRT, clear);
	HW.pContext->ClearRenderTargetView(rt_reticle_glow_source->pRT, clear);
	if (ps_r__scope_glass_debug)
		Msg("[RETICLE] glow targets: %u bytes, %.3f ms", 8u * (5u * PostWidth * PostHeight + 2u * hw * hh + 2u * _max(hw / 2, 1u) * _max(hh / 2, 1u)),
			allocation.GetElapsed_sec() * 1000.f);
}

// Allocate once on first fibre use, then retain until the render target is destroyed.
void CRenderTarget::reticle_fibre_create()
{
	if (rt_reticle_fibre_full)
		return;
	CTimer allocation;
	allocation.Start();
	const u32 hw = _max(PostWidth / 2, 1u);
	const u32 hh = _max(PostHeight / 2, 1u);
	rt_reticle_fibre_full.create("$user$reticle_fibre_full", PostWidth, PostHeight, D3DFMT_A16B16G16R16F);
	rt_reticle_fibre_half[0].create("$user$reticle_fibre_half0", hw, hh, D3DFMT_A16B16G16R16F);
	rt_reticle_fibre_half[1].create("$user$reticle_fibre_half1", hw, hh, D3DFMT_A16B16G16R16F);
	rt_reticle_fibre_quarter[0].create("$user$reticle_fibre_quarter0", _max(hw / 2, 1u), _max(hh / 2, 1u), D3DFMT_A16B16G16R16F);
	rt_reticle_fibre_quarter[1].create("$user$reticle_fibre_quarter1", _max(hw / 2, 1u), _max(hh / 2, 1u), D3DFMT_A16B16G16R16F);
	if (ps_r__scope_glass_debug)
		Msg("[RETICLE] fibre targets: %u bytes, %.3f ms", 8u * (PostWidth * PostHeight + 2u * hw * hh + 2u * _max(hw / 2, 1u) * _max(hh / 2, 1u)),
			allocation.GetElapsed_sec() * 1000.f);
}

// main view, before any HUD or lens pass of the frame
void CRenderTarget::reticle_glow_begin()
{
	if (this != RImplementation.TargetMain)
		return;
	reticle_vector_edit_apply(); // the reticle editor's queued rebuilds, on the render thread
	if (!reticle_glow_dirty)
		return;
	const FLOAT clear[4] = { 0.f, 0.f, 0.f, 0.f };
	HW.pContext->ClearRenderTargetView(rt_reticle_emission->pRT, clear);
	HW.pContext->ClearRenderTargetView(rt_reticle_glow_source->pRT, clear);
	reticle_glow_dirty = false;
}

void CRenderTarget::tube_illumination_note(dxRender_Visual* visual)
{
	// The main scope's material, never the last reflex visible in its capture.
	if (visual && visual == Device.m_SecondViewport.svp_lens_visual && RImplementation.Target == RImplementation.TargetMain &&
		Device.true_pip_on && !Device.m_SecondViewport.IsSVPFrame() && ps_r__svp_tube_illumination > 0.f &&
		!RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty())
	{
		auto* texture = visual->GetTexture();
		if (texture)
		{
			auto* surface = texture->surface_get();
			auto* bound = RImplementation.TargetMain->t_tube_reticle->surface_get();
			// Keep the SRV while the resource is unchanged; SVG reloads publish a new surface.
			if (surface != bound)
				RImplementation.TargetMain->t_tube_reticle->surface_set(surface);
			_RELEASE(bound);
			_RELEASE(surface);
			RImplementation.TargetMain->tube_source_frame = Device.dwFrame;
		}
	}
}

void CRenderTarget::reticle_glow_note(dxRender_Visual* visual)
{
	if (this != RImplementation.TargetMain || Device.m_SecondViewport.IsSVPFrame())
		return;
	const auto params = reticle_atlas_glow(visual ? visual->GetTexture() : nullptr);
	if (params)
		reticle_glow_settings.Note(Device.dwFrame, *params, visual == Device.m_SecondViewport.svp_lens_visual);
	if (visual != Device.m_SecondViewport.svp_lens_visual)
		reticle_glow_full_frame = Device.dwFrame;
}

// The glow sources of a PiP scope frame are the lens reticle's cores, inside the eyepiece disc. Every glow
// pass reaches at most RETICLE_GLOW_MAX_RADIUS texels per axis of its target, the widest at quarter
// size, so nothing outside the disc box grown by that reach changes: the passes are clipped to it, with the
// intermediate targets cleared so the clipped blurs read zeros where the full ones read zeros too.
bool CRenderTarget::reticle_glow_clip(Irect& r) const
{
	static const bool disabled = strstr(Core.Params, "-no_glow_clip") != nullptr;
	const auto& vp = Device.m_SecondViewport;
	if (disabled || reticle_glow_full_frame == Device.dwFrame || !Device.true_pip_on || !vp.IsSVPActive() || vp.eyepiece.radius <= EPS)
		return false;
	const Fmatrix& MH = Device.mFullTransformHud;
	const float w = float(Device.dwWidth), h = float(Device.dwHeight);
	auto to_px = [&](const Fvector& p, float& sx, float& sy) {
		const float x = p.x * MH._11 + p.y * MH._21 + p.z * MH._31 + MH._41;
		const float y = p.x * MH._12 + p.y * MH._22 + p.z * MH._32 + MH._42;
		const float q = p.x * MH._14 + p.y * MH._24 + p.z * MH._34 + MH._44;
		if (q <= 1e-6f)
			return false;
		sx = (x / q * 0.5f + 0.5f) * w;
		sy = (1.f - (y / q * 0.5f + 0.5f)) * h;
		return true;
	};
	Fvector edge_x, edge_y;
	vp.eyepiece.m_W.transform_tiny(edge_x, Fvector().set(vp.eyepiece.radius, 0.f, 0.f));
	vp.eyepiece.m_W.transform_tiny(edge_y, Fvector().set(0.f, vp.eyepiece.radius, 0.f));
	float cx, cy, ex, ey, fx, fy;
	if (!to_px(vp.eyepiece.m_W.c, cx, cy) || !to_px(edge_x, ex, ey) || !to_px(edge_y, fx, fy))
		return false;
	// disc radius in px (either lens axis), 1.25 for the lens rim and rounding
	const float rad = 1.25f * _max(_sqrt((ex - cx) * (ex - cx) + (ey - cy) * (ey - cy)), _sqrt((fx - cx) * (fx - cx) + (fy - cy) * (fy - cy)));
	// quarter-size lobe reach plus the down-sample and bilinear footprints, in full-size px
	const float reach = 4.f * (float(RETICLE_GLOW_MAX_RADIUS) + 2.f) + 16.f;
	const float m = rad + reach;
	if (!(m == m) || 2.f * m * 2.f * m > 0.8f * w * h) // NaN or most of the screen anyway
		return false;
	r.x1 = iFloor(_max(cx - m, 0.f));
	r.y1 = iFloor(_max(cy - m, 0.f));
	r.x2 = iCeil(_min(cx + m, w));
	r.y2 = iCeil(_min(cy + m, h));
	return r.x2 > r.x1 && r.y2 > r.y1;
}

static void reticle_glow_rebind(ID3DRenderTargetView* const views[4], ID3DDepthStencilView* depth)
{
	RCache.Invalidate();
	for (u32 i = 0; i < 4; ++i)
		RCache.set_RT(views[i], i);
	RCache.set_ZB(depth);
}

C3DSSReticleGlow::C3DSSReticleGlow(CRenderTarget* target, bool light, bool replace) : owner(target), replace_emission(replace)
{
	if (!target)
		return;
	const bool active = light && target == RImplementation.TargetMain && reticle_glow_wanted();
	if (active)
	{
		target->reticle_glow_targets();
		target->reticle_glow_frame = Device.dwFrame;
		target->reticle_glow_dirty = true;
	}
	hold(active ? target->rt_reticle_emission->pRT : nullptr, active ? target->rt_reticle_glow_source->pRT : nullptr, light);
}

C3DSSReticleGlow::C3DSSReticleGlow(const ref_rt& core, const ref_rt& glow)
{
	const bool active = core && glow && reticle_glow_wanted();
	hold(active ? core->pRT : nullptr, active ? glow->pRT : nullptr, true);
}

void C3DSSReticleGlow::hold(ID3DRenderTargetView* core, ID3DRenderTargetView* glow, bool light)
{
	for (u32 i = 0; i < 4; ++i)
		saved[i] = RCache.get_RT(i);
	depth = RCache.get_ZB();
	bound = core && glow;
	changed = bound || !light;
	if (!changed)
		return;
	saved_emission_mask = StateManager.PremultipliedTargets();
	saved_emission_additive = StateManager.PremultipliedAdditive();
	saved_reflex_glow = g_reticle_reflex_glow;
	g_reticle_reflex_glow = bound ? 1.f : -1.f;
	ID3DRenderTargetView* views[4] = { saved[0], saved[1], bound ? core : saved[2], bound ? glow : saved[3] };
	reticle_glow_rebind(views, depth);
	if (bound)
		StateManager.SetPremultipliedTargets((1u << 2) | (1u << 3), !replace_emission);
}

C3DSSReticleGlow::~C3DSSReticleGlow()
{
	if (!changed)
		return;
	g_reticle_reflex_glow = saved_reflex_glow;
	reticle_glow_rebind(saved, depth);
	StateManager.SetPremultipliedTargets(saved_emission_mask, saved_emission_additive);
}

// The stock 3DSS reticle pass: the reflex reticles, then the lenses, which show the frame as it is after the
// reflexes (a magnifier shows the red dot behind it). A lens shows the reflex glow through its image from copies
// of the glow targets taken with the frame (reticle_atlas_reflex_glow.y).
void CRenderTarget::render_3DSS_reticles()
{
	auto& G = RImplementation.GMBase.RGraph;
	u_setrt(late_image(), late_position(), 0, late_depth());
	RCache.set_CullMode(CULL_CCW);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();

	bool reflex_glow = false;
	if (!G.mapScopeReflexHUD.empty())
	{
		C3DSSReticleGlow glow(this);
		glow.note(G.mapScopeReflexHUD);
		reflex_glow = glow.active();
		RImplementation.GMBase.r_dsgraph_render_ReflexSorted();
	}

	if (!RImplementation.o.ssfx_core) // under SSS the lens reads the packed upscaled position (late_bind)
		CopyTextureSurface(rt_Generic_2->pTexture._get(), RImplementation.Target->rt_Position->pTexture._get());

	CopyTextureSurface(rt_Generic_temp->pTexture._get(), late_image()->pTexture._get());

	if (reflex_glow && !G.mapScopeHUDSorted.empty())
	{
		HW.pContext->CopyResource(rt_reticle_image_emission->pSurface, rt_reticle_emission->pSurface);
		HW.pContext->CopyResource(rt_reticle_image_glow->pSurface, rt_reticle_glow_source->pSurface);
		g_reticle_image_glow = 1.f;
	}
	if (!G.mapScopeHUDSorted.empty())
	{
		// Required: the lens marks itself in SSS's motion vectors (w = 1, SSS TAA's skip mask, as its PDA screen
		// does). Without it TAA blends the last frame's reticle in at the wrong place and the reticle smears and
		// shimmers whenever the sight moves. Slot 1 is free: the lens writes no position. Without SSS motion vectors
		// the mark goes nowhere. Under SSS 24 the lens draws after TAA, so there is nothing to mark.
		CRenderTarget* T = RImplementation.Target;
		const bool mark = RImplementation.o.ssfx_motionvectors && !RImplementation.o.ssfx_core;
		RCache.set_RT(mark ? T->rt_ssfx_motion_vectors->pRT : nullptr, 1);
		{
			C3DSSReticleGlow glow(this, true, true);
			glow.note(G.mapScopeHUDSorted);
			RImplementation.render_Reticle();
		}
		RCache.set_RT(T->late_position()->pRT, 1);
	}
	g_reticle_image_glow = 0.f;
}

// after the final tone curve and the HDR10 bloom, into the frame target combine_2 wrote; done already this
// frame when night vision took the reticle (reticle_glow_compose_before_nightvision)
void CRenderTarget::reticle_glow_compose()
{
	ref_rt& frame = RImplementation.o.ssfx_core ? rt_sceneFinal : RImplementation.o.dx10_msaa ? rt_Generic : rt_Color;
	tube_illumination_composite(frame, false);
	if (this != RImplementation.TargetMain || reticle_glow_frame != Device.dwFrame || reticle_glow_composed_frame == Device.dwFrame)
		return;
	reticle_glow_composite(frame, false);
}

// Night vision intensifies the reticle's light like the rest of the scene: under it the reticle's light is added
// to the image the night vision pass reads (rt_Generic_0, encoded by the installed combine), before the pass,
// instead of over the final frame.
void CRenderTarget::reticle_glow_compose_before_nightvision()
{
	tube_illumination_composite(late_image(), true);
	if (this != RImplementation.TargetMain || reticle_glow_frame != Device.dwFrame)
		return;
	reticle_glow_composite(late_image(), true);
	reticle_glow_composed_frame = Device.dwFrame;
}

// the glow lobes from this frame's reticle targets, then the cores and lobes over target (night vision: in the
// encoding of its combine)
void CRenderTarget::reticle_glow_composite(const ref_rt& target, bool night_vision)
{
	// A bitmap or an unloaded atlas must not inherit the previous sight's controls.
	const auto params = reticle_glow_settings.Get(Device.dwFrame);
	const float w = float(Device.dwWidth);
	const float h = float(Device.dwHeight);
	u32 offset = 0;
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	const u32 C = color_rgba(0, 0, 0, 255);
	pv->set(0, h, EPS_S, 1.f, C, 0.f, 1.f);
	pv++;
	pv->set(0, 0, EPS_S, 1.f, C, 0.f, 0.f);
	pv++;
	pv->set(w, h, EPS_S, 1.f, C, 1.f, 1.f);
	pv++;
	pv->set(w, 0, EPS_S, 1.f, C, 1.f, 0.f);
	pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// lobe sizes are set for 1080p and follow the resolution and the drawn sight's glow size
	const float px = h / 1080.f * params.illum_size;
	const Fvector& size = ps_r__reticle_glow_size;
	const Fvector& weight = ps_r__reticle_glow_weight;
	Irect clip;
	const bool clipped = reticle_glow_clip(clip);
	// the clip box in a target's texels, a little wider for the scaling
	auto clip_for = [&](const ref_rt& target) {
		const float sx = float(target->dwWidth) / w, sy = float(target->dwHeight) / h;
		Irect s;
		s.x1 = _max(iFloor(clip.x1 * sx) - 1, 0);
		s.y1 = _max(iFloor(clip.y1 * sy) - 1, 0);
		s.x2 = _min(iCeil(clip.x2 * sx) + 1, int(target->dwWidth));
		s.y2 = _min(iCeil(clip.y2 * sy) + 1, int(target->dwHeight));
		return s;
	};
	// The reach mask: which 16 px tiles each lobe can reach from any glow source, so every pass skips the
	// texels where it would only sum zeros. Reach per lobe in frame px from the sigmas the passes use (a blur
	// takes min(ceil(3 sigma), RETICLE_GLOW_MAX_RADIUS) taps of its target), plus the down-sample and bilinear footprints.
	static const bool no_mask = strstr(Core.Params, "-no_glow_mask") != nullptr;
	const bool masked = !no_mask && rt_reticle_glow_mask[0] && s_reticle_glow_mask;
	if (masked)
	{
		const float pmax = _max(px, h / 1080.f * params.fibre_size);
		auto taps = [](float sigma) { return float(_min(iCeil(3.f * sigma), RETICLE_GLOW_MAX_RADIUS)); };
		// per axis: a separable lobe reaches its taps along x and along y; the tight one blurs at full size,
		// the mid one at half (2 px down-sample, 2 px bilinear), the wide one at quarter (6 px down-samples, 4 px bilinear)
		const float reach_t = taps(size.x * pmax) + 2.f;
		const float reach_m = 2.f * taps(size.y * pmax / 2.f) + 6.f;
		const float reach_w = 4.f * taps(size.z * pmax / 4.f) + 12.f;
		auto tiles = [](float reach) { return ceilf(reach / 16.f) + 1.f; };
		auto mask_pass = [&](u32 element, const ref_rt& out, float ax, float ay) {
			set_viewport_size(HW.pContext, float(out->dwWidth), float(out->dwHeight));
			u_setrt(out, nullptr, nullptr, nullptr);
			RCache.set_Element(s_reticle_glow_mask->E[element]);
			RCache.set_c("reticle_glow_dilate", ax, ay, 0.f, 0.f);
			RCache.set_c("reticle_glow_reach", tiles(reach_t), tiles(reach_m), tiles(reach_w), 0.f);
			RCache.set_Geometry(g_combine);
			RCache.set_CullMode(CULL_NONE);
			RCache.set_Stencil(FALSE);
			RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
		};
		mask_pass(3, rt_reticle_glow_quad, 0.f, 0.f);
		mask_pass(0, rt_reticle_glow_mask[0], 0.f, 0.f);
		mask_pass(1, rt_reticle_glow_mask[1], 1.f, 0.f);
		mask_pass(2, rt_reticle_glow_mask[0], 0.f, 1.f);
	}
	auto pass = [&](ref_shader& shader, u32 element, const ref_rt& target, float dx, float dy, float sigma)
	{
		// the lobe each element feeds: the down-samples feed mid and wide (3), the quarter blurs the wide one (2),
		// the half blurs the mid one (1), the full-size pass the tight one (0)
		const bool tight = &shader == &s_reticle_glow_final || &shader == &s_reticle_fibre_final;
		const float channel = tight ? 0.f : (element < 2 ? 3.f : (element < 4 ? 2.f : 1.f));
		set_viewport_size(HW.pContext, float(target->dwWidth), float(target->dwHeight));
		u_setrt(target, nullptr, nullptr, nullptr);
		if (clipped)
		{
			const FLOAT zero[4] = { 0.f, 0.f, 0.f, 0.f };
			HW.pContext->ClearRenderTargetView(target->pRT, zero);
			Irect s = clip_for(target);
			RCache.set_Scissor(&s);
		}
		RCache.set_Element(shader->E[element]);
		RCache.set_c("reticle_glow_blur", dx, dy, sigma, 0.f);
		RCache.set_c("reticle_glow_maskp", masked ? w / float(target->dwWidth) : 0.f, channel, 0.f, 0.f);
		RCache.set_Geometry(g_combine);
		RCache.set_CullMode(CULL_NONE);
		RCache.set_Stencil(FALSE);
		RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
		if (clipped)
			RCache.set_Scissor(nullptr);
	};
	auto blur =
		[&](ref_shader& lobes, ref_shader& tight, const ref_rt& full, const ref_rt(&half)[2], const ref_rt(&quarter)[2], float pixels)
	{
		if (weight.y > 0.f || weight.z > 0.f)
			pass(lobes, 0, half[0], 0, 0, 0);
		if (weight.z > 0.f)
		{
			pass(lobes, 1, quarter[0], 0, 0, 0);
			pass(lobes, 2, quarter[1], 1, 0, size.z * pixels / 4.f);
			pass(lobes, 3, quarter[0], 0, 1, size.z * pixels / 4.f);
		}
		if (weight.y > 0.f)
		{
			pass(lobes, 4, half[1], 1, 0, size.y * pixels / 2.f);
			pass(lobes, 5, half[0], 0, 1, size.y * pixels / 2.f);
		}
		if (weight.x > 0.f)
			pass(tight, 0, full, 1, 0, size.x * pixels);
	};
	if (params.illum_strength > 0.f)
		blur(s_reticle_glow, s_reticle_glow_final, rt_reticle_glow_full, rt_reticle_glow_half, rt_reticle_glow_quarter, px);
	const float fibre_px = h / 1080.f * params.fibre_size;
	if (params.fibre_strength > 0.f)
	{
		reticle_fibre_create();
		blur(s_reticle_fibre, s_reticle_fibre_final, rt_reticle_fibre_full, rt_reticle_fibre_half, rt_reticle_fibre_quarter, fibre_px);
	}

	set_viewport_size(HW.pContext, w, h);
	u_setrt(target, nullptr, nullptr, HW.pBaseZB);
	RCache.set_Element(s_reticle_glow_final->E[1]);
	RCache.set_c("reticle_source_glow", params.illum_strength, params.fibre_strength, size.x * fibre_px, 0.f);
	RCache.set_c("reticle_glow_weight", weight.x, weight.y, weight.z, ps_r__reticle_glow_shoulder);
	RCache.set_c("reticle_glow_target", night_vision ? 1.f : 0.f, 0.f, 0.f, 0.f);
	RCache.set_c("reticle_glow_maskp", masked ? 1.f : 0.f, 0.f, 0.f, 0.f);
	RCache.set_c("reticle_glow_tint", ps_r__reticle_glow_tint, size.x * px, ps_r__reticle_glow_exposure, ps_r__reticle_glow_halo);
	// the main view's tone map as r4_rendertarget_phase_luminance.cpp sets it, with the glow's floor beside its own
	const float amount = ps_r2_ls_flags.test(R2FLAG_TONEMAP) ? ps_r2_tonemap_amount : 0.f;
	RCache.set_c("reticle_glow_exposure", 1.f + (ps_r2_tonemap_middlegray - 1.f) * amount, amount,
		1.f + (ps_r2_tonemap_low_lum - 1.f) * amount, 1.f + (ps_r__reticle_glow_lowlum - 1.f) * amount);
	RCache.set_Geometry(g_combine);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	if (clipped)
	{
		Irect s = clip_for(target);
		RCache.set_Scissor(&s);
	}
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
	if (clipped)
		RCache.set_Scissor(nullptr);
}
#endif
