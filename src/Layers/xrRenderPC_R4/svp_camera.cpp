#include "stdafx.h"
#include "svp_lens_projection.h"
#include "../../xrEngine/igame_persistent.h"
#include "../../xrEngine/svp_gameplay_cvars.h"
#include "svp_camera.h"
#include "svp_optics.h"
#include "svp_camera_debug.h"
#include "svp_camera_tracking.h"
#include "svp_physical_optics.h"
#include "svp_reference_entrance_policy.h"

static bool svp_rigid_camera_basis(Fmatrix& camera, const Fmatrix& main_eye, const Fvector& eyepiece, const Fvector& objective,
	const char*& forward_lane, const char*& basis_lane, bool& flipped)
{
	const Fvector raw_right = camera.i;
	Fvector forward = camera.k;
	bool main_fallback = false;
	forward_lane = "camera";

	if (!_valid(camera.c))
	{
		camera = main_eye;
		forward = camera.k;
		forward_lane = "main-eye";
		main_fallback = true;
	}
	else if (!_valid(forward) || forward.square_magnitude() <= EPS_S)
	{
		forward.sub(objective, eyepiece);
		if (_valid(forward) && forward.square_magnitude() > EPS_S)
			forward_lane = "optic-axis";
		else
		{
			camera = main_eye;
			forward = camera.k;
			forward_lane = "main-eye";
			main_fallback = true;
		}
	}
	forward.normalize_safe();

	Fvector projection;
	projection.set(forward);
	projection.mul(camera.j.dotproduct(forward));
	Fvector up;
	up.sub(camera.j, projection);
	Fvector right;
	if (_valid(up) && up.square_magnitude() > EPS_S)
	{
		up.normalize_safe();
		right.crossproduct(up, forward);
		right.normalize_safe();
		up.crossproduct(forward, right);
		up.normalize_safe();
		basis_lane = "up";
	}
	else
	{
		projection.set(forward);
		projection.mul(camera.i.dotproduct(forward));
		right.sub(camera.i, projection);
		if (_valid(right) && right.square_magnitude() > EPS_S)
		{
			right.normalize_safe();
			up.crossproduct(forward, right);
			up.normalize_safe();
			basis_lane = "right";
		}
		else
		{
			Fvector seed;
			_abs(forward.y) < 0.9f ? seed.set(0.f, 1.f, 0.f) : seed.set(1.f, 0.f, 0.f);
			right.crossproduct(seed, forward);
			right.normalize_safe();
			up.crossproduct(forward, right);
			up.normalize_safe();
			basis_lane = "world";
		}
	}

	Fvector raw_right_unit = raw_right;
	raw_right_unit.normalize_safe();
	flipped = _valid(raw_right_unit) && raw_right_unit.square_magnitude() > EPS_S && raw_right_unit.dotproduct(right) < 0.f;
	const Fvector position = camera.c;
	camera.set(right, up, forward, position);
	return main_fallback;
}

// F8: svp_cam_pos in the HUD frame at full precision, written with it, for the objective HUD view
Fvector g_svp_cam_pos_hud = {};

// the eye-perspective weapon view in the HUD frame: the eyepiece basis at the scope camera, moved by the
// eye's lateral offset in the eyepiece, with its principal point on that offset
void svp_objective_hud_view(const Fmatrix& camera_project, const Fvector& camera_pos_hud, Fmatrix& view, Fmatrix& projection)
{
	const auto& vp = Device.m_SecondViewport;
	Fmatrix eye, ocular_inverse, camera;
	eye.invert(Device.mViewHud);
	ocular_inverse.invert(vp.eyepiece.m_W);
	camera = vp.eyepiece.m_W;
	camera.c = camera_pos_hud;
	Fvector eye_local;
	ocular_inverse.transform_tiny(eye_local, eye.c);
	camera.c.mad(vp.eyepiece.m_W.i, eye_local.x);
	camera.c.mad(vp.eyepiece.m_W.j, eye_local.y);
	view.invert(camera);
	projection = camera_project;
	projection._31 = eye_local.x / vp.eyepiece.radius;
	projection._32 = eye_local.y / vp.eyepiece.radius;
}

// this frame's posed weapon list, measured before the camera is published (svp_hud_latch.cpp, svp_reflex.cpp)
extern float svp_hud_clipon_extent(CDSGraphManager& graph);
extern float svp_hud_near_clearance(
	CDSGraphManager& graph, const Fmatrix& view, const Fmatrix& project, float measure_front, u32& measured_bones, u32& axis_bones);
extern float svp_hybrid_reflex_front(const Fmatrix& view);

