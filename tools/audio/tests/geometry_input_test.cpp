#include "../../../src/xrSound/steam_audio_bake_level.h"
#include <array>
#include <cassert>
#include <iostream>

template <class Bvh, class Triangle>
void CheckSpatialSplit()
{
	// Two separated clusters leave most SAH bins empty. They must still form separate leaves.
	std::vector<Triangle> triangles;
	std::vector<LevelBvh::Vec3> vertices;
	for (unsigned i = 0; i < 8; ++i)
	{
		const float x = i < 4 ? 0.f : 100.f;
		const float z = float(i % 4);
		vertices.insert(vertices.end(), { { x, 0, z }, { x + 1, 0, z }, { x, 1, z } });
		triangles.push_back({ { 3 * i, 3 * i + 1, 3 * i + 2 }, int(i) });
	}
	Bvh tree;
	tree.Build(vertices.data(), triangles.data(), triangles.size(), {});
	assert(tree.stats().leaves >= 2);
	float distance = 0;
	int material = -1;
	assert(tree.First({ .2f, .2f, -1 }, { 0, 0, 1 }, 10, distance, material));
	assert(distance == 1 && material == 0);
	assert(!tree.First({ 50, .2f, -1 }, { 0, 0, 1 }, 10, distance, material));
}

int main()
{
	CheckSpatialSplit<LevelBvh::Bvh, LevelBvh::BvhTriangle>();
	std::array<unsigned char, 56 + 23> bytes{};
	auto put = [&](size_t offset, auto value)
	{
		std::memcpy(bytes.data() + offset, &value, sizeof(value));
	};
	put(0, uint32_t(10));
	put(4, uint32_t(1));
	put(8, 1.f);
	put(12, 1.f);
	put(28, 1.f);
	put(32, 1.f);
	put(36, 1.f);
	auto load = [&](float cellSize)
	{
		put(8, cellSize);
		try
		{
			SteamAudioBake::ReadNav(bytes.data(), bytes.size());
			return true;
		}
		catch (const std::runtime_error&)
		{
			return false;
		}
	};
	assert(load(1.f));
	assert(!load(0.f));
	assert(!load(-1.f));
	assert(!load(NAN));
	assert(!load(INFINITY));
	std::cout << "GEOMETRY_INPUT_PASS empty SAH bins, nearest hit, invalid nav dimensions\n";
}
