#pragma once
#include <array>
#include <cstddef>

namespace BodycamReference
{
enum class RegripAction : unsigned
{
#define REGRIP_ACTION(symbol, key, label) symbol,
#include "regrip_actions.inc"
#undef REGRIP_ACTION
	Count
};
struct RegripActionDescriptor
{
	const char* key;
	const char* label;
	const char* enable;
	const char* chance;
};
inline constexpr std::array<RegripActionDescriptor, static_cast<unsigned>(RegripAction::Count)> RegripActions = { {
#define REGRIP_ACTION(symbol, key, label) { #key, label, "classic_regrip_" #key "_enable", "classic_regrip_" #key "_chance" },
#include "regrip_actions.inc"
#undef REGRIP_ACTION
} };
struct RegripActionSetting
{
	bool enabled = true;
	float chance = 1.f;
};
using RegripActionSettings = std::array<RegripActionSetting, static_cast<unsigned>(RegripAction::Count)>;
}
