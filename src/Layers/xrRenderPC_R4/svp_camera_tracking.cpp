#include "stdafx.h"
#include "../../xrEngine/igame_persistent.h"
#include "../../xrEngine/svp_gameplay_cvars.h"
#include "svp_camera_tracking.h"

LPCSTR svp_camera_domain_name(CSecondVPParams::ECameraDomain domain)
{
	switch (domain)
	{
	case CSecondVPParams::camera_main_eye:
		return "main-eye";
	case CSecondVPParams::camera_objective:
		return "objective";
	default:
		return "unknown";
	}
}

// objective near plane, r__svp_near above zero is a manual override, otherwise the nearest weapon extent
// the scope sees this frame (min_axial: -1 nothing ahead so the cap is safe, 0 reaches the plane so only the
// floor is) bounded by an engaged hybrid's reflex front so the plane never clips the capture
float svp_auto_near(float cap, float min_axial, float hybrid_front, bool& out_manual)
{
	out_manual = (ps_r__svp_near > 0.f);
	if (out_manual)
		return ps_r__svp_near;
	if (!(cap > R_VIEWPORT_NEAR))
		return R_VIEWPORT_NEAR;
	float target = (min_axial < 0.f) ? cap : _max(min_axial, (float)R_VIEWPORT_NEAR);
	if (hybrid_front >= 0.f)
		target = _min(target, _max(hybrid_front, (float)R_VIEWPORT_NEAR));
	clamp(target, (float)R_VIEWPORT_NEAR, cap);
	return target;
}

// pip the camera history follows the optic publication (its generation) and the physical inputs
void svp_epoch_update(float lens_radius, CSecondVPParams& params)
{
	struct SCameraInputs
	{
		Fvector4 offset = {};
		float objective_mm = 0.f;
		float eye_relief_low_mm = 0.f;
		float eye_relief_high_mm = 0.f;
		float exit_pupil_low_mm = 0.f;
		float exit_pupil_high_mm = 0.f;
	};
	const auto& optic_config = params.RenderOpticConfig();
	SCameraInputs current;
	current.offset = params.svp_opt_offset;
	current.objective_mm = params.svp_opt_obj_mm;
	current.eye_relief_low_mm = optic_config.eye_relief_low_mm;
	current.eye_relief_high_mm = optic_config.eye_relief_high_mm;
	current.exit_pupil_low_mm = optic_config.exit_pupil_low_mm;
	current.exit_pupil_high_mm = optic_config.exit_pupil_high_mm;
	static bool s_have_prev = false;
	static bool s_prev_typed = false;
	static u32 s_prev_generation = 0;
	static float s_prev_r = 0.f;
	static SCameraInputs s_prev_inputs;
	static u32 s_camera_epoch = 0;
	if (lens_radius <= EPS)
		return;
	const bool have_prev = s_have_prev;
	auto differs = [](float a, float b, float epsilon)
	{
		return !_valid(a) || !_valid(b) || _abs(a - b) > epsilon;
	};
	const bool input_change = have_prev &&
		(differs(current.offset.x, s_prev_inputs.offset.x, 0.0001f) || differs(current.offset.y, s_prev_inputs.offset.y, 0.0001f) ||
			differs(current.offset.z, s_prev_inputs.offset.z, 0.0001f) || differs(current.offset.w, s_prev_inputs.offset.w, 0.0001f) ||
			differs(current.objective_mm, s_prev_inputs.objective_mm, 0.01f) ||
			differs(current.eye_relief_low_mm, s_prev_inputs.eye_relief_low_mm, 0.01f) ||
			differs(current.eye_relief_high_mm, s_prev_inputs.eye_relief_high_mm, 0.01f) ||
			differs(current.exit_pupil_low_mm, s_prev_inputs.exit_pupil_low_mm, 0.01f) ||
			differs(current.exit_pupil_high_mm, s_prev_inputs.exit_pupil_high_mm, 0.01f));
	const bool optic_change_now =
		have_prev && (optic_config.typed_route != s_prev_typed || optic_config.generation != s_prev_generation);
	if (optic_change_now || input_change)
	{
		++s_camera_epoch;
		if (ps_r__svp_cop_diag)
			PipMsg("[SVP-EPOCH] camera=%u reason=%s gen=%u weapon=%u r %.2f->%.2fcm", s_camera_epoch,
				optic_change_now ? "identity" : "inputs", optic_config.generation, optic_config.weapon_id, s_prev_r * 100.f,
				lens_radius * 100.f);
	}
	s_have_prev = true;
	s_prev_typed = optic_config.typed_route;
	s_prev_generation = optic_config.generation;
	s_prev_r = lens_radius;
	s_prev_inputs = current;
	params.svp_camera_epoch = s_camera_epoch;
}

