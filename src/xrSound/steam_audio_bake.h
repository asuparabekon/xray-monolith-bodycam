#pragma once

// The Steam Audio level baker. Probes go where the level's listeners and sounds can be (PlaceSeeds, then PlanProbes),
// then Steam Audio bakes paths and the room reverb region by region into a SAB1 file (BakeRegions, steam_audio_cache.h)
// that the game loads for that level, and paths over a sparse subset of the probes into the coarse layer's file
// (CoarseProbes). Engine-free: the game runs it for -steam_audio_bake (steam_audio_bake_engine.cpp), the native tools
// from files (tools/audio/bake_level.cpp).
#include "steam_audio_bake_identity.h"
#include "steam_audio_bake_level.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace SteamAudioBake
{
// The Steam Audio functions the baker calls; the caller fills them in.
#define STEAM_AUDIO_BAKE_API(X) \
	X(iplContextCreate) \
	X(iplContextRelease) \
	X(iplEmbreeDeviceCreate) \
	X(iplEmbreeDeviceRelease) \
	X(iplSceneCreate) \
	X(iplSceneRelease) \
	X(iplSceneCommit) \
	X(iplStaticMeshCreate) \
	X(iplStaticMeshRelease) \
	X(iplStaticMeshAdd) \
	X(iplProbeBatchCreate) \
	X(iplProbeBatchRelease) \
	X(iplProbeBatchAddProbe) \
	X(iplProbeBatchCommit) \
	X(iplProbeBatchSave) \
	X(iplProbeBatchGetDataSize) \
	X(iplPathBakerBake) \
	X(iplReflectionsBakerBake) \
	X(iplSerializedObjectCreate) \
	X(iplSerializedObjectRelease) \
	X(iplSerializedObjectGetData) \
	X(iplSerializedObjectGetSize) \
	X(iplOpenCLDeviceListCreate) \
	X(iplOpenCLDeviceListRelease) \
	X(iplOpenCLDeviceListGetNumDevices) \
	X(iplOpenCLDeviceListGetDeviceDesc) \
	X(iplOpenCLDeviceCreate) \
	X(iplOpenCLDeviceRelease) \
	X(iplRadeonRaysDeviceCreate) \
	X(iplRadeonRaysDeviceRelease)

struct Api
{
#define STEAM_AUDIO_BAKE_POINTER(name) decltype(&::name) name = nullptr;
	STEAM_AUDIO_BAKE_API(STEAM_AUDIO_BAKE_POINTER)
#undef STEAM_AUDIO_BAKE_POINTER
};

struct Bytes
{
	const uint8_t* data;
	size_t size;
};

struct AcousticKey
{
	std::string key; // lower case
	IPLMaterial material;
};

// A sound at a fixed place (steam_audio_bake_sources.ltx). up: what it plays on faces (an anomaly's), zero if unknown.
struct Source
{
	Vec3 p, up;
};
// A line of steam_audio_bake_sources.ltx, "x, y, z" or "x, y, z, up x, up y, up z", nothing else on it.
inline bool ParseSource(const char* line, Source& s)
{
	int end = 0;
	const int n = sscanf(line, "%f , %f , %f %n, %f , %f , %f %n", &s.p.x, &s.p.y, &s.p.z, &end, &s.up.x, &s.up.y, &s.up.z, &end);
	const bool finite = std::isfinite(s.p.x) && std::isfinite(s.p.y) && std::isfinite(s.p.z) &&
		(n == 3 || (std::isfinite(s.up.x) && std::isfinite(s.up.y) && std::isfinite(s.up.z)));
	return (n == 3 || n == 6) && line[end] == 0 && finite;
}

struct Inputs
{
	Bytes cform, ai; // level.cform, level.ai
	std::vector<LibraryMaterial> library;
	std::vector<AcousticKey> materials; // [steam_audio_materials], "default" first
	std::vector<std::string> skip; // [steam_audio] skip_materials, lower case
	SteamAudioBakeIdentity::Placement placement;
	SteamAudioBakeIdentity::Quality quality;
	uint64_t config_hash; // the game's SteamAudioBakeIdentity::ConfigHash of the same settings
	uint64_t coarse_config_hash; // and its CoarseConfigHash, for the coarse layer's file
	SteamAudioBakeIdentity::Coarse coarse;
	int coarse_max_probes = 5000; // [steam_audio_bake_coarse] max_probes: a limit, not part of the identity
	bool coarse_layer = false; // BakeRegions: paths only (the coarse layer)
	std::vector<Source> sources; // sounds at fixed places: each gets a probe
	unsigned threads;
	void (*log)(const char* line);
};

struct Level
{
	Mesh mesh;
	Nav nav;
	std::vector<int> acoustic; // per library material: its acoustic material, -1 left out
	std::vector<int> walls; // per library material: 0, or -1 for passable ones (what stops a player)
};

struct Seed
{
	Vec3 p;
	float radius;
};

// The stages throw std::runtime_error.
Level ReadLevel(const Inputs& in);
std::vector<Seed> PlaceSeeds(const Level& level, const Inputs& in);
std::vector<IPLSphere> PlanProbes(const Level& level, const Inputs& in, const std::vector<Seed>& seeds);
void BakeRegions(const Level& level, const Inputs& in, const std::vector<IPLSphere>& probes, const Api& api, const char* path);

// All of it. On failure, `error` says why and an earlier file at `path` stays as it was.
// The regions into path and the coarse path layer into coarse_path; either may be null.
bool Bake(const Inputs& in, const Api& api, const char* path, const char* coarse_path, std::string& error);
} // namespace SteamAudioBake
