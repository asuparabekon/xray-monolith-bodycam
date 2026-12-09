#pragma once

// Offline acoustic sampling and graph validation. No engine, SDK, or map-specific coordinates.
#include "steam_audio_physics.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <vector>

namespace AcousticProbes
{
using SteamAudioPhysics::Vec3;
using Clear = std::function<bool(const Vec3&, const Vec3&)>;
// More samples, probes or links than the planner holds: the caller plans a smaller area.
struct CapacityError : std::runtime_error
{
	using std::runtime_error::runtime_error;
};
using Cell = std::tuple<int, int, int>;
inline Cell Key(Vec3 p, float size)
{
	return { int(std::floor(p.x / size)), int(std::floor(p.y / size)), int(std::floor(p.z / size)) };
}
inline bool Finite(Vec3 p)
{
	return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

// Actual tuple keys, not a lossy hash: distant floors must never alias.
class Index
{
	float size_;
	std::map<Cell, std::vector<int>> cells_;

public:
	explicit Index(float size) : size_(size) {}
	void Add(Vec3 p, int id) { cells_[Key(p, size_)].push_back(id); }
	template <class Visit>
	void Near(Vec3 p, float radius, Visit visit) const
	{
		auto [x0, y0, z0] = Key(p - Vec3(radius, radius, radius), size_);
		auto [x1, y1, z1] = Key(p + Vec3(radius, radius, radius), size_);
		for (int x = x0; x <= x1; ++x)
			for (int y = y0; y <= y1; ++y)
				for (int z = z0; z <= z1; ++z)
				{
					auto it = cells_.find({ x, y, z });
					if (it != cells_.end())
						for (int id : it->second)
							visit(id);
				}
	}
};
struct Sample
{
	Vec3 p;
	float radius;
	float link;
	bool required = true;
};
struct Probe
{
	Vec3 p;
	float radius;
	int sample;
};
struct Edge
{
	int to;
	float length;
};
using Graph = std::vector<std::vector<Edge>>;
struct Settings
{
	float visibility = 50.f;
	float validationRange = 16.f; // Conservative subset; the SDK bake still uses its full visibility range.
	float maxStretch = 1.15f;
	size_t maxProbes = 50000;
	size_t maxEdges = 16000000;
	size_t routeChecks = 2048;
};
struct Report
{
	size_t initial = 0;
	size_t coverageAdded = 0;
	size_t bridgeAdded = 0;
	size_t routeAdded = 0;
	size_t islandsSeeded = 0; // floor islands with no link from the seeds
	size_t denseEdges = 0;
	size_t sparseEdges = 0;
	size_t uncovered = 0;
	size_t brokenConnections = 0;
	size_t routeCandidates = 0;
	size_t routesChecked = 0;
	size_t unresolvedRoutes = 0;
	float worstStretchBefore = 1.f;
	float worstStretchAfter = 1.f;
};

inline void Join(Graph& g, int a, int b, float length)
{
	g[a].push_back({ b, length });
	g[b].push_back({ a, length });
}
inline std::vector<int> Shortest(const Graph& g, const std::vector<Vec3>& points, int start, int goal)
{
	using Item = std::pair<float, int>;
	std::priority_queue<Item, std::vector<Item>, std::greater<Item>> queue;
	std::vector<float> distance(g.size(), std::numeric_limits<float>::infinity());
	std::vector<int> previous(g.size(), -1);
	distance[start] = 0;
	queue.push({ (points[start] - points[goal]).Length(), start });
	while (!queue.empty())
	{
		auto [priority, u] = queue.top();
		queue.pop();
		if (priority > distance[u] + (points[u] - points[goal]).Length() + .001f)
			continue;
		if (u == goal)
			break;
		for (auto e : g[u])
			if (distance[u] + e.length < distance[e.to])
			{
				distance[e.to] = distance[u] + e.length;
				previous[e.to] = u;
				queue.push({ distance[e.to] + (points[e.to] - points[goal]).Length(), e.to });
			}
	}
	if (!std::isfinite(distance[goal]))
		return {};
	std::vector<int> path;
	for (int at = goal; at != -1; at = previous[at])
		path.push_back(at);
	std::reverse(path.begin(), path.end());
	return path;
}
inline float Length(const std::vector<int>& path, const std::vector<Vec3>& points)
{
	if (path.empty())
		return std::numeric_limits<float>::infinity();
	float result = 0;
	for (size_t i = 1; i < path.size(); ++i)
		result += (points[path[i]] - points[path[i - 1]]).Length();
	return result;
}
inline std::vector<int> Simplify(const std::vector<int>& path, const std::vector<Vec3>& points, const Clear& clear, float range)
{
	if (path.empty())
		return {};
	std::vector<int> result{ path.front() };
	for (size_t i = 0; i + 1 < path.size();)
	{
		size_t next = i + 1;
		for (size_t j = path.size() - 1; j > i + 1; --j)
			if ((points[path[j]] - points[path[i]]).Length() <= range && clear(points[path[i]], points[path[j]]))
			{
				next = j;
				break;
			}
		result.push_back(path[next]);
		i = next;
	}
	return result;
}

class Planner
{
	const Clear clear_;
	Settings settings_;
	Index probeIndex_{ 8.f };
	float maxRadius_ = 0;
	std::vector<int> sampleProbe_;
	std::vector<Vec3> samplePoints_, probePoints_;
	size_t sparseEdges_ = 0;
	int Add(int sample)
	{
		if (sampleProbe_[sample] >= 0)
			return sampleProbe_[sample];
		if (probes.size() >= settings_.maxProbes)
			throw CapacityError("probe capacity exceeded");
		int id = int(probes.size());
		const auto& s = samples[sample];
		probes.push_back({ s.p, s.radius, sample });
		probePoints_.push_back(s.p);
		sampleProbe_[sample] = id;
		probeIndex_.Add(s.p, id);
		maxRadius_ = std::max(maxRadius_, s.radius);
		return id;
	}
	void ConnectNew(int id)
	{
		graph.resize(probes.size());
		probeIndex_.Near(probes[id].p, settings_.validationRange,
			[&](int other)
			{
				if (other >= id)
					return;
				float distance = (probes[id].p - probes[other].p).Length();
				if (distance <= settings_.validationRange && clear_(probes[id].p, probes[other].p))
				{
					if (++sparseEdges_ > settings_.maxEdges)
						throw CapacityError("visibility graph capacity exceeded");
					Join(graph, id, other, distance);
				}
			});
	}

public:
	std::vector<Sample> samples;
	std::vector<Probe> probes;
	Graph dense, graph;
	Report report;
	Planner(std::vector<Sample> points, Settings settings, Clear clear)
		: clear_(std::move(clear)),
		  settings_(settings),
		  samples(std::move(points))
	{
		if (!std::isfinite(settings.visibility) || settings.visibility <= 0 || !std::isfinite(settings.validationRange) ||
			settings.validationRange <= 0 || !std::isfinite(settings.maxStretch) || settings.maxStretch < 1 || !settings.maxProbes ||
			!settings.maxEdges || !settings.routeChecks)
			throw std::runtime_error("invalid planner settings");
		settings_.validationRange = std::min(settings.validationRange, settings.visibility);
		for (auto s : samples)
		{
			if (!Finite(s.p) || !std::isfinite(s.radius) || s.radius <= 0 || !std::isfinite(s.link) || s.link <= 0 ||
				s.link > settings.visibility)
				throw std::runtime_error("invalid acoustic sample");
			samplePoints_.push_back(s.p);
		}
		sampleProbe_.assign(samples.size(), -1);
	}
	int Cover(Vec3 p) const
	{
		int best = -1;
		float distance = std::numeric_limits<float>::infinity();
		probeIndex_.Near(p, maxRadius_,
			[&](int i)
			{
				float d = (p - probes[i].p).Length();
				if (d <= probes[i].radius && (d < distance || (d == distance && i < best)) && clear_(p, probes[i].p))
				{
					distance = d;
					best = i;
				}
			});
		return best;
	}
	void Run(size_t seedCount)
	{
		if (seedCount > samples.size() || !seedCount)
			throw std::runtime_error("missing seed samples");
		report.initial = seedCount;
		for (size_t i = 0; i < seedCount; ++i)
			Add(int(i));
		Index index(4.f);
		for (size_t i = 0; i < samples.size(); ++i)
			index.Add(samples[i].p, int(i));
		dense.resize(samples.size());
		for (size_t i = 0; i < samples.size(); ++i)
		{
			index.Near(samples[i].p, samples[i].link,
				[&](int j)
				{
					if (j == int(i) || samples[i].link < samples[j].link || (samples[i].link == samples[j].link && j > int(i)))
						return;
					float d = (samples[i].p - samples[j].p).Length();
					if (d > samples[i].link || !clear_(samples[i].p, samples[j].p))
						return;
					if (++report.denseEdges > settings_.maxEdges)
						throw CapacityError("reference graph capacity exceeded");
					Join(dense, int(i), j, d);
				});
		}
		std::vector<bool> reachable(samples.size(), false);
		std::vector<int> pending;
		for (size_t i = 0; i < seedCount; ++i)
		{
			reachable[i] = true;
			pending.push_back(int(i));
		}
		const auto flood = [&]
		{
			while (!pending.empty())
			{
				int at = pending.back();
				pending.pop_back();
				for (auto edge : dense[at])
					if (!reachable[edge.to])
					{
						reachable[edge.to] = true;
						pending.push_back(edge.to);
					}
			}
		};
		flood();
		// A floor island the links from the seeds never reach (a jump, a ladder, a roof) still needs probes: its first
		// required sample seeds it, and the flood goes on from there, so the coverage and connection gates judge it too.
		for (size_t i = seedCount; i < samples.size(); ++i)
			if (!reachable[i] && samples[i].required)
			{
				++report.islandsSeeded;
				reachable[i] = true;
				pending.push_back(int(i));
				flood();
			}
		for (size_t i = seedCount; i < samples.size(); ++i)
		{
			if (!reachable[i])
				continue;
			if (samples[i].required && Cover(samples[i].p) < 0)
			{
				Add(int(i));
				++report.coverageAdded;
			}
		}
		printf(
			"coverage probes=%zu islands_seeded=%zu dense_edges=%zu\n", probes.size(), report.islandsSeeded, report.denseEdges);
		std::vector<int> owner(samples.size(), -1);
		for (size_t i = 0; i < samples.size(); ++i)
			if (reachable[i])
				owner[i] = Cover(samples[i].p);
		// Uncovered air samples are routing candidates, not listener coverage requirements.
		// Assign them to covered samples through the dense graph, retaining the actual connection chain.
		std::vector<float> ownerDistance(samples.size(), std::numeric_limits<float>::infinity());
		std::vector<int> parent(samples.size(), -1);
		using Item = std::pair<float, int>;
		std::priority_queue<Item, std::vector<Item>, std::greater<Item>> queue;
		for (size_t i = 0; i < samples.size(); ++i)
			if (owner[i] >= 0)
			{
				ownerDistance[i] = (samples[i].p - probes[owner[i]].p).Length();
				queue.push({ ownerDistance[i], int(i) });
			}
		while (!queue.empty())
		{
			auto [distance, at] = queue.top();
			queue.pop();
			if (distance > ownerDistance[at])
				continue;
			for (auto edge : dense[at])
				if (!samples[edge.to].required && distance + edge.length < ownerDistance[edge.to])
				{
					ownerDistance[edge.to] = distance + edge.length;
					owner[edge.to] = owner[at];
					parent[edge.to] = at;
					queue.push({ ownerDistance[edge.to], edge.to });
				}
		}
		auto branch = [&](int sample)
		{
			std::vector<int> path{ sample };
			int at = sample;
			while (parent[at] >= 0)
			{
				at = parent[at];
				path.push_back(at);
			}
			int root = probes[owner[at]].sample;
			if (path.back() != root)
				path.push_back(root);
			return path;
		};
		std::set<std::pair<int, int>> boundaryPairs;
		std::map<std::pair<int, int>, bool> connections;
		struct Bridge
		{
			int a, b;
			float length;
		};
		std::map<std::pair<int, int>, Bridge> bridges;
		// Preserve every geometry-visible local connection. Cache tests between repeated coverage owners.
		for (size_t i = 0; i < dense.size(); ++i)
			if (reachable[i])
				for (auto edge : dense[i])
				{
					int j = edge.to;
					if (j >= int(i))
						continue;
					int a = owner[i];
					int b = owner[j];
					if (a == b)
						continue;
					const std::pair<int, int> pair = std::minmax(a, b);
					auto found = connections.find(pair);
					if (found == connections.end())
						found =
							connections
								.emplace(pair,
									(probes[a].p - probes[b].p).Length() <= settings_.validationRange && clear_(probes[a].p, probes[b].p))
								.first;
					if (!found->second)
					{
						boundaryPairs.insert(pair);
						float length = ownerDistance[i] + edge.length + ownerDistance[j];
						auto bridge = bridges.find(pair);
						if (bridge == bridges.end() || length < bridge->second.length)
							bridges[pair] = { int(i), j, length };
					}
				}
		for (const auto& entry : bridges)
		{
			auto path = branch(entry.second.a);
			auto other = branch(entry.second.b);
			std::reverse(path.begin(), path.end());
			path.insert(path.end(), other.begin(), other.end());
			size_t before = probes.size();
			for (int sample : Simplify(path, samplePoints_, clear_, settings_.validationRange))
				Add(sample);
			report.bridgeAdded += probes.size() - before;
		}
		printf("coverage=%zu bridges=%zu probes=%zu dense_edges=%zu; building visibility graph\n", report.coverageAdded, report.bridgeAdded,
			probes.size(), report.denseEdges);
		for (size_t i = 0; i < probes.size(); ++i)
			ConnectNew(int(i));
		printf("visibility_edges=%zu; checking routes\n", sparseEdges_);
		// Probe-to-probe shortcut checks against the denser sampled free space. Deterministic bounded
		// selection.
		report.routeCandidates = boundaryPairs.size();
		std::vector<std::pair<int, int>> pairs(boundaryPairs.begin(), boundaryPairs.end());
		size_t checks = std::min(settings_.routeChecks, pairs.size());
		for (size_t k = 0; k < checks; ++k)
		{
			auto [a, b] = pairs[k * pairs.size() / checks];
			auto reference = Simplify(
				Shortest(dense, samplePoints_, probes[a].sample, probes[b].sample), samplePoints_, clear_, settings_.validationRange);
			float referenceLength = Length(reference, samplePoints_);
			if (!std::isfinite(referenceLength) || referenceLength < .001f)
				continue;
			++report.routesChecked;
			auto path = Shortest(graph, probePoints_, a, b);
			float ratio = Length(path, probePoints_) / referenceLength;
			report.worstStretchBefore = std::max(report.worstStretchBefore, ratio);
			if (ratio > settings_.maxStretch)
			{
				for (int sample : reference)
				{
					size_t before = probes.size();
					int id = Add(sample);
					if (probes.size() != before)
					{
						ConnectNew(id);
						++report.routeAdded;
					}
				}
				ratio = Length(Shortest(graph, probePoints_, a, b), probePoints_) / referenceLength;
			}
			report.worstStretchAfter = std::max(report.worstStretchAfter, ratio);
			if (ratio > settings_.maxStretch + .001f)
				++report.unresolvedRoutes;
		}
		// Exhaustive sampled coverage and connectivity checks; all dense edges must remain connected in the
		// sparse graph.
		std::vector<int> component(probes.size(), -1);
		int components = 0;
		for (size_t i = 0; i < probes.size(); ++i)
			if (component[i] < 0)
			{
				std::vector<int> stack{ int(i) };
				component[i] = components;
				while (!stack.empty())
				{
					int at = stack.back();
					stack.pop_back();
					for (auto e : graph[at])
						if (component[e.to] < 0)
						{
							component[e.to] = components;
							stack.push_back(e.to);
						}
				}
				++components;
			}
		for (size_t i = 0; i < samples.size(); ++i)
			if (reachable[i] && samples[i].required)
			{
				owner[i] = Cover(samples[i].p);
				if (owner[i] < 0)
					++report.uncovered;
			}
		for (size_t i = 0; i < dense.size(); ++i)
			for (auto e : dense[i])
				if (e.to > int(i) && reachable[i])
					if (owner[i] < 0 || owner[e.to] < 0 || component[owner[i]] != component[owner[e.to]])
						++report.brokenConnections;
		report.sparseEdges = sparseEdges_;
	}
};
// A sparse subset of connected probes, for a layer with longer hops: a few that every probe sees within radius (greedy
// cover), joined where they do not see each other within reach by the probes on the fewest-hop way between them (one
// breadth-first search from all of them, cheapest joins first: Mehlhorn's Steiner tree). Probes that are connected in
// hops up to reach stay connected through the subset. Per probe, whether it is kept.
inline std::vector<char> Sparse(const std::vector<Vec3>& p, float radius, float reach, const Clear& clear, unsigned threads)
{
	const size_t n = p.size();
	// Each probe's clear neighbours within reach, found in parallel over a reach-wide grid (each pair once, then both ways).
	std::map<Cell, std::vector<uint32_t>> cells;
	for (size_t i = 0; i < n; ++i)
		cells[Key(p[i], reach)].push_back(uint32_t(i));
	std::vector<std::vector<uint32_t>> above(n), seen(n);
	std::atomic<size_t> next{ 0 };
	const auto work = [&]
	{
		for (size_t i; (i = next++) < n;)
		{
			const Cell c = Key(p[i], reach);
			for (int dx = -1; dx <= 1; ++dx)
				for (int dy = -1; dy <= 1; ++dy)
					for (int dz = -1; dz <= 1; ++dz)
					{
						const auto it = cells.find({ std::get<0>(c) + dx, std::get<1>(c) + dy, std::get<2>(c) + dz });
						if (it == cells.end())
							continue;
						for (uint32_t j : it->second)
							if (j > i && (p[j] - p[i]).Length() <= reach && clear(p[i], p[j]))
								above[i].push_back(j);
					}
		}
	};
	std::vector<std::thread> workers;
	for (unsigned t = 1; t < std::max(threads, 1u); ++t)
		workers.emplace_back(work);
	work();
	for (std::thread& worker : workers)
		worker.join();
	for (size_t i = 0; i < n; ++i)
		for (uint32_t j : above[i])
			seen[i].push_back(j), seen[j].push_back(uint32_t(i));
	above = {};

	// The cover: the probe that sees the most probes not yet covered, until every one is (lazy greedy).
	std::vector<char> covered(n, 0), kept(n, 0);
	const auto gain = [&](size_t v)
	{
		int g = !covered[v];
		for (uint32_t u : seen[v])
			g += !covered[u] && (p[u] - p[v]).Length() <= radius;
		return g;
	};
	std::priority_queue<std::pair<int, uint32_t>> best;
	for (size_t v = 0; v < n; ++v)
		best.push({ gain(v), uint32_t(v) });
	while (!best.empty())
	{
		const auto [stored, v] = best.top();
		best.pop();
		const int g = gain(v);
		if (g == 0)
			continue;
		if (g < stored)
		{
			best.push({ g, v });
			continue;
		}
		kept[v] = 1;
		covered[v] = 1;
		for (uint32_t u : seen[v])
			if ((p[u] - p[v]).Length() <= radius)
				covered[u] = 1;
	}

	// The joins: hops from the nearest kept probe; an edge between two kept probes' areas joins them at its cost.
	std::vector<int> from(n, -1), hops(n, 0), parent(n, -1);
	std::deque<uint32_t> queue;
	for (size_t v = 0; v < n; ++v)
		if (kept[v])
			from[v] = int(v), queue.push_back(uint32_t(v));
	while (!queue.empty())
	{
		const uint32_t v = queue.front();
		queue.pop_front();
		for (uint32_t u : seen[v])
			if (from[u] < 0)
				from[u] = from[v], hops[u] = hops[v] + 1, parent[u] = int(v), queue.push_back(u);
	}
	struct Join
	{
		int cost;
		uint32_t a, b;
	};
	std::vector<Join> joins;
	for (size_t v = 0; v < n; ++v)
		for (uint32_t u : seen[v])
			if (u > v && from[u] >= 0 && from[u] != from[v])
				joins.push_back({ hops[v] + hops[u], uint32_t(v), u });
	std::sort(joins.begin(), joins.end(), [](const Join& x, const Join& y) { return std::tie(x.cost, x.a, x.b) < std::tie(y.cost, y.a, y.b); });
	std::vector<int> root(n);
	for (size_t v = 0; v < n; ++v)
		root[v] = int(v);
	const auto find = [&root](int v)
	{
		while (root[v] != v)
			v = root[v] = root[root[v]];
		return v;
	};
	for (const Join& j : joins)
	{
		const int a = find(from[j.a]), b = find(from[j.b]);
		if (a == b)
			continue;
		root[a] = b;
		for (int v : { int(j.a), int(j.b) })
			for (; v >= 0 && !kept[v]; v = parent[v])
				kept[v] = 1;
	}

	return kept;
}

} // namespace AcousticProbes
