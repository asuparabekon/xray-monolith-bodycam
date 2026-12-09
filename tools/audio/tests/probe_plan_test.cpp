#include "../../../src/xrSound/steam_audio_bake_planner.h"
#include <cassert>
#include <iostream>
using namespace AcousticProbes;

static std::vector<Sample> Floor(float radius)
{
	std::vector<Sample> samples{ { { -2, 0, 0 }, radius, 1.1f }, { { 2, 0, 0 }, radius, 1.1f } };
	for (int x = -4; x <= 4; ++x)
		for (int z = -6; z <= 6; ++z)
			if (x)
				samples.push_back({ { x * .5f, 0, z * .5f }, radius, 1.1f });
	return samples;
}
static Clear Wall(float halfLength, float height)
{
	return [=](Vec3 a, Vec3 b)
	{
		if (a.x * b.x >= 0)
			return true;
		const float t = -a.x / (b.x - a.x);
		const Vec3 hit = a + (b - a) * t;
		return std::fabs(hit.z) > halfLength || hit.y > height;
	};
}
static void CheckEdges(const Planner& p, const Clear& clear)
{
	for (size_t i = 0; i < p.graph.size(); ++i)
		for (auto edge : p.graph[i])
			assert(clear(p.probes[i].p, p.probes[edge.to].p));
	assert(p.report.uncovered == 0 && p.report.brokenConnections == 0 && p.report.unresolvedRoutes == 0);
}
static std::vector<int> Route(const Planner& p, int a, int b)
{
	std::vector<Vec3> points;
	for (auto probe : p.probes)
		points.push_back(probe.p);
	return Shortest(p.graph, points, a, b);
}
int main()
{
	Settings settings;
	settings.visibility = 12;
	settings.routeChecks = 256;
	auto wall = Wall(2, 10);
	Planner doorway(Floor(5), settings, wall);
	doorway.Run(2);
	CheckEdges(doorway, wall);
	assert(doorway.Cover({ -1, 0, 0 }) != doorway.Cover({ 1, 0, 0 }));
	assert(!Route(doorway, 0, 1).empty());
	assert(doorway.report.bridgeAdded > 0 && doorway.report.routesChecked > 0);
	assert(doorway.report.worstStretchAfter <= settings.maxStretch + .001f);
	auto sealed = Wall(100, 100);
	Planner isolated(Floor(5), settings, sealed);
	isolated.Run(2);
	CheckEdges(isolated, sealed);
	assert(Route(isolated, 0, 1).empty());
	auto partition = Wall(100, 1);
	auto samples = Floor(5);
	for (int x = -4; x <= 4; ++x)
		samples.push_back({ { x * .5f, 1.5f, 0 }, 1.5f, 1.6f, false });
	Planner above(samples, settings, partition);
	above.Run(2);
	CheckEdges(above, partition);
	auto path = Route(above, 0, 1);
	assert(!path.empty());
	bool high = false;
	for (int id : path)
		high |= above.probes[id].p.y > 1;
	assert(high);
	// A stacked floor may be close in Euclidean distance but is not a visible acoustic connection.
	Clear slab = [](Vec3 a, Vec3 b)
	{
		return (a.y - .5f) * (b.y - .5f) >= 0;
	};
	Planner stacked({ { { 0, 0, 0 }, 3, 2 }, { { 0, 1, 0 }, 3, 2 } }, settings, slab);
	stacked.Run(2);
	assert(Route(stacked, 0, 1).empty());
	Planner repeated(Floor(5), settings, wall);
	repeated.Run(2);
	assert(repeated.probes.size() == doorway.probes.size());
	for (size_t i = 0; i < repeated.probes.size(); ++i)
		assert((repeated.probes[i].p - doorway.probes[i].p).Length() == 0);
	settings.maxProbes = 2;
	bool failed = false;
	try
	{
		Planner bounded(Floor(1), settings, wall);
		bounded.Run(2);
	}
	catch (const std::runtime_error&)
	{
		failed = true;
	}
	assert(failed);
	failed = false;
	try
	{
		Planner invalid({ { { NAN, 0, 0 }, 1, 1 } }, settings, wall);
	}
	catch (const std::runtime_error&)
	{
		failed = true;
	}
	assert(failed);
	// Nonfinite tolerances must not turn route-quality comparisons into silent passes.
	for (int field = 0; field < 3; ++field)
		for (float value : { NAN, INFINITY, -INFINITY })
		{
			Settings invalidSettings;
			if (field == 0)
				invalidSettings.visibility = value;
			if (field == 1)
				invalidSettings.validationRange = value;
			if (field == 2)
				invalidSettings.maxStretch = value;
			failed = false;
			try
			{
				Planner invalid(Floor(5), invalidSettings, wall);
			}
			catch (const std::runtime_error&)
			{
				failed = true;
			}
			assert(failed);
		}
	Index index(1);
	index.Add({ -100, 0, 0 }, 1);
	index.Add({ 100, 0, 0 }, 2);
	int found = 0;
	index.Near({ -100, 0, 0 }, .1f,
		[&](int id)
		{
			assert(id == 1);
			++found;
		});
	assert(found == 1);
	// The sparse layer: a long wall with openings only at its ends; every probe sees a kept one, and the kept ones
	// connect round the wall.
	{
		std::vector<Vec3> points;
		for (int x = -20; x <= 20; x += 2)
			for (int z = -20; z <= 20; z += 2)
				if (x)
					points.push_back({ float(x), 0, float(z) });
		const auto wall = Wall(18, 10);
		const float radius = 5, reach = 8;
		const std::vector<char> kept = Sparse(points, radius, reach, wall, 4);
		const auto sees = [&](size_t a, size_t b, float range)
		{ return (points[a] - points[b]).Length() <= range && wall(points[a], points[b]); };
		std::vector<size_t> ids;
		for (size_t i = 0; i < points.size(); ++i)
			if (kept[i])
				ids.push_back(i);
		assert(!ids.empty() && ids.size() < points.size() / 3);
		for (size_t i = 0; i < points.size(); ++i)
			assert(std::any_of(ids.begin(), ids.end(), [&](size_t k) { return sees(i, k, radius); }));
		std::vector<char> reached(ids.size(), 0);
		std::vector<size_t> stack{ 0 };
		reached[0] = 1;
		while (!stack.empty())
		{
			const size_t v = stack.back();
			stack.pop_back();
			for (size_t w = 0; w < ids.size(); ++w)
				if (!reached[w] && sees(ids[v], ids[w], reach))
					reached[w] = 1, stack.push_back(w);
		}
		assert(std::all_of(reached.begin(), reached.end(), [](char r) { return r; }));
	}
	std::cout << "PASS opening, sealed wall, above-partition route, stacked floors, deterministic placement, "
				 "capacity, invalid input, spatial index, sparse layer\n";
}
