#include <cassert>
#include <iostream>

struct IPLVector3
{
	float x, y, z;
};
struct IPLSphere
{
	IPLVector3 center;
	float radius;
};
#include "../../../src/xrSound/steam_audio_bake_regions.h"

static void CheckCoverage(const std::vector<IPLSphere>& probes, const std::vector<AudioBake::Region>& regions, float overlap)
{
	std::vector<bool> seen(probes.size());
	for (const auto& r : regions)
	{
		size_t index = 0;
		for (size_t i = 0; i < probes.size(); ++i)
		{
			const auto& p = probes[i];
			if (p.center.x < r.x0 - overlap || p.center.x > r.x1 + overlap || -p.center.z < r.z0 - overlap || -p.center.z > r.z1 + overlap)
				continue;
			assert(index < r.probes.size());
			const auto& actual = r.probes[index++];
			assert(actual.center.x == p.center.x && actual.center.y == p.center.y && actual.center.z == p.center.z &&
				actual.radius == p.radius);
			seen[i] = true;
		}
		assert(index == r.probes.size());
	}
	for (bool included : seen)
		assert(included);
}

int main()
{
	// Ordinary subdivision retains the old midpoint boundaries, ordering and halo.
	std::vector<IPLSphere> sparse;
	for (int x = 0; x < 100; ++x)
		sparse.push_back({ { float(x), float(x), 0 }, 1 });
	auto regions = AudioBake::BuildRegions(sparse, { 0, -1, 99, 1, {} }, 60, 1);
	assert(regions.size() == 2);
	assert(regions[0].x0 == 0 && regions[0].x1 == 49.5f);
	assert(regions[1].x0 == 49.5f && regions[1].x1 == 99);
	CheckCoverage(sparse, regions, 1);

	// A dense halo cannot be repaired by deeper subdivision. Preserve every
	// sphere (including its height/radius) when promoting the batch target.
	std::vector<IPLSphere> dense;
	for (int i = 0; i < 7001; ++i)
		dense.push_back({ { 0, float(i), 0 }, 1 + float(i) / 10000 });
	regions = AudioBake::BuildRegions(dense, { -20, -20, 20, 20, {} }, 6000, 40);
	assert(regions.size() == 1 && regions[0].probes.size() == dense.size());
	CheckCoverage(dense, regions, 40);

	dense.resize(8193, dense.front());
	bool rejected = false;
	try
	{
		AudioBake::BuildRegions(dense, { -20, -20, 20, 20, {} }, 6000, 40);
	}
	catch (const std::runtime_error&)
	{
		rejected = true;
	}
	assert(rejected);
	regions = AudioBake::BuildRegions(dense, { -20, -20, 20, 20, {} }, 8200, 40);
	assert(regions.size() == 1 && regions.front().probes.size() == dense.size());
	std::cout << "REGION_TEST_PASS: ordinary boundaries, full halo coverage, dense fallback, bounded failure\n";
}
