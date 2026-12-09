#pragma once
LPCSTR svp_camera_domain_name(CSecondVPParams::ECameraDomain domain);

float svp_auto_near(float cap, float min_axial, float hybrid_front, bool& out_manual);
void svp_epoch_update(float lens_radius, CSecondVPParams& params);
bool svp_camera_history(const CSecondVPParams& params, u32 camera_session, bool entrance_enabled, bool referenceEffects);

void svp_config_magnification_bounds(float fov_aim, float& max_mag, float& min_mag);
float svp_clamp_magnification(float scope_magnification, float fov_aim);
