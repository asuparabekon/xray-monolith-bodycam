#pragma once
#include "svp_optics.h"
#include "svp_physical_optics.h"

// svpCamera's result for the end-of-frame diagnostics; F8: the camera and main eye are in the lens's HUD frame
struct SSvpCameraDiagnostics
{
	float scope_magnification;
	const Fmatrix& m_W_svpcam;
	const Fvector& main_eye;
	const Fvector2& principal_ndc;
	const SSvpEyeSample& eye_sample;
	const SvpPhysicalOptics::ObjectiveRegistration& registration;
	const Fvector& registration_eye_local;
	const Fvector& registration_objective_local;
	bool entrance_enabled;
	float pupil_parity;
	float near_plane;
	float near_min_axial;
	bool near_manual;
	bool near_fresh;
	u32 hud_min_bones; // bones the near derive measured, 0 = whole-visual box path
	u32 hud_axis_skip; // bones excluded because the sight axis passes through their box
	u32 camera_session;
	float fNearPlane;
};

void debug_scope(Fmatrix scope_camera, const Fmatrix& projection);
void svp_camera_diagnostics(const SSvpCameraDiagnostics& frame);
// in-place svpCamera logs, each throttled and gated by its own cvar
void svp_camera_ratio_log(float ratio_magnification, float apparent_tangent, bool reference_effects);
void svp_camera_basis_log(const Fmatrix& raw, const Fmatrix& camera, const char* forward_lane, const char* basis_lane, bool flipped,
	bool main_fallback, u32 camera_session);
void svp_camera_orient_log(const Fmatrix& camera);
