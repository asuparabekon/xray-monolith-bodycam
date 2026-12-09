#pragma once

// SAB1 container reader. SDK objects, engine paths and codec choice belong to the caller.
// The decompress callback keeps it testable. The writer is audio_cache_compress.h.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <type_traits>

namespace SteamAudioCache
{
constexpr uint32_t kMagic = 0x31424153;
struct Header
{
	uint32_t magic, version, sdk, regions;
	uint64_t geometry, config, nav;
};
static_assert(sizeof(Header) == 40, "SAB1 header layout");

struct Cursor
{
	const uint8_t* p;
	const uint8_t* end;
	size_t Remaining() const { return size_t(end - p); }
	bool Read(void* destination, size_t bytes)
	{
		if (bytes > Remaining())
			return false;
		if (bytes)
			std::memcpy(destination, p, bytes);
		p += bytes;
		return true;
	}
	template <class T>
	bool Get(T& value)
	{
		static_assert(std::is_trivially_copyable<T>::value, "cache values must have a fixed binary representation");
		return Read(&value, sizeof(value));
	}
};

template <class Bytes, class Crc>
bool Matches(const Bytes& data, uint32_t version, uint32_t sdk, uint64_t geometry, uint64_t config, Crc crc, bool check_crc = true)
{
	if (data.size() < sizeof(Header) + sizeof(uint32_t) || data.size() - sizeof(uint32_t) > UINT32_MAX)
		return false;
	Header header;
	uint32_t stored_crc;
	std::memcpy(&header, data.data(), sizeof(header));
	std::memcpy(&stored_crc, data.data() + data.size() - sizeof(stored_crc), sizeof(stored_crc));
	return header.magic == kMagic && header.version == version && header.sdk == sdk && header.geometry == geometry &&
		header.config == config && (!check_crc || crc(data.data(), uint32_t(data.size() - sizeof(stored_crc))) == stored_crc);
}

// Each batch carries raw/packed lengths and probe spheres. Raw size is capped before allocation;
// a single batch larger than 512 MiB is not suitable for this runtime's bounded cache loading.
constexpr uint32_t kMaxBatchBytes = 512u * 1024u * 1024u;
// A batch's spheres and where its packed bytes are, without decompressing them; the cursor moves past it.
template <class Spheres>
bool ReadBatch(Cursor& cursor, Spheres& spheres, uint32_t& raw, Cursor& packed)
{
	uint32_t packed_bytes, count;
	if (!cursor.Get(raw) || !cursor.Get(packed_bytes) || !cursor.Get(count) || !raw || raw > kMaxBatchBytes || !packed_bytes)
		return false;
	using Sphere = typename Spheres::value_type;
	const uint64_t sphere_bytes = uint64_t(count) * sizeof(Sphere);
	if (sphere_bytes + packed_bytes > cursor.Remaining())
		return false;
	spheres.resize(count);
	if (!cursor.Read(spheres.data(), size_t(sphere_bytes)))
		return false;
	packed = { cursor.p, cursor.p + packed_bytes };
	cursor.p += packed_bytes;
	return true;
}

// Each region's route batch is followed by its reverb batch: the reverb of the probes whose home is the region's core
// (their first region by file order whose core holds them), stored once per file. Raw size 0 = none: the coarse layer,
// or a region home to no probe.
template <class Spheres>
bool ReadReverb(Cursor& cursor, Spheres& spheres, uint32_t& raw, Cursor& packed)
{
	Cursor peek = cursor;
	uint32_t packed_bytes, count;
	if (!peek.Get(raw) || !peek.Get(packed_bytes) || !peek.Get(count))
		return false;
	if (raw)
		return ReadBatch(cursor, spheres, raw, packed);
	spheres.clear();
	cursor = peek;
	packed = { cursor.p, cursor.p };
	return !packed_bytes && !count;
}

template <class Bytes, class Spheres, class Decompress>
bool UnpackBatch(Cursor& cursor, Spheres& spheres, Bytes& data, Decompress decompress)
{
	uint32_t raw;
	Cursor packed;
	if (!ReadBatch(cursor, spheres, raw, packed))
		return false;
	data.resize(raw);
	return decompress(data.data(), raw, packed.p, uint32_t(packed.Remaining())) == raw;
}

struct CloseFile
{
	void operator()(std::FILE* f) const { std::fclose(f); }
};
using File = std::unique_ptr<std::FILE, CloseFile>;

template <class Bytes>
Bytes ReadWholeFile(const char* path)
{
	Bytes data;
	File file(std::fopen(path, "rb"));
	if (!file || std::fseek(file.get(), 0, SEEK_END) != 0)
		return data;
	const long size = std::ftell(file.get());
	if (size <= 0 || std::fseek(file.get(), 0, SEEK_SET) != 0)
		return data;
	data.resize(size_t(size));
	if (std::fread(data.data(), 1, data.size(), file.get()) != data.size())
		data.clear();
	return data;
}
} // namespace SteamAudioCache
