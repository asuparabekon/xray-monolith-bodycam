#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

// DDS storage layout, validated before reading any subresource. No engine deps.
namespace texture_stream
{
struct mip_span
{
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t pitch = 0;
	uint32_t bytes = 0;
	uint32_t depth = 1;
	uint32_t slice = 0;
	uint64_t offset = 0;
};
struct dds_layout
{
	uint32_t format = 0;
	uint32_t count = 0;
	uint32_t arrays = 1;
	uint32_t dimension = 3;
	bool cube = false;
	std::array<mip_span, 15> mips{};
	uint64_t end = 0;
	uint64_t chain_bytes = 0;
	uint32_t first_at_most(uint32_t size, uint32_t minimum = 0) const
	{
		uint32_t first = (std::min)(minimum, count - 1);
		while (first + 1 < count && (mips[first].width > size || mips[first].height > size || mips[first].depth > size))
			++first;
		return first;
	}
	uint64_t bytes_from(uint32_t first) const { return (chain_bytes - (mips[first].offset - mips[0].offset)) * arrays; }
};
inline uint32_t little32(const uint8_t* p)
{
	return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
inline bool parse_dds(const uint8_t* h, size_t header_bytes, uint64_t file_bytes, dds_layout& result)
{
	if (header_bytes < 128 || file_bytes < 128 || little32(h) != 0x20534444 || little32(h + 4) != 124 || little32(h + 76) != 32)
		return false;
	uint32_t w = little32(h + 16);
	uint32_t height = little32(h + 12);
	uint32_t depth = (std::max)(1u, little32(h + 24));
	uint32_t count = (std::max)(1u, little32(h + 28));
	uint32_t caps = little32(h + 112);
	uint32_t pf = little32(h + 80);
	if (!w || !height || w > 16384 || height > 16384 || depth > 2048 || count > 15)
		return false;
	dds_layout parsed;
	parsed.count = count;
	parsed.cube = (caps & 0x200) != 0;
	parsed.dimension = (caps & 0x200000) ? 4 : 3;
	if (parsed.cube)
	{
		if ((caps & 0xfc00) != 0xfc00 || w != height || depth != 1)
			return false;
		parsed.arrays = 6;
	}
	if (parsed.dimension == 4 && parsed.cube)
		return false;
	if (parsed.dimension != 4 && depth != 1 && little32(h + 84) != 0x30315844)
		return false;
	uint32_t format = 0;
	uint32_t block = 0;
	uint32_t bits = 0;
	uint64_t offset = 128;
	if (pf & 4)
	{
		switch (little32(h + 84))
		{
		case 0x31545844:
			format = 71;
			break;
		case 0x32545844:
		case 0x33545844:
			format = 74;
			break;
		case 0x34545844:
		case 0x35545844:
			format = 77;
			break;
		case 0x31495441:
		case 0x55344342:
			format = 80;
			break;
		case 0x53344342:
			format = 81;
			break;
		case 0x32495441:
		case 0x55354342:
			format = 83;
			break;
		case 0x53354342:
			format = 84;
			break;
		case 36:
			format = 11;
			break;
		case 110:
			format = 13;
			break;
		case 111:
			format = 54;
			break;
		case 112:
			format = 34;
			break;
		case 113:
			format = 10;
			break;
		case 114:
			format = 41;
			break;
		case 115:
			format = 16;
			break;
		case 116:
			format = 2;
			break;
		case 0x30315844:
			if (header_bytes < 148 || file_bytes < 148)
				return false;
			offset = 148;
			format = little32(h + 128);
			parsed.dimension = little32(h + 132);
			parsed.arrays = little32(h + 140);
			parsed.cube = (little32(h + 136) & 4) != 0;
			if (!parsed.arrays || parsed.arrays > 2048 || (little32(h + 136) & ~4u) || parsed.dimension < 2 || parsed.dimension > 4)
				return false;
			if (parsed.dimension == 2 && (height != 1 || depth != 1))
				return false;
			if (parsed.dimension == 3 && depth != 1)
				return false;
			if (parsed.dimension == 4 && (parsed.arrays != 1 || parsed.cube))
				return false;
			if (parsed.cube)
			{
				if (parsed.dimension != 3 || w != height || parsed.arrays > 341)
					return false;
				parsed.arrays *= 6;
			}
			break;
		default:
			return false;
		}
	}
	else
	{
		const uint32_t bpp = little32(h + 88);
		const uint32_t r = little32(h + 92);
		const uint32_t g = little32(h + 96);
		const uint32_t b = little32(h + 100);
		const uint32_t a = little32(h + 104);
		if ((pf & 0x40) && bpp == 32 && r == 0xff && g == 0xff00 && b == 0xff0000 && a == 0xff000000)
			format = 28;
		else if ((pf & 0x40) && bpp == 32 && r == 0xff0000 && g == 0xff00 && b == 0xff && a == 0xff000000)
			format = 87;
		else if ((pf & 0x40) && bpp == 32 && r == 0xff0000 && g == 0xff00 && b == 0xff && a == 0)
			format = 88;
		else if ((pf & 0x40) && bpp == 16 && r == 0xf800 && g == 0x7e0 && b == 0x1f)
			format = 85;
		else if ((pf & 0x40) && bpp == 16 && r == 0x7c00 && g == 0x3e0 && b == 0x1f && a == 0x8000)
			format = 86;
		// Legacy luminance requires channel replication, unlike typed DX10 R/RG.
		// Use the conversion streaming path to preserve established shader values.
		else if (pf & 0x20000)
			return false;
		else if ((pf & 2) && bpp == 8)
			format = 65;
		else
			return false; // legacy conversion layouts use the established decoder
	}
	switch (format)
	{
	case 71:
	case 72:
	case 80:
	case 81:
		block = 8;
		break;
	case 74:
	case 75:
	case 77:
	case 78:
	case 83:
	case 84:
	case 95:
	case 96:
	case 98:
	case 99:
		block = 16;
		break;
	case 2:
	case 3:
	case 4:
		bits = 128;
		break;
	case 6:
	case 7:
	case 8:
		bits = 96;
		break;
	case 10:
	case 11:
	case 12:
	case 13:
	case 14:
	case 16:
	case 17:
	case 18:
		bits = 64;
		break;
	case 24:
	case 25:
	case 26:
	case 28:
	case 29:
	case 30:
	case 31:
	case 32:
	case 34:
	case 35:
	case 36:
	case 37:
	case 38:
	case 41:
	case 42:
	case 43:
	case 67:
	case 87:
	case 88:
	case 91:
	case 93:
		bits = 32;
		break;
	case 49:
	case 50:
	case 51:
	case 52:
	case 54:
	case 56:
	case 57:
	case 58:
	case 59:
	case 85:
	case 86:
	case 115:
		bits = 16;
		break;
	case 61:
	case 62:
	case 63:
	case 64:
	case 65:
		bits = 8;
		break;
	default:
		return false; // typeless, depth/planar and unknown layouts are not guessed
	}
	uint32_t maximum = 1;
	for (uint32_t n = (std::max)((std::max)(w, height), depth); n > 1; n >>= 1)
		++maximum;
	if (count > maximum || (block && parsed.dimension == 4))
		return false;
	parsed.format = format;
	const uint64_t begin = offset;
	for (uint32_t i = 0; i < count; ++i)
	{
		const uint64_t pitch = block ? uint64_t((w + 3) / 4) * block : (uint64_t(w) * bits + 7) / 8;
		const uint64_t slice = pitch * (block ? (height + 3) / 4 : height);
		const uint64_t size = slice * depth;
		if (size > 0xffffffffull || offset > file_bytes || size > file_bytes - offset)
			return false;
		// Padded legacy rows require decoder conversion; do not misinterpret bytes.
		if (i == 0 && !block && (little32(h + 8) & 8) && little32(h + 20) != pitch)
			return false;
		parsed.mips[i] = { w, height, uint32_t(pitch), uint32_t(size), depth, uint32_t(slice), offset };
		offset += size;
		w = (std::max)(1u, w / 2);
		height = (std::max)(1u, height / 2);
		depth = (std::max)(1u, depth / 2);
	}
	parsed.chain_bytes = offset - begin;
	if (parsed.chain_bytes > (file_bytes - begin) / parsed.arrays)
		return false;
	parsed.end = begin + parsed.chain_bytes * parsed.arrays;
	result = parsed;
	return true;
}
}