// pip build the SVP camera (fills Device.matrices[1]) from the captured lens + the weapon
// zoom factor, called after the lens derives so TargetSVP->SetActive reads it ready
bool svpCamera()
{
	// the published zoom is raise transient free, unset falls back to the shader constant
	const float zoom_src = (Device.m_SecondViewport.svp_zoom_pub > 1.f) ? Device.m_SecondViewport.svp_zoom_pub
																		: g_pGamePersistent->m_pGShaderConstants->hud_params.y;
	// Decode authored zoom factors; optical field is independent of display FOV.
	float svp_fov = svp_factor_to_fov(zoom_src, 1.f);
	float _, fov, fNearPlane, fFarPlane;
	Device.matrices[0].mProject.decompose_projection(fov, _, fNearPlane, fFarPlane);
	// A steady weapon reference decodes magnification without camera recoil/Inspect.
	const float aim_fov_pub = Device.m_SecondViewport.svp_aim_fov;
	const float fov_aim = (aim_fov_pub > 1.f) ? deg2rad(aim_fov_pub) : fov;

	// a zoom-0 tube sight (1x thermal/nv) has no zoom fov and re-images at 1x, the near-0 value
	// would also blow up the vFov/offset tan() math, the floor sits under the highest ladder mag
	const float fov_floor = 0.5f * SVP_ZOOM_BASE_FOV / SVP_MAG_LIMIT;
	if (svp_fov < fov_floor)
		svp_fov = rad2deg(fov_aim);

	auto& params = Device.m_SecondViewport;
	const u32 camera_session = params.GetSVPSession();
	const float apparentTangent = _max(svp_lens_apparent_tangent(), EPS);
	// Reference and Classic share the same optical field.
	const bool referenceEffects = RImplementation.TargetMain && RImplementation.TargetMain->scope_reference_prepare_capture();
	const float pupil_parity = params.RenderOpticConfig().pupil_parity;

	// F8: the optics run in the HUD frame of the captured lens; only the finished camera goes to world
	Fmatrix eyeW0;
	eyeW0.invert(Device.mViewHud);

	// the magnification of the scope (1X 4X etc)
	float scope_magnification = fov_aim / deg2rad(svp_fov);

	const bool flat_optic = svp_flat_window();
	// Lens UV owns the reticle chart: display FOV, camera distance, Inspect and
	// HUD placement only change where the reticle is rasterized. The ratio remains a compatibility conversion for bitmap reticle shaders;
	// it uses the fixed authored zoom base, never the player's display FOV.
	const float ratio_magnification = tanf(deg2rad(SVP_ZOOM_BASE_FOV) * .5f) / apparentTangent;

	// magnification ceiling, the optic's authored config max zoom (hud_fov_params.x, the same source
	// as g_pip_scope_max_mag), held through section churn so a flip cannot push the mag past the optic
	scope_magnification = svp_clamp_magnification(scope_magnification, fov_aim);

	svp_camera_ratio_log(ratio_magnification, apparentTangent, referenceEffects);

	// expose engine magnification so the shader has a curMag with no 3DSS config
	extern float g_pip_scope_magnification;
	extern float g_pip_scope_min_mag;
	extern float g_pip_scope_max_mag;
	extern float g_pip_scope_ratio;
	// Optical zoom is capped above. Capping the lens field by screen-size
	// magnification would reintroduce presentation-dependent reticle scaling.

	if (svp_fov > EPS)
	{
		g_pip_scope_magnification = scope_magnification;
		g_pip_scope_ratio = ratio_magnification;
		// min/max mag for variable reticles (fixed scope: x == y)
		float config_max, config_min;
		svp_config_magnification_bounds(fov_aim, config_max, config_min);
		g_pip_scope_max_mag = (config_max > 0.f) ? config_max : scope_magnification;
		g_pip_scope_min_mag = (config_min > 0.f) ? config_min : scope_magnification;
	}
	params.svp_mag = _max(g_pip_scope_magnification, 0.f);

	SSvpEyeSample eye_sample;
	if (scope_svp_enabled >= 2 && params.IsSVPActive())
		eye_sample = svp_update_eye_sample(Device.mViewHud);

	// The world image fills the lens at its true magnification: the field follows the lens's on-screen
	// angle, so ADS closeness and HUD placement change how much world the glass shows, never its scale.
	// The reticle keeps the authored lens chart, so it stays the same part of the glass (svp_reticle_scale).
	const float chartTangent = SvpLensProjection::ImageTangent(apparentTangent, scope_magnification);
	float imageTangent = chartTangent;
	if (params.eyepiece.radius > EPS)
	{
		Fvector lensView;
		Device.mViewHud.transform_tiny(lensView, params.eyepiece.m_W.c);
		if (lensView.z > EPS)
			imageTangent = SvpLensProjection::ImageTangent(
				params.eyepiece.radius / lensView.z * Device.matrices[0].mProjectHud._22 * tanf(fov_aim * .5f), scope_magnification);
	}
	const float vFov = 2.f * atanf(imageTangent);

	auto near_plane = fNearPlane;
	auto m_W_svpcam = params.eyepiece.m_W;
	params.svp_camera_domain = CSecondVPParams::camera_main_eye;
	Fvector2 principal_ndc = {};
	Fvector registration_eye_local = {};
	Fvector registration_objective_local = {};
	SvpPhysicalOptics::ObjectiveRegistration objective_registration;
	float near_min_axial = 0.f;
	bool near_manual = false;
	bool near_fresh = false;
	bool entrance_enabled = false; // the objective registers its axis on the eyepiece chart
	u32 hud_min_bones = 0;
	u32 hud_axis_skip = 0;
	// True PiP falls back to the main eye until a valid objective is available
	if (scope_svp_enabled >= 2)
	{
		m_W_svpcam.c.set(eyeW0.c);
		params.svp_camera_domain = CSecondVPParams::camera_main_eye;
		Fvector ax;
		ax.set(params.eyepiece.m_W.k);
		ax.normalize_safe();
		Fvector objective_delta;
		objective_delta.sub(params.objective.m_W.c, params.eyepiece.m_W.c);
		const float front_use_lens = objective_delta.dotproduct(ax);
		float front_use = front_use_lens;
		// a clip-on ahead of the objective owns the entrance, the camera clears its far face
		params.svp_clipon_axial = svp_hud_clipon_extent(RImplementation.GMBase);
		params.svp_hud_extent_frame = Device.dwFrame;
		params.svp_hud_extent_session = camera_session;
		if (SvpReferenceCapture::UseInferredClipOn(referenceEffects, ps_r__svp_clipon != 0, params.svp_clipon_axial, front_use))
			front_use = params.svp_clipon_axial + R_VIEWPORT_NEAR;
		params.svp_front_use_m = (_valid(front_use) && front_use > EPS) ? front_use : 0.f;
		if (params.svp_front_use_m > EPS)
		{
			m_W_svpcam.c.set(params.objective.m_W.c);
			// the camera slides up the axis when the entrance sits past the objective lens
			if (front_use > front_use_lens + EPS)
				m_W_svpcam.c.mad(ax, front_use - front_use_lens);
			params.svp_camera_domain = CSecondVPParams::camera_objective;

			// an uncoupled display panel holds its principal point, the image never rides the eye
			if (!flat_optic && svp_optic_eye_coupled() && params.objective.radius > EPS)
			{
				Fmatrix eyepiece_inverse;
				if (_valid(params.eyepiece.m_W.i) && _valid(params.eyepiece.m_W.j) && _valid(params.eyepiece.m_W.k) &&
					_valid(params.eyepiece.m_W.c) && eyepiece_inverse.invert_b(params.eyepiece.m_W))
				{
					eyepiece_inverse.transform_tiny(registration_eye_local, eyeW0.c);
					eyepiece_inverse.transform_tiny(registration_objective_local, params.objective.m_W.c);
					objective_registration = SvpPhysicalOptics::MapObjectiveAxisToEyepiece(
						{ registration_eye_local.x, registration_eye_local.y, registration_eye_local.z },
						{ 0.f, 0.f, registration_objective_local.z }, { params.eyepiece.radius, params.eyepiece.radius });
					if (objective_registration.valid)
					{
						principal_ndc.set(objective_registration.principal.x, objective_registration.principal.y);
						entrance_enabled = true;
					}
				}
			}
		}
	}

	if (scope_svp_enabled >= 2)
	{
		const Fmatrix raw_basis = m_W_svpcam;
		const char* forward_lane;
		const char* basis_lane;
		bool flipped;
		const bool main_fallback =
			svp_rigid_camera_basis(m_W_svpcam, eyeW0, params.eyepiece.m_W.c, params.objective.m_W.c, forward_lane, basis_lane, flipped);
		if (main_fallback)
		{
			near_plane = fNearPlane;
			params.svp_camera_domain = CSecondVPParams::camera_main_eye;
			params.svp_front_use_m = 0.f;
			entrance_enabled = false;
			principal_ndc.set(0.f, 0.f);
			objective_registration = {};
		}

		svp_camera_basis_log(raw_basis, m_W_svpcam, forward_lane, basis_lane, flipped, main_fallback, camera_session);
	}

	// Aligning to view-up is optional. Raw mode keeps the camera, aperture and
	// reticle in the same weapon-relative eyepiece frame.
	if (ps_r__svp_roll_stabilize)
	{
		Fvector fwd, wup, right, up;
		fwd.set(m_W_svpcam.k.x, m_W_svpcam.k.y, m_W_svpcam.k.z);
		fwd.normalize();
		wup.set(Device.vCameraTop.x, Device.vCameraTop.y, Device.vCameraTop.z);
		right.crossproduct(wup, fwd);
		if (right.magnitude() > EPS_S)
		{
			right.normalize();
			up.crossproduct(fwd, right);
			up.normalize();
			m_W_svpcam.i.set(right);
			m_W_svpcam.j.set(up);
			m_W_svpcam.k.set(fwd);
		}
	}

	svp_camera_orient_log(m_W_svpcam);

	// the objective near plane from this frame's weapon, measured through the view the weapon drains with;
	// a sensor display drains no weapon, so it keeps the floor
	params.svp_hybrid_front = -1.f;
	if (params.svp_camera_domain == CSecondVPParams::camera_objective && !svp_optic_eye_coupled())
		near_plane = svp_auto_near(fNearPlane, 0.f, -1.f, near_manual);
	else if (params.svp_camera_domain == CSecondVPParams::camera_objective)
	{
		Fmatrix cone_project = Fmatrix().build_projection(vFov, 1.f, fNearPlane, fFarPlane);
		if (entrance_enabled)
		{
			cone_project._31 += principal_ndc.x;
			cone_project._32 += principal_ndc.y;
		}
		Fmatrix cone_view;
		svp_objective_hud_view(Fmatrix(cone_project), m_W_svpcam.c, cone_view, cone_project);
		// the measure runs from the camera plane, a clip-on front sits past the objective
		const float tube = params.objective.m_W.c.distance_to(params.eyepiece.m_W.c);
		near_min_axial = svp_hud_near_clearance(RImplementation.GMBase, cone_view, cone_project, _max(tube, params.svp_front_use_m),
			hud_min_bones, hud_axis_skip);
		params.svp_hybrid_front = svp_hybrid_reflex_front(cone_view);
		near_plane = svp_auto_near(fNearPlane, near_min_axial, params.svp_hybrid_front, near_manual);
		near_fresh = true;
	}

	// a non-square SVP keeps the horizontal window subtense at vFov, the vertical follows the aspect
	auto svp_proj = Fmatrix().build_projection(vFov, 1.f, near_plane, fFarPlane);
	// Place the objective axis on its physical eyepiece chart point
	if (entrance_enabled)
	{
		svp_proj._31 += principal_ndc.x;
		svp_proj._32 += principal_ndc.y;
	}

	// the held dbg radius keeps the lines through a culled weapon, it zeroes on unscope
	if (scope_debug >= 2 && (params.eyepiece.radius > EPS || params.dbg_eyepiece_r > EPS))
		debug_scope(m_W_svpcam, svp_proj);

	// the SVP renders the world, so its camera is stored in world space
	const Fmatrix m_W_svpcam_world = Device.hud_frame_to_world(m_W_svpcam);
	Device.matrices[1].mView.invert(m_W_svpcam_world);
	Device.matrices[1].mProject = svp_proj;
	Device.matrices[1].mProjectHud = svp_proj;

	// pip cache the SVP scene constants for the defocus bind and later SVP passes (render thread,
	// written then read the same frame). svp_fov is radians from the projection, the basis is the camera world
	if (params.IsSVPActive() && params.GetSVPSession() == camera_session)
	{
		auto& vp = Device.m_SecondViewport;
		float aspect;
		Device.matrices[1].mProject.decompose_projection(vp.svp_fov, aspect, vp.svp_near, vp.svp_far);
		vp.svp_reticle_scale = chartTangent / imageTangent;
		vp.svp_cam_pos = m_W_svpcam_world.c;
		g_svp_cam_pos_hud = m_W_svpcam.c;
		vp.svp_right = m_W_svpcam.i;
		vp.svp_up = m_W_svpcam.j;
		vp.svp_fwd = m_W_svpcam.k;
		vp.svp_camera_session = camera_session;
		vp.svp_camera_frame = Device.dwFrame;
	}

	svp_camera_diagnostics({ scope_magnification, m_W_svpcam, eyeW0.c, principal_ndc, eye_sample, objective_registration,
		registration_eye_local, registration_objective_local, entrance_enabled, pupil_parity, near_plane, near_min_axial, near_manual,
		near_fresh, hud_min_bones, hud_axis_skip, camera_session, fNearPlane });

	return svp_camera_history(params, camera_session, entrance_enabled, referenceEffects);
}
