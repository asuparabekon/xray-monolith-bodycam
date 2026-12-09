#pragma once
#include <cstdint>

namespace AudioCacheDecompress
{
// The SAB1 container this build reads: version 3, each probe's reverb stored once per file (ReadReverb). Version 1
// (reverb in every region batch) and version 2 (pre-release LZO) are rejected.
constexpr uint32_t kContainerVersion = 3;
// Each batch in it: an SDZ1 packet (version 1), sorted delta ranges, one checksummed Zstd frame. The header and each
// (byte offset, uint32 count) pair are little endian.
constexpr uint32_t kMagic = 0x315a4453;
constexpr uint32_t kVersion = 1;
constexpr uint32_t kHeaderBytes = 16;
constexpr uint32_t kMaxRawBytes = 512u * 1024u * 1024u;

inline uint32_t Read32(const uint8_t* p)
{
	return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
inline void Write32(uint8_t* p, uint32_t value)
{
	for (unsigned i = 0; i < 4; ++i)
		p[i] = uint8_t(value >> (8 * i));
}

// Returns the exact decoded size, or zero. On failure destination contents are unspecified.
// No engine, SDK, filesystem or audio-thread state is accessed.
uint32_t Decode(void* destination, uint32_t capacity, const void* source, uint32_t bytes);
} // namespace AudioCacheDecompress