bool svp_camera_history(const CSecondVPParams& params, u32 camera_session, bool entrance_enabled, bool referenceEffects)
{
	static bool s_camera_valid = false;
	static bool s_reference_camera = false;
	static u32 s_camera_frame = u32(-1);
	static u32 s_camera_session = 0;
	static u32 s_camera_epoch = 0;
	static CSecondVPParams::ECameraDomain s_camera_domain = CSecondVPParams::camera_main_eye;
	static bool s_camera_entrance = false;
	const bool first_camera = !s_camera_valid;
	const bool frame_gap = s_camera_valid && Device.dwFrame != s_camera_frame + 1;
	const bool session_change = s_camera_valid && camera_session != s_camera_session;
	const bool epoch_change = s_camera_valid && params.svp_camera_epoch != s_camera_epoch;
	const bool domain_change = s_camera_valid && params.svp_camera_domain != s_camera_domain;
	const bool ray_change = s_camera_valid && entrance_enabled != s_camera_entrance;
	const bool history_reset = first_camera || frame_gap || session_change || epoch_change || domain_change || ray_change ||
		referenceEffects != s_reference_camera;
	if (history_reset)
	{
		if (ps_r__svp_cop_diag)
		{
			LPCSTR reason = first_camera
				? "initial"
				: (session_change ? "session"
								  : (frame_gap ? "gap"
											   : (epoch_change ? "camera"
															   : (domain_change ? "domain" : (ray_change ? "ray" : "reference-effects")))));
			PipMsg("[SVP-CAM] history=reset reason=%s previous=%s current=%s frame=%u session=%u", reason,
				svp_camera_domain_name(s_camera_domain), svp_camera_domain_name(params.svp_camera_domain), Device.dwFrame, camera_session);
		}
	}
	s_camera_valid = true;
	s_reference_camera = referenceEffects;
	s_camera_frame = Device.dwFrame;
	s_camera_session = camera_session;
	s_camera_epoch = params.svp_camera_epoch;
	s_camera_domain = params.svp_camera_domain;
	s_camera_entrance = entrance_enabled;
	return history_reset;
}

// the optic's configured zoom bounds (hud_fov_params x = max, y = min factor) as magnifications at the
// aim fov, 0 when unset; the 75-base bounds rescale to the aim fov, authored mins are 75-base too, only the
// optical-model min already rides the aim fov and passes through
void svp_config_magnification_bounds(float fov_aim, float& max_mag, float& min_mag)
{
	const Fvector4& fovp = g_pGamePersistent->m_pGShaderConstants->hud_fov_params;
	const float fscale = rad2deg(fov_aim) / SVP_ZOOM_BASE_FOV;
	const float yscale = (_abs(fovp.y - fovp.x) < 0.01f || Device.m_SecondViewport.svp_min_75base) ? fscale : 1.f;
	max_mag = (fovp.x > EPS) ? fov_aim / deg2rad(svp_factor_to_fov(fovp.x, fscale)) : 0.f;
	min_mag = (fovp.y > EPS) ? fov_aim / deg2rad(svp_factor_to_fov(fovp.y, yscale)) : 0.f;
}

float svp_clamp_magnification(float scope_magnification, float fov_aim)
{
	float cfg_max, cfg_min;
	svp_config_magnification_bounds(fov_aim, cfg_max, cfg_min);
	static float s_mag_ceiling = 0.f;
	static u32 s_ceiling_frame = 0;
	if (Device.dwFrame != s_ceiling_frame + 1)
		s_mag_ceiling = 0.f; // session gap drops the hold
	s_ceiling_frame = Device.dwFrame;
	const float rot_c = g_pGamePersistent->m_pGShaderConstants->hud_params.x;
	if (cfg_max > EPS && rot_c > 0.999f)
		s_mag_ceiling = cfg_max; // latch the settled config max
	const float ceiling = (s_mag_ceiling > EPS) ? s_mag_ceiling : cfg_max;
	if (ceiling > EPS && scope_magnification > ceiling)
		scope_magnification = ceiling;
	return scope_magnification;
}
