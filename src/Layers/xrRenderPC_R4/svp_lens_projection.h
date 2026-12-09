#pragma once
#include <algorithm>
#include <cmath>

// The optical image lives in lens UV, independently of the camera projecting
// the weapon onto the screen. Both scene capture and reticles use this chart.
namespace SvpLensProjection
{
inline float ImageTangent(float apparentTangent, float magnification)
{
	return apparentTangent / std::max(magnification, 0.01f);
}

inline float ImageFov(float apparentTangent, float magnification)
{
	return 2.f * std::atan(ImageTangent(apparentTangent, magnification));
}
}
