#include "../../../src/xrSound/steam_audio_cache.h"
#include "../../../src/xrSound/audio_cache_decompress.h"
#include <steamaudio/phonon.h>
#include "../../../src/xrSound/crc32c.h"
#include <cassert>
#include <vector>
#include <cstdio>
#ifdef _WIN32
#define SYMBOL GetProcAddress
#else
#include <dlfcn.h>
#define SYMBOL dlsym
#endif
int main(int argc, char** argv)
{
	assert(argc == 3);
#ifdef _WIN32
	auto library = LoadLibraryA(argv[2]);
#else
	auto library = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
#endif
	assert(library);
#define GET(name) \
	auto name##_call = reinterpret_cast<decltype(&name)>(SYMBOL(library, #name)); \
	assert(name##_call)
	GET(iplContextCreate);
	GET(iplContextRelease);
	GET(iplSerializedObjectCreate);
	GET(iplSerializedObjectRelease);
	GET(iplProbeBatchLoad);
	GET(iplProbeBatchCommit);
	GET(iplProbeBatchGetNumProbes);
	GET(iplProbeBatchGetDataSize);
	GET(iplProbeBatchRelease);
	IPLContextSettings settings{};
	settings.version = STEAMAUDIO_VERSION;
	IPLContext context = nullptr;
	assert(iplContextCreate_call(&settings, &context) == IPL_STATUS_SUCCESS);
	using Bytes = std::vector<uint8_t>;
	namespace C = SteamAudioCache;
	Bytes file = C::ReadWholeFile<Bytes>(argv[1]);
	assert(file.size() > 44);
	C::Header h;
	memcpy(&h, file.data(), sizeof(h));
	assert(C::Matches(file, AudioCacheDecompress::kContainerVersion, STEAMAUDIO_VERSION, h.geometry, h.config, Crc32c));
	C::Cursor cursor{ file.data() + sizeof(h), file.data() + file.size() - 4 };
	size_t probes = 0;
	for (uint32_t i = 0; i < h.regions; ++i)
	{
		float bounds[5];
		assert(cursor.Read(bounds, sizeof(bounds)));
		std::vector<IPLSphere> spheres;
		Bytes raw;
		assert(C::UnpackBatch(cursor, spheres, raw, AudioCacheDecompress::Decode));
		IPLSerializedObjectSettings serialized{ raw.data(), raw.size() };
		IPLSerializedObject object = nullptr;
		IPLProbeBatch batch = nullptr;
		assert(iplSerializedObjectCreate_call(context, &serialized, &object) == IPL_STATUS_SUCCESS);
		assert(iplProbeBatchLoad_call(context, object, &batch) == IPL_STATUS_SUCCESS);
		iplProbeBatchCommit_call(batch);
		assert(iplProbeBatchGetNumProbes_call(batch) == int(spheres.size()));
		IPLBakedDataIdentifier path{};
		IPLBakedDataIdentifier room{};
		path.type = IPL_BAKEDDATATYPE_PATHING;
		path.variation = IPL_BAKEDDATAVARIATION_DYNAMIC;
		room.type = IPL_BAKEDDATATYPE_REFLECTIONS;
		room.variation = IPL_BAKEDDATAVARIATION_REVERB;
		assert(iplProbeBatchGetDataSize_call(batch, &path) > 0);
		probes += spheres.size();
		iplProbeBatchRelease_call(&batch);
		iplSerializedObjectRelease_call(&object);
		// the room reverb of the region's home probes, stored once per file
		std::vector<IPLSphere> homes;
		uint32_t reverb_raw;
		C::Cursor reverb;
		assert(C::ReadReverb(cursor, homes, reverb_raw, reverb));
		if (reverb_raw)
		{
			raw.resize(reverb_raw);
			assert(AudioCacheDecompress::Decode(raw.data(), reverb_raw, reverb.p, uint32_t(reverb.Remaining())) == reverb_raw);
			IPLSerializedObjectSettings stored{ raw.data(), raw.size() };
			assert(iplSerializedObjectCreate_call(context, &stored, &object) == IPL_STATUS_SUCCESS);
			assert(iplProbeBatchLoad_call(context, object, &batch) == IPL_STATUS_SUCCESS);
			iplProbeBatchCommit_call(batch);
			assert(iplProbeBatchGetNumProbes_call(batch) == int(homes.size()) && iplProbeBatchGetDataSize_call(batch, &room) > 0);
			iplProbeBatchRelease_call(&batch);
			iplSerializedObjectRelease_call(&object);
		}
	}
	assert(!cursor.Remaining());
	iplContextRelease_call(&context);
#ifdef _WIN32
	FreeLibrary(library);
#else
	dlclose(library);
#endif
	printf("SDK_CACHE_PASS regions=%u probes=%zu; production decode, CRC, SDK load/commit and path/reflection layers\n", h.regions, probes);
}
