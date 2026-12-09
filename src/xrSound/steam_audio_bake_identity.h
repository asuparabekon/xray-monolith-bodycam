#pragma once

// The identity of a baked level file (the SAB1 header's geometry and config hashes) and its region record. The baker
// (steam_audio_bake.cpp) stamps them, the game checks a file against them: one copy for both. Engine-free.
#include <steamaudio/phonon.h>
#include <cstdint>
#include <cstring>
#include <map>
#include <tuple>

namespace SteamAudioBakeIdentity
{
// Part of the config hash: bump it when what a bake computes changes (storage compression does not).
constexpr uint32_t kVersion = 2;
constexpr uint64_t kHashStart = 1469598103934665603ull;

// FNV-1a over 32-bit words, then the bytes left.
inline uint64_t Hash(uint64_t h, const void* data, size_t bytes)
{
	const uint8_t* p = static_cast<const uint8_t*>(data);
	size_t i = 0;
	for (; i + 4 <= bytes; i += 4)
	{
		uint32_t word;
		memcpy(&word, p + i, sizeof(word));
		h = (h ^ word) * 1099511628211ull;
	}
	for (; i < bytes; ++i)
		h = (h ^ p[i]) * 1099511628211ull;
	return h;
}

// [steam_audio_bake] in mod_system_steam_audio.ltx. Both are hashed as raw bytes: their fields are part of the identity.
struct Placement
{
	float spacing_narrow = 1.25f;
	float spacing_stairs = 1.5f;
	float spacing_covered = 2.5f;
	float spacing_open = 5.f;
	int max_probes = 6000; // per region: Steam Audio keeps a probes-squared table per batch
	float overlap = 40.f;
};
struct Quality
{
	float path_range = 150.f; // the longest path, metres along it
	float vis_range = 50.f; // the longest hop between two probes
	float vis_radius = 0.5f; // the visibility samples round a probe
	float vis_threshold = 0.1f;
	int reverb_rays = 16384;
	int reverb_bounces = 128;
	float reverb_simulated = 2.f; // traced; the response kept is the simulator's longest (1.5 s)
};
// [steam_audio_bake_coarse]: one sparse batch over the whole level, kept resident beside the listener's region, so a
// blocked sound in another region still finds a path. Its probes are some of the regions' (steam_audio_bake.cpp).
struct Coarse
{
	float radius = 45.f; // a probe's reach: listeners and sources within it use it
	float vis_range = 120.f; // the longest hop between two probes
	float path_range = 2500.f; // the longest path, metres along it
};

// A level triangle in Steam coordinates: mirroring z reverses the winding.
inline IPLTriangle MirroredTriangle(uint32_t a, uint32_t b, uint32_t c)
{
	return IPLTriangle{ { int(a), int(c), int(b) } };
}

// The acoustic material of a game material, given its lower-case name: -1 leaves it out (passable, or a skip_materials
// part in the name), else the index of the longest [steam_audio_materials] key in the name ("default", 0, when none is).
template <class Materials, class Strings>
int AcousticMaterial(const char* name, bool passable, const Materials& materials, const Strings& skip)
{
	if (passable)
		return -1;
	for (const auto& part : skip)
		if (strstr(name, part.c_str()))
			return -1;
	int best = 0;
	size_t best_size = 0;
	for (size_t k = 1; k < materials.size(); ++k)
		if (materials[k].key.size() > best_size && strstr(name, materials[k].key.c_str()))
			best_size = materials[k].key.size(), best = int(k);
	return best;
}

// The acoustic mesh: vertices (z mirrored), triangles and one material index per triangle.
inline uint64_t GeometryHash(
	const IPLVector3* vertices, size_t vertex_count, const IPLTriangle* triangles, const IPLint32* materials, size_t triangle_count)
{
	uint64_t h = Hash(kHashStart, vertices, vertex_count * sizeof(IPLVector3));
	h = Hash(h, triangles, triangle_count * sizeof(IPLTriangle));
	return Hash(h, materials, triangle_count * sizeof(IPLint32));
}

// The acoustic mesh of a level's collision model into `out` (vertices, triangles, material_indices, skipped, hash):
// triangles whose material_of(library index) is -1 left out. The game's scene and the baker both build it here.
template <class Vertex, class Tri, class MaterialOf, class Mesh>
void BuildMesh(const Vertex* verts, size_t vertex_count, const Tri* tris, size_t tri_count, MaterialOf material_of, Mesh& out)
{
	out.vertices.resize(vertex_count);
	for (size_t i = 0; i < vertex_count; ++i)
		out.vertices[i] = IPLVector3{ verts[i].x, verts[i].y, -verts[i].z };
	out.triangles.reserve(tri_count);
	out.material_indices.reserve(tri_count);
	for (size_t i = 0; i < tri_count; ++i)
	{
		const int m = material_of(tris[i].material);
		if (m < 0)
		{
			++out.skipped;
			continue;
		}
		out.triangles.push_back(MirroredTriangle(tris[i].verts[0], tris[i].verts[1], tris[i].verts[2]));
		out.material_indices.push_back(m);
	}
	out.hash = GeometryHash(out.vertices.data(), out.vertices.size(), out.triangles.data(), out.material_indices.data(), out.triangles.size());
}

// What else the bake depends on: this version, the SDK, the acoustic materials in table order ("default" first; each
// with .key and .material), the skipped material name parts and the bake settings.
template <class Materials, class Strings>
uint64_t ConfigHash(const Materials& materials, const Strings& skip, const Placement& placement, const Quality& quality)
{
	const uint32_t versions[2] = { kVersion, STEAMAUDIO_VERSION };
	uint64_t h = Hash(kHashStart, versions, sizeof(versions));
	for (const auto& m : materials)
	{
		h = Hash(h, m.key.data(), m.key.size());
		h = Hash(h, &m.material, sizeof(IPLMaterial));
	}
	for (const auto& part : skip)
		h = Hash(h, part.data(), part.size());
	h = Hash(h, &placement, sizeof(placement));
	return Hash(h, &quality, sizeof(quality));
}

// The coarse layer's file: the same settings plus its own.
template <class Materials, class Strings>
uint64_t CoarseConfigHash(const Materials& materials, const Strings& skip, const Placement& placement, const Quality& quality, const Coarse& coarse)
{
	return Hash(ConfigHash(materials, skip, placement, quality), &coarse, sizeof(coarse));
}

// Before each region's probe batch: its core (engine x, z) and how far outside it sources still find paths.
struct RegionRecord
{
	float x0, z0, x1, z1, overlap;
};

// Where a region probe's reverb is stored: its home region's reverb batch, at index.
struct Home
{
	uint32_t region, index;
};

// Each region probe's home: the first region, in file order, whose core holds it (game x and z; Steam z is mirrored).
// The baker writes each region's home probes in this order; the game finds them the same way. False if a probe lies
// in no core.
template <class Records, class SphereLists, class HomeLists>
bool FindHomes(const Records& records, const SphereLists& spheres, HomeLists& homes)
{
	std::map<std::tuple<float, float, float>, Home> found;
	homes.resize(records.size());
	for (size_t i = 0; i < records.size(); ++i)
	{
		uint32_t count = 0;
		for (const auto& s : spheres[i])
		{
			const float x = s.center.x, z = -s.center.z;
			const auto& r = records[i];
			if (x >= r.x0 && x <= r.x1 && z >= r.z0 && z <= r.z1 && found.emplace(std::tuple{ s.center.x, s.center.y, s.center.z }, Home{ uint32_t(i), count }).second)
				++count;
		}
	}
	for (size_t i = 0; i < records.size(); ++i)
	{
		homes[i].clear();
		for (const auto& s : spheres[i])
		{
			const auto it = found.find({ s.center.x, s.center.y, s.center.z });
			if (it == found.end())
				return false;
			homes[i].push_back(it->second);
		}
	}
	return true;
}
} // namespace SteamAudioBakeIdentity
