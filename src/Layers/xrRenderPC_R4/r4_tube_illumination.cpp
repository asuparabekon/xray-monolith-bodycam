#include "stdafx.h"
#include "r4.h"
#include "r4_tube_illumination.h"
#include "svp_optics.h"
#include "../xrRender/svp_console.h"
#include "svp_stats.h"

namespace
{
class CBlender_tube_illumination : public IBlender
{
public:
	CBlender_tube_illumination() { description.CLS = 0; }
	LPCSTR getComment() override { return "PiP physical tube illumination"; }
	BOOL canBeDetailed() override { return FALSE; }
	BOOL canBeLMAPped() override { return FALSE; }
	void Compile(CBlender_Compile& C) override
	{
		IBlender::Compile(C);
		if (C.iElement == 0)
		{
			C.r_Pass("stub_screen_space", "scope_tube_source", FALSE, FALSE, FALSE);
			C.r_dx10Texture("s_tube_reticle", "$user$tube_reticle");
		}
		else
		{
			C.r_Pass("stub_screen_space", "scope_tube_light", FALSE, FALSE, FALSE, TRUE, D3DBLEND_ONE, D3DBLEND_ONE);
			C.r_dx10Texture("s_tube_source", "$user$tube_source");
			C.r_dx10Texture("s_position", r2_RT_P);
			C.r_dx10Texture("s_diffuse", r2_RT_albedo);
			C.r_dx10Texture("s_tube_motion", r2_RT_ssfx_motion_vectors);
			C.r_dx10Texture("s_tube_interior", "$user$svp_reference_capture_tc");
			C.r_dx10Texture("s_tonemap", "$user$tonemap");
		}
		C.r_dx10Sampler("smp_nofilter");
		C.r_End();
	}
};

}

IBlender& tube_illumination_blender()
{
	static CBlender_tube_illumination blender;
	return blender;
}

void CRenderTarget::tube_illumination_composite(const ref_rt& target, bool night_vision)
{
	const auto& vp = Device.m_SecondViewport;
	// The illuminated reticle lights the tube from inside; a live night vision or thermal screen also lights what
	// lies on the eye's side of the eyepiece. Either one runs the pass.
	const bool reticle = ps_r__svp_tube_illumination > 0.f && tube_source_frame == Device.dwFrame;
	const Fvector display = svp_display_glow();
	if (this != RImplementation.TargetMain || !Device.true_pip_on || (!reticle && display.magnitude() <= 0.f) ||
		tube_composed_frame == Device.dwFrame || vp.svp_lens_frame != Device.dwFrame || vp.eyepiece.radius <= EPS ||
		vp.objective.radius <= EPS)
		return;
	Fvector axis;
	axis.sub(vp.objective.m_W.c, vp.eyepiece.m_W.c);
	const float length = axis.magnitude();
	if (length <= EPS)
		return;
	axis.div(length);
	u32 offset = 0;
	FVF::TL* v = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	const u32 colour = color_rgba(0, 0, 0, 255);
	v[0].set(0, float(PostHeight), EPS_S, 1.f, colour, 0, 1);
	v[1].set(0, 0, EPS_S, 1.f, colour, 0, 0);
	v[2].set(float(PostWidth), float(PostHeight), EPS_S, 1.f, colour, 1, 1);
	v[3].set(float(PostWidth), 0, EPS_S, 1.f, colour, 1, 0);
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	auto draw = [&]()
	{
		RCache.set_Geometry(g_combine);
		RCache.set_CullMode(CULL_NONE);
		RCache.set_Stencil(FALSE);
		RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
	};
	set_viewport_size(HW.pContext, 1.f, 1.f);
	u_setrt(rt_tube_source, nullptr, nullptr, nullptr);
	RCache.set_Element(s_tube_illumination->E[0]);
	svp_stats::section_begin(svp_stats::SEC_D_TUBESRC);
	draw();
	svp_stats::section_end(svp_stats::SEC_D_TUBESRC);
	set_viewport_size(HW.pContext, float(PostWidth), float(PostHeight));
	u_setrt(target, nullptr, nullptr, HW.pBaseZB);
	RCache.set_Element(s_tube_illumination->E[1]);
	svp_bind_lens_constants();
	// F8: scope_tube_light rebuilds world positions through m_inv_V, the eyepiece is in the HUD frame
	const Fvector eye = Device.hud_frame_to_world(vp.eyepiece.m_W.c);
	RCache.set_c("tube_eye", eye.x, eye.y, eye.z, vp.eyepiece.radius);
	RCache.set_c("tube_axis", axis.x, axis.y, axis.z, length);
	RCache.set_c("tube_display", display.x, display.y, display.z, 0.f);
	RCache.set_c("tube_control", reticle ? ps_r__svp_tube_illumination : 0.f, vp.objective.radius, night_vision ? 1.f : 0.f,
		scope_reference_current() && scope_reference_composited_frame == Device.dwFrame ? 1.f : 0.f);
	RCache.set_c("tube_hud_ray", Device.mProject._11 / Device.mProjectHud._11, Device.mProject._22 / Device.mProjectHud._22,
		1.f / Device.mProjectHud._11, 1.f / Device.mProjectHud._22);
	svp_stats::section_begin(svp_stats::SEC_D_TUBE);
	draw();
	svp_stats::section_end(svp_stats::SEC_D_TUBE);
	tube_composed_frame = Device.dwFrame;
}
