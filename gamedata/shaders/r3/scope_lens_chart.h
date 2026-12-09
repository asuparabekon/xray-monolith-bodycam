#ifndef SCOPE_LENS_CHART_INCLUDED
#define SCOPE_LENS_CHART_INCLUDED

// The lens owns its angular field. Neither the HUD projection nor the eye's
// distance to the mesh changes this chart. y is the weapon's optical zoom.
uniform float4 scope_lens_chart;

float2 scope_lens_tangent(float2 uv)
{
    return (uv - 0.5) * float2(2.0, -2.0)
        * scope_lens_chart.x / max(scope_lens_chart.y, 0.01);
}

// DDS artwork has its own legacy calibration. Optical specifications must not
// resize it; its fixed chart still follows the lens through every HUD pose.
float2 scope_lens_bitmap_tangent(float2 uv)
{
    const float field = scope_lens_chart.z;
    return -(uv - 0.5) * (2.0 * field / sqrt(1.0 + field * field));
}

// True when the lens mesh's UV chart is mirrored on screen (some scope models author the lens V
// flipped). The sign of the screen-to-UV Jacobian is a property of the mesh, not of its pose: a roll
// of the weapon cannot change it, unlike the sign of ddy(uv.y).
bool scope_lens_uv_mirrored(float2 mesh_uv)
{
    const float2 dx = ddx(mesh_uv), dy = ddy(mesh_uv);
    return dx.x * dy.y - dy.x * dx.y < 0.0;
}

// Native scopes reuse the main frame. Reproject the same optical rays that a
// PiP camera would capture; do not derive their field from the mesh's pixel size.
// UV derivatives recover the lens axes without depending on model scale.
float2 scope_native_frame_uv(float2 uv, float2 mesh_uv, float3 view_position, float3 view_normal, float4 main_projection)
{
    const float2 dx = ddx(mesh_uv), dy = ddy(mesh_uv);
    const float orientation = scope_lens_uv_mirrored(mesh_uv) ? -1.0 : 1.0;
    const float3 px = ddx(view_position), py = ddy(view_position);
    const float3 right = normalize((px * dy.y - py * dx.y) * orientation);
    const float3 down = normalize((py * dx.x - px * dy.x) * orientation);
    const float3 forward = normalize(view_normal) * (view_normal.z < 0.0 ? -1.0 : 1.0);
    const float2 tangent = scope_lens_tangent(uv);
    const float3 ray = forward + right * tangent.x - down * tangent.y;
    const float2 tan_half = float2(main_projection.z / max(main_projection.y, 0.01), main_projection.z);
    return 0.5 + ray.xy / max(ray.z, 1e-5) / (2.0 * tan_half) * float2(1.0, -1.0);
}
#endif
