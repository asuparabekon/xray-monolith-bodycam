#pragma once

#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace AudioBake
{
struct Region
{
	float x0, z0, x1, z1;
	std::vector<IPLSphere> probes;
};

// A 40 m halo can contain more probes than the requested batch target even when
// its core shrinks to a point. Retrying with a larger batch preserves both the
// halo and every probe; deeper subdivision cannot resolve that density floor.
inline bool SplitRegions(
	const std::vector<IPLSphere>& probes, Region region, size_t capacity, float overlap, unsigned depth, std::vector<Region>& regions)
{
	for (const auto& p : probes)
		if (p.center.x >= region.x0 - overlap && p.center.x <= region.x1 + overlap && -p.center.z >= region.z0 - overlap &&
			-p.center.z <= region.z1 + overlap)
			region.probes.push_back(p);
	if (region.probes.empty())
		return true;
	if (region.probes.size() <= capacity)
	{
		regions.push_back(std::move(region));
		return true;
	}
	if (depth == 16)
		return false;
	const float xm = (region.x0 + region.x1) * .5f;
	const float zm = (region.z0 + region.z1) * .5f;
	if (region.x1 - region.x0 >= region.z1 - region.z0)
	{
		if (xm <= region.x0 || xm >= region.x1)
			return false;
		return SplitRegions(region.probes, { region.x0, region.z0, xm, region.z1, {} }, capacity, overlap, depth + 1, regions) &&
			SplitRegions(region.probes, { xm, region.z0, region.x1, region.z1, {} }, capacity, overlap, depth + 1, regions);
	}
	if (zm <= region.z0 || zm >= region.z1)
		return false;
	return SplitRegions(region.probes, { region.x0, region.z0, region.x1, zm, {} }, capacity, overlap, depth + 1, regions) &&
		SplitRegions(region.probes, { region.x0, zm, region.x1, region.z1, {} }, capacity, overlap, depth + 1, regions);
}

inline std::vector<Region> BuildRegions(const std::vector<IPLSphere>& probes, Region bounds, int requestedCapacity, float overlap)
{
	// 8192 probes use 256 MiB for the SDK's int32 path-reference table alone.
	// Leave space below SAB1's 512 MiB per-batch limit for the remaining data.
	// AppendBatch still checks the actual serialized size; this is not a promise
	// that every possible geometry fits. Never expand without a bound.
	// Explicit larger targets retain their existing meaning, within the SDK's
	// signed 16-bit probe-index range. Only automatic expansion stops at 8192.
	if (requestedCapacity <= 0 || requestedCapacity > 32767)
		throw std::runtime_error("region probe target must be between 1 and 32767");
	const size_t maximumCapacity = std::max(size_t(requestedCapacity), size_t(8192));
	size_t capacity = size_t(requestedCapacity);
	for (;;)
	{
		std::vector<Region> regions;
		if (SplitRegions(probes, bounds, capacity, overlap, 0, regions))
		{
			if (capacity != size_t(requestedCapacity))
				printf("REGION_CAPACITY target=%d effective=%zu regions=%zu (all probes and overlap retained)\n", requestedCapacity,
					capacity, regions.size());
			return regions;
		}
		if (capacity == maximumCapacity)
			throw std::runtime_error("dense probe overlap exceeds region capacity; no probes removed (increase the explicit target "
									 "only after checking batch size)");
		const size_t next = std::min(maximumCapacity, capacity + std::max(size_t(1), capacity / 4));
		printf("REGION_RETRY capacity=%zu next=%zu (subdivision exhausted)\n", capacity, next);
		capacity = next;
	}
}
} // namespace AudioBake
