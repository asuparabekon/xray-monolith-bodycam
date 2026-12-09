// Reflection lookups against a camera-centred radial distance cubemap.
// Distance is in metres; zero denotes an empty texel. Colour is linear HDR, zero in empty texels;
// coverage is one where the scene was captured. Colour and coverage carry mip chains. The previous
// capture's colour and coverage stay bound while a new capture fades in.
#ifndef SCOPE_VSLR_TRACE_H
#define SCOPE_VSLR_TRACE_H
TextureCube<float> vslr_distance;
TextureCube<float3> vslr_colour;
TextureCube<float> vslr_coverage;
TextureCube<float3> vslr_colour_previous;
TextureCube<float> vslr_coverage_previous;
SamplerState vslr_point;
SamplerState vslr_linear;
// Captured distance along a direction from the capture centre, filtered linearly so it varies continuously
// between texels; an empty texel reads as the capture radius, where the ray leaves into the sky.
float vslr_surface(float3 position, float radius)
{
    float distance = vslr_distance.SampleLevel(vslr_linear, position, 0);
    return distance > 0.0f ? min(distance, radius) : radius;
}

// Direction from the capture centre to where a ray from origin (relative to the capture centre) meets the
// captured scene: a distance impostor (Szirmay-Kalos, Szecsi and Sbert, "Approximate Ray-Tracing on the GPU
// with Distance Impostors", Eurographics 2005). A coarse march finds the first crossing of
// f(t) = |origin + t direction| - distance, and secant steps on the filtered distance place the hit between
// texels, so reflected silhouettes move smoothly instead of snapping to the capture's texels.
float3 vslr_hit_direction(float3 origin, float3 direction, float radius)
{
    float b = dot(origin, direction);
    float discriminant = b * b + radius * radius - dot(origin, origin);
    if (discriminant <= 0.0f)
        return direction;
    float end = -b + sqrt(discriminant);
    if (end <= 0.0f)
        return direction;
    float lo = max(0.0f, -b - sqrt(discriminant));
    float3 position = origin + lo * direction;
    float fLo = length(position) - vslr_surface(position, radius);
    if (fLo >= 0.0f)
        return normalize(position); // already at or behind the captured surface
    float hi = end;
    float fHi = 0.0f;
    [loop]
    for (uint step = 1; step <= 16; ++step)
    {
        float fraction = float(step) / 16.0f;
        float t = lo + (end - lo) * fraction * fraction;
        position = origin + t * direction;
        float f = length(position) - vslr_surface(position, radius);
        if (f >= 0.0f)
        {
            hi = t;
            fHi = f;
            break;
        }
        lo = t;
        fLo = f;
    }
    [unroll]
    for (uint refinement = 0; refinement < 4; ++refinement)
    {
        float t = lerp(lo, hi, saturate(fLo / min(fLo - fHi, -1.0e-5f)));
        position = origin + t * direction;
        float f = length(position) - vslr_surface(position, radius);
        if (f < 0.0f)
        {
            lo = t;
            fLo = f;
        }
        else
        {
            hi = t;
            fHi = f;
        }
    }
    return normalize(origin + lerp(lo, hi, saturate(fLo / min(fLo - fHi, -1.0e-5f))) * direction);
}

// A reflection lobe from the capture at a mip: the captured scene, with background radiance behind
// the share of the lobe where nothing was captured.
float3 vslr_lobe_of(TextureCube<float3> colour, TextureCube<float> coverage, float3 direction, float lod,
    float3 background)
{
    return colour.SampleLevel(vslr_linear, direction, lod) +
        (1.0f - coverage.SampleLevel(vslr_linear, direction, lod)) * background;
}

float3 vslr_lobe(float3 direction, float lod, float3 background)
{
    return vslr_lobe_of(vslr_colour, vslr_coverage, direction, lod, background);
}

// The lobe while the published capture fades in over the previous one; fade is its weight.
float3 vslr_lobe_faded(float3 direction, float lod, float3 background, float fade)
{
    float3 current = vslr_lobe(direction, lod, background);
    [branch] if (fade >= 1.0f)
        return current;
    return lerp(vslr_lobe_of(vslr_colour_previous, vslr_coverage_previous, direction, lod, background), current, fade);
}
#endif
