#pragma once
#include <string>
#include <string_view>
#include <vector>
namespace BodycamReference
{
// Script layers (.anm names) the host skips while Reference drives the hands, because Reference poses
// what they would add itself. Every other layer, and every layer outside Reference, applies.
struct ScriptLayerPolicy
{
	std::vector<std::string> referenceSkipped;
	// Lean layers Classic turns about the camera while aiming (player_hud ClassicAdsLean).
	std::vector<std::string> classicAdsLean;

	bool ClassicAdsLean(std::string_view name) const
	{
		for (const auto& lean : classicAdsLean)
			if (name == lean)
				return true;
		return false;
	}

	bool Apply(bool reference, std::string_view name) const
	{
		if (!reference)
			return true;
		for (const auto& skipped : referenceSkipped)
			if (name == skipped)
				return false;
		return true;
	}
};
}
