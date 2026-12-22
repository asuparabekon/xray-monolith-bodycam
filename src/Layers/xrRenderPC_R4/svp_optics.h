#pragma once

struct SSvpEyeSample
{
	Fvector2 raw_mm = {};
	Fvector2 residual_mm = {};
	float eye_relief_mm = 0.f;
	float entrance_scale = 1.f;
	bool valid = false;
};

// Samples the exit pupil and advances the virtual eye once per frame
SSvpEyeSample svp_update_eye_sample(const Fmatrix& eye_view);

// True when the optic image follows the eye through an eyepiece, false on a rigid panel
bool svp_optic_eye_coupled();
bool svp_lens_shaders_present(); // the PiP lens blenders are in the shader folder
bool svp_objective_hud_current();
float svp_eye_relief_mm();
float svp_eye_pupil_mm(); // the eye's pupil diameter at the adapted luminance
float svp_lens_apparent_tangent();

// Bind the optical constants for the current lens draw.
void svp_bind_lens_constants();
bool svp_thermal_overlay_active();
bool svp_electronic_image_active(); // live NV or thermal display, the 3DSS image owns the lens
Fvector svp_display_glow(); // the light of that display, zero when none is live or its battery is dead
bool svp_clipon_resolved();

#include "../xrRender/svp_constants.h" // the 3DSS lane decode

// F8: a forward HUD lens draw that sets the HUD projection by hand also takes the HUD-frame view and eye
// (what CHudInitializer::SetHudMode does), leaving the prev matrices as they were; a no-op while vHudOrigin is 0
class SvpHudFrameView
{
public:
	explicit SvpHudFrameView(bool enabled = true) : active(enabled && Device.hud_frame_relative())
	{
		if (!active)
			return;
		view = Device.mView;
		cache_view = RCache.get_xform_view();
		eye = Device.vCameraPosition;
		hud_frame = Device.hud_frame_active;
		Device.mView = Device.mViewHud;
		Device.vCameraPosition = Device.vCameraPositionHud;
		Device.hud_frame_active = true;
		RCache.set_xform_view(Device.mViewHud);
		RCache.reload_Constants(); // eye_position rebinds even for an unchanged material
	}
	~SvpHudFrameView()
	{
		if (!active)
			return;
		Device.mView = view;
		Device.vCameraPosition = eye;
		Device.hud_frame_active = hud_frame;
		RCache.set_xform_view(cache_view);
		RCache.reload_Constants();
	}
	SvpHudFrameView(const SvpHudFrameView&) = delete;
	SvpHudFrameView& operator=(const SvpHudFrameView&) = delete;

private:
	const bool active;
	Fmatrix view, cache_view;
	Fvector eye;
	bool hud_frame = false;
};
