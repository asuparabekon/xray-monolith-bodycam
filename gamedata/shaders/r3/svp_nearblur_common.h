// PIP_COMPAT_PATCH svp_nearblur 20261115
// near-field circle of confusion shared by the near-blur gather and its tile reach passes

#ifndef SVP_NEARBLUR_COMMON_H
#define SVP_NEARBLUR_COMMON_H

Texture2D s_nb_z; // position z (svp_nearblur_z)

uniform float4 svp_nearblur_params; // x focus m, y thin-lens k px*m, z max radius px, w muzzle distance m

#define NB_TILE 16

float nb_depth_z(float z)
{
	return (z < 0.02f) ? 10000.0f : z; // unwritten gbuffer (sky) counts as far
}

float nb_size(float z) // near-field CoC radius in px from the objective aperture, fades out by 3m
{
	float coc = svp_nearblur_params.y * max(1.0f / max(z, 0.05f) - 1.0f / svp_nearblur_params.x, 0.0f);
	// the near field ends at the weapon's own muzzle, fading over one octave past it
	coc *= smoothstep(svp_nearblur_params.w * 2.0f, svp_nearblur_params.w, z);
	return min(coc, svp_nearblur_params.z);
}

#endif
