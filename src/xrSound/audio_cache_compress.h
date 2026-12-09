#pragma once
// Offline SAB1 writer side: container output and batch encoding. The engine only reads (steam_audio_cache.h).
#include "steam_audio_cache.h"
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX // std::min and std::max
#endif
#include <windows.h>
#endif

namespace SteamAudioCache
{
template <class Bytes, class T>
void Put(Bytes& out, const T& value)
{
	static_assert(std::is_trivially_copyable<T>::value, "cache values must have a fixed binary representation");
	const auto* p = reinterpret_cast<const uint8_t*>(&value);
	out.insert(out.end(), p, p + sizeof(value));
}

inline bool WriteBytes(const char* path, const void* data, size_t bytes)
{
	std::FILE* file = std::fopen(path, "wb");
	if (!file)
		return false;
	const bool written = std::fwrite(data, 1, bytes, file) == bytes;
	const bool closed = std::fclose(file) == 0;
	return written && closed;
}
inline bool ReplaceFile(const char* temporary, const char* destination)
{
#ifdef _WIN32
	return !!MoveFileExA(temporary, destination, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
#else
	return std::rename(temporary, destination) == 0;
#endif
}
// One writer per path (the offline baker). On failure, remove only its temporary sibling.
inline bool WriteAtomic(const char* path, const void* data, size_t bytes, bool (*write)(const char*, const void*, size_t) = WriteBytes,
	bool (*replace)(const char*, const char*) = ReplaceFile)
{
	const std::string temporary = std::string(path) + ".tmp";
	if (write(temporary.c_str(), data, bytes) && replace(temporary.c_str(), path))
		return true;
	std::remove(temporary.c_str());
	return false;
}
} // namespace SteamAudioCache

namespace AudioCacheCompress
{
// Validates a serialized SDK probe batch, then applies path-index deltas and Zstd19.
bool Encode(const void* data, size_t bytes, std::vector<uint8_t>& encoded);

template <class Bytes, class Spheres>
bool AppendBatch(Bytes& out, const void* data, size_t bytes, const Spheres& spheres)
{
	if (!bytes || bytes > SteamAudioCache::kMaxBatchBytes || spheres.size() > UINT32_MAX)
		return false;
	std::vector<uint8_t> encoded;
	if (!Encode(data, bytes, encoded) || encoded.size() > UINT32_MAX)
		return false;
	SteamAudioCache::Put(out, uint32_t(bytes));
	SteamAudioCache::Put(out, uint32_t(encoded.size()));
	SteamAudioCache::Put(out, uint32_t(spheres.size()));
	for (const auto& sphere : spheres)
		SteamAudioCache::Put(out, sphere);
	out.insert(out.end(), encoded.begin(), encoded.end());
	return true;
}

// No reverb batch after a region's route batch (SteamAudioCache::ReadReverb).
template <class Bytes>
void AppendNoReverb(Bytes& out)
{
	for (int i = 0; i < 3; ++i)
		SteamAudioCache::Put(out, uint32_t(0));
}
} // namespace AudioCacheCompress
