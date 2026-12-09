#include "stdafx.h"
#pragma hdrstop

#include "steam_audio_internal.h"

// Propagation Steam Audio lacks, traced through the engine geometry: wall thickness, ground, wind, distant echoes
// and the baked paths' endpoint coverage.
namespace SteamAudio
{
std::mutex g_wind_mutex;
Fvector g_wind{}; // SetWind: m/s, engine coordinates

namespace
{
// The level for the renderer's own models (steam_audio_physics.h): the collision model's acoustic triangles (the
// materials MaterialIndex keeps) and the doors and vehicles in the scene (not bodies: they are soft and move). The
// same world Steam Audio traces, so a route never passes through a shut door. With g_geometry_mutex held (the model
// goes with the level).
struct EngineRays final : Physics::Rays
{
	CDB::MODEL* model = nullptr;
	mutable CDB::COLLIDER collider;
	const xr_vector<DynamicInstance>* boxes = &g_dynamic; // simulation-thread dynamic geometry

	// A box crossed by the ray from `from` along `dir` (engine coordinates) within `range`: entry and exit distances.
	static bool CrossBox(
		const DynamicInstance& d, const Physics::Vec3& from, const Physics::Vec3& dir, float range, float& near_t, float& far_t)
	{
		const IPLVector3 p = ToSteam(Fvector().set(from.x, from.y, from.z));
		const IPLVector3 v{ dir.x, dir.y, -dir.z };
		// Quick reject by the bounding sphere.
		const IPLVector3 c{ d.centre.x - p.x, d.centre.y - p.y, d.centre.z - p.z };
		const float along = c.x * v.x + c.y * v.y + c.z * v.z;
		const float off2 = c.x * c.x + c.y * c.y + c.z * c.z - along * along;
		if (off2 > d.radius * d.radius || along < -d.radius || along > range + d.radius)
			return false;
		float lo = 0.f;
		float hi = range;
		for (int r = 0; r < 3; ++r)
		{
			const float o = d.inverse[r][0] * p.x + d.inverse[r][1] * p.y + d.inverse[r][2] * p.z + d.inverse[r][3];
			const float w = d.inverse[r][0] * v.x + d.inverse[r][1] * v.y + d.inverse[r][2] * v.z;
			if (std::abs(w) < 1e-9f)
			{
				if (o < -0.5f || o > 0.5f)
					return false;
				continue;
			}
			float t0 = (-0.5f - o) / w;
			float t1 = (0.5f - o) / w;
			if (t0 > t1)
				std::swap(t0, t1);
			lo = std::max(lo, t0);
			hi = std::min(hi, t1);
			if (lo > hi)
				return false;
		}
		near_t = lo, far_t = hi;
		return true;
	}

	bool First(const Physics::Vec3& from, const Physics::Vec3& dir, float range, float& distance, int& material) const override
	{
		AcousticHit static_hit;
		bool hit = FirstAcousticStaticHit(
			collider, model, Fvector().set(from.x, from.y, from.z), Fvector().set(dir.x, dir.y, dir.z), range, static_hit);
		distance = hit ? static_hit.distance : range;
		if (hit)
			material = static_hit.material;
		for (const DynamicInstance& d : *boxes)
		{
			float t0, t1;
			if (d.body || !CrossBox(d, from, dir, distance, t0, t1))
				continue;
			const float t = t0 > 1e-4f ? t0 : t1; // from inside a box, its far side
			if (t < distance)
				distance = t, material = d.material, hit = true;
		}
		return hit;
	}

