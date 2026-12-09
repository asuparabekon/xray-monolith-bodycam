#include "../../../src/xrSound/audio_cache_compress.h"
#include <cassert>
#include <vector>
#include <cstdio>
using Bytes = std::vector<uint8_t>;
namespace C = SteamAudioCache;
struct Sphere
{
	float x, y, z, r;
};
static uint32_t Copy(void* out, uint32_t capacity, const void* in, uint32_t size)
{
	if (size > capacity)
		return 0;
	std::memcpy(out, in, size);
	return size;
}
static bool ShortWrite(const char* p, const void*, size_t)
{
	C::WriteBytes(p, "partial", 7);
	return false;
}
static bool FailedReplace(const char*, const char*)
{
	return false;
}
int main(int argc, char** argv)
{
	assert(argc == 2);
	const Bytes raw = { 1, 2, 3, 4, 5 };
	Bytes decoded;
	std::vector<Sphere> loaded;
	// The little-endian SAB1 batch layout: raw size, packed size, sphere count, spheres, payload (here stored as is).
	const Bytes batch = { 5, 0, 0, 0, 5, 0, 0, 0, 1, 0, 0, 0, 0, 0, 128, 63, 0, 0, 0, 64, 0, 0, 64, 64, 0, 0, 128, 64, 1, 2, 3, 4, 5 };
	C::Cursor cursor{ batch.data(), batch.data() + batch.size() };
	assert(C::UnpackBatch(cursor, loaded, decoded, Copy) && decoded == raw && loaded.size() == 1 && !cursor.Remaining());
	assert(loaded[0].x == 1 && loaded[0].y == 2 && loaded[0].z == 3 && loaded[0].r == 4);
	for (size_t n = 0; n < batch.size(); ++n)
	{
		C::Cursor c{ batch.data(), batch.data() + n };
		assert(!C::UnpackBatch(c, loaded, decoded, Copy));
	}
	for (uint32_t size : { 0u, UINT32_MAX })
	{
		Bytes bad = batch;
		std::memcpy(bad.data(), &size, 4);
		C::Cursor c{ bad.data(), bad.data() + bad.size() };
		assert(!C::UnpackBatch(c, loaded, decoded, Copy));
	}
	Bytes file;
	C::Header header{ C::kMagic, 1, 2, 1, 3, 4, 5 };
	C::Put(file, header);
	C::Put(file, uint32_t(42));
	auto crc = [](const uint8_t*, uint32_t)
	{
		return 42u;
	};
	assert(C::Matches(file, 1, 2, 3, 4, crc));
	assert(!C::Matches(file, 1, 2, 99, 4, crc));
	file.back() = 0xff;
	assert(!C::Matches(file, 1, 2, 3, 4, crc));
	const char* path = argv[1];
	assert(C::WriteAtomic(path, raw.data(), raw.size()));
	assert(!C::WriteAtomic(path, "new", 3, ShortWrite));
	assert(C::ReadWholeFile<Bytes>(path) == raw);
	assert(!C::WriteAtomic(path, "new", 3, C::WriteBytes, FailedReplace));
	assert(C::ReadWholeFile<Bytes>(path) == raw);
	FILE* temporary = std::fopen((std::string(path) + ".tmp").c_str(), "rb");
	assert(!temporary);
	assert(C::WriteAtomic(path, "new", 3));
	assert(C::ReadWholeFile<Bytes>(path) == Bytes({ 'n', 'e', 'w' }));
	std::remove(path);
	assert(C::ReadWholeFile<Bytes>(path).empty());
	std::puts("PASS cache layout/roundtrip/truncation/size guards and atomic short-write/replace-failure recovery");
}
