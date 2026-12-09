// The probe grid against a scan of every sphere: same coverage result, same spheres tested in the same order.
#include "../../../src/xrSound/steam_audio_probe_grid.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
struct Vec
{
	float x, y, z;
};
struct Sphere
{
	Vec center;
	float radius;
};
static float Distance(const Vec& a, const Vec& b) // as steam_audio_internal.h
{
	const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
	return std::sqrt(x * x + y * y + z * z);
}
// The spheres a test at p accepts, in the order tested, for the grid and for a full scan.
static void Check(const SteamAudioProbeGrid::Grid& grid, const std::vector<Sphere>& spheres, const Vec& p)
{
	for (bool inclusive : { false, true })
	{
		const auto inside = [&](const Sphere& s) { return inclusive ? Distance(s.center, p) <= s.radius : Distance(s.center, p) < s.radius; };
		std::vector<const Sphere*> full, cell;
		for (const Sphere& s : spheres)
			if (inside(s))
				full.push_back(&s);
		grid.Any(spheres, p, [&](const Sphere& s) { return inside(s) && (cell.push_back(&s), false); });
		assert(cell == full);
		assert(grid.Any(spheres, p, inside) == !full.empty());
	}
}
int main()
{
	std::mt19937 rng(7);
	std::uniform_real_distribution<float> unit(0.f, 1.f);
	for (float offset : { 0.f, -1800.f, 2500.f })
	{
		std::vector<Sphere> spheres;
		for (int i = 0; i < 3000; ++i)
			spheres.push_back({ { offset + 300.f * unit(rng), 20.f * unit(rng), offset - 200.f * unit(rng) }, 0.1f + 6.f * unit(rng) });
		spheres.push_back({ { offset, 0.f, offset }, -1.f });
		SteamAudioProbeGrid::Grid grid;
		grid.Build(spheres);
		size_t tested = 0; // a cell holds few of the spheres
		grid.Any(spheres, Vec{ offset + 150.f, 0.f, offset - 100.f }, [&](const Sphere&) { return ++tested, false; });
		assert(tested < 100);
		for (int i = 0; i < 20000; ++i)
		{
			const Sphere& s = spheres[rng() % spheres.size()];
			const float a = 6.2831853f * unit(rng);
			const float d = s.radius * (0.9f + 0.2f * unit(rng)); // around the surface
			Check(grid, spheres, { s.center.x + d * std::cos(a), s.center.y, s.center.z + d * std::sin(a) });
			Check(grid, spheres, { s.center.x + std::nextafter(s.radius, 0.f), s.center.y, s.center.z }); // on the boundary
			Check(grid, spheres, { offset - 50.f + 400.f * unit(rng), 10.f, offset + 50.f - 300.f * unit(rng) });
		}
		Check(grid, spheres, { NAN, 0.f, 0.f });
		Check(grid, spheres, { INFINITY, 0.f, 0.f });
	}
	// Unbounded spheres, huge radii and no spheres: every sphere is scanned.
	for (float radius : { NAN, INFINITY, 5000.f })
	{
		std::vector<Sphere> spheres = { { { 0.f, 0.f, 0.f }, 1.f }, { { 10.f, 0.f, 10.f }, radius }, { { 20.f, 0.f, 0.f }, 2.f } };
		SteamAudioProbeGrid::Grid grid;
		grid.Build(spheres);
		for (float x = -30.f; x <= 30.f; x += 0.37f)
			Check(grid, spheres, { x, 0.f, 0.5f * x });
	}
	SteamAudioProbeGrid::Grid empty;
	empty.Build(std::vector<Sphere>{});
	Check(empty, {}, { 0.f, 0.f, 0.f });
	std::puts("PROBE_GRID_PASS same spheres tested in order, boundaries, far coordinates, unbounded and empty sets");
}
