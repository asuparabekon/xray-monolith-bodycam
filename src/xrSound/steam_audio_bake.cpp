// Engine-free (no precompiled header); built with exceptions on.
#include "steam_audio_bake.h"
#include "steam_audio_bake_planner.h"
#include "steam_audio_bake_regions.h"
#include "audio_cache_compress.h"
#include "audio_cache_decompress.h"
#include "crc32c.h"

#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <deque>
#include <exception>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>

namespace SteamAudioBake
{
namespace
{
void Log(const Inputs& in, const char* format, ...)
{
	char line[512];
	va_list args;
	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	static std::mutex mutex; // the reverb bake logs from its own thread
	std::lock_guard<std::mutex> lock(mutex);
	in.log(line);
}

void Require(bool ok, const char* message)
{
	if (!ok)
		throw std::runtime_error(message);
}

int64_t CellKey(int x, int y, int z)
{
	return (int64_t(x) * 73856093) ^ (int64_t(y) * 19349663) ^ (int64_t(z) * 83492791);
}

// Steam Audio's bake progress, logged every 10% (its path baker crashes without a progress callback).
struct Progress
{
	const Inputs& in;
	const char* stage;
	int shown = 0;
	static void IPLCALL Report(float fraction, void* data)
	{
		Progress& p = *static_cast<Progress*>(data);
		const int tenth = int(fraction * 10);
		if (tenth > p.shown)
			p.shown = tenth, Log(p.in, "    %s %d%%", p.stage, tenth * 10);
	}
};

uint64_t ColumnKey(int x, int z)
{
	return (uint64_t(uint32_t(x)) << 32) | uint64_t(uint32_t(z));
}
} // namespace

Level ReadLevel(const Inputs& in)
{
	Level level{ ReadMesh(in.cform.data, in.cform.size, in.library), ReadNav(in.ai.data, in.ai.size), {}, {} };
	for (const LibraryMaterial& m : in.library)
	{
		std::string name = m.name;
		for (char& c : name)
			c = char(tolower((unsigned char)c));
		level.acoustic.push_back(SteamAudioBakeIdentity::AcousticMaterial(name.c_str(), m.passable, in.materials, in.skip));
		level.walls.push_back(m.passable ? -1 : 0);
	}
	return level;
}

// Where the game plays a sound at a fixed place (steam_audio_bake_sources.ltx): Clearance in steam_audio_simulation.cpp
// for a sound with no owner, ported to the bake's rays. Keep the two alike. The point (an object's origin, often on or
// just behind a wall or shelf) moves 0.4 m off the nearest surface, twice for a corner; a point in front of the surface
// stays on that side, else the side its up faces (an anomaly's), else a side with a floor below beats one with none
// (the void under a terrain), else the more open side. Never past halfway to an opposing surface.
namespace SourceClearance
{
constexpr float kClearance = 0.4f, kOnSurface = 0.02f, kOpenRange = 30.f, kFaces = 0.5f;

float Dist(const Rays& rays, const Vec3& from, const Vec3& dir, float range)
{
	float d;
	int m;
	return rays.First(from, dir, range, d, m) ? d : range;
}

// The nearest surface along 26 directions within kClearance: its normal and the point's height over its plane.
bool NearestSurface(const Rays& rays, const Vec3& p, Vec3& normal, float& side)
{
	float range = kClearance;
	bool found = false;
	for (int x = -1; x <= 1; ++x)
		for (int y = -1; y <= 1; ++y)
			for (int z = -1; z <= 1; ++z)
			{
				const Vec3 dir = Vec3(float(x), float(y), float(z)).Normalized();
				float d;
				Vec3 n;
				if ((x || y || z) && rays.Face(p, dir, range, d, n) && (!found || d < range))
					range = d, normal = n, side = -d * dir.Dot(n), found = true;
			}
	return found;
}

float Openness(const Rays& rays, const Vec3& p, const Vec3& n)
{
	const Vec3 t1 = n.Cross(std::abs(n.y) < 0.9f ? Vec3(0, 1, 0) : Vec3(1, 0, 0)).Normalized(), t2 = n.Cross(t1);
	float sum = 0;
	for (int a = -1; a <= 1; ++a)
		for (int b = -1; b <= 1; ++b)
			sum += Dist(rays, p + n * 0.05f, (n + t1 * (0.8f * a) + t2 * (0.8f * b)).Normalized(), kOpenRange);
	return sum / 9;
}

bool Grounded(const Rays& rays, const Vec3& p, const Vec3& n, float away)
{
	return Dist(rays, p + n * away, Vec3(0, -1, 0), kOpenRange) < kOpenRange;
}

bool OtherSide(const Rays& rays, const Vec3& p, const Vec3& n, float side)
{
	const Vec3 minus_n = n * -1.f, on_surface = p - n * side;
	const bool here = Grounded(rays, p, n, std::max(-side, 0.f) + 0.05f), there = Grounded(rays, p, minus_n, std::max(side, 0.f) + 0.05f);
	return here != there ? there : Openness(rays, on_surface, minus_n) > Openness(rays, on_surface, n);
}

Vec3 Place(const Rays& rays, const Source& source)
{
	Vec3 p = source.p, pass1_n;
	for (int pass = 0; pass < 2; ++pass)
	{
		Vec3 n;
		float side;
		if (!NearestSurface(rays, p, n, side))
			break;
		const float faces = source.up.Dot(n);
		if (side <= kOnSurface && (std::abs(faces) > kFaces ? faces < 0 : OtherSide(rays, p, n, side)))
			n = n * -1.f, side = -side;
		Vec3 push_dir = n;
		if (pass == 1) // a corner: never back into the first surface
		{
			const float back = push_dir.Dot(pass1_n);
			if (back < 0)
			{
				push_dir = push_dir - pass1_n * back;
				if (push_dir.Length() < 1e-4f)
					break;
				push_dir = push_dir.Normalized();
			}
		}
		float push = kClearance - side;
		if (push > 0)
		{
			const float behind = side < 0 ? -side / std::max(push_dir.Dot(n), 0.1f) + 0.005f : 0.f;
			const float reach = push + 0.05f;
			const float free = behind + Dist(rays, p + push_dir * behind, push_dir, std::max(reach - behind, 0.f));
			if (free < reach)
				push = std::max(0.f, free * 0.5f);
			p = p + push_dir * push;
		}
		pass1_n = n;
	}
	return p;
}
} // namespace SourceClearance

std::vector<Seed> PlaceSeeds(const Level& level, const Inputs& in)
{
	const Rays rays(level.mesh, level.acoustic);
	const float narrow = in.placement.spacing_narrow, open = in.placement.spacing_open;
	const std::vector<Vec3>& nav = level.nav.floors;
	std::vector<Vec3> ear(nav.size());
	std::vector<float> spacing(nav.size());
	std::vector<char> roomy(nav.size()); // room for a probe above the node (Ear)
	for (size_t i = 0; i < nav.size(); ++i)
	{
		roomy[i] = Ear(rays, nav[i], ear[i]);
		spacing[i] = EnclosureSpacing(rays, ear[i], narrow, open);
	}
	std::unordered_map<int64_t, std::vector<size_t>> kept_cells; // 6 m cells
	std::vector<size_t> kept;
	const auto place = [&](size_t first)
	{
		std::vector<size_t> order;
		for (size_t i = first; i < ear.size(); ++i)
			order.push_back(i);
		// Ties by index: equal spacings (clamped, so common) must come out the same with every standard library.
		std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return std::tie(spacing[a], a) < std::tie(spacing[b], b); });
		for (size_t i : order)
		{
			if (!roomy[i])
				continue;
			const Vec3& p = ear[i];
			const int cx = int(std::floor(p.x / 6)), cy = int(std::floor(p.y / 6)), cz = int(std::floor(p.z / 6));
			bool crowded = false;
			for (int dx = -1; dx <= 1 && !crowded; ++dx)
				for (int dy = -1; dy <= 1 && !crowded; ++dy)
					for (int dz = -1; dz <= 1 && !crowded; ++dz)
					{
						const auto cell = kept_cells.find(CellKey(cx + dx, cy + dy, cz + dz));
						if (cell == kept_cells.end())
							continue;
						for (size_t j : cell->second)
						{
							const Vec3 d = ear[j] - p;
							if (d.x * d.x + 4 * d.y * d.y + d.z * d.z < spacing[i] * spacing[i])
							{
								crowded = true;
								break;
							}
						}
					}
			if (crowded)
				continue;
			kept.push_back(i);
			kept_cells[CellKey(cx, cy, cz)].push_back(i);
		}
	};
	place(0);

	// Floors off the AI map: upward triangles sampled on a 0.5 m grid with 1.8 m headroom, flood-filled from the
	// samples at nav nodes over steps up to 1 m (down to 6 m) with the way clear at knee and head height. Every
	// non-passable triangle is a wall here: fences and invisible walls stop a player too.
	const Rays walls(level.mesh, level.walls);
	const float grid = 0.5f, leash = 2.f;
	struct Floor
	{
		Vec3 p;
		int ix, iz;
	};
	std::vector<Floor> floors;
	std::unordered_map<uint64_t, std::vector<uint32_t>> columns; // grid column -> samples at any height
	for (const Mesh::Tri& t : level.mesh.tris)
	{
		if (level.walls[t.material] < 0)
			continue;
		const Vec3 a = level.mesh.verts[t.verts[0]], b = level.mesh.verts[t.verts[1]], c = level.mesh.verts[t.verts[2]];
		const Vec3 normal = (b - a).Cross(c - a);
		const float length = std::sqrt(normal.Dot(normal));
		if (length < 1e-8f || std::fabs(normal.y) < 0.7f * length)
			continue; // either winding: the headroom test drops undersides
		const int x0 = int(std::ceil(std::min({ a.x, b.x, c.x }) / grid)), x1 = int(std::floor(std::max({ a.x, b.x, c.x }) / grid));
		const int z0 = int(std::ceil(std::min({ a.z, b.z, c.z }) / grid)), z1 = int(std::floor(std::max({ a.z, b.z, c.z }) / grid));
		const float det = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
		for (int ix = x0; ix <= x1; ++ix)
			for (int iz = z0; iz <= z1; ++iz)
			{
				const float x = ix * grid, z = iz * grid;
				const float u = ((b.z - c.z) * (x - c.x) + (c.x - b.x) * (z - c.z)) / det;
				const float v = ((c.z - a.z) * (x - c.x) + (a.x - c.x) * (z - c.z)) / det;
				if (u < 0 || v < 0 || u + v > 1)
					continue;
				const float y = u * a.y + v * b.y + (1 - u - v) * c.y;
				std::vector<uint32_t>& column = columns[ColumnKey(ix, iz)];
				bool duplicate = false;
				for (uint32_t k : column)
					duplicate = duplicate || std::fabs(floors[k].p.y - y) < 0.2f;
				if (duplicate)
					continue;
				column.push_back(uint32_t(floors.size()));
				floors.push_back({ Vec3(x, y, z), ix, iz });
			}
	}
	const auto clear = [&](const Vec3& a, const Vec3& b)
	{
		const Vec3 d = b - a;
		const float length = std::sqrt(d.Dot(d));
		float t;
		int m;
		return length < 1e-4f || !walls.First(a, d * (1.f / length), length, t, m);
	};
	// Nothing closes the play area, so floors count only within the leash of a nav node (xz, any height).
	const int reach = int(std::ceil(std::max(leash, 2.f)));
	std::unordered_map<uint64_t, std::vector<uint32_t>> nav_columns; // 1 m columns
	for (uint32_t i = 0; i < nav.size(); ++i)
		nav_columns[ColumnKey(int(std::floor(nav[i].x)), int(std::floor(nav[i].z)))].push_back(i);
	const auto near_nav = [&](const Vec3& p, float radius, float dy)
	{
		const int cx = int(std::floor(p.x)), cz = int(std::floor(p.z));
		for (int dx = -reach; dx <= reach; ++dx)
			for (int dz = -reach; dz <= reach; ++dz)
			{
				const auto column = nav_columns.find(ColumnKey(cx + dx, cz + dz));
				if (column == nav_columns.end())
					continue;
				for (uint32_t i : column->second)
				{
					const float x = nav[i].x - p.x, z = nav[i].z - p.z;
					if (x * x + z * z <= radius * radius && std::fabs(nav[i].y - p.y) < dy)
						return true;
				}
			}
		return false;
	};
	std::vector<uint8_t> standing(floors.size()), reached(floors.size());
	for (size_t i = 0; i < floors.size(); ++i)
	{
		float t;
		int m;
		standing[i] = !walls.First(floors[i].p + Vec3(0, 0.05f, 0), Vec3(0, 1, 0), 1.8f, t, m) && near_nav(floors[i].p, leash, 1e9f);
	}
	std::vector<uint32_t> queue;
	for (const Vec3& node : nav)
	{
		const int cx = int(std::lround(node.x / grid)), cz = int(std::lround(node.z / grid));
		for (int dx = -2; dx <= 2; ++dx)
			for (int dz = -2; dz <= 2; ++dz)
			{
				const auto column = columns.find(ColumnKey(cx + dx, cz + dz));
				if (column == columns.end())
					continue;
				for (uint32_t k : column->second)
				{
					const Vec3 d = floors[k].p - node;
					if (standing[k] && !reached[k] && std::fabs(d.y) <= 0.6f && d.x * d.x + d.z * d.z <= 0.49f)
						reached[k] = 1, queue.push_back(k);
				}
			}
	}
	for (size_t q = 0; q < queue.size(); ++q)
	{
		const Floor& a = floors[queue[q]];
		for (int dx = -1; dx <= 1; ++dx)
			for (int dz = -1; dz <= 1; ++dz)
			{
				if (!dx && !dz)
					continue;
				const auto column = columns.find(ColumnKey(a.ix + dx, a.iz + dz));
				if (column == columns.end())
					continue;
				for (uint32_t k : column->second)
				{
					const Vec3& b = floors[k].p;
					const float up = b.y - a.p.y;
					if (!standing[k] || reached[k] || up > 1.f || up < -6.f)
						continue;
					const float top = std::max(a.p.y, b.y);
					if (!clear(Vec3(a.p.x, top + 0.5f, a.p.z), Vec3(b.x, top + 0.5f, b.z)) ||
						!clear(Vec3(a.p.x, top + 1.5f, a.p.z), Vec3(b.x, top + 1.5f, b.z)) || !clear(Vec3(b.x, top + 0.5f, b.z), b + Vec3(0, 0.5f, 0)))
						continue;
					reached[k] = 1, queue.push_back(k);
				}
			}
	}
	// A reached floor gets its own seed when no nav seed's lookup (1.5 x its spacing, height weighted) covers it.
	std::unordered_map<int64_t, std::vector<size_t>> cover; // 9 m cells
	for (size_t i : kept)
		cover[CellKey(int(std::floor(ear[i].x / 9)), int(std::floor(ear[i].y / 9)), int(std::floor(ear[i].z / 9)))].push_back(i);
	for (size_t k = 0; k < floors.size(); ++k)
	{
		// Beside the AI map on its own level (the strip along walls the nav cells leave out) is not a new floor.
		if (!reached[k] || near_nav(floors[k].p, 2.f, 0.6f))
			continue;
		Vec3 p;
		if (!Ear(rays, floors[k].p, p))
			continue;
		const int cx = int(std::floor(p.x / 9)), cy = int(std::floor(p.y / 9)), cz = int(std::floor(p.z / 9));
		bool covered = false;
		for (int dx = -1; dx <= 1 && !covered; ++dx)
			for (int dy = -1; dy <= 1 && !covered; ++dy)
				for (int dz = -1; dz <= 1 && !covered; ++dz)
				{
					const auto cell = cover.find(CellKey(cx + dx, cy + dy, cz + dz));
					if (cell == cover.end())
						continue;
					for (size_t j : cell->second)
					{
						const Vec3 d = ear[j] - p;
						if (d.x * d.x + 4 * d.y * d.y + d.z * d.z < 2.25f * spacing[j] * spacing[j])
						{
							covered = true;
							break;
						}
					}
				}
		if (!covered)
		{
			ear.push_back(p);
			spacing.push_back(EnclosureSpacing(rays, p, narrow, open));
			roomy.push_back(true);
		}
	}
	place(nav.size());

	std::vector<Seed> seeds;
	for (size_t i : kept)
		seeds.push_back({ ear[i], std::max(1.5f, spacing[i] * 1.15f) });
	for (const Source& source : in.sources)
		seeds.push_back({ SourceClearance::Place(rays, source), 1.5f });
	return seeds;
}

