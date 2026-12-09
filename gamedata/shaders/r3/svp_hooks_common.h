// shared SVP uniform + texture decls for the hook headers and monolith scopes, no shader_scope_params here
#ifndef SVP_HOOKS_COMMON_INCLUDED
#define SVP_HOOKS_COMMON_INCLUDED

Texture2D s_tonemap_svp;
Texture2D s_svp_rain; // objective-glass rain droplet atlas, x=Fade y=NormalY z=NormalX w=TimeOffset
#ifndef SVP_EXPOSURE_DECLARED
#define SVP_EXPOSURE_DECLARED
uniform float4 svp_exposure; // x = 0 off else 2^bias, y = twilight dim, zw = crescent swing side offset
#endif
#ifndef SVP_APERTURE_DECLARED
#define SVP_APERTURE_DECLARED
uniform float4 svp_aperture; // x 1 once the lens constants are bound, y current magnification, z min, w max
#endif
#ifndef SVP_EYEBOX_DECLARED
#define SVP_EYEBOX_DECLARED
uniform float4 svp_eyebox; // xy live eye offset at the virtual pupil, zw exit/eye pupil radii mm
#endif
#ifndef SVP_OPTIC_PROFILE_DECLARED
#define SVP_OPTIC_PROFILE_DECLARED
uniform float4 svp_optic_profile; // x parallax, yz profile tunnel min/max, w global curve multiplier
uniform float4 svp_pupil_model; // x field decenter, y pupil sensitivity, z tunnel offset, w tunnel softness
#endif

// shader_scope_params.w below -1.5 marks a true PiP scope
#define SVP_TRUE_PIP (shader_scope_params.w < -1.5)

// True PiP: the capture is pre-tonemap and the main pass grades it with the MAIN exposure, so the image is rescaled
// by the scope's own measured exposure (x), then dimmed by the exit-pupil twilight (y). 1 outside true PiP.
// s_tonemap_svp is bound by the packed scope_color_write.s; the 0 guard keeps a foreign loose copy (if one ever
// wins the VFS) from flooring the image. shortcut: the 0.25-4 bounds are tuned, not derived from the adaptation.
float svp_scope_exposure_scale()
{
	float scale = 1.0;
	if (SVP_TRUE_PIP && svp_exposure.x > 0)
	{
		const float lm = s_tonemap.Load(int3(0, 0, 0)).x;
		const float ls = s_tonemap_svp.Load(int3(0, 0, 0)).x;
		if (lm > 0.0001 && ls > 0.0001)
			scale = clamp(svp_exposure.x * ls / lm, 0.25, 4.0);
	}
	if (SVP_TRUE_PIP && svp_exposure.y > 0)
		scale *= svp_exposure.y;
	return scale;
}

bool svp_physical_optics_active()
{
	return SVP_TRUE_PIP && svp_aperture.x > 0.5;
}

bool svp_scope_uses_authored_inside(int ffp, bool excluded_type)
{
	return ffp == 0 && !excluded_type;
}
#ifndef SVP_LENS_GEOMETRY_DECLARED
#define SVP_LENS_GEOMETRY_DECLARED
uniform float4 svp_lens_center; // xyz eyepiece center, w inverse lens diameter
uniform float4 svp_lens_right;
uniform float4 svp_lens_up;
uniform float4 svp_barrel_alignment; // xy final projectile direction in lens UV, z valid
uniform float4 svp_scope_alignment; // xy physical scope axis in lens UV, z valid
#endif
#ifndef SVP_LENS_LIGHTING_DECLARED
#define SVP_LENS_LIGHTING_DECLARED
uniform float4 svp_lens_light0_position; // xyz world position, w range
uniform float4 svp_lens_light0_color; // rgb radiance at source, w enabled
uniform float4 svp_lens_light1_position;
uniform float4 svp_lens_light1_color;
uniform float4 svp_lens_tuning; // environment, direct, ghosts, reserved
uniform float4 svp_lens_control; // opacity, debug channel, reserved, reserved
uniform float4 svp_lens_environment; // rgb radiance scale, w weather blend
#include "svp_lens_object_light.h"
uniform float4 svp_lens_deadzone;
#endif
#ifndef SVP_OPTICS_DECLARED
#define SVP_OPTICS_DECLARED
uniform float4 svp_optics; // x lens geometry, y reticle parallax, z sine-exact reticle slope, w optical ratio
#endif
#ifndef SVP_CONTROL_DECLARED
#define SVP_CONTROL_DECLARED
uniform float4 svp_control; // engine intent, x/y/z = strip parallax shadow/chromatism/nvg blur under true PiP
#endif
#ifndef SVP_MAS_DECLARED
#define SVP_MAS_DECLARED
uniform float4 svp_mas; // x effective scale, y override active, z authored scale, w packed source
float svp_effective_mas(float authored)
{
	return SVP_TRUE_PIP && svp_mas.y > 0.5 ? svp_mas.x : authored;
}
#endif
#ifndef SVP_GLASS_DECLARED
#define SVP_GLASS_DECLARED
uniform float4 svp_glass; // engine glass tunables, y = field curvature, w = auto reticle flip
#endif
#ifndef SVP_ENV_DECLARED
#define SVP_ENV_DECLARED
uniform float4 svp_env; // engine glass environment, x = 0 (retired), y = rain intensity, z = r__svp_uv_debug, w = auto lens flip
#endif
#ifndef SVP_GLASS2_DECLARED
#define SVP_GLASS2_DECLARED
uniform float4 svp_glass2; // engine glass optics 2, w = flat-panel V-crop (x, y retired, 0)
#endif
#ifndef SVP_GLASS3_DECLARED
#define SVP_GLASS3_DECLARED
// engine glass optics 3, x = sharpen amount, y = field-stop onset (z, w retired, 0)
uniform float4 svp_glass3;
#endif
#ifndef SVP_GLASS4_DECLARED
#define SVP_GLASS4_DECLARED
uniform float4 svp_glass4; // engine glass optics 4, x = nvg bleach roll-off, y = nvg auto-gain, w = shadow swing envelope
#endif

#endif
