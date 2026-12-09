#ifndef SCOPE_ZOOM_VIGNETTE_H
#define SCOPE_ZOOM_VIGNETTE_H
// Lens-relative width, resolved against the active optic's own zoom range.
uniform float4 scope_zoom_vignette; // x opacity, y fraction of radius covered
float svp_zoom_vignette_alpha(float2 lens_uv)
{
    float width = scope_zoom_vignette.y;
    if (width <= 0.00001 || scope_zoom_vignette.x <= 0.0) return 0.0;
    float radius = length((lens_uv - 0.5) * 2.0);
    return saturate(scope_zoom_vignette.x) * smoothstep(1.0 - width, 1.0, radius);
}
#endif