// ---- Planning: the seeds plus probes the geometry needs, so every floor sample sees a probe and probe routes are
// close to the shortest way through the level (AcousticProbes::Planner). A level is planned in tiles: a tile holds
// the seeds inside it plus those within kHalo of it, and a tile the planner can not hold is halved again.
namespace
{
constexpr float kSpacing = 0.75f; // floor sample grid
constexpr float kDomainMargin = 4.f; // samples reach this far past a seed's radius
constexpr float kAirStep = 1.5f; // vertical routing samples above floors
constexpr size_t kMaxSamples = 2000000;
constexpr size_t kTileSeeds = 5000;
constexpr float kHalo = 50.f;

struct Tile
{
	float x0, z0, x1, z1;
	std::vector<Seed> core;
	int depth;
};

// The planner's probes for one tile, or false when the tile is more than the planner can hold.
bool PlanTile(const Level& level, const Rays& rays, const Inputs& in, const std::vector<Seed>& seeds, std::vector<AcousticProbes::Probe>& out)
{
	using namespace AcousticProbes;
	Settings settings;
	settings.visibility = in.quality.vis_range;
	settings.validationRange = std::min(settings.visibility, 16.f);
	settings.routeChecks = 4096;
	settings.maxProbes = 100000;
	// The planner stores undirected edges: a clear way must be clear both ways.
	const auto clear = [&rays](Vec3 a, Vec3 b) { return rays.Clear(a, b) && rays.Clear(b, a); };
	std::vector<Sample> samples;
	Index domain(8.f);
	float max_radius = 0;
	std::vector<Vec3> elevated; // seeds with no floor within 3 m below
	for (const Seed& seed : seeds)
	{
		domain.Add(seed.p, int(samples.size()));
		samples.push_back({ seed.p, seed.radius, std::min(settings.visibility, 2 * kSpacing) });
		max_radius = std::max(max_radius, seed.radius);
		float distance;
		int material;
		if (!rays.First(seed.p, { 0, -1, 0 }, 3.f, distance, material))
			elevated.push_back(seed.p);
	}
	const auto in_domain = [&](Vec3 p)
	{
		bool inside = false;
		domain.Near(p, max_radius + kDomainMargin,
			[&](int i)
			{
				if ((samples[i].p - p).Length() <= samples[i].radius + kDomainMargin)
					inside = true;
			});
		return inside;
	};
	const auto radius_at = [&](Vec3 p)
	{ return std::max(1.5f, EnclosureSpacing(rays, p, in.placement.spacing_narrow, in.placement.spacing_open) * 1.15f); };
	// Floor samples from the geometry, distinct stacked floors kept.
	std::set<Cell> visited;
	std::vector<Vec3> floors;
	for (const Mesh::Tri& tri : level.mesh.tris)
	{
		if (level.acoustic[tri.material] < 0)
			continue;
		const Vec3 a = level.mesh.verts[tri.verts[0]], b = level.mesh.verts[tri.verts[1]], c = level.mesh.verts[tri.verts[2]];
		const Vec3 normal = (b - a).Cross(c - a);
		if (normal.Length() < 1e-6f || normal.y < .70710678f * normal.Length())
			continue;
		const float det = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
		if (std::fabs(det) < 1e-8f)
			continue;
		const int x0 = int(std::ceil(std::min({ a.x, b.x, c.x }) / kSpacing)), x1 = int(std::floor(std::max({ a.x, b.x, c.x }) / kSpacing));
		const int z0 = int(std::ceil(std::min({ a.z, b.z, c.z }) / kSpacing)), z1 = int(std::floor(std::max({ a.z, b.z, c.z }) / kSpacing));
		for (int x = x0; x <= x1; ++x)
			for (int z = z0; z <= z1; ++z)
			{
				const float px = x * kSpacing, pz = z * kSpacing;
				const float u = ((b.z - c.z) * (px - c.x) + (c.x - b.x) * (pz - c.z)) / det;
				const float v = ((c.z - a.z) * (px - c.x) + (a.x - c.x) * (pz - c.z)) / det;
				if (u < -.00001f || v < -.00001f || u + v > 1.00001f)
					continue;
				const Vec3 floor(px, u * a.y + v * b.y + (1 - u - v) * c.y, pz);
				Vec3 p;
				if (!Ear(rays, floor, p) || !in_domain(p) || !visited.insert({ x, int(std::lround(floor.y * 50)), z }).second)
					continue;
				if (floors.size() + samples.size() >= kMaxSamples)
					return false;
				floors.push_back(p);
			}
	}
	std::sort(floors.begin(), floors.end(), [](Vec3 a, Vec3 b) { return std::tie(a.x, a.z, a.y) < std::tie(b.x, b.z, b.y); });
	const auto append = [&](Vec3 p, float radius, float link, bool required)
	{
		if (samples.size() >= kMaxSamples)
			return false;
		samples.push_back({ p, radius, link, required });
		return true;
	};
	for (Vec3 p : floors)
		if (!append(p, radius_at(p), 2 * kSpacing, true))
			return false;
	// AI map nodes cover floors too small for the grid.
	for (const Vec3& node : level.nav.floors)
	{
		Vec3 p;
		if (Ear(rays, node, p) && in_domain(p) && !append(p, radius_at(p), 2 * kSpacing, true))
			return false;
	}
	// Samples in the air let routes pass over partitions and reach sounds above the floor; each column is clear.
	std::set<Cell> air_columns;
	for (Vec3 floor : floors)
	{
		if (!air_columns.insert(Key(floor, kAirStep)).second)
			continue;
		float top = floor.y + 2 * kAirStep;
		for (Vec3 p : elevated)
			if ((p - floor).Length() < settings.visibility)
				top = std::max(top, p.y);
		for (float y = floor.y + kAirStep; y <= top + .001f; y += kAirStep)
		{
			const Vec3 p(floor.x, y, floor.z);
			if (!clear(floor, p + Vec3(0, .1f, 0)))
				break;
			bool useful = in_domain(p);
			for (size_t i = 0; i < elevated.size() && !useful; ++i)
				useful = (elevated[i] - p).Length() <= settings.visibility && clear(elevated[i], p);
			if (useful && !append(p, std::max(1.5f, kAirStep * 1.15f), std::min(settings.visibility, kAirStep * 1.8f), false))
				return false;
		}
	}
	try
	{
		Planner planner(std::move(samples), settings, clear);
		planner.Run(seeds.size());
		const Report& report = planner.report;
		Require(report.uncovered == 0 && report.brokenConnections == 0 && report.unresolvedRoutes == 0,
			"the probe plan leaves floors uncovered or routes unresolved");
		out = std::move(planner.probes);
		return true;
	}
	catch (const CapacityError&)
	{
		return false;
	}
}
} // namespace

