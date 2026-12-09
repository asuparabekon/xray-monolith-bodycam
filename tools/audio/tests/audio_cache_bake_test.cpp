#include "../../../src/xrSound/steam_audio_cache.h"
#include "../../../src/xrSound/audio_cache_decompress.h"
#include "../../../src/xrSound/crc32c.h"
#include <cassert>
#include <vector>
#include <cstdio>
namespace C = SteamAudioCache;
using Bytes = std::vector<uint8_t>;
struct Sphere
{
	float x, y, z, r;
};
int main(int argc, char** argv)
{
	assert(argc == 2);
	Bytes file = C::ReadWholeFile<Bytes>(argv[1]);
	assert(file.size() > 44);
	C::Header h;
	std::memcpy(&h, file.data(), sizeof(h));
	assert(h.version == AudioCacheDecompress::kContainerVersion);
	assert(C::Matches(file, h.version, h.sdk, h.geometry, h.config, Crc32c));
	C::Cursor c{ file.data() + sizeof(h), file.data() + file.size() - 4 };
	size_t probes = 0;
	size_t raw = 0;
	for (uint32_t i = 0; i < h.regions; ++i)
	{
		float bounds[5];
		assert(c.Read(bounds, sizeof(bounds)));
		std::vector<Sphere> spheres;
		Bytes data;
		assert(C::UnpackBatch(c, spheres, data, AudioCacheDecompress::Decode));
		probes += spheres.size();
		raw += data.size();
		std::vector<Sphere> homes;
		uint32_t reverb_raw;
		C::Cursor reverb;
		assert(C::ReadReverb(c, homes, reverb_raw, reverb) && homes.size() <= spheres.size());
		if (reverb_raw)
		{
			data.resize(reverb_raw);
			assert(AudioCacheDecompress::Decode(data.data(), reverb_raw, reverb.p, uint32_t(reverb.Remaining())) == reverb_raw);
			raw += reverb_raw;
		}
	}
	assert(!c.Remaining());
	uint8_t invalid[4] = { 255, 255, 255, 255 };
	uint8_t output[8];
	assert(AudioCacheDecompress::Decode(output, sizeof(output), invalid, sizeof(invalid)) == 0);
	std::printf(
		"PASS accepted SAB1 CRC/layout/Zstd decode: regions=%u probes=%zu raw=%zu; malformed Zstd rejected\n", h.regions, probes, raw);
}
