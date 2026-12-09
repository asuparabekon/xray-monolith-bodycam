#include "audio_cache_decompress.h"
#include "../3rd party/zstd/zstd.h"

namespace AudioCacheDecompress
{
uint32_t Decode(void* destination, uint32_t capacity, const void* source, uint32_t bytes)
{
	if (!destination || !source || !capacity || capacity > kMaxRawBytes || bytes < kHeaderBytes)
		return 0;
	const auto* input = static_cast<const uint8_t*>(source);
	if (Read32(input) != kMagic || Read32(input + 4) != kVersion || Read32(input + 8) != capacity)
		return 0;
	const uint32_t ranges = Read32(input + 12);
	const uint64_t frameOffset = kHeaderBytes + uint64_t(ranges) * 8;
	if (frameOffset >= bytes)
		return 0;
	uint64_t previousEnd = 0;
	for (uint32_t i = 0; i < ranges; ++i)
	{
		const auto* range = input + kHeaderBytes + size_t(i) * 8;
		const uint32_t offset = Read32(range);
		const uint32_t count = Read32(range + 4);
		const uint64_t end = uint64_t(offset) + uint64_t(count) * 4;
		if (!count || offset < previousEnd || end > capacity)
			return 0;
		previousEnd = end;
	}
	const auto* frame = input + size_t(frameOffset);
	const size_t frameBytes = bytes - size_t(frameOffset);
	if (ZSTD_getFrameContentSize(frame, frameBytes) != capacity)
		return 0;
	struct DCtxHolder
	{
		ZSTD_DCtx* ctx = nullptr;
		~DCtxHolder()
		{
			if (ctx)
				ZSTD_freeDCtx(ctx);
		}
	};
	thread_local DCtxHolder holder;
	if (!holder.ctx)
		holder.ctx = ZSTD_createDCtx();
	ZSTD_DCtx* context = holder.ctx;
	if (!context)
		return 0;
	const size_t configured = ZSTD_DCtx_setParameter(context, ZSTD_d_windowLogMax, 29);
	const size_t decoded = ZSTD_isError(configured) ? configured : ZSTD_decompressDCtx(context, destination, capacity, frame, frameBytes);
	if (ZSTD_isError(decoded) || decoded != capacity)
		return 0;
	auto* output = static_cast<uint8_t*>(destination);
	for (uint32_t i = 0; i < ranges; ++i)
	{
		const auto* range = input + kHeaderBytes + size_t(i) * 8;
		const uint32_t offset = Read32(range);
		const uint32_t count = Read32(range + 4);
		uint32_t previous = 0;
		for (uint32_t j = 0; j < count; ++j)
		{
			auto* value = output + offset + size_t(j) * 4;
			previous += Read32(value);
			Write32(value, previous);
		}
	}
	return capacity;
}
} // namespace AudioCacheDecompress
