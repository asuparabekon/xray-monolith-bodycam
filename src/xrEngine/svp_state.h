#ifndef svp_stateH
#define svp_stateH
#pragma once

#include <functional>
#include <atomic>
#include "../xrcore/xrSyncronize.h"

// the SVP (PiP second viewport) cross-thread data bus, logic publishes and render consumes by
// field name, device.h includes this just before CRenderDevice and aliases it back inside
class ENGINE_API CSecondVPParams //--#SM+#-- +SecondVP+
{
	std::atomic<bool> isActive{ false };
	std::atomic<u32> m_svp_session{ 0 };
	std::atomic<u8> frameDelay{ 2 }; // the second viewport renders every frameDelay-th frame (at least 2, every other frame); higher lowers its FPS

public:
	std::atomic<bool> isCamReady{ false }; // the second viewport camera (FOV, position, ...) is ready to render

	IC bool IsSVPActive() const { return isActive.load(std::memory_order_acquire); }
	IC u32 GetSVPSession() const { return m_svp_session.load(std::memory_order_acquire); }
	IC bool SnapshotExact(u32 frame, u32 session, u32 current) const { return frame == current && session == GetSVPSession(); }
	IC bool SnapshotRecent(u32 frame, u32 session, u32 current) const
	{
		const bool fresh = frame != u32(-1) && (frame == current || frame + 1 == current);
		return fresh && session == GetSVPSession();
	}
	void SetSVPActive(bool bState);
	bool IsSVPFrame();

	IC u8 GetSVPFrameDelay() const { return frameDelay.load(std::memory_order_relaxed); }
	void SetSVPFrameDelay(u8 iDelay)
	{
		clamp<u8>(iDelay, 2, u8(-1));
		frameDelay.store(iDelay, std::memory_order_relaxed);
	}

	// true PiP additions
	struct Lens
	{
		Fmatrix m_W;
		float radius;
	};
	enum ECameraDomain : u8
	{
		camera_main_eye,
		camera_objective
	};
	Lens eyepiece;
	Lens objective;
	Fvector3 w_ffp;
	Fvector3 w_sfp;
	// pip held lens radii for the debug overlays, cleared when the svp deactivates
	float dbg_eyepiece_r = 0.f;
	float dbg_objective_r = 0.f;

	// pip SVP scene constants refreshed at the svpCamera tail (render thread, written then read same frame)
	float svp_near = 0.f;
	float svp_far = 0.f;
	float svp_fov = 0.f;
	float svp_reticle_scale = 1.f; // authored lens-chart tangent over the capture's: reticles map lens UV through the chart
	Fvector svp_cam_pos = {};
	Fvector svp_up = {};
	Fvector svp_right = {};
	Fvector svp_fwd = {};
	float svp_front_use_m = 0.f; // signed eyepiece to objective distance used by true PiP
	ECameraDomain svp_camera_domain = camera_main_eye;
	u32 svp_camera_frame = u32(-1); // render frame that published matrices[1]
	u32 svp_camera_session = 0; // SVP session that published matrices[1]
	const void* svp_lens_root = nullptr;
	const void* svp_lens_visual = nullptr;
	const void* svp_lens_owner = nullptr;
	u32 svp_lens_frame = u32(-1);

	float svp_disc_px = 0.f; // pip on-screen eyepiece disc diameter (px), learned in the lens composite
	float svp_disc_applied = 0.f; // pip disc px the SVP target is sized to, locked at ADS-in so it never resizes mid-ADS
	float svp_panel_aspect = 1.f; // pip flat-panel lens W:H from the lens AABB (1 = round/square scope)

	// pip flat-panel on-screen quad for the binocular target brackets, plane half-extent world vectors
	// (logic projects them through the hud transform), the shader V-crop, and the active-panel flag
	Fvector svp_panel_ax_w = {}; // panel center -> width edge (svp ndc +x)
	Fvector svp_panel_ax_h = {}; // panel center -> height edge (svp ndc -y)
	float svp_panel_vcrop = 1.f; // svp_glass2.w flat-panel V-crop (1 = svp matches the panel)
	bool svp_panel_flat = false; // a reticle_type 8 flat window drives the svp this frame

	// pip this frame's weapon extents, measured by svpCamera from the posed HUD lists before it builds the
	// objective camera; the stamp names the frame and session they belong to
	float svp_clipon_axial = -1.f; // far extent of a body ahead of the objective (m), -1 = none
	float svp_hybrid_front = -1.f; // near extent of an engaged hybrid's capture reflex (m), -1 = none
	u32 svp_hud_extent_frame = u32(-1);
	u32 svp_hud_extent_session = 0;

