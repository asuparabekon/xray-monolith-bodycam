#pragma once
#include <algorithm>
#include <cmath>

namespace SvpAdsPosition
{
struct Offset
{
	float x, y, z;
};
// Move on the lens-to-eye ray, preserving the projected lens centre and the
// eye's angle to the optical axis. A Z-only shift introduces false off-axis blackout.
inline Offset Translation(float x, float y, float z, float fraction)
{
	return { x * fraction, y * fraction, z * fraction };
}

// Fraction of camera-relative depth to add: 2x closeness halves depth.
inline float Step(float current, bool active, float multiplier, float adsStep)
{
	const float target = active ? 1.f / std::clamp(multiplier, .5f, 2.f) - 1.f : 0.f;
	const float blend = std::clamp(adsStep * 2.5f, 0.f, 1.f);
	const float next = current + (target - current) * blend;
	return std::abs(next - target) < 0.00001f ? target : next;
}
}
