#ifndef RETICLE_CORE_H
#define RETICLE_CORE_H

// Emission is pixel-averaged radiance; coverage is the area occupied by the mark.
// Apply the brightness curve to the covered area before averaging over the pixel.
// Otherwise a bright, barely covered pixel approaches full display brightness.
float4 reticle_core_display(float3 emission, float coverage, float exposure, float shoulder, bool hdr)
{
    coverage = saturate(coverage);
    if (coverage <= 0.0) return 0;
    const float3 core = emission * exposure / max(coverage, 1e-6);
    const float peak = max(core.r, max(core.g, core.b));
    if (peak <= 0.0) return 0;
    const float level = (1.0 - exp(-peak)) * coverage;
    const float white = 1.0 - exp(-shoulder * max(peak - 1.0, 0.0));
    const float3 hue = lerp(core / peak, 1.0, white);
    return float4(hue * (hdr ? peak * coverage : level), level);
}

#endif
