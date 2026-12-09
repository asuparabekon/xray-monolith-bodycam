#include "stdafx.h"
#include "upscaler.h"
#include "dlss.h"
#include "../../xrRenderDX10/StateManager/dx10SamplerStateCache.h"
#include "../../../xrEngine/XR_IOConsole.h"

namespace Upscaler
{
namespace
{
Dlss dlss;
bool enabled = false;
u32 display_width = 0, display_height = 0;
u32 render_width = 0, render_height = 0;
// sub-pixel offset of this frame in render pixels (+y down) and in clip units, and the previous frame's clip offset
u32 jitter_frame = u32(-1), hud_prev_jitter_frame = u32(-1), jitter_index = 0;
float jitter_x = 0.f, jitter_y = 0.f;
Fvector2 clip_jitter = {}, clip_jitter_previous = {};
u32 evaluated_frame = u32(-1);
ref_shader s_resolve;
ref_geom g_screen;
// the scene's G-buffer targets, which the post stage's own targets replace under the stock names
ref_texture t_scene_position, t_scene_albedo, t_scene_motion;

float Halton(u32 index, u32 base)
{
	float value = 0.f, fraction = 1.f;
	for (; index; index /= base)
	{
		fraction /= float(base);
		value += fraction * float(index % base);
	}
	return value;
}

void AddJitter(Fmatrix& m, const Fvector2& offset)
{
	// clip x += offset.x * clip w, so a perspective and an orthographic projection both shift by the offset
	m._11 += offset.x * m._14;
	m._21 += offset.x * m._24;
	m._31 += offset.x * m._34;
	m._41 += offset.x * m._44;
	m._12 += offset.y * m._14;
	m._22 += offset.y * m._24;
	m._32 += offset.y * m._34;
	m._42 += offset.y * m._44;
}

void NextJitter()
{
	jitter_frame = Device.dwFrame;
	clip_jitter_previous = clip_jitter;
	// Halton(2,3) with 8 phases per display pixel that one render pixel covers (DLSS programming guide)
	const float ratio = float(display_width) / float(render_width);
	const u32 phases = u32(ceilf(8.f * ratio * ratio));
	const u32 index = jitter_index++ % phases + 1;
	jitter_x = Halton(index, 2) - 0.5f;
	jitter_y = Halton(index, 3) - 0.5f;
	clip_jitter.set(2.f * jitter_x / float(render_width), -2.f * jitter_y / float(render_height));
}

void SwapTwins(CRenderTarget& target)
{
	for (auto& twin : target.upscaler_twins)
		twin.first->swap(*twin.second);
}

void TurnOff()
{
	ps_r__upscaler = 0;
	Console->Execute("vid_restart");
}

u32 Draw(ref_shader& shader, u32 width, u32 height)
{
	u32 offset = 0;
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(3, g_screen->vb_stride, offset);
	pv->set(0, float(height * 2), EPS_S, 1.f, 0xffffffff, 0.f, 2.f);
	pv++;
	pv->set(0, 0, EPS_S, 1.f, 0xffffffff, 0.f, 0.f);
	pv++;
	pv->set(float(width * 2), 0, EPS_S, 1.f, 0xffffffff, 2.f, 0.f);
	pv++;
	RCache.Vertex.Unlock(3, g_screen->vb_stride);
	RCache.set_Geometry(g_screen);
	RCache.set_Element(shader->E[0]);
	return offset;
}
}

void Configure(u32 width, u32 height)
{
	display_width = render_width = width;
	display_height = render_height = height;
	enabled = false;
	dlss.ReleaseFeature();
	if (!ps_r__upscaler)
		return;
	if (RImplementation.o.dx10_msaa)
	{
		Msg("! [UPSCALER] off: MSAA is on");
		return;
	}
	if (!RImplementation.o.ssfx_motionvectors)
	{
		Msg("! [UPSCALER] off: no motion vectors (Screen Space Shaders are not installed)");
		return;
	}
	string_path path;
	FS.update_path(path, "$app_data_root$", "");
	wchar_t cache_path[_MAX_PATH];
	MultiByteToWideChar(CP_ACP, 0, path, -1, cache_path, _MAX_PATH);
	u32 w, h;
	if (!dlss.Initialize(HW.pDevice, cache_path) || !dlss.OptimalSize(ps_r__upscaler, width, height, w, h) ||
		!dlss.Create(ps_r__upscaler, ps_r__upscaler_preset, w, h, width, height))
		return;
	render_width = w;
	render_height = h;
	enabled = true;
	evaluated_frame = u32(-1);
	// NVIDIA DLSS Programming Guide (3.8): mipBias = log2(renderWidth / displayWidth) - 1.0
	SSManager.SetSceneMipBias(log2f(float(w) / float(width)) - 1.f);
	s_resolve.create("upscaler_resolve");
	g_screen.create(FVF::F_TL, RCache.Vertex.Buffer(), RCache.QuadIB);
	t_scene_position.create("$user$upscaler_scene_position");
	t_scene_albedo.create("$user$upscaler_scene_albedo");
	t_scene_motion.create("$user$upscaler_scene_motion");
	static const char* const preset_names[] = { "default", "J", "K", "L", "M" };
	constexpr size_t preset_count = sizeof(preset_names) / sizeof(preset_names[0]);
	const char* preset_name = ps_r__upscaler_preset < preset_count ? preset_names[ps_r__upscaler_preset] : "default";
	Msg("[UPSCALER] DLSS %ux%u -> %ux%u (preset %s)", w, h, width, height, preset_name);
}

void ReleaseFeature()
{
	dlss.ReleaseFeature();
	s_resolve.destroy();
	g_screen.destroy();
	t_scene_position.destroy();
	t_scene_albedo.destroy();
	t_scene_motion.destroy();
	enabled = false;
}

void Shutdown()
{
	ReleaseFeature();
	dlss.Shutdown();
}

bool Enabled() { return enabled; }
u32 RenderWidth() { return render_width; }
u32 RenderHeight() { return render_height; }
u32 DisplayWidth() { return display_width; }
u32 DisplayHeight() { return display_height; }

u32 StreamingHeight(u32 height)
{
	return enabled && RImplementation.Target == RImplementation.TargetMain ? display_height : height;
}

bool Activate(CRenderTarget& target, bool main)
{
	if (main && target.upscaler_post && evaluated_frame != Device.dwFrame)
	{
		SwapTwins(target);
		target.upscaler_post = false;
	}
	const bool post = main && target.upscaler_post;
	SSManager.UseSceneMipBias(enabled && main && !post);
	return post;
}

void Jitter(Fmatrix& projection, Fmatrix& projection_hud)
{
	if (!enabled)
		return;
	if (jitter_frame != Device.dwFrame)
		NextJitter();
	AddJitter(projection, clip_jitter);
	AddJitter(projection_hud, clip_jitter);
}

void ApplyPreviousJitter()
{
	if (!enabled)
		return;
	if (jitter_frame != Device.dwFrame)
		NextJitter();
	// SetMatrices() -> Device.prepare_matrices() resets mProject_prev to unjittered matrices_previous[0].mProject.
	// Re-apply clip_jitter_previous here so world MVs match NVSDK_NGX_DLSS_Feature_Flags_MVJittered.
	Device.mProject_prev = Device.matrices_previous[0].mProject;
	AddJitter(Device.mProject_prev, clip_jitter_previous);
	Device.m_pRender->SetCacheXform_prev(Device.mView_prev, Device.mProject_prev);
	// mProjectHud_prev is rebuilt once per frame in on_idle(); guard so repeat SetActive() calls never double-jitter it.
	if (hud_prev_jitter_frame != Device.dwFrame)
	{
		hud_prev_jitter_frame = Device.dwFrame;
		AddJitter(Device.mProjectHud_prev, clip_jitter_previous);
	}
}

void Evaluate(CRenderTarget& target, bool copy_position_history)
{
	if (!enabled || &target != RImplementation.TargetMain)
		return;
	PIX_EVENT(upscale);
	if (copy_position_history)
		HW.pContext->CopyResource(target.rt_ssfx_prevPos->pSurface, target.rt_Position->pSurface);
	if (!t_scene_position->surface_is(target.rt_Position->pSurface))
		t_scene_position->surface_set(target.rt_Position->pSurface);
	if (!t_scene_albedo->surface_is(target.rt_Color->pSurface))
		t_scene_albedo->surface_set(target.rt_Color->pSurface);
	if (!t_scene_motion->surface_is(target.rt_ssfx_motion_vectors->pSurface))
		t_scene_motion->surface_set(target.rt_ssfx_motion_vectors->pSurface);

	Dlss::Frame frame = {};
	frame.color = target.rt_Generic_0->pSurface;
	frame.depth = target.rt_baseZB->pSurface;
	frame.motion = target.rt_ssfx_motion_vectors->pSurface;
	frame.jitter_x = jitter_x;
	frame.jitter_y = jitter_y;
	frame.delta_ms = Device.fTimeDelta * 1000.f;
	// history holds the previous frame only when that frame was upscaled too (not across menus or loading)
	frame.reset = evaluated_frame + 1 != Device.dwFrame || Device.camera_cut;
	SwapTwins(target);
	frame.output = target.rt_Generic_0->pSurface;
	if (!dlss.Evaluate(frame))
	{
		Msg("! [UPSCALER] off after a failed evaluation");
		// the main thread runs these before the next frame's update; the reset must not run beside rendering
		xrCriticalSectionGuard guard(&Device.seqParallelBeforRenderCS);
		Device.seqParallelBeforRender.push_back(xr_delegate<void()>(&TurnOff));
	}
	evaluated_frame = Device.dwFrame;
	// the post stage holds until the next frame: display size, plain matrices, the swapchain targets
	target.upscaler_post = true;
	target.SetActive(true);

	// the display-size G-buffer (depth, position, albedo, motion) for the passes that test against or read the scene;
	// the albedo target becomes the final image at the end of the frame, as without the upscaler
	HW.pContext->ClearDepthStencilView(HW.pBaseZB, D3D_CLEAR_DEPTH | D3D_CLEAR_STENCIL, 1.f, 0);
	target.u_setrt(target.rt_Position, target.rt_Color, target.rt_ssfx_motion_vectors, HW.pBaseZB);
	const u32 offset = Draw(s_resolve, display_width, display_height);
	RCache.set_c("upscaler_scale", float(render_width) / float(display_width), float(render_height) / float(display_height), jitter_x, jitter_y);
	RCache.set_c("upscaler_mv_jitter", (clip_jitter.x - clip_jitter_previous.x) * 0.5f, -(clip_jitter.y - clip_jitter_previous.y) * 0.5f,
		float(render_width - 1), float(render_height - 1));
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 3, 0, 1);
}
}
