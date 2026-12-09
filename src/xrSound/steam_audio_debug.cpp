#include "stdafx.h"
#pragma hdrstop

#include "steam_audio_internal.h"

// Statistics, the stuck-thread log and the debug overlay's snapshot.
namespace SteamAudio
{
// Statistics, reset once a second by the simulation thread.
Telemetry g_stats;
std::atomic<int> g_regions{ 0 }; // the level's baked pathing regions, once one is in the simulator
// The simulation thread's step and since when (stats): a step that takes seconds is logged by the sound thread.
std::atomic<const char*> g_sim_step{ "idle" };
std::atomic<u32> g_sim_step_ms{ 0 };
xr_vector<DebugSegment> g_run_segments; // the pathing run in progress
std::atomic<bool> g_capture_debug_segments{ false };

std::mutex g_debug_mutex;
DebugSnapshot g_debug;

namespace
{
// Path segments Steam Audio tested during pathing runs, for the live test and the debug overlay. Simulation thread.
std::atomic<int> s_path_segments{ 0 };
std::atomic<int> s_path_occluded{ 0 };
std::mutex g_debug_segments_mutex; // SDK callbacks may arrive on SDK worker threads
} // namespace

void NoteStock(std::atomic<int>& why, LPCSTR tag, LPCSTR file)
{
	++why;
	if (!file)
		return;
	const xr_string name = xr_string(tag) + ":" + file;
	std::lock_guard<std::mutex> guard(g_stats.stock_mutex);
	if (g_stats.stock_names.size() < 6 && std::find(g_stats.stock_names.begin(), g_stats.stock_names.end(), name) == g_stats.stock_names.end())
		g_stats.stock_names.push_back(name);
}
void SimStep(const char* step)
{
	g_sim_step.store(step, std::memory_order_relaxed);
	g_sim_step_ms.store(GetTickCount(), std::memory_order_relaxed);
}
void IPLCALL PathSegment(IPLVector3 from, IPLVector3 to, IPLbool occluded, void*)
{
	++s_path_segments;
	if (occluded)
		++s_path_occluded;
	if (g_capture_debug_segments.load(std::memory_order_relaxed))
	{
		std::lock_guard<std::mutex> lock(g_debug_segments_mutex);
		if (g_run_segments.size() < 512)
			g_run_segments.push_back(DebugSegment{ FromSteam(from), FromSteam(to), occluded == IPL_TRUE });
	}
}

void PublishDebug(const IPLCoordinateSpace3& listener, bool new_paths)
{
	DebugSnapshot snapshot;
	snapshot.valid = true;
	snapshot.updated = NowMs();
	snapshot.listener = FromSteam(listener.origin);
	snapshot.listener_dir = FromSteam(listener.ahead);
	for (auto& sim : g_scene.sources)
	{
		if (!sim->source || sim->listener_reverb || sim->wants_reflections || snapshot.voices.size() >= 64)
			continue;
		DebugVoice v{};
		{
			std::lock_guard<std::mutex> guard(sim->lock);
			v.source = FromSteam(sim->position);
			v.emitter = sim->emitter_position;
			xr_sprintf(v.name, "%.*s", int(sizeof(v.name) - 1), sim->name.c_str());
			v.occlusion = sim->direct_valid ? sim->direct.occlusion : 1.f;
			for (int b = 0; b < IPL_NUM_BANDS; ++b)
				v.transmission[b] = sim->direct_valid ? sim->direct.transmission[b] : 1.f;
			v.pathing = sim->pathing;
			if (v.pathing && sim->path_valid)
				for (int b = 0; b < IPL_NUM_BANDS; ++b)
					v.path_eq[b] = sim->path_eq[b];
		}
		{
			// This mutex protects the mixer and reflection-slot assignment. Debug never waits for it.
			std::unique_lock<std::mutex> mixer(g_voices_mutex, std::try_to_lock);
			if (mixer.owns_lock())
				for (const Voice* voice : g_voices)
					if (voice->sim == sim)
					{
						v.reflections_known = true;
						const int slot = voice->reflection_slot;
						v.own_reflections = slot >= 0 && g_reflection_slots[slot].sim && g_reflection_slots[slot].sim->reflections_ready;
						break;
					}
		}
		snapshot.voices.push_back(v);
	}
	{
		std::lock_guard<std::mutex> seg_lock(g_debug_segments_mutex);
		snapshot.segments = g_run_segments;
	}
	std::lock_guard<std::mutex> guard(g_debug_mutex);
	g_debug = std::move(snapshot);
}

// One line per voice source (an object's voices of one class share one): what the simulation decided, for the live test
// (snd_steam_audio_stats).
void LogVoices()
{
	IPLCoordinateSpace3 listener;
	{
		std::lock_guard<std::mutex> guard(g_listener_mutex);
		listener = g_listener;
	}
	// The 12 nearest: the ones a test listens to.
	xr_vector<std::pair<float, SimShared*>> nearest;
	for (auto& sim : g_scene.sources)
		if (!sim->listener_reverb && sim->source)
		{
			std::lock_guard<std::mutex> guard(sim->lock);
			nearest.push_back({ Distance(sim->position, listener.origin), sim.get() });
		}
	std::sort(nearest.begin(), nearest.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
	if (nearest.size() > 12)
		nearest.resize(12);
	for (auto& entry : nearest)
	{
		SimShared* sim = entry.second;
		IPLVector3 position;
		IPLDirectEffectParams direct{};
		bool valid, pathing, path_valid, thick_valid;
		float path_eq[IPL_NUM_BANDS] = {};
		float thick[IPL_NUM_BANDS];
		xr_string name;
		{
			std::lock_guard<std::mutex> guard(sim->lock);
			position = sim->position;
			direct = sim->direct;
			valid = sim->direct_valid;
			pathing = sim->pathing;
			path_valid = sim->path_valid;
			memcpy(path_eq, sim->path_eq, sizeof(path_eq));
			name = sim->name;
			thick_valid = sim->thick_valid;
			memcpy(thick, sim->thick, sizeof(thick));
		}
		const IPLVector3 dir = api.iplCalculateRelativeDirection(g_context, position, listener.origin, listener.ahead, listener.up);
		Msg("[STEAM-AUDIO] voice dist=%.1f rel=%.2f,%.2f,%.2f direct=%d occlusion=%.2f transmission=%.3f,%.3f,%.3f "
			"air=%.2f,%.2f,%.2f pathing=%d path_eq=%.3f,%.3f,%.3f path_sh=%d own_reflections=%d probe=%d "
			"thick=%d,%.3f,%.3f,%.3f name=%s",
			Distance(position, listener.origin), dir.x, dir.y, dir.z, int(valid), direct.occlusion, direct.transmission[0],
			direct.transmission[1], direct.transmission[2], direct.airAbsorption[0], direct.airAbsorption[1], direct.airAbsorption[2],
			int(pathing), path_eq[0], path_eq[1], path_eq[2],
			int(path_valid), int(sim->wants_reflections && sim->reflections_ready),
			int(g_scene.region >= 0 &&
				g_scene.baked.regions[g_scene.region].grid.Any(g_scene.baked.regions[g_scene.region].spheres, position,
					[&position](const IPLSphere& s) { return Distance(s.center, position) <= s.radius; })),
			int(thick_valid), thick[0], thick[1], thick[2], name.c_str());
	}
	// Gunfire and explosions: the level each layer plays at, to judge a shot's layers against each other.
	// Snapshot under try_to_lock so logging never stalls the real-time audio mixer, and compute distance
	// from the already-locked simulation listener instead of racing on SoundRender->render_listener_position().
	{
		struct LoudEntry
		{
			xr_string name;
			int distant;
			float dist;
			float gain;
			int slot;
			int rendering;
		};
		xr_vector<LoudEntry> entries;
		const Fvector listener_pos = FromSteam(listener.origin);
		std::unique_lock<std::mutex> guard(g_voices_mutex, std::try_to_lock);
		if (guard.owns_lock())
		{
			for (Voice* v : g_voices)
			{
				if (!v->loud || !v->target || !v->sim || v->kind != Kind::World || entries.size() >= 12)
					continue;
				Fvector at;
				{
					std::unique_lock<std::mutex> lock(v->sim->lock, std::try_to_lock);
					if (!lock.owns_lock())
						continue;
					at = v->emitter_position;
				}
				entries.push_back({ v->name, int(v->sim->distant), listener_pos.distance_to(at),
					v->gain_direct.load(std::memory_order_relaxed), v->reflection_slot, int(v->rendering) });
			}
		}
		if (guard.owns_lock())
			guard.unlock();
		for (const LoudEntry& e : entries)
			Msg("[STEAM-AUDIO] loud %s distant=%d dist=%.1f gain=%.4f emitter=%d rendering=%d", e.name.c_str(), e.distant, e.dist, e.gain,
				e.slot, e.rendering);
	}
	if (g_scene.region >= 0)
	{
		const Region& r = g_scene.baked.regions[g_scene.region];
		int covering = 0;
		for (const IPLSphere& s : r.spheres)
			covering += Distance(s.center, listener.origin) <= s.radius;
		Msg("[STEAM-AUDIO] probes region=%d total=%d listener_covered=%d reverb_covered=%d segments=%d occluded=%d", g_scene.region,
			int(r.spheres.size()), covering, int(ReverbCovered(listener.origin)), s_path_segments.exchange(0), s_path_occluded.exchange(0));
	}
	if (Cfg().debug)
	{
		std::lock_guard<std::mutex> seg_lock(g_debug_segments_mutex);
		for (size_t i = 0; i < g_run_segments.size() && i < 12; ++i)
		{
			const DebugSegment& s = g_run_segments[i];
			Msg("[STEAM-AUDIO] path hop=%d from=%.1f,%.1f,%.1f to=%.1f,%.1f,%.1f occluded=%d", int(i), s.from.x, s.from.y, s.from.z, s.to.x,
				s.to.y, s.to.z, int(s.occluded));
		}
	}
}
void ClearRunSegments(bool shrink)
{
	std::lock_guard<std::mutex> lock(g_debug_segments_mutex);
	if (shrink)
		xr_vector<DebugSegment>().swap(g_run_segments);
	else
		g_run_segments.clear();
}

bool DebugActive()
{
	return g_debug_active.load(std::memory_order_relaxed);
}

void GetDebugSnapshot(DebugSnapshot& out)
{
	const bool active = g_debug_active.load(std::memory_order_relaxed);
	if (!active || !g_scene_ready.load(std::memory_order_relaxed))
	{
		if (!active)
		{
			std::lock_guard<std::mutex> lock(g_debug_mutex);
			g_debug = DebugSnapshot{};
		}
		out = DebugSnapshot{};
		return;
	}
	std::lock_guard<std::mutex> guard(g_debug_mutex);
	out = g_debug;
}
} // namespace SteamAudio