	u32 svp_camera_epoch = 0; // pip camera input counter, leaves target and disc sizing untouched
	// pip resolved per-optic optics inputs, the bus fills these once at the lens derive so one
	// precedence and one eps gate govern every consumer instead of each re-reading the raw cvars
	Fvector4 svp_opt_offset = { 0.f, 0.f, 0.f, 0.f }; // xy lateral zw front/radius (eyepiece radii), authored_optics gated, 0 = none
	float svp_opt_obj_mm = 0.f; // objective clear aperture mm, the spec cvar then the authored w fallback, 0 = none
	float svp_zoom_pub = 0.f; // raise transient free zoom for the svp camera, 0 = unset falls back to hud_params.y
	float svp_shadow_gain = 0.f; // the lever throw's shadow, 0..1
	u32 svp_lever_ms = 0; // pip lever throw stamp, a click flip pulses the transition shadow for the throw
	// latched swing side unit vector for the crescent
	float svp_swing_x = 0.f;
	float svp_swing_y = 0.f;
	float svp_mag = 0.f; // current scope magnification for the zoom scaled trigger, 0 unknown
	float svp_aim_fov = 0.f; // optical reference FOV (deg): authored base or script-command calibration, 0 unset
	bool svp_min_75base = false; // pip the min zoom bound was computed in the 75 base so it rescales to the aim fov

	// pip optic identity stamped into the pose and sight records; generation alone names a publication
	struct OpticStamp
	{
		bool typed = false;
		bool valid = false;
		u32 generation = 0;
		bool Matches(const OpticStamp& other) const
		{
			return typed == other.typed && (!typed || (valid && other.valid && generation == other.generation));
		}
	};

	// logic flags a broken cheek weld while render owns the eye follower
	std::atomic<bool> svp_eye_tracking_suspended{ false };

	// pip logic publishes the complete weapon pose as one record
	struct WeaponPoseSnapshot
	{
		Fvector fire_ray_pos = {};
		Fvector fire_ray_dir = {};
		Fvector fire_ray_target = {};
		float fire_ray_zero = 0.f;
		bool fire_ray_target_valid = false;
		u16 weapon_id = u16(-1);
		OpticStamp optic;
		u32 frame = u32(-1);
		u32 session = 0;
		Fvector muzzle_pos = {};
		Fvector eye_ray_pos = {};
		Fvector eye_ray_dir = {};
		Fvector camera_pos = {};
		Fvector camera_right = {};
		Fvector camera_up = {};
		Fvector camera_forward = {};
	};

	// pip render publishes the complete sight line as one record
	struct SightSnapshot
	{
		Fvector position = {};
		Fvector direction = {};
		Fvector root_local_position = {};
		Fvector root_local_direction = {};
		u64 root_token = 0;
		u16 weapon_id = u16(-1);
		u8 root_role = 0;
		bool root_local_valid = false;
		float lens_radius = 0.f;
		OpticStamp optic;
		u32 frame = u32(-1);
		u32 session = 0;
	};

	struct FireTrace
	{
		Fvector pos;
		Fvector dir;
		u32 time_ms;
	};

	enum EOpticFieldType : u8
	{
		optic_type_integer,
		optic_type_number,
		optic_type_boolean,
		optic_type_string,
		optic_type_objective,
		optic_type_mode,
		optic_type_magnifications,
		optic_type_lane,
		optic_type_sources
	};

	enum EOpticFieldId : u8
	{
		optic_field_context_token,
		optic_field_context,
		optic_field_weapon,
		optic_field_weapon_id,
		optic_field_scope,
		optic_field_diagnostic_scope,
		optic_field_identity_source,
		optic_field_zoom_type,
		optic_field_profile_id,
		optic_field_spec_section,
		optic_field_model,
		optic_field_binding,
		optic_field_binding_section,
		optic_field_reticle_type,
		optic_field_hybrid_reflex,
		optic_field_objective_offset,
		optic_field_objective_mm,
		optic_field_middle_grey,
		optic_field_adapt_speed,
		optic_field_convergence_limit_m,
		optic_field_tunneling_parallax,
		optic_field_tunneling_min,
		optic_field_tunneling_max,
		optic_field_tunneling_softness,
		optic_field_tracking_speed,
		optic_field_tracking_accel,
		optic_field_tracking_limit,
		optic_field_eye_relief_low,
		optic_field_eye_relief_high,
		optic_field_exit_pupil_low,
		optic_field_exit_pupil_high,
		optic_field_pupil_parity,
		optic_field_pupil_field_low,
		optic_field_pupil_field_high,
		optic_field_transmission,
		optic_field_twilight_strength,
		optic_field_glass_tint_r,
		optic_field_glass_tint_g,
		optic_field_glass_tint_b,
		optic_field_glass_tint_strength,
		optic_field_lens_coating,
		optic_field_apparent_field_tangent,
		optic_field_bitmap_field_tangent,
		optic_field_physical_min,
		optic_field_physical_max,
		optic_field_eye_coupling,
		optic_field_reticle_illum,
		optic_field_magnification_mode,
		optic_field_magnifications,
		optic_field_mod_lane,
		optic_field_sources,
		optic_field_count
	};

