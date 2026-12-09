#ifndef svp_constantsH
#define svp_constantsH
#pragma once

class CBlender_Compile;

// registers every PiP auto-bound shader constant with its binder, called once from
// CBlender_Compile::SetMapping, a name registered without its binder never binds
void RegisterSvpConstants(CBlender_Compile& dst);

// The current sight's 3DSS values decoded in one place. 3DSS 5.03 on an exe with the shader bus sends them on its
// bus lanes and sets s3ds_ready; older 3DSS writes the s3ds_param_* and markswitch_* console values.
struct Svp3dssValues
{
	Fvector4 optics; // reticle size, eye relief, exit pupil, ffp
	float reflection_hue;
	float lens_brightness;
	float min_zoom_1x;
	float zoom; // zoom factor
	float mas_scale; // MAS attach scale, 1 unless the weapon's hud sets attach_scale
	float battery_charge; // a powered sight's charge, 0 at or below its critical level, -1 without a battery
	Fvector4 image; // image type (0 optical, 1 night vision, 2 thermal), reticle type, dirt, chroma power
	int settings; // the 3DSS settings bits
	int mark_current; // Mark Switch mark, 0 based
};
Svp3dssValues svp_3dss();

constexpr int svp_reticle_screen = 6; // a rectangular display screen
constexpr int svp_reticle_flat_window = 8; // a flat display panel fills the whole lens rect
// the reticle type, -1 when the value holds no type
inline int svp_3dss_reticle_type()
{
	const float value = svp_3dss().image.y;
	return _valid(value) && value >= 0.f && value <= float(u8(-1)) && floorf(value) == value ? int(value) : -1;
}
inline bool svp_flat_window() { return svp_3dss_reticle_type() == svp_reticle_flat_window; }
inline bool svp_3dss_image_thermal() { return svp_3dss().image.x >= 1.5f; }
inline bool svp_3dss_battery_dead()
{
	const float charge = svp_3dss().battery_charge;
	return charge > -.5f && charge < .001f;
}

#endif
