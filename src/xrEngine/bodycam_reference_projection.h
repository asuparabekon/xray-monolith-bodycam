#pragma once
#include <cstdint>
#include <cmath>

namespace BodycamReference
{
// Half of an angle in degrees, in radians.
constexpr double kHalfDegreesToRadians = 3.14159265358979323846 / 360.;
// The HUD FOV the engine draws at hud_fov 1, in degrees; psHUD_FOV scales it.
constexpr float kHudFovDegrees = 83.f;
// Magnify the projected image by zoom, rather than dividing its FOV angle.
// Apply the same zoom to scene and HUD so optical marks and their image stay registered.
inline float InspectProjectionFov(float fov, float zoom)
{
	if (!std::isfinite(fov) || !std::isfinite(zoom) || fov <= 0.f || fov >= 179.f || zoom <= 1.f)
		return fov;
	return float(std::atan(std::tan(fov * kHalfDegreesToRadians) / zoom) / kHalfDegreesToRadians);
}
// How much larger the HUD is drawn at engineFov than at unobstructedFov: what
// the engine's near-wall FOV change does to the picture.
inline float NearwallProjectionScale(float engineFov, float unobstructedFov)
{
	if (engineFov <= 0 || unobstructedFov <= 0 || engineFov >= 179 || unobstructedFov >= 179)
		return 1.f;
	return float(std::tan(engineFov * kHalfDegreesToRadians) / std::tan(unobstructedFov * kHalfDegreesToRadians));
}
// The clip-space scale that makes a HUD projected at sceneFov look as it does
// at engineHudFov, faded in by adsAlpha (0..1). It applies to X and Y at every depth.
inline float AdsClipScale(float sceneFov, float engineHudFov, float adsAlpha)
{
	return 1.f + adsAlpha * (1.f / NearwallProjectionScale(engineHudFov, sceneFov) - 1.f);
}
// The Reference projection applies only in the frame the game marked with
// referenceFrame; any other frame keeps the engine's HUD projection.
inline bool IsReferenceFrame(std::uint32_t frame, std::uint32_t referenceFrame)
{
	return referenceFrame != UINT32_MAX && referenceFrame == frame;
}
inline float HudProjectionClipScale(std::uint32_t frame, std::uint32_t referenceFrame, float scale)
{
	return IsReferenceFrame(frame, referenceFrame) ? scale : 1.f;
}
inline float HudProjectionFov(
	std::uint32_t frame, std::uint32_t referenceFrame, float sceneFov, float stockHudFov, float nearwallScale = 1.f)
{
	if (IsReferenceFrame(frame, referenceFrame))
	{
		if (nearwallScale == 1)
			return sceneFov;
		return float(std::atan(std::tan(sceneFov * kHalfDegreesToRadians) * nearwallScale) / kHalfDegreesToRadians);
	}
	return stockHudFov;
}
// The HUD FOV, in degrees, that device (the engine's CRenderDeviceData) draws this frame.
template <class DeviceData>
float DeviceHudFov(const DeviceData& device, float hudFovScale)
{
	return HudProjectionFov(device.dwFrame, device.reference_hud_projection_frame, device.fFOV, hudFovScale * kHudFovDegrees,
		device.reference_hud_nearwall_scale);
}
// Scales a built HUD projection's X and Y by the Reference frame's clip scale.
template <class DeviceData, class Matrix>
void ApplyHudClipScale(Matrix& projection, const DeviceData& device)
{
	const float scale = HudProjectionClipScale(device.dwFrame, device.reference_hud_projection_frame, device.reference_hud_clip_scale);
	projection._11 *= scale;
	projection._22 *= scale;
}
}