	struct OpticObjectMemberDescriptor
	{
		LPCSTR name;
		bool finite;
		bool has_range;
		double minimum;
		double maximum;
		bool minimum_exclusive;
		bool maximum_exclusive;
	};

	struct OpticFieldDescriptor
	{
		EOpticFieldId id;
		LPCSTR name;
		EOpticFieldType type;
		bool required;
		bool registrable;
		bool source_required;
		double minimum;
		double maximum;
		u16 string_capacity;
		u8 array_min;
		u8 array_max;
		bool finite;
		bool ordered;
		bool allow_zero;
		bool minimum_exclusive;
		bool maximum_exclusive;
		bool non_empty;
		const OpticObjectMemberDescriptor* members;
		u8 member_count;
		const LPCSTR* enum_values;
		u8 enum_value_count;
		LPCSTR element_type;
		bool element_non_empty;
		u16 element_string_capacity;
		LPCSTR constraint;
	};

	using OpticFieldDescriptorArray = OpticFieldDescriptor[optic_field_count];
	static const OpticFieldDescriptorArray& OpticFieldDescriptors();
	static LPCSTR OpticFieldTypeName(EOpticFieldType type);

	enum EOpticConfigValue : u8
	{
		optic_reticle_type,
		optic_hybrid_reflex,
		optic_objective_offset,
		optic_objective_mm,
		optic_middle_grey,
		optic_adapt_speed,
		optic_convergence_limit_m,
		optic_tunneling_parallax,
		optic_tunneling_min,
		optic_tunneling_max,
		optic_tunneling_softness,
		optic_tracking_speed,
		optic_tracking_accel,
		optic_tracking_limit,
		optic_eye_relief_low,
		optic_eye_relief_high,
		optic_exit_pupil_low,
		optic_exit_pupil_high,
		optic_pupil_parity,
		optic_pupil_field_low,
		optic_pupil_field_high,
		optic_transmission,
		optic_twilight_strength,
		optic_glass_tint_r,
		optic_glass_tint_g,
		optic_glass_tint_b,
		optic_glass_tint_strength,
		optic_lens_coating,
		optic_apparent_field_tangent,
		optic_bitmap_field_tangent,
		optic_physical_min,
		optic_physical_max,
		optic_eye_coupling,
		optic_reticle_illum,
		optic_magnification_mode,
		optic_magnifications,
		optic_mod_lane,
		optic_value_count
	};

	enum EOpticMagnificationMode : u8
	{
		optic_magnification_none,
		optic_magnification_fixed,
		optic_magnification_continuous,
		optic_magnification_detent
	};

	struct OpticMagnifications
	{
		EOpticMagnificationMode mode = optic_magnification_none;
		u8 count = 0;
		float values[16] = {};
	};

