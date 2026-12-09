#ifndef SCOPE_SCENE_WARP_INCLUDED
#define SCOPE_SCENE_WARP_INCLUDED
// Master blends authored and additional scene distortion to a genuinely flat view.
uniform float4 scope_scene_control; // x: 0 flat, 1 authored warp plus custom adjustments
// Signed additional distortion, independent of coating and lens reflections.
uniform float4 scope_scene_warp; // xy strength (-0.2 .. 0.2), z start radius (0 .. 0.95), w falloff (1 .. 8)

float2 scope_scene_warp_delta(float2 lens_uv)
{
    const float2 p = 2.0 * (lens_uv - 0.5);
    const float radius2 = saturate(dot(p, p));
    // Keep the optical centre, central magnification and aperture rim fixed. The
    // bounded coefficients keep the radial map monotonic, including combined extremes.
    const float2 amount = clamp(scope_scene_warp.xy, -0.2, 0.2);
    const float start = clamp(scope_scene_warp.z, 0.0, 0.95);
    const float start2 = start * start;
    const float edge = saturate((radius2 - start2) / (1.0 - start2));
    const float falloff = scope_scene_warp.w;
    const float edge_shape = falloff == 3.0 ? edge * edge * edge : pow(edge, falloff);
    const float scale_delta = (1.0 - radius2)
        * (amount.x * radius2 + amount.y * edge_shape);
    return 0.5 * p * scale_delta * saturate(scope_scene_control.x);
}

// Transfer the lens-space displacement into the sampled image's coordinate chart.
// The Jacobian handles UV orientation, HUD projection and non-PiP frame sampling.
// Call before sampling, outside coverage branches; all inputs need valid derivatives.
float2 scope_scene_warp_uv(float2 source_uv, float2 lens_uv)
{
    if (all(scope_scene_warp.xy == 0.0)) return source_uv;
    const float2 lx = ddx(lens_uv), ly = ddy(lens_uv);
    const float determinant = lx.x * ly.y - ly.x * lx.y;
    const float2 delta = scope_scene_warp_delta(lens_uv);
    const float2 pixels = float2(ly.y * delta.x - ly.x * delta.y,
        lx.x * delta.y - lx.y * delta.x) / (abs(determinant) > 1e-12 ? determinant : 1.0);
    return source_uv + ddx(source_uv) * pixels.x + ddy(source_uv) * pixels.y;
}
#endif
