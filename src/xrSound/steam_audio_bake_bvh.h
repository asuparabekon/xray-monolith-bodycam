#pragma once

// A BVH over a level's triangles (binned SAH, Moller-Trumbore as CDB's ray collider) for the native acoustics tools
// (level_rays.h): the engine traces with CDB. Header only, standard C++17. Read-only after Build: safe from any number
// of threads.

#include "steam_audio_physics.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace LevelBvh
{
using SteamAudioPhysics::Vec3;

struct BvhTriangle
{
	uint32_t v[3];
	int material;
};
class Bvh final : public SteamAudioPhysics::Rays
{
public:
	struct Options
	{
		bool cull = false; // hit front faces only (det > EPS), as CDB OPT_CULL
		int max_leaf = 4;
	};
	struct Stats
	{
		size_t nodes = 0;
		size_t leaves = 0;
		size_t bytes = 0;
		int depth = 0;
	};
	void Build(const Vec3* positions, const BvhTriangle* tris, size_t count, const Options& options);
	const Stats& stats() const { return stats_; }
	size_t triangle_count() const { return tris_.size(); }
	bool First(const Vec3& from, const Vec3& dir, float range, float& distance, int& material) const override;
	// First, giving the surface's unit normal instead: (v1 - v0) x (v2 - v0), as the engine's Fvector::mknormal.
	bool Face(const Vec3& from, const Vec3& dir, float range, float& distance, Vec3& normal) const;
	int All(const Vec3& a, const Vec3& b, float* distances, int* materials, int max) const override;

private:
	struct Box
	{
		Vec3 lo{ 3.402823466e+38f, 3.402823466e+38f, 3.402823466e+38f };
		Vec3 hi{ -3.402823466e+38f, -3.402823466e+38f, -3.402823466e+38f };
		void Grow(const Vec3& p);
		void Grow(const Box& b);
		float Area() const;
	};
	struct Node // 32 bytes: a leaf has count > 0 and its triangles at first; an inner node its children at first, +1
	{
		Box box;
		uint32_t first = 0;
		uint32_t count = 0;
	};
	struct Tri // 40 bytes
	{
		Vec3 p0, e1, e2;
		int material;
	};
	uint32_t Split(std::vector<uint32_t>& order, const std::vector<Box>& bounds, const std::vector<Vec3>& centre, uint32_t first,
		uint32_t count, const Box& box, const Box& cbox) const;
	bool Hit(const Tri& t, const Vec3& from, const Vec3& dir, float& r) const;
	int Nearest(const Vec3& from, const Vec3& dir, float range, float& distance) const; // the triangle, -1 for none
	template <class Visit>
	void Traverse(const Vec3& from, const Vec3& dir, float range, Visit&& visit) const;

	Options options_;
	Stats stats_;
	std::vector<Node> nodes_;
	std::vector<Tri> tris_;
};

inline float Axis(const Vec3& v, int a)
{
	return a == 0 ? v.x : a == 1 ? v.y : v.z;
}

inline void Bvh::Box::Grow(const Vec3& p)
{
	lo = { (std::min)(lo.x, p.x), (std::min)(lo.y, p.y), (std::min)(lo.z, p.z) };
	hi = { (std::max)(hi.x, p.x), (std::max)(hi.y, p.y), (std::max)(hi.z, p.z) };
}
inline void Bvh::Box::Grow(const Box& b)
{
	// Empty SAH bins carry inverted bounds; merging them would expand to +/-FLT_MAX.
	if (b.lo.x > b.hi.x || b.lo.y > b.hi.y || b.lo.z > b.hi.z)
		return;
	Grow(b.lo);
	Grow(b.hi);
}
inline float Bvh::Box::Area() const
{
	const Vec3 e = hi - lo;
	return e.x < 0 ? 0.f : 2.f * (e.x * e.y + e.y * e.z + e.z * e.x);
}

inline void Bvh::Build(const Vec3* positions, const BvhTriangle* tris, size_t n, const Options& options)
{
	options_ = options;
	stats_ = Stats{};
	// Per triangle: bounds and centroid for the build.
	std::vector<Box> bounds(n);
	std::vector<Vec3> centre(n);
	for (size_t k = 0; k < n; ++k)
	{
		Box b;
		for (int j = 0; j < 3; ++j)
			b.Grow(positions[tris[k].v[j]]);
		bounds[k] = b;
		centre[k] = (b.lo + b.hi) * 0.5f;
	}
	std::vector<uint32_t> order(n);
	for (size_t k = 0; k < n; ++k)
		order[k] = uint32_t(k);
	nodes_.clear();
	nodes_.reserve(n / 2 + 1);
	nodes_.push_back(Node{});
	struct Job
	{
		uint32_t node, first, count;
		int depth;
	};
	std::vector<Job> jobs{ { 0, 0, uint32_t(n), 1 } };
	while (!jobs.empty())
	{
		const Job job = jobs.back();
		jobs.pop_back();
		stats_.depth = (std::max)(stats_.depth, job.depth);
		Box b, cb;
		for (uint32_t k = job.first; k < job.first + job.count; ++k)
		{
			b.Grow(bounds[order[k]]);
			cb.Grow(centre[order[k]]);
		}
		nodes_[job.node].box = b;
		uint32_t split = 0;
		if (job.count > uint32_t(options.max_leaf) && job.depth < 128)
			split = Split(order, bounds, centre, job.first, job.count, b, cb);
		if (split == 0)
		{
			nodes_[job.node].first = job.first;
			nodes_[job.node].count = job.count;
			++stats_.leaves;
			continue;
		}
		const uint32_t left = uint32_t(nodes_.size());
		nodes_.push_back(Node{});
		nodes_.push_back(Node{});
		nodes_[job.node].first = left;
		nodes_[job.node].count = 0;
		jobs.push_back({ left + 1, job.first + split, job.count - split, job.depth + 1 });
		jobs.push_back({ left, job.first, split, job.depth + 1 });
	}
	nodes_.shrink_to_fit();
	// Triangles in leaf order, ready to intersect.
	tris_.resize(n);
	for (size_t k = 0; k < n; ++k)
	{
		const BvhTriangle& t = tris[order[k]];
		const Vec3 &a = positions[t.v[0]], &b2 = positions[t.v[1]], &c = positions[t.v[2]];
		tris_[k] = { a, b2 - a, c - a, t.material };
	}
	stats_.nodes = nodes_.size();
	stats_.bytes = nodes_.size() * sizeof(Node) + tris_.size() * sizeof(Tri);
}

inline int Bvh::Nearest(const Vec3& from, const Vec3& dir, float range, float& distance) const
{
	float best = range;
	int hit = -1;
	Traverse(from, dir, range,
		[&](uint32_t k, float r)
		{
			if (r < best)
			{
				best = r;
				hit = int(k);
			}
			return best;
		});
	if (hit >= 0)
		distance = best;
	return hit;
}

inline bool Bvh::First(const Vec3& from, const Vec3& dir, float range, float& distance, int& material) const
{
	const int hit = Nearest(from, dir, range, distance);
	if (hit >= 0)
		material = tris_[hit].material;
	return hit >= 0;
}

inline bool Bvh::Face(const Vec3& from, const Vec3& dir, float range, float& distance, Vec3& normal) const
{
	const int hit = Nearest(from, dir, range, distance);
	if (hit >= 0)
		normal = tris_[hit].e1.Cross(tris_[hit].e2).Normalized();
	return hit >= 0;
}

inline int Bvh::All(const Vec3& a, const Vec3& b, float* distances, int* materials, int max) const
{
	const Vec3 d = b - a;
	const float length = d.Length();
	if (length < 1e-6f || max <= 0)
		return 0;
	const Vec3 dir = d * (1.f / length);
	int count = 0;
	Traverse(a, dir, length,
		[&](uint32_t k, float r)
		{
			// keep the `max` nearest, sorted
			if (count == max && r >= distances[max - 1])
				return distances[max - 1];
			int at = count < max ? count++ : max - 1;
			while (at > 0 && distances[at - 1] > r)
			{
				distances[at] = distances[at - 1];
				materials[at] = materials[at - 1];
				--at;
			}
			distances[at] = r;
			materials[at] = tris_[k].material;
			return count == max ? distances[max - 1] : length;
		});
	return count;
}

// Binned SAH (16 bins per axis): the left count, or 0 for a leaf.
inline uint32_t Bvh::Split(std::vector<uint32_t>& order, const std::vector<Box>& bounds, const std::vector<Vec3>& centre, uint32_t first,
	uint32_t count, const Box& box, const Box& cbox) const
{
	constexpr int kBins = 16;
	int best_axis = -1;
	int best_bin = 0;
	float best_cost = 3.402823466e+38f;
	for (int axis = 0; axis < 3; ++axis)
	{
		const float lo = Axis(cbox.lo, axis);
		const float extent = Axis(cbox.hi, axis) - lo;
		if (extent <= 1e-6f)
			continue;
		Box bin_box[kBins];
		uint32_t bin_count[kBins] = {};
		const float scale = kBins / extent;
		for (uint32_t k = first; k < first + count; ++k)
		{
			const int bin = (std::min)(kBins - 1, int((Axis(centre[order[k]], axis) - lo) * scale));
			bin_box[bin].Grow(bounds[order[k]]);
			++bin_count[bin];
		}
		float right_area[kBins];
		uint32_t right_count[kBins];
		Box acc;
		uint32_t c = 0;
		for (int i = kBins - 1; i > 0; --i)
		{
			acc.Grow(bin_box[i]);
			c += bin_count[i];
			right_area[i] = acc.Area();
			right_count[i] = c;
		}
		acc = Box{};
		c = 0;
		for (int i = 0; i < kBins - 1; ++i)
		{
			acc.Grow(bin_box[i]);
			c += bin_count[i];
			if (c == 0 || right_count[i + 1] == 0)
				continue;
			const float cost = acc.Area() * c + right_area[i + 1] * right_count[i + 1];
			if (cost < best_cost)
				best_cost = cost, best_axis = axis, best_bin = i;
		}
	}
	if (best_axis < 0)
	{
		// every centroid in one spot: halve by count
		return count > 16 ? count / 2 : 0;
	}
	if (count <= 16 && box.Area() > 0.f && 1.f + best_cost / box.Area() >= float(count)) // a box test ~ a triangle test
		return 0;
	const float lo = Axis(cbox.lo, best_axis);
	const float scale = kBins / (Axis(cbox.hi, best_axis) - lo);
	const auto mid = std::partition(order.begin() + first, order.begin() + first + count,
		[&](uint32_t k) { return (std::min)(kBins - 1, int((Axis(centre[k], best_axis) - lo) * scale)) <= best_bin; });
	const uint32_t left = uint32_t(mid - (order.begin() + first));
	return left == 0 || left == count ? count / 2 : left;
}

// Möller-Trumbore as CDB's ray collider (xrCDB_ray.cpp _tri): a hit at 0 < r <= range.
inline bool Bvh::Hit(const Tri& t, const Vec3& from, const Vec3& dir, float& r) const
{
	constexpr float kEps = 0.00001f;
	const Vec3 p = dir.Cross(t.e2);
	const float det = t.e1.Dot(p);
	const Vec3 tv = from - t.p0;
	if (options_.cull)
	{
		if (det < kEps)
			return false;
		const float u = tv.Dot(p);
		if (u < 0.f || u > det)
			return false;
		const Vec3 q = tv.Cross(t.e1);
		const float v = dir.Dot(q);
		if (v < 0.f || u + v > det)
			return false;
		r = t.e2.Dot(q) / det;
		return true;
	}
	if (det > -kEps && det < kEps)
		return false;
	const float inv = 1.f / det;
	const float u = tv.Dot(p) * inv;
	if (u < 0.f || u > 1.f)
		return false;
	const Vec3 q = tv.Cross(t.e1);
	const float v = dir.Dot(q) * inv;
	if (v < 0.f || u + v > 1.f)
		return false;
	r = t.e2.Dot(q) * inv;
	return true;
}

// Visits every triangle hit within the current range, near boxes first; `visit(k, r)` returns the new range.
template <class Visit>
void Bvh::Traverse(const Vec3& from, const Vec3& dir, float range, Visit&& visit) const
{
	if (nodes_.empty() || tris_.empty())
		return;
	const float inf = HUGE_VALF;
	const Vec3 inv{ dir.x != 0.f ? 1.f / dir.x : inf, dir.y != 0.f ? 1.f / dir.y : inf, dir.z != 0.f ? 1.f / dir.z : inf };
	const auto enter = [&](const Box& b, float limit)
	{
		float t0 = 0.f;
		float t1 = limit;
		for (int a = 0; a < 3; ++a)
		{
			const float o = Axis(from, a);
			const float i = Axis(inv, a);
			float n = (Axis(b.lo, a) - o) * i;
			float f = (Axis(b.hi, a) - o) * i;
			if (n != n)
				n = -inf; // 0 * inf: the ray lies in the slab's plane
			if (f != f)
				f = inf;
			if (n > f)
				std::swap(n, f);
			t0 = (std::max)(t0, n);
			t1 = (std::min)(t1, f);
			if (t0 > t1)
				return inf;
		}
		return t0;
	};
	uint32_t stack[256]; // the build's depth (stats().depth) stays far below
	int top = 0;
	if (enter(nodes_[0].box, range) == inf)
		return;
	stack[top++] = 0;
	while (top)
	{
		const Node& node = nodes_[stack[--top]];
		if (node.count)
		{
			for (uint32_t k = node.first; k < node.first + node.count; ++k)
			{
				float r;
				if (Hit(tris_[k], from, dir, r) && r > 0.f && r <= range)
					range = visit(k, r);
			}
			continue;
		}
		const uint32_t a = node.first;
		const uint32_t b = node.first + 1;
		const float ta = enter(nodes_[a].box, range);
		const float tb = enter(nodes_[b].box, range);
		if (ta != inf && tb != inf)
		{
			const bool a_first = ta <= tb;
			stack[top++] = a_first ? b : a;
			stack[top++] = a_first ? a : b;
		}
		else if (ta != inf)
			stack[top++] = a;
		else if (tb != inf)
			stack[top++] = b;
	}
}
} // namespace LevelBvh
