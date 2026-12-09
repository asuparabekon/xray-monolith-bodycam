// The 3DSS reticle glow (r4_rendertarget_phase_3dss_reticle.cpp). $user$reticle_glow_source holds the lit reticle cores in scene
// luminance, each weighted by its atlas's glow strength; the glow spreads it in three Gaussian lobes.
#ifndef RETICLE_GLOW_H
#define RETICLE_GLOW_H
#include "common.h"
#include "reticle_layout.h"

// x, y = source texels per step along the blur (one of them 0), z = sigma in source texels
uniform float4 reticle_glow_blur;

// Per 16 px tile of the frame, which lobes any glow source can reach: r tight, g mid, b wide
// (reticle_glow_tile.ps, then reticle_glow_dilate.ps by each lobe's reach). A pass whose texel no source
// reaches only sums zeros, so it returns 0 at once; the image is the same.
Texture2D s_glow_mask;
uniform float4 reticle_glow_maskp; // x frame px per texel of the pass target (0: no mask), y lobe as the mask channel (3: mid or wide)

bool reticle_glow_unreached(int2 px)
{
	if (reticle_glow_maskp.x <= 0.0)
		return false;
	const float4 m = s_glow_mask.Load(int3(int2(px * reticle_glow_maskp.x) / 16, 0));
	const int c = int(reticle_glow_maskp.y);
	return (c == 0 ? m.r : (c == 1 ? m.g : (c == 2 ? m.b : max(m.g, m.b)))) <= 0.0;
}

// One Gaussian pass over texels of `source` from pixel `px`, normalised over the taps it takes
float3 reticle_glow_gauss(Texture2D source, int2 px, float2 step, float sigma)
{
	uint w, h;
	source.GetDimensions(w, h);
	const int radius = min(int(ceil(3.0 * sigma)), RETICLE_GLOW_MAX_RADIUS);
	const float k = -0.5 / max(sigma * sigma, 1e-4);
	float3 sum = 0;
	float total = 0;
	[loop] for (int i = -radius; i <= radius; ++i)
	{
		const int2 p = clamp(px + int2(step * i), int2(0, 0), int2(w, h) - 1);
		const float g = exp(k * i * i);
		sum += g * source.Load(int3(p, 0)).rgb;
		total += g;
	}
	return sum / total;
}

int2 reticle_glow_pixel(Texture2D target_sized, float2 tc)
{
	uint w, h;
	target_sized.GetDimensions(w, h);
	return int2(tc * float2(w, h));
}
#endif
