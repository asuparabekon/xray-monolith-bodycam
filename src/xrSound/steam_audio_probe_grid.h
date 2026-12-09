#pragma once

// Which baked probe spheres can contain a point: a grid over Steam x and z. Each cell lists, in sphere order, every
// sphere whose bounds widened by kMargin overlap it, so scanning a point's cell tests every sphere that can contain the
// point, in the same order as scanning them all. Spheres the grid cannot bound (non-finite, or radii so large the
// lists would grow past kMaxEntriesPerSphere) leave it scanning all of them. Engine-free, tested natively.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace SteamAudioProbeGrid
{
constexpr float kCell = 4.f; // metres
constexpr float kMargin = 0.5f; // far above float rounding at level coordinates: the caller's distance test decides
constexpr size_t kMaxCellsPerAxis = 256;
constexpr uint64_t kMaxEntriesPerSphere = 64;

class Grid
{
public:
	template <class Spheres>
	void Build(const Spheres& spheres)
	{
		m_all = true;
		m_first.clear();
		m_index.clear();
		if (spheres.empty())
			return;
		m_x0 = m_z0 = INFINITY;
		m_x1 = m_z1 = -INFINITY;
		for (const auto& s : spheres)
		{
			const float r = s.radius + kMargin;
			const float x0 = s.center.x - r, x1 = s.center.x + r, z0 = s.center.z - r, z1 = s.center.z + r;
			if (!std::isfinite(x0) || !std::isfinite(x1) || !std::isfinite(z0) || !std::isfinite(z1))
				return;
			m_x0 = std::min(m_x0, x0);
			m_x1 = std::max(m_x1, x1);
			m_z0 = std::min(m_z0, z0);
			m_z1 = std::max(m_z1, z1);
		}
		m_cell = std::max(kCell, std::max(m_x1 - m_x0, m_z1 - m_z0) / float(kMaxCellsPerAxis));
		m_nx = size_t((m_x1 - m_x0) / m_cell) + 1;
		m_nz = size_t((m_z1 - m_z0) / m_cell) + 1;
		uint64_t total = 0;
		std::vector<uint32_t> first(m_nx * m_nz + 1, 0);
		ForCells(spheres, [&](size_t, size_t cell) { ++first[cell + 1], ++total; });
		if (total > kMaxEntriesPerSphere * spheres.size())
			return;
		for (size_t c = 1; c < first.size(); ++c)
			first[c] += first[c - 1];
		m_index.resize(size_t(total));
		std::vector<uint32_t> next(first.begin(), first.end() - 1);
		ForCells(spheres, [&](size_t i, size_t cell) { m_index[next[cell]++] = uint32_t(i); });
		m_first = std::move(first);
		m_all = false;
	}

	// True at the first sphere, by index, that passes test (and could contain the point). test must have no side
	// effects a skipped sphere would need.
	template <class Spheres, class Point, class Test>
	bool Any(const Spheres& spheres, const Point& p, Test test) const
	{
		if (m_all)
		{
			for (const auto& s : spheres)
				if (test(s))
					return true;
			return false;
		}
		if (!(p.x >= m_x0 && p.x <= m_x1 && p.z >= m_z0 && p.z <= m_z1))
			return false;
		const size_t cell = Cell(p.x, m_x0, m_nx) * m_nz + Cell(p.z, m_z0, m_nz);
		for (uint32_t k = m_first[cell]; k < m_first[cell + 1]; ++k)
			if (test(spheres[m_index[k]]))
				return true;
		return false;
	}

private:
	// Monotonic in v, so a point inside a sphere's widened bounds falls in one of the sphere's cells.
	size_t Cell(float v, float origin, size_t n) const { return std::min(size_t((v - origin) / m_cell), n - 1); }
	template <class Spheres, class F>
	void ForCells(const Spheres& spheres, F f) const
	{
		for (size_t i = 0; i < spheres.size(); ++i)
		{
			const auto& s = spheres[i];
			const float r = s.radius + kMargin;
			if (r < 0.f)
				continue; // contains nothing
			const size_t x0 = Cell(s.center.x - r, m_x0, m_nx), x1 = Cell(s.center.x + r, m_x0, m_nx);
			const size_t z0 = Cell(s.center.z - r, m_z0, m_nz), z1 = Cell(s.center.z + r, m_z0, m_nz);
			for (size_t x = x0; x <= x1; ++x)
				for (size_t z = z0; z <= z1; ++z)
					f(i, x * m_nz + z);
		}
	}

	bool m_all = true;
	float m_x0 = 0.f, m_x1 = 0.f, m_z0 = 0.f, m_z1 = 0.f, m_cell = kCell;
	size_t m_nx = 0, m_nz = 0;
	std::vector<uint32_t> m_first; // m_nx * m_nz + 1 offsets into m_index
	std::vector<uint32_t> m_index;
};
} // namespace SteamAudioProbeGrid