std::vector<IPLSphere> PlanProbes(const Level& level, const Inputs& in, const std::vector<Seed>& seeds)
{
	Require(!seeds.empty(), "the level has no seeds: no AI map nodes and no fixed sounds");
	const Rays rays(level.mesh, level.acoustic);
	Tile root{ seeds[0].p.x, seeds[0].p.z, seeds[0].p.x, seeds[0].p.z, seeds, 0 };
	for (const Seed& s : seeds)
		root.x0 = std::min(root.x0, s.p.x - .01f), root.z0 = std::min(root.z0, s.p.z - .01f), root.x1 = std::max(root.x1, s.p.x + .01f),
		root.z1 = std::max(root.z1, s.p.z + .01f);
	std::deque<Tile> pending{ std::move(root) };
	std::map<std::tuple<float, float, float>, float> merged; // a probe in several tiles keeps its largest radius
	std::mutex mutex;
	std::condition_variable wake;
	size_t busy = 0, done = 0;
	std::exception_ptr failure;
	const auto split = [](const Tile& t, std::deque<Tile>& into)
	{
		Require(t.depth < 16 && std::max(t.x1 - t.x0, t.z1 - t.z0) >= 8, "a planning tile does not fit even at 8 m");
		const bool along_x = t.x1 - t.x0 >= t.z1 - t.z0;
		const float mid = along_x ? (t.x0 + t.x1) / 2 : (t.z0 + t.z1) / 2;
		Tile low{ t.x0, t.z0, along_x ? mid : t.x1, along_x ? t.z1 : mid, {}, t.depth + 1 };
		Tile high{ along_x ? mid : t.x0, along_x ? t.z0 : mid, t.x1, t.z1, {}, t.depth + 1 };
		for (const Seed& s : t.core)
			((along_x ? s.p.x : s.p.z) < mid ? low : high).core.push_back(s);
		into.push_front(std::move(high));
		into.push_front(std::move(low));
	};
	const auto work = [&]
	{
		std::unique_lock<std::mutex> lock(mutex);
		for (;;)
		{
			wake.wait(lock, [&] { return failure || !pending.empty() || !busy; });
			if (failure || pending.empty())
				return;
			Tile tile = std::move(pending.front());
			pending.pop_front();
			if (tile.core.empty())
				continue;
			if (tile.core.size() > kTileSeeds)
			{
				try
				{
					split(tile, pending);
				}
				catch (...)
				{
					failure = std::current_exception();
					wake.notify_all();
					return;
				}
				wake.notify_all();
				continue;
			}
			++busy;
			lock.unlock();
			std::vector<AcousticProbes::Probe> probes;
			bool fits = false;
			std::exception_ptr error;
			try
			{
				std::vector<Seed> with_halo;
				for (const Seed& s : seeds)
					if (s.p.x >= tile.x0 - kHalo && s.p.x <= tile.x1 + kHalo && s.p.z >= tile.z0 - kHalo && s.p.z <= tile.z1 + kHalo)
						with_halo.push_back(s);
				fits = PlanTile(level, rays, in, with_halo, probes);
			}
			catch (...)
			{
				error = std::current_exception();
			}
			lock.lock();
			--busy;
			try
			{
				if (error)
					std::rethrow_exception(error);
				if (!fits)
					split(tile, pending);
				else
				{
					for (const AcousticProbes::Probe& p : probes)
					{
						float& radius = merged[{ p.p.x, p.p.y, p.p.z }];
						radius = std::max(radius, p.radius);
					}
					Log(in, "  planned tile %zu: %zu seeds, %zu probes", ++done, tile.core.size(), probes.size());
				}
			}
			catch (...)
			{
				failure = std::current_exception();
			}
			wake.notify_all();
		}
	};
	std::vector<std::thread> workers;
	for (unsigned i = 1; i < std::max(in.threads, 1u); ++i)
		workers.emplace_back(work);
	work();
	for (std::thread& worker : workers)
		worker.join();
	if (failure)
		std::rethrow_exception(failure);
	std::vector<IPLSphere> spheres;
	spheres.reserve(merged.size());
	// A probe stands at ear height: its sphere must also hold the floor below it, where steps, impacts and casings
	// sound. Needs the nearest-probe lookup in the SDK fork, so grown spheres don't push near probes out of a point's 8
	// slots.
	constexpr float kFloorReach = 1.7f, kBelowFloor = 0.35f;
	for (const auto& [p, radius] : merged)
	{
		const Vec3 centre(std::get<0>(p), std::get<1>(p), std::get<2>(p));
		float drop; int material;
		const bool floor = rays.First(centre, Vec3(0, -1, 0), kFloorReach, drop, material);
		spheres.push_back({ { centre.x, centre.y, -centre.z }, floor ? std::max(radius, drop + kBelowFloor) : radius });
	}
	return spheres;
}

