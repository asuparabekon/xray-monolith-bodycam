#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "../../../gamedata/shaders/r3/reticle_layout.h"

// A reticle atlas's authored glow ([illumination] and [fibre] glow_size / glow_strength)
struct ReticleGlowSettings
{
	float illum_size = 1.f;
	float illum_strength = 1.f;
	float fibre_size = 1.f;
	float fibre_strength = 1.f;
};

// The glow a reticle atlas authors, from its texels: row 0 the header, row 1 from the settings record, `width`
// texels a row
inline ReticleGlowSettings reticle_glow_of(const std::uint8_t* texels, std::uint32_t width)
{
	const std::uint8_t* record = texels + std::size_t(width) * 4;
	const bool fibre = texels[RETICLE_HEADER_FLAGS] & RETICLE_FLAG_FIBRE;
	return { record[RETICLE_RECORD_GLOW_SIZE] / 32.f, record[RETICLE_RECORD_GLOW_STRENGTH] / 32.f,
		record[RETICLE_RECORD_FIBRE_GLOW_SIZE] / 32.f, fibre ? record[RETICLE_RECORD_FIBRE_GLOW_STRENGTH] / 32.f : 0.f };
}

// Where a reticle texture came from (r__reticle_source)
enum class ReticleSource : std::uint8_t
{
	Unknown, // not looked at yet (a .dds header is read on first use)
	Bitmap,
	YourDrawing, // appdata\reticles\<texture>.svg + .reticle.ini, built in game
	ShippedDrawing, // gamedata\textures\<texture>.svg + .reticle.ini, built in game
	BuiltDds // a .dds reticle atlas built ahead (svg_to_vector or the studio's save)
};

struct ReticleGlowMetadata
{
	ReticleGlowSettings settings{};
	ReticleSource source = ReticleSource::Unknown;

	const ReticleGlowSettings* Get() const { return source >= ReticleSource::YourDrawing ? &settings : nullptr; }
};

// The glow settings of one frame. The glow targets are shared, so one set applies: the component maxima of the
// visible sights, so draw order cannot change them.
// PiP (fork): the aimed scope's own settings win over the maxima (active_scope).
struct ReticleGlowFrame
{
	std::uint32_t frame = std::uint32_t(-1);
	ReticleGlowSettings settings{};
	bool selected = false;
	bool primary = false;

	void Note(std::uint32_t current, const ReticleGlowSettings& value, bool active_scope)
	{
		if (frame != current)
		{
			frame = current;
			selected = primary = false;
		}
		if (primary && !active_scope)
			return;
		if (!selected || active_scope)
			settings = value;
		else
		{
			settings.illum_size = std::max(settings.illum_size, value.illum_size);
			settings.illum_strength = std::max(settings.illum_strength, value.illum_strength);
			settings.fibre_size = std::max(settings.fibre_size, value.fibre_size);
			settings.fibre_strength = std::max(settings.fibre_strength, value.fibre_strength);
		}
		selected = true;
		primary = active_scope;
	}
	ReticleGlowSettings Get(std::uint32_t current) const { return frame == current && selected ? settings : ReticleGlowSettings{}; }
};