	int All(const Physics::Vec3& a, const Physics::Vec3& b, float* distances, int* materials, int max) const override
	{
		const Physics::Vec3 d = b - a;
		const float length = d.Length();
		if (length < 1e-4f || max <= 0)
			return 0;
		const Physics::Vec3 dir = d * (1.f / length);
		std::pair<float, int> hits[64];
		int n = 0;
		collider.ray_options(0);
		collider.ray_query(model, Fvector().set(a.x, a.y, a.z), Fvector().set(dir.x, dir.y, dir.z), length);
		const CDB::TRI* tris = model->get_tris();
		for (const CDB::RESULT* r = collider.r_begin(); r != collider.r_end() && n < 64; ++r)
		{
			const int m = MaterialIndex(u16(tris[r->id].material));
			if (m >= 0)
				hits[n++] = { r->range, m };
		}
		for (const DynamicInstance& box : *boxes)
		{
			float t0, t1;
			if (box.body || n > 62 || !CrossBox(box, a, dir, length, t0, t1))
				continue;
			if (t0 > 1e-4f)
				hits[n++] = { t0, box.material };
			if (t1 < length)
				hits[n++] = { t1, box.material };
		}
		std::sort(hits, hits + n, [](const auto& x, const auto& y) { return x.first < y.first; });
		n = std::min(n, max);
		for (int i = 0; i < n; ++i)
			distances[i] = hits[i].first, materials[i] = hits[i].second;
		return n;
	}
};
} // namespace

// Wall thickness for every blocked source, ground and wind for every far one, echoes for loud ones.
constexpr float kEchoMove = 2.f;

void UpdateLocal(const IPLVector3& listener_steam)
{
	const bool outdoor = Cfg().outdoor != 0;
	std::shared_lock<std::shared_mutex> geometry(g_geometry_mutex);
	if (!g_model || g_model_generation != g_scene.generation)
		return;
	static EngineRays rays;
	rays.model = g_model;
	Fvector wind;
	{
		std::lock_guard<std::mutex> guard(g_wind_mutex);
		wind = g_wind;
	}
	const Fvector lf = FromSteam(listener_steam);
	const Physics::Vec3 listener{ lf.x, lf.y, lf.z };
	struct Candidate
	{
		float distance;
		SimShared* sim;
		Physics::Vec3 at;
		bool blocked;
		u32 restarts;
		float direct_trans[IPL_NUM_BANDS];
	};
	xr_vector<Candidate> candidates;
	for (auto& sim : g_scene.sources)
	{
		if (sim->listener_reverb || sim->wants_reflections || !sim->source)
			continue;
		Candidate c{};
		{
			std::lock_guard<std::mutex> guard(sim->lock);
			if (!sim->direct_valid)
				continue;
			const Fvector p = FromSteam(sim->position);
			c.at = Physics::Vec3{ p.x, p.y, p.z };
			c.blocked = sim->direct.occlusion < 0.99f;
			c.restarts = sim->restarts;
			for (int b = 0; b < IPL_NUM_BANDS; ++b)
				c.direct_trans[b] = sim->direct.transmission[b];
		}
		c.distance = (c.at - listener).Length();
		c.sim = sim.get();
		candidates.push_back(c);
	}
	// Distant echoes for loud sounds while the listener is outdoors: found when one starts, found again once it or the
	// listener moved kEchoMove (they come from surfaces tens of metres off: 2 m moves an echo by 6 ms).
	const bool echoes = (Cfg().echoes == 2 || (Cfg().echoes == 1 && !Cfg().keep_tails)) && g_listener_indoor.load() < 0.3f;
	{
		const Physics::EchoSettings es;
		for (const Candidate& c : candidates)
		{
			if (!c.sim->loud || c.sim->distant)
				continue;
			bool found_here;
			{
				std::lock_guard<std::mutex> guard(c.sim->lock);
				found_here = c.sim->echoes_found && c.sim->echo_at.distance_to(Fvector().set(c.at.x, c.at.y, c.at.z)) < kEchoMove &&
					c.sim->echo_listener.distance_to(lf) < kEchoMove;
			}
			if (!echoes)
			{
				std::lock_guard<std::mutex> guard(c.sim->lock);
				c.sim->echoes = 0;
				c.sim->echoes_found = false;
				continue;
			}
			if (found_here)
				continue;
			Physics::Echo found[kMaxEchoes];
			const int n =
				Physics::FindEchoes(rays, g_config.physics.data(), int(g_config.physics.size()), listener, c.at, es, found, kMaxEchoes);
			std::lock_guard<std::mutex> guard(c.sim->lock);
			c.sim->echoes = n;
			c.sim->echoes_found = true;
			c.sim->echo_at.set(c.at.x, c.at.y, c.at.z);
			c.sim->echo_listener = lf;
			for (int i = 0; i < n; ++i)
			{
				c.sim->echo_point[i] = ToSteam(Fvector().set(found[i].point.x, found[i].point.y, found[i].point.z));
				c.sim->echo_delay[i] = found[i].delay;
				for (int b = 0; b < Physics::kBands; ++b)
					c.sim->echo_gain[i][b] = found[i].gain[b];
			}
		}
	}
	constexpr float kLocalMove2 = 0.5f * 0.5f;
	for (const Candidate& c : candidates)
	{
		const bool thickness_this = c.blocked;
		const bool outdoor_this = outdoor && !c.sim->distant && c.distance > 10.f;
		const Fvector at_f = Fvector().set(c.at.x, c.at.y, c.at.z);
		const bool trans_same = !thickness_this ||
			(std::abs(c.direct_trans[0] - c.sim->local_direct_trans[0]) <= 0.05f &&
				std::abs(c.direct_trans[1] - c.sim->local_direct_trans[1]) <= 0.05f &&
				std::abs(c.direct_trans[2] - c.sim->local_direct_trans[2]) <= 0.05f);
		const float at_d2 = c.sim->local_at.distance_to_sqr(at_f);
		const float lf_d2 = c.sim->local_listener.distance_to_sqr(lf);
		if (c.sim->local_cached && c.sim->local_blocked == thickness_this && c.sim->local_outdoor == outdoor_this && trans_same &&
			c.sim->local_generation == g_scene.generation && c.sim->local_revision == g_acoustic_revision &&
			c.sim->local_restarts == c.restarts && at_d2 < kLocalMove2 && lf_d2 < kLocalMove2 &&
			(!outdoor_this || c.sim->local_wind.distance_to_sqr(wind) < kLocalMove2))
		{
			const bool moved_small = at_d2 > 1e-4f || lf_d2 > 1e-4f;
			if (!moved_small || ++c.sim->local_stale_ticks < 16)
				continue;
		}
		float thick[Physics::kBands] = { 1.f, 1.f, 1.f };
		if (thickness_this)
		{
			Physics::Transmission(rays, g_config.physics.data(), int(g_config.physics.size()), listener, c.at, thick);
		}
		float eq[Physics::kBands] = { 1.f, 1.f, 1.f };
		if (outdoor_this)
		{
			float ground[Physics::kBands], air[Physics::kBands];
			Physics::GroundEffect(rays, g_config.physics.data(), int(g_config.physics.size()), listener, c.at, ground);
			Physics::WindEffect(listener, c.at, Physics::Vec3{ wind.x, wind.y, wind.z }, air);
			// Only the dip: the ground's reflection itself is already in the traced reflections.
			for (int b = 0; b < Physics::kBands; ++b)
				eq[b] = std::min(ground[b], 1.f) * air[b];
		}
		std::lock_guard<std::mutex> guard(c.sim->lock);
		if (c.sim->restarts != c.restarts)
			continue;
		c.sim->local_cached = true;
		c.sim->local_blocked = thickness_this;
		c.sim->local_outdoor = outdoor_this;
		c.sim->local_generation = g_scene.generation;
		c.sim->local_revision = g_acoustic_revision;
		c.sim->local_restarts = c.restarts;
		c.sim->local_stale_ticks = 0;
		c.sim->local_at = at_f;
		c.sim->local_listener = lf;
		c.sim->local_wind = wind;
		for (int b = 0; b < IPL_NUM_BANDS; ++b)
			c.sim->local_direct_trans[b] = c.direct_trans[b];
		for (int b = 0; b < Physics::kBands; ++b)
			c.sim->outdoor[b] = eq[b];
		c.sim->thick_valid = thickness_this;
		if (thickness_this)
			for (int b = 0; b < Physics::kBands; ++b)
				c.sim->thick[b] = thick[b];
	}
}

// SDK 4.8.1 findPaths returns early without clearing its previous coefficients when
// either blocked endpoint has no visible influencing probe. A non-null SH pointer
// therefore does not establish a current path. Require connected probe coverage
// before enabling this branch; direct transmission/reflections remain independent.
// A source within the listener's region takes its paths from there; any other, or one that region does not cover, from
// the coarse layer.
void ValidatePathCoverage(const Region* region, const Region* coarse, const IPLVector3& listener)
{
	std::shared_lock<std::shared_mutex> geometry(g_geometry_mutex);
	static EngineRays rays;
	rays.model = g_model;
	const bool available = Cfg().pathing && g_model && g_model_generation == g_scene.generation;
	const auto covered = [&](const Region* r, const IPLVector3& p)
	{
		if (!available || !r)
			return false;
		const Physics::Vec3 at{ p.x, p.y, -p.z };
		return r->grid.Any(r->spheres, p,
			[&](const IPLSphere& sphere)
			{
				return Distance(sphere.center, p) < sphere.radius &&
					rays.Clear(at, Physics::Vec3{ sphere.center.x, sphere.center.y, -sphere.center.z });
			});
	};
	const bool listener_fine = covered(region, listener), listener_coarse = covered(coarse, listener);
	for (auto& sim : g_scene.sources)
	{
		if (!sim->source || sim->listener_reverb || sim->wants_reflections)
			continue;
		IPLVector3 position;
		bool had_path = false;
		{
			std::lock_guard<std::mutex> guard(sim->lock);
			position = sim->position;
			had_path = sim->path_valid;
		}
		// Traced outside sim->lock so audio workers are never blocked by coverage raycasts.
		const int listener_layers = int(listener_fine) | int(listener_coarse) << 1;
		const float move_eps = ((sim->coverage_fine || sim->coverage_rough) && had_path) ? 0.25f : 0.02f;
		if (sim->coverage_listener != listener_layers || sim->coverage_region != region || Distance(position, sim->coverage_at) > move_eps ||
			sim->coverage_generation != g_scene.generation || sim->coverage_revision != g_acoustic_revision)
		{
			sim->coverage_fine = listener_fine && InRegion(*region, position, region->overlap) && covered(region, position);
			sim->coverage_rough = !sim->coverage_fine && listener_coarse && covered(coarse, position);
			sim->coverage_listener = listener_layers;
			sim->coverage_region = region;
			sim->coverage_at = position;
			sim->coverage_generation = g_scene.generation;
			sim->coverage_revision = g_acoustic_revision;
		}
		const bool fine = sim->coverage_fine, rough = sim->coverage_rough;
		std::lock_guard<std::mutex> guard(sim->lock);
		sim->path_covered = fine || rough;
		sim->path_batch = fine ? region->batch : rough ? coarse->batch : nullptr;
		const bool path_covered = sim->path_covered;
		if (!path_covered)
			sim->pathing = sim->path_valid = false;
	}
}
} // namespace SteamAudio
