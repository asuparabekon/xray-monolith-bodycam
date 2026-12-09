#pragma once

// A level's bake inputs, parsed from the bytes of level.cform and level.ai, and the ray scene over its triangles
// (steam_audio_bake_bvh.h). Engine-free: the engine and the native tests feed it the same files.
#include "steam_audio_bake_bvh.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace SteamAudioBake
{
using SteamAudioPhysics::Vec3;

// The game material library in its own order (CGameMtlLibrary): a material's index is its position.
struct LibraryMaterial
{
	uint32_t id;
	std::string name;
	bool passable;
	bool dynamic;
};

struct Mesh
{
	struct Tri
	{
		uint32_t verts[3];
		uint32_t material; // library index
	};
	std::vector<Vec3> verts;
	std::vector<Tri> tris;
};

// hdrCFORM {u32 version (4), u32 vertcount, u32 facecount, Fbox aabb}, Fvector verts[], CDB::TRI tris[] (16 bytes:
// u32 verts[3], then material:14 in the low bits). The file stores game material IDs; CLevel::Load_GameSpecific_CFORM
// maps each to the first non-dynamic library material with that ID, and so does this.
inline Mesh ReadMesh(const uint8_t* data, size_t size, const std::vector<LibraryMaterial>& library)
{
	uint32_t header[3];
	if (size < 36)
		throw std::runtime_error("level.cform is too short");
	memcpy(header, data, sizeof(header));
	const uint32_t vertex_count = header[1], tri_count = header[2];
	if (header[0] != 4 || 36 + uint64_t(vertex_count) * 12 + uint64_t(tri_count) * 16 > size)
		throw std::runtime_error("level.cform is not version 4");
	std::unordered_map<uint32_t, uint32_t> index_of;
	for (uint32_t i = 0; i < library.size(); ++i)
		if (!library[i].dynamic)
			index_of.emplace(library[i].id, i);
	Mesh mesh;
	mesh.verts.resize(vertex_count);
	memcpy(mesh.verts.data(), data + 36, size_t(vertex_count) * 12);
	mesh.tris.resize(tri_count);
	const uint8_t* t = data + 36 + size_t(vertex_count) * 12;
	for (Mesh::Tri& tri : mesh.tris)
	{
		uint32_t raw[4];
		memcpy(raw, t, sizeof(raw));
		t += sizeof(raw);
		const auto found = index_of.find(raw[3] & 0x3fffu);
		if (found == index_of.end())
			throw std::runtime_error("level.cform uses game material " + std::to_string(raw[3] & 0x3fffu) + ", which the library lacks");
		if (raw[0] >= vertex_count || raw[1] >= vertex_count || raw[2] >= vertex_count)
			throw std::runtime_error("level.cform has a vertex index out of range");
		tri = { { raw[0], raw[1], raw[2] }, found->second };
	}
	return mesh;
}

// The AI map's floor points, and the hash of what decides them that a baked file records.
struct Nav
{
	std::vector<Vec3> floors;
	uint64_t hash = 0;
};

// hdrNODES {u32 version, u32 count, float size, float size_y, Fbox aabb, xrGUID guid} (56 bytes), then the nodes:
// version 10 is 23 bytes with a 24-bit packed xz at 18 and u16 y after it; version 13 is 25 bytes with a 32-bit xz at 19.
inline Nav ReadNav(const uint8_t* data, size_t size)
{
	if (size < 56)
		throw std::runtime_error("level.ai is too short");
	uint32_t version, count;
	float cell, height;
	Vec3 lo, hi;
	memcpy(&version, data, 4);
	memcpy(&count, data + 4, 4);
	memcpy(&cell, data + 8, 4);
	memcpy(&height, data + 12, 4);
	memcpy(&lo, data + 16, 12);
	memcpy(&hi, data + 28, 12);
	const bool large = version == 13;
	const size_t node_size = large ? 25 : 23, at = large ? 19 : 18, xz_size = large ? 4 : 3;
	if ((version != 10 && !large) || size - 56 < uint64_t(count) * node_size)
		throw std::runtime_error("level.ai has an unknown version");
	const auto finite = [](const Vec3& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); };
	if (!std::isfinite(cell) || cell <= 0 || !std::isfinite(height) || height < 0 || !finite(lo) || !finite(hi) || hi.x < lo.x ||
		hi.y < lo.y || hi.z < lo.z || double(hi.x - lo.x) / cell > 1e9 || double(hi.z - lo.z) / cell > 1e9)
		throw std::runtime_error("level.ai has invalid dimensions");
	Nav nav;
	const auto hash = [&nav](const uint8_t* p, size_t bytes)
	{
		for (size_t i = 0; i < bytes; ++i)
			nav.hash = (nav.hash ^ p[i]) * 1099511628211ull;
	};
	nav.hash = 1469598103934665603ull;
	hash(data, 56);
	const uint32_t row = uint32_t(std::floor((hi.z - lo.z) / cell + 0.001f + 1.5f));
	nav.floors.resize(count);
	for (uint32_t i = 0; i < count; ++i)
	{
		const uint8_t* node = data + 56 + size_t(i) * node_size;
		uint32_t xz = 0;
		uint16_t y = 0;
		memcpy(&xz, node + at, xz_size);
		memcpy(&y, node + at + xz_size, 2);
		hash(node + at, xz_size + 2);
		nav.floors[i] = { float(xz / row) * cell + lo.x, float(y) / 65535.f * height + lo.y, float(xz % row) * cell + lo.z };
	}
	return nav;
}

