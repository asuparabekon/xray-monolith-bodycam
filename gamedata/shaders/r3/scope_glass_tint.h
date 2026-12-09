#ifndef SCOPE_GLASS_TINT_INCLUDED
#define SCOPE_GLASS_TINT_INCLUDED
uniform float4 scope_glass_tint;
float3 scope_glass_transmission_tint()
{
    return lerp(1.0, saturate(scope_glass_tint.rgb), saturate(scope_glass_tint.a));
}
#endif