// ---- Baking: per region, Steam Audio's paths between probes and the room reverb at each, packed and appended to
// `path`.tmp as they finish, so one region's batch is in memory at a time. The file replaces `path` once complete.
void BakeRegions(const Level& level, const Inputs& in, const std::vector<IPLSphere>& probes, const Api& api, const char* path)
{
	using namespace SteamAudioCache;
	using namespace SteamAudioBakeIdentity;
	struct
	{
		std::vector<IPLVector3> vertices;
		std::vector<IPLTriangle> triangles;
		std::vector<IPLint32> material_indices;
		size_t skipped = 0;
		uint64_t hash = 0;
	} mesh;
	BuildMesh(level.mesh.verts.data(), level.mesh.verts.size(), level.mesh.tris.data(), level.mesh.tris.size(),
		[&level](uint32_t material) { return level.acoustic[material]; }, mesh);
	std::vector<IPLMaterial> materials;
	for (const AcousticKey& m : in.materials)
		materials.push_back(m.material);
	const Quality& quality = in.quality;
	Require(quality.vis_radius == 0 && quality.vis_threshold == 1, "[steam_audio_bake] needs vis_radius = 0 and vis_threshold = 1");

	AudioBake::Region bounds{ 1e30f, 1e30f, -1e30f, -1e30f, {} };
	for (const IPLSphere& s : probes)
	{
		bounds.x0 = std::min(bounds.x0, s.center.x - 20), bounds.x1 = std::max(bounds.x1, s.center.x + 20);
		bounds.z0 = std::min(bounds.z0, -s.center.z - 20), bounds.z1 = std::max(bounds.z1, -s.center.z + 20);
	}
	const std::vector<AudioBake::Region> regions = AudioBake::BuildRegions(probes, bounds, in.placement.max_probes, in.placement.overlap);

	// Steam Audio objects and the temporary file, released and removed however this ends.
	struct Session
	{
		const Api& api;
		std::string temporary;
		IPLContext context = nullptr;
		IPLEmbreeDevice embree = nullptr;
		IPLScene scene = nullptr;
		IPLStaticMesh mesh = nullptr;
		// The reverb on the GPU (Radeon Rays over OpenCL), when there is one.
		IPLOpenCLDeviceList gpus = nullptr;
		IPLOpenCLDevice gpu = nullptr;
		IPLRadeonRaysDevice rays = nullptr;
		IPLScene gpu_scene = nullptr;
		IPLStaticMesh gpu_mesh = nullptr;
		std::vector<IPLProbeBatch> reverb_batches; // each region's core probes, their room reverb baked once
		File file;
		~Session()
		{
			if (file)
			{
				file.reset();
				std::remove(temporary.c_str());
			}
			for (IPLProbeBatch& batch : reverb_batches)
				if (batch)
					api.iplProbeBatchRelease(&batch);
			if (gpu_mesh)
				api.iplStaticMeshRelease(&gpu_mesh);
			if (gpu_scene)
				api.iplSceneRelease(&gpu_scene);
			if (rays)
				api.iplRadeonRaysDeviceRelease(&rays);
			if (gpu)
				api.iplOpenCLDeviceRelease(&gpu);
			if (gpus)
				api.iplOpenCLDeviceListRelease(&gpus);
			if (mesh)
				api.iplStaticMeshRelease(&mesh);
			if (scene)
				api.iplSceneRelease(&scene);
			if (embree)
				api.iplEmbreeDeviceRelease(&embree);
			if (context)
				api.iplContextRelease(&context);
		}
		Session(const Api& api, std::string temporary) : api(api), temporary(std::move(temporary)) {}
	} sdk(api, std::string(path) + ".tmp");
	IPLContextSettings context_settings{};
	context_settings.version = STEAMAUDIO_VERSION;
	context_settings.simdLevel = IPL_SIMDLEVEL_AVX2;
	Require(api.iplContextCreate(&context_settings, &sdk.context) == IPL_STATUS_SUCCESS, "Steam Audio: no context");
	IPLEmbreeDeviceSettings embree_settings{};
	Require(api.iplEmbreeDeviceCreate(sdk.context, &embree_settings, &sdk.embree) == IPL_STATUS_SUCCESS, "Steam Audio: no Embree device");
	IPLSceneSettings scene_settings{};
	scene_settings.type = IPL_SCENETYPE_EMBREE;
	scene_settings.embreeDevice = sdk.embree;
	Require(api.iplSceneCreate(sdk.context, &scene_settings, &sdk.scene) == IPL_STATUS_SUCCESS, "Steam Audio: no scene");
	IPLStaticMeshSettings mesh_settings{};
	mesh_settings.numVertices = int(mesh.vertices.size());
	mesh_settings.numTriangles = int(mesh.triangles.size());
	mesh_settings.numMaterials = int(materials.size());
	mesh_settings.vertices = mesh.vertices.data();
	mesh_settings.triangles = mesh.triangles.data();
	mesh_settings.materialIndices = mesh.material_indices.data();
	mesh_settings.materials = materials.data();
	Require(api.iplStaticMeshCreate(sdk.scene, &mesh_settings, &sdk.mesh) == IPL_STATUS_SUCCESS, "Steam Audio: no mesh");
	api.iplStaticMeshAdd(sdk.mesh, sdk.scene);
	api.iplSceneCommit(sdk.scene);
	// Paths are traced on the CPU either way; the reverb, most of the time, goes to the first OpenCL GPU if it takes the
	// scene, and to the CPU otherwise.
	IPLOpenCLDeviceSettings gpu_settings{};
	gpu_settings.type = IPL_OPENCLDEVICETYPE_GPU;
	IPLRadeonRaysDeviceSettings rays_settings{};
	IPLSceneSettings gpu_scene_settings{};
	gpu_scene_settings.type = IPL_SCENETYPE_RADEONRAYS;
	IPLOpenCLDeviceDesc gpu_desc{};
	const bool on_gpu = api.iplOpenCLDeviceListCreate(sdk.context, &gpu_settings, &sdk.gpus) == IPL_STATUS_SUCCESS &&
		api.iplOpenCLDeviceListGetNumDevices(sdk.gpus) > 0 && (api.iplOpenCLDeviceListGetDeviceDesc(sdk.gpus, 0, &gpu_desc), true) &&
		api.iplOpenCLDeviceCreate(sdk.context, sdk.gpus, 0, &sdk.gpu) == IPL_STATUS_SUCCESS &&
		api.iplRadeonRaysDeviceCreate(sdk.gpu, &rays_settings, &sdk.rays) == IPL_STATUS_SUCCESS &&
		(gpu_scene_settings.radeonRaysDevice = sdk.rays, api.iplSceneCreate(sdk.context, &gpu_scene_settings, &sdk.gpu_scene) == IPL_STATUS_SUCCESS) &&
		api.iplStaticMeshCreate(sdk.gpu_scene, &mesh_settings, &sdk.gpu_mesh) == IPL_STATUS_SUCCESS;
	if (on_gpu)
	{
		api.iplStaticMeshAdd(sdk.gpu_mesh, sdk.gpu_scene);
		api.iplSceneCommit(sdk.gpu_scene);
	}
	Log(in, on_gpu ? "  reverb on the GPU: %s" : "  reverb on the CPU: no OpenCL GPU%s", on_gpu ? gpu_desc.deviceName : "");

	sdk.file.reset(std::fopen(sdk.temporary.c_str(), "wb"));
	Require(sdk.file != nullptr, "can not create the output file");
	uint32_t crc = ~0u;
	uint64_t written = 0;
	const auto write = [&](const void* data, size_t bytes)
	{
		// The game reads at most 4 GiB before the CRC.
		Require(written + bytes <= UINT32_MAX && std::fwrite(data, 1, bytes, sdk.file.get()) == bytes, "can not write the output file");
		crc = Crc32cUpdate(crc, data, bytes);
		written += bytes;
	};
	const Header header{ kMagic, AudioCacheDecompress::kContainerVersion, STEAMAUDIO_VERSION, uint32_t(regions.size()), mesh.hash,
		in.config_hash, level.nav.hash };
	write(&header, sizeof(header));
	IPLBakedDataIdentifier paths{ IPL_BAKEDDATATYPE_PATHING, IPL_BAKEDDATAVARIATION_DYNAMIC, {} };
	IPLBakedDataIdentifier reverb{ IPL_BAKEDDATATYPE_REFLECTIONS, IPL_BAKEDDATAVARIATION_REVERB, {} };
	const int threads = int(std::max(in.threads, 1u));
	IPLReflectionsBakeParams reverb_params{};
	reverb_params.scene = sdk.scene;
	reverb_params.sceneType = IPL_SCENETYPE_EMBREE;
	reverb_params.identifier = reverb;
	reverb_params.bakeFlags = IPLReflectionsBakeFlags(IPL_REFLECTIONSBAKEFLAGS_BAKECONVOLUTION | IPL_REFLECTIONSBAKEFLAGS_BAKEPARAMETRIC);
	reverb_params.numRays = quality.reverb_rays;
	reverb_params.numDiffuseSamples = 32;
	reverb_params.numBounces = quality.reverb_bounces;
	reverb_params.simulatedDuration = std::max(quality.reverb_simulated, 1.5f);
	reverb_params.savedDuration = 1.5f;
	reverb_params.order = 1;
	reverb_params.numThreads = threads;
	reverb_params.rayBatchSize = 16;
	reverb_params.irradianceMinDistance = 1;
	reverb_params.bakeBatchSize = 1;
	if (on_gpu)
	{
		reverb_params.scene = sdk.gpu_scene;
		reverb_params.sceneType = IPL_SCENETYPE_RADEONRAYS;
		reverb_params.openCLDevice = sdk.gpu;
		reverb_params.radeonRaysDevice = sdk.rays;
		reverb_params.bakeBatchSize = 32; // probes per GPU dispatch
	}
	// The room reverb, once per probe: in the reverb batch of its home, the first region whose core holds it (FindHomes;
	// the overlap repeats probes in neighbouring regions, and the game copies each one's reverb in when it loads a
	// region). The coarse layer holds paths only: the room reverb comes from the listener's region. On a GPU the reverb
	// bakes on its own thread while the CPU bakes paths; a region is written once its reverb batch is done.
	std::vector<char> reverb_done(regions.size(), 0);
	std::vector<int> counts(regions.size(), 0); // probes in each reverb batch (read by the reverb thread)
	std::vector<std::vector<IPLSphere>> home_spheres(regions.size()); // their spheres, in batch order
	using Clock = std::chrono::steady_clock;
	const auto seconds = [](Clock::time_point since) { return std::chrono::duration<double>(Clock::now() - since).count(); };
	double reverb_seconds = 0, path_seconds = 0, waited_seconds = 0;
	std::mutex reverb_mutex;
	std::condition_variable reverb_wake;
	std::exception_ptr reverb_failure;
	std::thread reverb_thread;
	struct Join
	{
		std::thread& thread;
		~Join()
		{
			if (thread.joinable())
				thread.join();
		}
	} join_reverb{ reverb_thread };
	int path_threads = threads;
	if (!in.coarse_layer)
	{
		std::vector<RegionRecord> records;
		std::vector<std::vector<IPLSphere>> spheres;
		for (const AudioBake::Region& region : regions)
			records.push_back({ region.x0, region.z0, region.x1, region.z1, in.placement.overlap }), spheres.push_back(region.probes);
		std::vector<std::vector<SteamAudioBakeIdentity::Home>> homes;
		Require(SteamAudioBakeIdentity::FindHomes(records, spheres, homes), "a probe lies in no region's core");
		sdk.reverb_batches.assign(regions.size(), nullptr);
		for (size_t i = 0; i < regions.size(); ++i)
		{
			IPLProbeBatch& batch = sdk.reverb_batches[i];
			Require(api.iplProbeBatchCreate(sdk.context, &batch) == IPL_STATUS_SUCCESS, "Steam Audio: no probe batch");
			for (size_t k = 0; k < regions[i].probes.size(); ++k)
				if (homes[i][k].region == i)
				{
					api.iplProbeBatchAddProbe(batch, regions[i].probes[k]);
					home_spheres[i].push_back(regions[i].probes[k]);
					++counts[i];
				}
			api.iplProbeBatchCommit(batch);
		}
		const auto bake_reverb = [&](unsigned reverb_threads)
		{
			try
			{
				const Clock::time_point start = Clock::now();
				IPLReflectionsBakeParams params = reverb_params;
				params.numThreads = int(reverb_threads);
				for (size_t i = 0; i < regions.size(); ++i)
				{
					Log(in, "  reverb %zu/%zu: %d probes", i + 1, regions.size(), counts[i]);
					if (counts[i])
					{
						params.probeBatch = sdk.reverb_batches[i];
						Progress reverb_progress{ in, "reverb" };
						api.iplReflectionsBakerBake(sdk.context, &params, Progress::Report, &reverb_progress);
					}
					std::lock_guard<std::mutex> lock(reverb_mutex);
					reverb_done[i] = 1;
					reverb_seconds = seconds(start);
					reverb_wake.notify_all();
				}
			}
			catch (...)
			{
				std::lock_guard<std::mutex> lock(reverb_mutex);
				reverb_failure = std::current_exception();
				reverb_wake.notify_all();
			}
		};
		if (on_gpu && threads > 2)
		{
			// The GPU's host side needs few threads; the paths take the rest.
			path_threads = threads - 2;
			reverb_thread = std::thread(bake_reverb, 2u);
		}
		else
		{
			bake_reverb(unsigned(threads));
			if (reverb_failure)
				std::rethrow_exception(reverb_failure);
		}
	}
	for (size_t i = 0; i < regions.size(); ++i)
	{
		const AudioBake::Region& region = regions[i];
		Log(in, "  region %zu/%zu: %zu probes", i + 1, regions.size(), region.probes.size());
		IPLProbeBatch batch = nullptr;
		Require(api.iplProbeBatchCreate(sdk.context, &batch) == IPL_STATUS_SUCCESS, "Steam Audio: no probe batch");
		for (const IPLSphere& sphere : region.probes)
			api.iplProbeBatchAddProbe(batch, sphere);
		api.iplProbeBatchCommit(batch);
		IPLPathBakeParams path_params{};
		path_params.scene = sdk.scene;
		path_params.probeBatch = batch;
		path_params.identifier = paths;
		path_params.numSamples = 4;
		path_params.radius = quality.vis_radius;
		path_params.threshold = quality.vis_threshold;
		path_params.visRange = quality.vis_range;
		path_params.pathRange = quality.path_range;
		path_params.numThreads = path_threads;
		Progress path_progress{ in, "paths" };
		const Clock::time_point path_start = Clock::now();
		api.iplPathBakerBake(sdk.context, &path_params, Progress::Report, &path_progress);
		path_seconds += seconds(path_start);
		std::vector<uint8_t> packed;
		Put(packed, RegionRecord{ region.x0, region.z0, region.x1, region.z1, in.placement.overlap });
		// The batch must decode back to exactly what Steam Audio wrote.
		const auto append = [&](IPLProbeBatch saved, const std::vector<IPLSphere>& spheres)
		{
			IPLSerializedObjectSettings object_settings{};
			IPLSerializedObject object = nullptr;
			Require(api.iplSerializedObjectCreate(sdk.context, &object_settings, &object) == IPL_STATUS_SUCCESS, "Steam Audio: no serialized object");
			api.iplProbeBatchSave(saved, object);
			const IPLbyte* raw = api.iplSerializedObjectGetData(object);
			const size_t raw_size = api.iplSerializedObjectGetSize(object);
			const size_t at = packed.size();
			const bool appended = AudioCacheCompress::AppendBatch(packed, raw, raw_size, spheres);
			Cursor cursor{ packed.data() + at, packed.data() + packed.size() };
			std::vector<IPLSphere> loaded;
			std::vector<uint8_t> decoded;
			const bool round_trip = appended && SteamAudioCache::UnpackBatch(cursor, loaded, decoded, AudioCacheDecompress::Decode) &&
				!cursor.Remaining() && decoded.size() == raw_size && !memcmp(decoded.data(), raw, raw_size);
			api.iplSerializedObjectRelease(&object);
			Require(appended, "a region's batch is over the 512 MiB the game reads");
			Require(round_trip, "a region's batch does not decode back to what Steam Audio baked");
		};
		const bool baked = api.iplProbeBatchGetDataSize(batch, &paths) > 0;
		if (baked)
			append(batch, region.probes);
		api.iplProbeBatchRelease(&batch);
		Require(baked, "Steam Audio baked nothing for a region");
		if (in.coarse_layer || !counts[i])
			AudioCacheCompress::AppendNoReverb(packed);
		else
		{
			const Clock::time_point wait_start = Clock::now();
			std::unique_lock<std::mutex> lock(reverb_mutex);
			reverb_wake.wait(lock, [&] { return reverb_failure || reverb_done[i]; });
			if (reverb_failure)
				std::rethrow_exception(reverb_failure);
			lock.unlock();
			waited_seconds += seconds(wait_start);
			Require(api.iplProbeBatchGetDataSize(sdk.reverb_batches[i], &reverb) > 0, "Steam Audio baked no reverb for a region");
			append(sdk.reverb_batches[i], home_spheres[i]);
		}
		write(packed.data(), packed.size());
	}
	if (reverb_thread.joinable())
		reverb_thread.join(); // every batch is done: each region waited for its own
	const uint32_t trailer = crc;
	Require(std::fwrite(&trailer, sizeof(trailer), 1, sdk.file.get()) == 1 && std::fclose(sdk.file.release()) == 0,
		"can not write the output file");
	if (!ReplaceFile(sdk.temporary.c_str(), path))
	{
		std::remove(sdk.temporary.c_str());
		throw std::runtime_error("can not replace the output file");
	}
	Log(in, "  %zu regions, %llu bytes; paths %.0f s, reverb %.0f s, waited for reverb %.0f s", regions.size(),
		(unsigned long long)(written + sizeof(trailer)), path_seconds, reverb_seconds, waited_seconds);
}

