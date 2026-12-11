// Temporal upscaling of the main view and the scope image (DLSS Super Resolution and DLAA), see docs/UPSCALER.md.
#pragma once

class CRenderTarget;

// r__upscaler: 0 off, 1 DLAA, 2 quality, 3 balanced, 4 performance
extern u32 ps_r__upscaler;
// r__upscaler_preset: 0 default, 1 J, 2 K, 3 L, 4 M
extern u32 ps_r__upscaler_preset;

namespace Upscaler
{
// Picks the scene size for a display size: before the main target is created and after a reset.
void Configure(u32 width, u32 height);
// The scope's scene and image sizes for a lens's image size. Upscaled, the image has the fixed size its DLSS features
// were created for and the scene renders the lens's size at the mode's scale; otherwise both are the lens's size.
void ConfigureScope(u32 width, u32 height, u32& render_width, u32& render_height, u32& image_width, u32& image_height);
void ReleaseFeature();
void Shutdown();
bool Enabled();
bool ScopeEnabled();
u32 RenderWidth();
u32 RenderHeight();
u32 DisplayWidth();
u32 DisplayHeight();
// Detail demand of a texture on screen: an upscaled view renders below its display size with a matching negative mip bias.
u32 StreamingHeight(u32 height);

// SetActive: true while the view is in this frame's post stage. A new frame returns the target to its scene stage;
// the mip bias follows the stage.
bool Activate(CRenderTarget& target, bool main);
// The view's (0 main, 1 scope) sub-pixel offset of this frame.
void Jitter(u32 view, Fmatrix& projection, Fmatrix& projection_hud);
// Re-applies the previous frame's jitter to mProject_prev / mProjectHud_prev after SetMatrices() resets them.
void ApplyPreviousJitter(u32 view);
// The upscale point: the scene image into the display-size target, then the post stage at display size.
void Evaluate(CRenderTarget& target, bool copy_position_history);
// The scope's upscale point: its scene image, or the Reference image, into the image the lens samples. Each has its
// own DLSS feature and history.
void EvaluateScope(CRenderTarget& target, ID3D11Resource* color, ID3D11Resource* output, bool reference);
// After the scope's upscale: the draws onto its image use the image size and the plain matrices.
void BeginScopePost(CRenderTarget& target);
}
