#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string_view>

namespace AudioTestTexturesPolicy
{
enum class Shape
{
	Keep,
	Flat,
	Cube
};
inline bool KeepName(std::string_view name)
{
	// UI dimensions and shader lookup data are functional, not world decoration.
	for (auto prefix : { "ui", "font", "map", "pda", "hud", "icon", "inventory", "ed/", "fx/", "effects", "grad", "shader", "light", "lut",
			 "noise", "internal/", "$" })
		if (name.substr(0, std::strlen(prefix)) == prefix)
			return true;
	return false;
}
inline Shape Classify(const void* bytes, std::size_t size)
{
	if (size < 128)
		return Shape::Keep;
	std::uint32_t h[37] = {};
	std::memcpy(h, bytes, size < sizeof(h) ? size : sizeof(h));
	if (h[0] != 0x20534444 || h[1] != 124 || h[19] != 32 || !h[3] || !h[4])
		return Shape::Keep;
	if (h[28] & 0x200000)
		return Shape::Keep; // volume: often a shader lookup
	bool cube = (h[28] & 0x200) != 0;
	if (h[21] == 0x30315844) // DX10 extension
	{
		if (size < 148 || h[33] != 3 || h[35] != 1)
			return Shape::Keep; // 2D only, no arrays
		cube = (h[34] & 4) != 0;
	}
	if (cube)
		return Shape::Cube;
	// Tiny helpers cost little and can encode data the shader needs.
	if (h[3] <= 128 && h[4] <= 128)
		return Shape::Keep;
	return Shape::Flat;
}
}