// The coarse layer's probes: a sparse subset of the regions' (AcousticProbes::Sparse) with the coarse reach.
std::vector<IPLSphere> CoarseProbes(const Level& level, const Inputs& in, const std::vector<IPLSphere>& fine)
{
	const Rays rays(level.mesh, level.acoustic);
	std::vector<Vec3> points;
	for (const IPLSphere& s : fine)
		points.push_back(Vec3(s.center.x, s.center.y, -s.center.z));
	const auto clear = [&rays](const Vec3& a, const Vec3& b)
	{
		float distance;
		int material;
		return rays.All(a, b, &distance, &material, 1) == 0;
	};
	const std::vector<char> kept = AcousticProbes::Sparse(points, in.coarse.radius, in.coarse.vis_range, clear, in.threads);
	std::vector<IPLSphere> spheres;
	for (size_t i = 0; i < fine.size(); ++i)
		if (kept[i])
			spheres.push_back({ fine[i].center, in.coarse.radius });
	if (int(spheres.size()) > in.coarse_max_probes)
		throw std::runtime_error("the coarse layer needs " + std::to_string(spheres.size()) + " probes, more than [steam_audio_bake_coarse] max_probes");
	return spheres;
}

bool Bake(const Inputs& in, const Api& api, const char* path, const char* coarse_path, std::string& error)
{
	try
	{
		const Level level = ReadLevel(in);
		Log(in, "%zu triangles, %zu AI map nodes", level.mesh.tris.size(), level.nav.floors.size());
		const std::vector<Seed> seeds = PlaceSeeds(level, in);
		Log(in, "%zu seeds; planning", seeds.size());
		const std::vector<IPLSphere> probes = PlanProbes(level, in, seeds);
		Log(in, "%zu probes", probes.size());
		// The coarse layer's probes first: a level over its max_probes fails before hours of region baking.
		std::vector<IPLSphere> sparse;
		if (coarse_path)
		{
			sparse = CoarseProbes(level, in, probes);
			Log(in, "coarse layer: %zu probes", sparse.size());
		}
		if (path)
			BakeRegions(level, in, probes, api, path);
		if (coarse_path)
		{
			// One region over the whole level, paths only, its hops and paths as long as the coarse settings allow.
			Inputs coarse = in;
			coarse.coarse_layer = true;
			coarse.config_hash = in.coarse_config_hash;
			coarse.placement.max_probes = int(sparse.size());
			coarse.placement.overlap = 1e6f;
			coarse.quality.vis_range = in.coarse.vis_range;
			coarse.quality.path_range = in.coarse.path_range;
			BakeRegions(level, coarse, sparse, api, coarse_path);
		}
		return true;
	}
	catch (const std::exception& e)
	{
		error = e.what();
		return false;
	}
}
} // namespace SteamAudioBake