// The mesh in a BVH: material_of[library index] is the material a hit reports, -1 to leave the triangle out.
class Rays final : public SteamAudioPhysics::Rays
{
public:
	Rays(const Mesh& mesh, const std::vector<int>& material_of)
	{
		std::vector<LevelBvh::BvhTriangle> kept;
		kept.reserve(mesh.tris.size());
		for (const Mesh::Tri& t : mesh.tris)
			if (material_of[t.material] >= 0)
				kept.push_back({ { t.verts[0], t.verts[1], t.verts[2] }, material_of[t.material] });
		bvh_.Build(mesh.verts.data(), kept.data(), kept.size(), {});
	}

	bool First(const Vec3& from, const Vec3& dir, float range, float& distance, int& material) const override
	{
		return bvh_.First(from, dir, range, distance, material);
	}
	bool Face(const Vec3& from, const Vec3& dir, float range, float& distance, Vec3& normal) const
	{
		return bvh_.Face(from, dir, range, distance, normal);
	}
	int All(const Vec3& a, const Vec3& b, float* distances, int* materials, int max) const override
	{
		return bvh_.All(a, b, distances, materials, max);
	}

private:
	LevelBvh::Bvh bvh_;
};

// Where a probe goes above a floor point: ear height (1.6 m), or half the headroom under a lower ceiling, so it never
// sits in or against the ceiling (rays from there see nothing). False when there is no room for one (under 0.4 m).
inline bool Ear(const SteamAudioPhysics::Rays& rays, const Vec3& floor, Vec3& ear)
{
	float d;
	int m;
	const float headroom = rays.First(floor + Vec3(0, 0.05f, 0), Vec3(0, 1, 0), 1.75f, d, m) ? d + 0.05f : 1.8f;
	ear = floor + Vec3(0, headroom >= 1.8f ? 1.6f : headroom * 0.5f, 0);
	return headroom >= 0.4f;
}

// The probe spacing a point's enclosure asks for: 0.35 x the median horizontal free distance over 16 rays, kept within
// [narrow, open]. The rays reach only as far as can matter (open / 0.35).
inline float EnclosureSpacing(const SteamAudioPhysics::Rays& rays, const Vec3& p, float narrow, float open)
{
	const float range = open / 0.35f;
	float distances[16];
	for (int i = 0; i < 16; ++i)
	{
		const float a = i * 6.28318530718f / 16;
		float d;
		int m;
		distances[i] = rays.First(p, Vec3(std::cos(a), 0, std::sin(a)), range, d, m) ? d : range;
	}
	std::nth_element(distances, distances + 8, distances + 16);
	return std::clamp(0.35f * distances[8], narrow, open);
}
} // namespace SteamAudioBake
