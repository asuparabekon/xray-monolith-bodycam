#pragma once
#include "scope_glass_surface_frames.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

// Scope glass by geometry: a mesh is the glass of a sight when a part of it lies on that sight's 3DSS eyepiece,
// the lens mesh 3DSS draws the reticle and image on. Texture names say nothing about glass (one atlas paints a
// lens on one model and a whole sight body on another); the eyepiece is authored as exactly that surface.
// Shapes are compared in the eyepiece's plane, so round, half-moon and rectangular glass all qualify. All
// positions are the model's bind pose, where every mesh of the model shares one frame.
namespace scope_glass_eyepiece
{
using namespace scope_surface_detail;

// A set of triangles' plane: their area-weighted normal, each triangle turned to face the way the first does (a
// double-sided lens does not cancel), through their vertices' centroid; radius is the farthest vertex in it.
// Every part with a triangle has one, however few vertices it has.
struct Plane
{
	svp_v3 center = { 0, 0, 0 }, normal = { 0, 0, 0 };
	float radius = 0;
	bool valid = false;
};

inline Plane PlaneOf(const std::vector<scope_surface_vertex>& v, const std::vector<unsigned>& part, const std::vector<bool>& member,
	const std::vector<unsigned>& indices)
{
	Plane plane;
	svp_v3 sum = { 0, 0, 0 }, first = { 0, 0, 0 };
	for (size_t t = 0; t + 2 < indices.size(); t += 3)
	{
		if (indices[t] >= v.size() || indices[t + 1] >= v.size() || indices[t + 2] >= v.size() || !member[indices[t]])
			continue;
		svp_v3 n = cross(sub(v[indices[t + 1]].p, v[indices[t]].p), sub(v[indices[t + 2]].p, v[indices[t]].p));
		if (dot(first, first) == 0)
			first = n;
		sum = add(sum, dot(n, first) < 0 ? mul(n, -1) : n);
	}
	if (length(sum) < 1e-12f || part.empty())
		return plane;
	plane.normal = unit(sum);
	plane.center = { 0, 0, 0 };
	for (unsigned i : part)
		plane.center = add(plane.center, v[i].p);
	plane.center = mul(plane.center, 1.f / part.size());
	for (unsigned i : part)
	{
		const svp_v3 d = sub(v[i].p, plane.center);
		const svp_v3 radial = sub(d, mul(plane.normal, dot(d, plane.normal)));
		plane.radius = std::max(plane.radius, length(radial));
	}
	plane.valid = plane.radius > 0;
	return plane;
}

// The eyepiece's plane and its outline in that plane.
struct Eyepiece
{
	svp_v3 center, axis, right, up;
	float minx, maxx, miny, maxy;
	bool valid = false;
};

inline Eyepiece MakeEyepiece(const std::vector<scope_surface_vertex>& v, const std::vector<unsigned>& indices)
{
	Eyepiece e;
	std::vector<unsigned> all(v.size());
	std::iota(all.begin(), all.end(), 0);
	const Plane plane = PlaneOf(v, all, std::vector<bool>(v.size(), true), indices);
	if (!plane.valid)
		return e;
	e.axis = plane.normal;
	const svp_v3 seed = std::abs(e.axis.x) < .8f ? svp_v3{ 1, 0, 0 } : svp_v3{ 0, 1, 0 };
	e.right = unit(sub(seed, mul(e.axis, dot(seed, e.axis))));
	e.up = unit(cross(e.axis, e.right));
	e.center = plane.center;
	e.minx = e.miny = 1e9f;
	e.maxx = e.maxy = -1e9f;
	for (const auto& x : v)
	{
		const svp_v3 d = sub(x.p, e.center);
		e.minx = std::min(e.minx, dot(d, e.right));
		e.maxx = std::max(e.maxx, dot(d, e.right));
		e.miny = std::min(e.miny, dot(d, e.up));
		e.maxy = std::max(e.maxy, dot(d, e.up));
	}
	e.valid = e.maxx - e.minx > 1e-4f && e.maxy - e.miny > 1e-4f;
	return e;
}

// The mesh's connected parts: the vertices its triangles join.
inline std::vector<std::vector<unsigned>> Parts(size_t count, const std::vector<unsigned>& indices)
{
	std::vector<unsigned> parent(count);
	std::iota(parent.begin(), parent.end(), 0);
	std::vector<bool> used(count, false);
	for (size_t i = 0; i + 2 < indices.size(); i += 3)
		for (unsigned k = 0; k < 3; ++k)
			if (indices[i] < count && indices[i + k] < count)
			{
				parent[root(parent, indices[i + k])] = root(parent, indices[i]);
				used[indices[i + k]] = true;
			}
	std::vector<std::vector<unsigned>> parts(count);
	for (unsigned i = 0; i < count; ++i)
		if (used[i])
			parts[root(parent, i)].push_back(i);
	parts.erase(std::remove_if(parts.begin(), parts.end(), [](const auto& part) { return part.empty(); }), parts.end());
	return parts;
}

// A thin, flat part facing along its own plane's normal: what a lens element looks like, and a body part does not.
inline bool IsFlatElement(const std::vector<scope_surface_vertex>& v, const std::vector<unsigned>& part, const std::vector<bool>& member,
	const std::vector<unsigned>& indices, svp_v3& normal)
{
	const Plane plane = PlaneOf(v, part, member, indices);
	normal = plane.normal;
	// a part with no area draws nothing, so it says nothing either way (its zero normal lies on no eyepiece)
	if (!plane.valid)
		return true;
	float depth = 0, facing = 0;
	for (unsigned i : part)
	{
		depth = std::max(depth, std::abs(dot(sub(v[i].p, plane.center), normal)));
		facing += std::abs(dot(unit(v[i].n), normal));
	}
	// a convex lens bulges by a fraction of its radius; its normals stay within about 45 degrees of the axis
	return depth <= .5f * plane.radius && facing / part.size() >= .7f;
}

// Whether a flat part lies on the eyepiece: its outline overlaps the eyepiece's by most of either, and one of
// its triangles covers the eyepiece's centre (a retaining ring around the glass does not).
inline bool OnEyepiece(const Eyepiece& e, const std::vector<scope_surface_vertex>& v, const std::vector<unsigned>& part,
	const std::vector<bool>& member, const std::vector<unsigned>& indices, svp_v3 normal)
{
	if (std::abs(dot(normal, e.axis)) < .9f)
		return false;
	const float extent = .5f * std::max(e.maxx - e.minx, e.maxy - e.miny);
	float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
	for (unsigned i : part)
	{
		const svp_v3 d = sub(v[i].p, e.center);
		if (std::abs(dot(d, e.axis)) > extent)
			return false;
		minx = std::min(minx, dot(d, e.right));
		maxx = std::max(maxx, dot(d, e.right));
		miny = std::min(miny, dot(d, e.up));
		maxy = std::max(maxy, dot(d, e.up));
	}
	const float overlap = std::max(0.f, std::min(maxx, e.maxx) - std::max(minx, e.minx)) *
		std::max(0.f, std::min(maxy, e.maxy) - std::max(miny, e.miny));
	const float area = (maxx - minx) * (maxy - miny), eyeArea = (e.maxx - e.minx) * (e.maxy - e.miny);
	if (overlap < .6f * std::max(area, eyeArea))
		return false;
	const svp_v3 middle = add(e.center, add(mul(e.right, .5f * (e.minx + e.maxx)), mul(e.up, .5f * (e.miny + e.maxy))));
	for (size_t t = 0; t + 2 < indices.size(); t += 3)
	{
		if (indices[t] >= v.size() || indices[t + 1] >= v.size() || indices[t + 2] >= v.size() || !member[indices[t]])
			continue;
		float x[3], y[3];
		for (int k = 0; k < 3; ++k)
		{
			const svp_v3 d = sub(v[indices[t + k]].p, middle);
			x[k] = dot(d, e.right);
			y[k] = dot(d, e.up);
		}
		const float a = (x[1] - x[0]) * (0 - y[0]) - (y[1] - y[0]) * (0 - x[0]);
		const float b = (x[2] - x[1]) * (0 - y[1]) - (y[2] - y[1]) * (0 - x[1]);
		const float c = (x[0] - x[2]) * (0 - y[2]) - (y[0] - y[2]) * (0 - x[2]);
		if ((a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0))
			return true;
	}
	return false;
}

// The mesh is glass when one part lies on an eyepiece and every part is a flat element (a lens pair's front
// element may lie elsewhere); one body part keeps the whole mesh as authored.
inline bool IsEyepieceGlass(const std::vector<Eyepiece>& eyepieces, const std::vector<scope_surface_vertex>& v,
	const std::vector<unsigned>& indices)
{
	const auto parts = Parts(v.size(), indices);
	bool on = false;
	std::vector<bool> member(v.size(), false);
	for (const auto& part : parts)
	{
		for (unsigned i : part)
			member[i] = true;
		svp_v3 normal;
		const bool flat = IsFlatElement(v, part, member, indices, normal);
		for (const auto& e : eyepieces)
			on = on || (flat && OnEyepiece(e, v, part, member, indices, normal));
		for (unsigned i : part)
			member[i] = false;
		if (!flat)
			return false;
	}
	return on;
}
// A mesh's shape up to a rigid motion: its vertex and index counts and its vertices' distances from their centroid,
// sorted. A magnifier flipped aside carries the same lens mesh as when it is up, turned about its hinge, under its
// own bone or in a model of its own.
struct Shape
{
	size_t vertices = 0, indices = 0;
	std::vector<float> radii;
};

inline Shape ShapeOf(const std::vector<scope_surface_vertex>& v, const std::vector<unsigned>& indices)
{
	Shape shape;
	shape.vertices = v.size();
	shape.indices = indices.size();
	if (v.empty())
		return shape;
	svp_v3 centroid = { 0, 0, 0 };
	for (const auto& vertex : v)
		centroid = add(centroid, vertex.p);
	centroid = mul(centroid, 1.f / v.size());
	shape.radii.reserve(v.size());
	for (const auto& vertex : v)
		shape.radii.push_back(length(sub(vertex.p, centroid)));
	std::sort(shape.radii.begin(), shape.radii.end());
	return shape;
}

// Equal within a ten-thousandth of the mesh's size, the precision a turned copy of float positions keeps.
inline bool SameShape(const Shape& a, const Shape& b)
{
	if (a.vertices != b.vertices || a.indices != b.indices || a.radii.empty() || a.radii.size() != b.radii.size())
		return false;
	const float tolerance = 1e-4f * std::max(a.radii.back(), 1e-6f);
	for (size_t i = 0; i < a.radii.size(); ++i)
		if (std::fabs(a.radii[i] - b.radii[i]) > tolerance)
			return false;
	return true;
}
}
