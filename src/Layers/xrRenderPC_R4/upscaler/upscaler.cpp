#include "stdafx.h"
#include "upscaler.h"
#include "dlss.h"
#include "../svp_stats.h"
#include "../../xrRender/svp_console.h"
#include "../../xrRenderDX10/StateManager/dx10SamplerStateCache.h"
#include "../../../xrEngine/XR_IOConsole.h"
#include <algorithm>

namespace Upscaler
{
namespace
{
struct View
{
	// by input: [0] display colour, [1] HDR colour; the scope's Reference image is HDR
	Dlss::Feature features[2];
	u32 feature_frame[2] = { u32(-1), u32(-1) };
	bool enabled = false;
	u32 display_width = 0, display_height = 0;
	u32 render_width = 0, render_height = 0;
	// the input sizes the features accept per frame; the main view always renders its optimal size
	u32 min_width = 0, min_height = 0, max_width = 0, max_height = 0;
	u32 optimal_width = 0, optimal_height = 0;
	// sub-pixel offset of this frame in render pixels (+y down) and in clip units, and the previous frame's clip offset
	u32 jitter_frame = u32(-1), jitter_index = 0;
	float jitter_x = 0.f, jitter_y = 0.f;
	Fvector2 clip_jitter = {}, clip_jitter_previous = {};
	// the frame the view entered its post stage
	u32 post_frame = u32(-1);
};

Dlss dlss;
// indexed like Device.matrices: 0 the main view, 1 the scope
View views[2];
View& main_view = views[0];
View& scope_view = views[1];
// mProjectHud_prev before any view's jitter, rebuilt once per frame in on_idle()
Fmatrix hud_prev_plain;
u32 hud_prev_frame = u32(-1);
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

void NextJitter(View& v)
{
	if (v.jitter_frame == Device.dwFrame)
		return;
	v.jitter_frame = Device.dwFrame;
	v.clip_jitter_previous = v.clip_jitter;
	// Halton(2,3) with 8 phases per display pixel that one render pixel covers (DLSS programming guide)
	const float ratio = float(v.display_width) / float(v.render_width);
	const u32 phases = u32(ceilf(8.f * ratio * ratio));
	const u32 index = v.jitter_index++ % phases + 1;
	v.jitter_x = Halton(index, 2) - 0.5f;
	v.jitter_y = Halton(index, 3) - 0.5f;
	v.clip_jitter.set(2.f * v.jitter_x / float(v.render_width), -2.f * v.jitter_y / float(v.render_height));
}

bool Size(View& v, u32 width, u32 height)
{
	v.display_width = width;
	v.display_height = height;
	if (!dlss.OptimalSize(ps_r__upscaler, width, height, v.render_width, v.render_height))
	{
		v.render_width = width;
		v.render_height = height;
		return false;
	}
	return true;
}

void Release(View& v)
{
	for (auto& feature : v.features)
		dlss.Release(feature);
	v.feature_frame[0] = v.feature_frame[1] = u32(-1);
	v.enabled = false;
}

// The view's colour into output through its feature `slot` (main view: HDR colour; scope: the Reference image). Configure
// creates every feature a view uses: creation stalls the frame for ~150 ms.
bool Evaluate(View& v, ID3D11Resource* color, ID3D11Resource* depth, ID3D11Resource* motion, ID3D11Resource* output, bool slot)
{
	Dlss::Feature& feature = v.features[slot];
	if (!feature.handle)
	{
		Msg("! [UPSCALER] no DLSS feature %u", unsigned(slot));
		return false;
	}
	Dlss::Frame frame = {};
	frame.render_width = v.render_width;
	frame.render_height = v.render_height;
	frame.color = color;
	frame.depth = depth;
	frame.motion = motion;
	frame.output = output;
	frame.jitter_x = v.jitter_x;
	frame.jitter_y = v.jitter_y;
	frame.delta_ms = Device.fTimeDelta * 1000.f;
	// history holds the previous frame only when that frame was upscaled too (not across menus, loading or a lowered scope)
	frame.reset = v.feature_frame[slot] + 1 != Device.dwFrame || Device.camera_cut;
	v.feature_frame[slot] = Device.dwFrame;
	return dlss.Evaluate(feature, frame);
}

void TurnOff()
{
	ps_r__upscaler = 0;
	Console->Execute("vid_restart");
}

void Failed()
{
	Msg("! [UPSCALER] off after a failed evaluation");
	// the main thread runs these before the next frame's update; the reset must not run beside rendering
	xrCriticalSectionGuard guard(&Device.seqParallelBeforRenderCS);
	Device.seqParallelBeforRender.push_back(xr_delegate<void()>(&TurnOff));
}

// the post stage holds until the next frame: display size, plain matrices
void EnterPost(View& v, CRenderTarget& target)
{
	v.post_frame = Device.dwFrame;
	target.upscaler_post = true;
	target.SetActive(true);
}

void SwapTwins(CRenderTarget& target)
{
	for (auto& twin : target.upscaler_twins)
		twin.first->swap(*twin.second);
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

// The scope image is a square of half the display height, a little under a typical eyepiece's size on screen, so a lens
// magnifies it slightly and the largest at most 2x (the owner accepts that softening for the GPU time); DLSS's input floor is half its output, so a smaller image also
// lets the faster modes render fewer scope pixels. It never changes size in play: DLSS fixes its output size at creation. Each lens renders its own size below it (ConfigureScope). Both colours are
// created together, the scope image (display colour) and the Reference image (HDR): with PiP on, when the main view is
// configured; PiP switched on later creates them at its first scope target.
bool scope_features_tried = false;
void CreateScopeFeatures(u32 display_height)
{
	View& v = scope_view;
	scope_features_tried = true;
	const u32 side = (display_height / 2) & ~1u;
	v.display_width = v.display_height = side;
	if (!dlss.OptimalSize(ps_r__upscaler, side, side, v.optimal_width, v.optimal_height, &v.min_width, &v.min_height,
			&v.max_width, &v.max_height))
		return;
	v.render_width = v.optimal_width;
	v.render_height = v.optimal_height;
	const bool display_hdr = RImplementation.o.dx11_hdr10;
	for (const bool reference : { false, true })
		if (!v.features[reference].handle && !dlss.Create(v.features[reference], ps_r__upscaler, ps_r__upscaler_preset,
												 v.max_width, v.max_height, side, side, reference || display_hdr))
		{
			Release(v);
			return;
		}
	v.enabled = true;
	Msg("[UPSCALER] scope DLSS %ux%u, lens input %ux%u..%ux%u", side, side, v.min_width, v.min_height, v.max_width, v.max_height);
}
}

void Configure(u32 width, u32 height)
{
	Release(scope_view);
	Release(main_view);
	scope_features_tried = false;
	main_view.display_width = main_view.render_width = width;
	main_view.display_height = main_view.render_height = height;
	main_view.enabled = false;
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
	if (!dlss.Initialize(HW.pDevice, cache_path) || !Size(main_view, width, height))
		return;
	// the main feature is created here, so a failure leaves the upscaler off before the targets are sized
	const u32 w = main_view.render_width, h = main_view.render_height;
	const bool hdr = RImplementation.o.dx11_hdr10;
	if (!dlss.Create(main_view.features[hdr], ps_r__upscaler, ps_r__upscaler_preset, w, h, width, height, hdr))
	{
		main_view.render_width = width;
		main_view.render_height = height;
		return;
	}
	main_view.enabled = true;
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
	if (scope_svp_enabled)
		CreateScopeFeatures(height);
}

void ConfigureScope(u32 width, u32 height, u32& render_width, u32& render_height, u32& image_width, u32& image_height)
{
	if (!scope_features_tried && main_view.enabled)
		CreateScopeFeatures(main_view.display_height);
	if (!scope_view.enabled)
	{
		image_width = render_width = width;
		image_height = render_height = height;
		return;
	}
	// the lens's image side at the mode's scale, inside the range the features accept; the image keeps its fixed size
	const auto input = [](u32 side, u32 optimal, u32 display, u32 low, u32 high)
	{ return std::clamp(u32(float(side) * float(optimal) / float(display) + .5f), low, high); };
	const View& v = scope_view;
	scope_view.render_width = input(width, v.optimal_width, v.display_width, v.min_width, v.max_width);
	scope_view.render_height = input(width, v.optimal_height, v.display_height, v.min_height, v.max_height);
	render_width = scope_view.render_width;
	render_height = scope_view.render_height;
	image_width = scope_view.display_width;
	image_height = scope_view.display_height;
}

void ReleaseFeature()
{
	Release(scope_view);
	Release(main_view);
	s_resolve.destroy();
	g_screen.destroy();
	t_scene_position.destroy();
	t_scene_albedo.destroy();
	t_scene_motion.destroy();
}

void Shutdown()
{
	ReleaseFeature();
	dlss.Shutdown();
}

bool Enabled() { return main_view.enabled; }
bool ScopeEnabled() { return scope_view.enabled; }
u32 RenderWidth() { return main_view.render_width; }
u32 RenderHeight() { return main_view.render_height; }
u32 DisplayWidth() { return main_view.display_width; }
u32 DisplayHeight() { return main_view.display_height; }

u32 StreamingHeight(u32 height)
{
	const View& v = views[RImplementation.Target == RImplementation.TargetMain ? 0 : 1];
	return v.enabled ? v.display_height : height;
}

bool Activate(CRenderTarget& target, bool main)
{
	const View& v = views[main ? 0 : 1];
	if (target.upscaler_post && v.post_frame != Device.dwFrame)
	{
		if (main)
			SwapTwins(target);
		target.upscaler_post = false;
	}
	SSManager.UseSceneMipBias(v.enabled && !target.upscaler_post);
	return target.upscaler_post;
}

void Jitter(u32 view, Fmatrix& projection, Fmatrix& projection_hud)
{
	View& v = views[view];
	if (!v.enabled)
		return;
	NextJitter(v);
	AddJitter(projection, v.clip_jitter);
	AddJitter(projection_hud, v.clip_jitter);
}

void ApplyPreviousJitter(u32 view)
{
	View& v = views[view];
	if (!v.enabled)
		return;
	NextJitter(v);
	// SetMatrices() -> Device.prepare_matrices() resets mProject_prev to the unjittered matrices_previous[view].mProject.
	// Re-apply clip_jitter_previous here so world MVs match NVSDK_NGX_DLSS_Feature_Flags_MVJittered.
	Device.mProject_prev = Device.matrices_previous[view].mProject;
	AddJitter(Device.mProject_prev, v.clip_jitter_previous);
	Device.m_pRender->SetCacheXform_prev(Device.mView_prev, Device.mProject_prev);
	if (hud_prev_frame != Device.dwFrame)
	{
		hud_prev_frame = Device.dwFrame;
		hud_prev_plain = Device.mProjectHud_prev;
	}
	Device.mProjectHud_prev = hud_prev_plain;
	AddJitter(Device.mProjectHud_prev, v.clip_jitter_previous);
}

void EvaluateScope(CRenderTarget& target, ID3D11Resource* color, ID3D11Resource* output, bool reference)
{
	PIX_EVENT(upscale_scope);
	svp_stats::section_begin(svp_stats::SEC_D_UPSCALE);
	if (!Evaluate(scope_view, color, target.rt_baseZB->pSurface, target.rt_ssfx_motion_vectors->pSurface, output, reference))
		Failed();
	svp_stats::section_end(svp_stats::SEC_D_UPSCALE);
}

void BeginScopePost(CRenderTarget& target)
{
	EnterPost(scope_view, target);
}

void Evaluate(CRenderTarget& target, bool copy_position_history)
{
	if (!main_view.enabled || &target != RImplementation.TargetMain)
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

	// the scene-size inputs, before the twins trade them for the display-size targets
	ID3D11Resource* color = target.rt_Generic_0->pSurface;
	ID3D11Resource* depth = target.rt_baseZB->pSurface;
	ID3D11Resource* motion = target.rt_ssfx_motion_vectors->pSurface;
	SwapTwins(target);
	if (!Evaluate(main_view, color, depth, motion, target.rt_Generic_0->pSurface, RImplementation.o.dx11_hdr10))
		Failed();
	// the main view's post stage also returns to the swapchain targets
	EnterPost(main_view, target);

	// the display-size G-buffer (depth, position, albedo, motion) for the passes that test against or read the scene;
	// the albedo target becomes the final image at the end of the frame, as without the upscaler
	HW.pContext->ClearDepthStencilView(HW.pBaseZB, D3D_CLEAR_DEPTH | D3D_CLEAR_STENCIL, 1.f, 0);
	target.u_setrt(target.rt_Position, target.rt_Color, target.rt_ssfx_motion_vectors, HW.pBaseZB);
	const View& v = main_view;
	const u32 offset = Draw(s_resolve, v.display_width, v.display_height);
	RCache.set_c("upscaler_scale", float(v.render_width) / float(v.display_width), float(v.render_height) / float(v.display_height),
		v.jitter_x, v.jitter_y);
	RCache.set_c("upscaler_mv_jitter", (v.clip_jitter.x - v.clip_jitter_previous.x) * 0.5f,
		-(v.clip_jitter.y - v.clip_jitter_previous.y) * 0.5f, float(v.render_width - 1), float(v.render_height - 1));
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 3, 0, 1);
}
}
