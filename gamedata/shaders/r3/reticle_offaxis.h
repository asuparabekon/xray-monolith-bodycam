// The off-axis fade of reflex marks, bitmap and atlas alike, in the current view space.
#ifndef RETICLE_OFFAXIS_INCLUDED
#define RETICLE_OFFAXIS_INCLUDED
uniform float4 reticle_offaxis;
#ifndef RETICLE_HOLO_EYE_DECLARED
#define RETICLE_HOLO_EYE_DECLARED
uniform float4 reticle_holo_eye;
#endif
// The off-axis fade of a reflex mark (r__reticle_offaxis, faded in with aiming): opaque while the eye is near the
// sight's axis, translucent toward the rim. P: view-space position of the glass fragment, uv its glass UV (the
// sight's centre at 0.5). Call it in uniform control flow: it uses screen derivatives.
float reticle_axis_fade(float3 P, float2 uv)
{
    const float2 ux = ddx(uv), uy = ddy(uv);
    const float3 px = ddx(P), py = ddy(P);
    const float det = ux.x * uy.y - uy.x * ux.y;
    if (abs(det) < 1e-12 || reticle_offaxis.x <= 0.0) return 1.0;
    const float3 du = (px * uy.y - py * ux.y) / det;
    const float3 dv = (py * ux.x - px * uy.x) / det;
    const float3 centre = P + du * (0.5 - uv.x) + dv * (0.5 - uv.y);
    const float3 eye = reticle_holo_eye.w > 0.5 ? reticle_holo_eye.xyz : 0.0;
    const float3 delta = eye - centre;
    const float uu = dot(du,du), vv = dot(dv,dv), uvv = dot(du,dv);
    const float gram = uu * vv - uvv * uvv;
    if (gram <= 1e-16) return 1.0;
    const float2 offset = float2(dot(delta,du)*vv-dot(delta,dv)*uvv,
        dot(delta,dv)*uu-dot(delta,du)*uvv) / gram;
    return 1.0 - saturate(reticle_offaxis.x) * smoothstep(0.15, 1.0, length(offset * 2.0));
}
#endif
