#pragma once
#include "audio_cache_decompress.h"
#include "../3rd party/zstd/zstd.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>

namespace AudioCacheEncode
{
struct Range
{
	uint32_t offset, count;
};
using AudioCacheDecompress::Read32;
using AudioCacheDecompress::Write32;
inline void Check(size_t result)
{
	if (ZSTD_isError(result))
		throw std::runtime_error(ZSTD_getErrorName(result));
}
inline std::vector<uint8_t> Encode(const std::vector<uint8_t>& raw, std::vector<Range> ranges, int level = 19)
{
	using namespace AudioCacheDecompress;
	if (raw.empty() || raw.size() > kMaxRawBytes || ranges.size() > UINT32_MAX)
		throw std::runtime_error("invalid raw batch or range count");
	std::sort(ranges.begin(), ranges.end(), [](Range a, Range b) { return a.offset < b.offset; });
	uint64_t previousEnd = 0;
	for (Range range : ranges)
	{
		uint64_t end = uint64_t(range.offset) + uint64_t(range.count) * 4;
		if (!range.count || range.offset < previousEnd || end > raw.size())
			throw std::runtime_error("invalid delta range");
		previousEnd = end;
	}
	std::vector<uint8_t> transformed(raw);
	for (Range range : ranges)
	{
		uint32_t previous = 0;
		for (uint32_t i = 0; i < range.count; ++i)
		{
			auto* p = transformed.data() + range.offset + size_t(i) * 4;
			uint32_t value = Read32(p);
			Write32(p, value - previous);
			previous = value;
		}
	}
	const size_t prefix = kHeaderBytes + ranges.size() * 8;
	std::vector<uint8_t> encoded(prefix + ZSTD_compressBound(raw.size()));
	Write32(encoded.data(), kMagic);
	Write32(encoded.data() + 4, kVersion);
	Write32(encoded.data() + 8, uint32_t(raw.size()));
	Write32(encoded.data() + 12, uint32_t(ranges.size()));
	for (size_t i = 0; i < ranges.size(); ++i)
	{
		Write32(encoded.data() + kHeaderBytes + i * 8, ranges[i].offset);
		Write32(encoded.data() + kHeaderBytes + i * 8 + 4, ranges[i].count);
	}
	std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> context(ZSTD_createCCtx(), ZSTD_freeCCtx);
	if (!context)
		throw std::bad_alloc();
	Check(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_compressionLevel, level));
	Check(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_checksumFlag, 1));
	size_t written =
		ZSTD_compress2(context.get(), encoded.data() + prefix, encoded.size() - prefix, transformed.data(), transformed.size());
	Check(written);
	encoded.resize(prefix + written);
	return encoded;
}
} // namespace AudioCacheEncode
