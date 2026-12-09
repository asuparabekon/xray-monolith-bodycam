#pragma once
// The SAB1 trailer CRC: CRC32C, initial ~0, no final inversion (as xrCore crc32 computes it). Needs SSE4.2.
#include <nmmintrin.h>
#include <cstdint>
#include <cstring>

inline uint32_t Crc32cUpdate(uint32_t crc, const void* data, size_t size)
{
	const auto* p = static_cast<const uint8_t*>(data);
	while (size >= 8)
	{
		uint64_t word;
		std::memcpy(&word, p, 8);
		crc = uint32_t(_mm_crc32_u64(crc, word));
		p += 8;
		size -= 8;
	}
	while (size--)
		crc = _mm_crc32_u8(crc, *p++);
	return crc;
}
inline uint32_t Crc32c(const void* data, size_t size)
{
	return Crc32cUpdate(~0u, data, size);
}
