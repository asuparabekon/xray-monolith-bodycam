#pragma once
#include <algorithm>

namespace svp
{
struct TargetSettings
{
	bool flatWindow;
	float adaptiveResolution;
};

struct TargetFrame
{
	unsigned baseHeight;
	unsigned displayHeight;
	float disc;
	float panelAspect;
};

struct TargetSize
{
	unsigned width;
	unsigned height;
};

// The scope image's side: the lens's on-screen disc scaled by adaptiveResolution (a flat window shows it 1:1), between
// 256 px and the display height; half the display height until a disc is learned or with adaptiveResolution 0.
inline unsigned ImageExtent(const TargetSettings& settings, const TargetFrame& frame)
{
	const float scale = settings.flatWindow ? 1.f : settings.adaptiveResolution;
	if (!(frame.disc > 1.0f) || !(scale > 0.f))
		return frame.baseHeight;
	const unsigned cap = frame.displayHeight & ~1u;
	// Cap in floating point before conversion: near-eye projections can be enormous.
	const float requested = frame.disc * scale;
	if (double(requested) >= double(cap))
		return cap;
	const unsigned want = unsigned(requested) & ~1u;
	return want < 256 ? 256 : want;
}

inline TargetSize Size(const TargetSettings& settings, const TargetFrame& frame)
{
	// Round up to avoid reallocating the chain for small changes in lens size.
	unsigned side = (ImageExtent(settings, frame) + 31u) & ~31u;
	if (side < 64)
		side = 64;
	TargetSize result{ side, side };
	if (settings.flatWindow && frame.panelAspect > 1.01f)
	{
		result.height = (unsigned(side / frame.panelAspect) + 31u) & ~31u;
		if (result.height < 64)
			result.height = 64;
	}
	return result;
}
}
