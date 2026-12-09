// Maps the optical kernel's capture coordinates onto the PiP image.
#ifndef SCOPE_REFERENCE_CAPTURE_UV_H
#define SCOPE_REFERENCE_CAPTURE_UV_H
#include "scope_scene_warp.h"
float4 svp_env;
float4 svp_lens_center,svp_lens_right,svp_lens_up;
float3 eye_position;
static float2 reference_image_uv=.5;
static float2 reference_source_capture_base=.5;
static bool reference_capture_flip=false;
// The primary RGB image paths have distinct authored distortion. Remove only
// that displacement: secondary ghost offsets stay relative to their own image.
static float2 reference_primary_uv2=.5, reference_primary_uv3=.5, reference_primary_uv4=.5;
#define SCOPE_REFERENCE_IMAGE_BASES(a,b,c) reference_primary_uv2=a; reference_primary_uv3=b; reference_primary_uv4=c
float2 reference_capture_uv(int slot,float2 sampleUV)
{
    float2 kernelBase=slot==4?.5+(reference_source_capture_base-.5)*.8:reference_source_capture_base;
    float2 primary=slot==2?reference_primary_uv2:slot==3?reference_primary_uv3:reference_primary_uv4;
    const float amount=saturate(scope_scene_control.x);
    // Explicit endpoints preserve the authored path exactly and make primary
    // samples coincide with the flat capture at zero, without residual warp.
    float2 offset=amount==0.0 ? sampleUV-primary :
        (sampleUV-kernelBase)-(1.0-amount)*(primary-kernelBase);
    float2 tc=reference_image_uv+offset;
    if(reference_capture_flip)tc.y=1-tc.y;
    return tc;
}
#endif