	struct OpticConfig
	{
		bool valid = false;
		bool typed_route = false;
		bool has_objective_offset = false;
		bool has_objective_mm = false;
		bool has_hybrid_reflex = false;
		bool hybrid_reflex = false;
		bool has_physical_range = false;
		bool has_mod_lane = false;
		u8 zoom_type = 0;
		u8 reticle_type = 0;
		u32 weapon_id = 0;
		u32 context_token = 0;
		u32 generation = 0;
		u32 frame = u32(-1);
		u32 session = 0;
		u64 fingerprint = 0;
		Fvector4 objective_offset = { 0.f, 0.f, 0.f, 0.f };
		float objective_mm = 0.f;
		float middle_grey = 0.f;
		float adapt_speed = 0.f;
		float convergence_limit_m = 100.f;
		float tunneling_parallax = 0.035f;
		float tunneling_min = 0.04f;
		float tunneling_max = 0.06f;
		float tunneling_softness = 0.018f;
		float tracking_speed = 5.f;
		float tracking_accel_mm_s2 = 80.f;
		float tracking_limit_mm = 7.f;
		float eye_relief_low_mm = 80.f;
		float eye_relief_high_mm = 80.f;
		float exit_pupil_low_mm = 0.f;
		float exit_pupil_high_mm = 0.f;
		float pupil_parity = -1.f;
		float pupil_field_low = 0.55f;
		float pupil_field_high = 0.55f;
		float transmission = 1.f;
		float twilight_strength = 1.f;
		float glass_tint_r = 1.f;
		float glass_tint_g = 1.f;
		float glass_tint_b = 1.f;
		float glass_tint_strength = 0.f;
		// The lens reflection profile: coating row of the glass shading (scope_glass_coating_lut.h); zero is the
		// universal default.
		u8 lens_coating = 0;
		float apparent_field_tangent = .175f; // tan(half apparent field), independent of viewmodel presentation.
		float bitmap_field_tangent = .16f; // Legacy bitmap reference chart; independent of the optical scene field.
		float physical_min = 0.f;
		float physical_max = 0.f;
		bool eye_coupling = true;
		float reticle_illum = 1.f;
		Fvector4 mod_lane = { 0.f, 0.f, 0.f, 0.f };
		OpticMagnifications magnifications;
		string256 context = {};
		string128 weapon = {};
		string128 scope = {};
		string128 diagnostic_scope = {};
		string64 identity_source = {};
		string128 profile_id = {};
		string128 spec_section = {};
		string32 model = {};
		string32 binding = {};
		string128 binding_section = {};
		string256 source[optic_value_count] = {};
	};

	struct OpticPublication
	{
		OpticConfig accepted;
		u32 base_generation = 0;
	};

	static OpticStamp StampOf(const OpticConfig& config) { return { config.typed_route, config.valid, config.generation }; }
	void PublishWeaponPose(const WeaponPoseSnapshot& pose);
	bool ReadWeaponPose(WeaponPoseSnapshot& pose) const;
	void ClearWeaponPose();
	void PublishSight(const SightSnapshot& sight);
	bool ReadSight(SightSnapshot& sight) const;
	void ClearSight();
	void AppendFireTrace(const FireTrace& trace);
	void ReadFireTraces(FireTrace (&traces)[16]) const;
	void ConnectOpticApi() { m_optic_api_connected.store(true, std::memory_order_release); }
	void SetOpticScopeMode(u8 mode);
	// optical metadata is shared by native and PiP rendering, capture activation stays with the viewport mode
	IC bool IsOpticApiConnected() const { return m_optic_api_connected.load(std::memory_order_acquire); }
	u32 BeginOpticContext(
		LPCSTR context, LPCSTR weapon, u32 weapon_id, LPCSTR scope, u8 zoom_type, LPCSTR identity_source, LPCSTR diagnostic_scope);
	bool PrepareOpticConfig(u32 context_token, const OpticConfig& config, OpticPublication& publication);
	bool PublishOpticConfig(u32 context_token, const OpticPublication& publication);
	bool ClearOpticConfig(u32 context_token);
	void InvalidateOpticConfig();
	bool ReadOpticConfig(OpticConfig& config) const;
	void LatchOpticConfig(u32 frame, u32 session);
	const OpticConfig& RenderOpticConfig() const;
	void ReadOpticConfigState(OpticConfig& accepted, OpticConfig& active) const;

private:
	mutable xrCriticalSection m_snapshot_lock;
	WeaponPoseSnapshot m_weapon_pose;
	SightSnapshot m_sight;
	FireTrace m_fire_traces[16] = {};
	u32 m_fire_trace_head = 0;
	OpticConfig m_optic_accepted;
	OpticConfig m_optic_active;
	OpticConfig m_optic_neutral;
	std::atomic<bool> m_optic_api_connected{ false };
	u8 m_optic_scope_mode = 0;
	u32 m_optic_token_counter = 0;
	void ResetOpticConfigLocked();

public:
	// set by the double-pass, read by the hybrid IsSVPFrame when true_pip is on
	bool m_render_pass_is_svp = false;

	// pip set only when the hybrid reflex drew into rt_secondVP this frame
	bool svp_reflex_capture_ok = false;
	u32 svp_reflex_capture_session = 0;

	// pip set only around the SVP water surface draw, makes ssfx_issvp read 0 so the SSS water shader
	// uses the SVP reflection instead of its flat-scope fallback (ssfx_water.ps reflection = turbidity)
	bool force_water_reflect = false;

	// pip set around the SVP sun accum, makes ssfx_issvp read 0 so the sun keeps the SSS contact term
	bool force_svp_sss = false;

	// pip shared-shadow hook, called as accum(); if (dual_accum) dual_accum(accum), the lambda
	// re-accumulates the shadow unit into the SVP, null for R2/R3 and when PiP is off
	std::function<void(const std::function<void()>&)> dual_accum;
};

#endif
