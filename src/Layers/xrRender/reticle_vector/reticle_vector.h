// Vector reticles built from an SVG: a reticle drawing (<texture>.svg, layer rules in reticle_vector_svg.h) and
// its settings (<texture>.reticle.ini) become the reticle atlas that core's gamedata/shaders/r3/reticle_vector.h
// draws (layout in reticle_layout.h, every byte in reticle_vector.h). The engine (r4_reticle_vector.cpp) builds it in
// memory, and writes it as .dds when the player's reticle is saved; the command-line tool (tools/reticle_vector)
// writes it as .dds outside the game.
#pragma once

#include "../../../../gamedata/shaders/r3/reticle_layout.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace reticle_vector
{
// A file the settings name (the holographic mask), relative to the settings file; empty when it is missing.
using ReadFile = std::function<std::vector<std::uint8_t>(const std::string& relative)>;

struct Texture
{
	// powers of two
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::vector<std::uint8_t> rgba; // width * height texels, R first, row by row, one mip
};

struct Report
{
	std::vector<std::string> errors; // any error means no texture
	std::vector<std::string> warnings; // the build went ahead, but something in the drawing draws nothing
	std::vector<std::string> notes; // what was built
};

// Builds the texture of `texture_name` (the game texture path, for messages). Returns false with the reasons in
// report.errors when the drawing or the settings are not usable. Reentrant: no state outside the call.
bool Build(const std::string& texture_name, const std::string& svg, const std::string& settings, const ReadFile& read, Texture& out,
	Report& report);

// The texture as a .dds file: uncompressed RGBA8, one mip.
std::vector<std::uint8_t> DdsFile(const Texture& texture);
}
