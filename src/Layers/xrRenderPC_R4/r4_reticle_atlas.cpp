#include "stdafx.h"
#include "r4_reticle_atlas.h"
#include "../xrRender/texture_file.h"

namespace
{
// The atlas texels of an uncompressed RGBA8 .dds (R in the low byte) of at least two rows, else null
const u8* dds_texels(const u8* data, u64 length, u32& width)
{
	auto read32 = [&](u64 offset)
	{
		u32 v = 0;
		if (offset + 4 <= length)
			memcpy(&v, data + offset, 4);
		return v;
	};
	width = read32(16);
	const bool rgba8 = read32(0) == 0x20534444 /* "DDS " */ && (read32(80) & 0x40) && read32(88) == 32 &&
		read32(92) == 0x000000FF && read32(96) == 0x0000FF00 && read32(100) == 0x00FF0000;
	if (!rgba8 || width < RETICLE_STREAM_WIDTH || width > 16384 || 128 + u64(width) * 4 + RETICLE_RECORD_BYTES > length)
		return nullptr;
	return data + 128;
}
}

// An SVG build stores its settings at load; a .dds atlas has its header read here the first time it is drawn.
const ReticleGlowSettings* reticle_atlas_glow(CTexture* texture)
{
	// IsLoading() first: its acquire publishes the loading thread's writes, bLoaded among them.
	if (!texture || !texture->cName.size() || *texture->cName.c_str() == '$' || texture->IsLoading() || !texture->flags.bLoaded)
		return nullptr;
	ReticleGlowMetadata& metadata = texture->reticle_glow;
	if (metadata.source != ReticleSource::Unknown)
		return metadata.Get();
	metadata.source = ReticleSource::Bitmap;
	string_path file;
	IReader* F = texture_file(file, texture->cName.c_str()) ? FS.r_open(file) : nullptr;
	if (!F)
		return nullptr;
	u32 width = 0;
	const u8* texels = dds_texels(static_cast<const u8*>(F->pointer()), u64(_max(F->length(), 0)), width);
	if (texels && !memcmp(texels, "RETICLE", 7))
	{
		if (texels[RETICLE_HEADER_VERSION] == RETICLE_FORMAT_VERSION)
		{
			metadata.settings = reticle_glow_of(texels, width);
			metadata.source = ReticleSource::BuiltDds;
		}
		else
			Msg("! [RETICLE] %s.dds is reticle atlas format %u and draws nothing; this engine draws format %d: rebuild it "
				"from its SVG",
				texture->cName.c_str(), texels[RETICLE_HEADER_VERSION], RETICLE_FORMAT_VERSION);
	}
	FS.r_close(F);
	return metadata.Get();
}
