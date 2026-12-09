#pragma once
#include <algorithm>

namespace svp
{
struct TargetSettings
{
	bool flatWindow;
	bool adaptiveGrow;
	float adaptiveResolution;
	float supersample;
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

inline unsigned RenderExtent(const TargetSettings& settings, const TargetFrame& frame)
{
	unsigned base = frame.baseHeight;
	if (settings.flatWindow && frame.disc > 1.0f)
	{
		const unsigned cap = frame.displayHeight & ~1u;
		unsigned want = unsigned(std::min(double(frame.disc), double(cap))) & ~1u;
		if (want > base)
			base = want;
	}
	else if (settings.adaptiveResolution > 0.f)
	{
		if (frame.disc > 1.0f)
		{
			// Cap in floating point before conversion: near-eye projections can be enormous.
			const unsigned cap = settings.adaptiveGrow ? frame.displayHeight & ~1u : base;
			const float requested = frame.disc * settings.adaptiveResolution;
			unsigned want = double(requested) >= double(cap) ? cap : unsigned(requested) & ~1u;
			if (want < 256)
				want = 256;
			if (settings.adaptiveGrow)
			{
				base = (want > cap) ? cap : want;
			}
			else if (want < base)
				base = want;
		}
	}
	float ss = settings.supersample;
	if (ss < 1.0f)
		ss = 1.0f;
	if (ss > 2.0f)
		ss = 2.0f;
	if (base == frame.baseHeight && ss <= 1.0f)
		return frame.baseHeight;
	unsigned e = unsigned(base * ss) & ~1u;
	return (e < 2) ? 2 : e;
}

inline TargetSize Size(const TargetSettings& settings, const TargetFrame& frame)
{
	// Round up to avoid reallocating the chain for small changes in lens size.
	unsigned side = (RenderExtent(settings, frame) + 31u) & ~31u;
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
