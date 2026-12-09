#include "stdafx.h"
#pragma hdrstop

#include "steam_audio_internal.h"

#include <condition_variable>

// The simulation thread: direct sound, reflections and pathing for every source, and the stand-in direct result
// a sound starts with.
namespace SteamAudio
{
namespace
{
void HoldReflectionPoint(IPLVector3& held, bool& valid, const IPLVector3& p)
{
	if (!valid || Distance(held, p) > kReflectionHold)
		held = p, valid = true;
}

// The reflections run on their own thread, handed a batch by the simulation thread: a run (one trace from the listener
// shared by its sources, then each source's response) took up to 30 ms, and inside a 33 ms tick it carried only a few
// sources, so in a firefight responses lagged seconds behind moving emitters. While a run is in flight the simulation
// thread leaves alone what Steam Audio forbids during one (commits, probe batches, the scene) and the reflection inputs
// (phonon.h iplSourceSetInputs), and catches up at the first tick after it.
struct ReflectionRun
{
	std::mutex mutex;
	std::condition_variable done;
	std::condition_variable start;
	bool pending = false; // under mutex: a batch handed over, not yet published
	bool quit = false;
	xr_vector<std::shared_ptr<SimShared>> batch; // the worker's while pending
	std::atomic<float> last_ms{ -1.f }; // the last run's length, for the next batch's size
};
ReflectionRun g_run;
std::atomic<float> s_reflections_ms{ 0.f }; // the longest run this second

void ReflectionThread()
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
	std::unique_lock<std::mutex> lock(g_run.mutex);
	while (true)
	{
		g_run.start.wait(lock, [] { return g_run.pending || g_run.quit; });
		if (!g_run.pending)
			return;
		lock.unlock();
		const Clock::time_point start = Clock::now();
		api.iplSimulatorRunReflections(g_scene.simulator);
		const float run_ms = MsSince(start);
		for (auto& sim : g_run.batch)
		{
			// Its source stays in the SDK while a run is in flight (UpdateSimulationSources).
			IPLSimulationOutputs outputs{};
			api.iplSourceGetOutputs(sim->source, IPL_SIMULATIONFLAGS_REFLECTIONS, &outputs);
			std::lock_guard<std::mutex> guard(sim->lock);
			sim->reflections = outputs.reflections;
			sim->response_published = Clock::now();
			sim->reflections_ready = outputs.reflections.ir != nullptr;
		}
		g_stats.reflections_traced += int(g_run.batch.size());
		AtomicMax(s_reflections_ms, MsSince(start));
		g_run.batch.clear();
		g_run.last_ms.store(run_ms, std::memory_order_relaxed);
		lock.lock();
		g_run.pending = false;
		g_run.done.notify_all();
	}
}

bool ReflectionsInFlight()
{
	std::lock_guard<std::mutex> lock(g_run.mutex);
	return g_run.pending;
}

void WaitReflections()
{
	std::unique_lock<std::mutex> lock(g_run.mutex);
	g_run.done.wait(lock, [] { return !g_run.pending; });
}

// Retirement must continue while simulation is disabled: stopped voices and
// emitters otherwise keep their SDK responses until the next enable.
// remove: no reflection run is in flight (its sources stay until it is published).
bool UpdateSimulationSources(bool create, bool remove)
{
	bool commit = false;
	{
		std::lock_guard<std::mutex> guard(g_pending_mutex);
		for (auto& sim : g_pending)
			g_scene.sources.push_back(sim);
		g_pending.clear();
	}
	g_sources.Expire(NowMs(), kSourceIdleMs, [](SimShared& sim) { sim.released = true; });
	for (auto it = g_scene.sources.begin(); it != g_scene.sources.end();)
	{
		auto& sim = *it;
		// A voice's source with no voice is not simulated: it leaves the SDK and keeps its results for its next voice.
		const bool live = !sim->voiced || sim->use.voices.load() > 0;
		if ((sim->released || !live) && !remove)
		{
			++it;
			continue;
		}
		if (sim->released || !live)
		{
			IPLSource source = nullptr;
			{
				std::lock_guard<std::mutex> guard(sim->lock);
				source = sim->source;
				sim->source = nullptr;
			}
			if (source)
			{
				api.iplSourceRemove(source, g_scene.simulator);
				api.iplSourceRelease(&source);
				commit = true;
			}
			if (sim->released)
				it = g_scene.sources.erase(it);
			else
				++it;
			continue;
		}
		if (create && !sim->source)
		{
			// Only the emitters and the room reverb trace reflections. A source made for them holds a whole response
			// (megabytes), and voices come and go many times a second: made and freed for each, that memory cost every
			// game thread about 6% of the frame rate (fresh pages, and Wine unmapping it on each free).
			IPLSourceSettings settings{};
			settings.flags = IPLSimulationFlags(IPL_SIMULATIONFLAGS_DIRECT | IPL_SIMULATIONFLAGS_PATHING |
				(sim->wants_reflections || sim->listener_reverb ? IPL_SIMULATIONFLAGS_REFLECTIONS : 0));
			IPLSource source = nullptr;
			if (IPL_STATUS_SUCCESS == api.iplSourceCreate(g_scene.simulator, &settings, &source))
			{
				api.iplSourceAdd(source, g_scene.simulator);
				std::lock_guard<std::mutex> guard(sim->lock);
				sim->source = source;
				commit = true;
			}
		}
		++it;
	}

	return commit;
}

void SimulationTick(int tick, float& direct_ms, float& pathing_ms)
{
	// Commits, probe batches, the scene and reflection inputs wait for a tick with no run in flight; only such a tick
	// hands over the next run, so they are never put off for more than one run.
	const bool idle = !ReflectionsInFlight();
	static bool commit_waiting = false;
	// A source made now is simulated only once committed: until then its outputs are the SDK's defaults (unoccluded, no
	// paths), not its seed, so new sources are made only when they can be committed.
	bool commit = UpdateSimulationSources(idle, idle) || commit_waiting;

	IPLSimulationSharedInputs shared{};
	{
		std::lock_guard<std::mutex> guard(g_listener_mutex);
		if (!g_listener_valid)
			return;
		shared.listener = g_listener;
	}
	SimStep("baked data");
	if (idle)
		UpdateBaked(shared.listener.origin, commit);
	commit_waiting = commit && !idle;
	if (commit && idle)
	{
		const Clock::time_point start = Clock::now();
		api.iplSimulatorCommit(g_scene.simulator);
		AtomicMax(g_stats.sim_commit_ms, MsSince(start));
	}
	if (g_scene.sources.empty())
		return;

	shared.numRays = std::clamp(Cfg().rays, 256, kMaxRays);
	shared.numBounces = std::clamp(Cfg().bounces, 1, 256);
	{
		// Follow the decay heard lately: up at once, down slowly (halving in about 1.5 s).
		static float recent = 0.f;
		recent = std::max(g_rt_peak.exchange(0.f), recent * 0.985f);
		const float longest = std::clamp(Cfg().duration, 0.1f, kMaxDuration);
		static float previous = kMinSimulated;
		// In quarter seconds: a source is re-traced for a longer duration, not for every small change.
		shared.duration = std::clamp(std::ceil(1.5f * recent * 4.f) / 4.f, std::min(kMinSimulated, longest), longest);
		// Responses still in use may come from the last run: never apply more than either run simulated. The duration is
		// the reflection run's, set only between runs.
		if (idle)
		{
			g_sim_duration.store(std::min(previous, shared.duration), std::memory_order_relaxed);
			previous = shared.duration;
		}
	}
	shared.order = g_order;
	shared.irradianceMinDistance = 1.f;
	shared.pathingVisCallback = Cfg().stats || Cfg().debug ? PathSegment : nullptr;
	api.iplSimulatorSetSharedInputs(
		g_scene.simulator, IPLSimulationFlags(IPL_SIMULATIONFLAGS_DIRECT | IPL_SIMULATIONFLAGS_PATHING), &shared);
	HoldReflectionPoint(g_scene.reflection_listener, g_scene.reflection_listener_valid, shared.listener.origin);
	if (idle)
	{
		IPLSimulationSharedInputs reflection_shared = shared;
		reflection_shared.listener.origin = g_scene.reflection_listener;
		api.iplSimulatorSetSharedInputs(g_scene.simulator, IPL_SIMULATIONFLAGS_REFLECTIONS, &reflection_shared);
	}

	// Sources re-traced per run, the rest waiting for the next: as many as fit in kReflectionRunMs. The trace from the
	// listener is shared by a run's sources, so a run carries many rather than runs coming often.
	static int traced_per_run = 4;
	const float last_run_ms = g_run.last_ms.exchange(-1.f, std::memory_order_relaxed);
	if (last_run_ms >= 0.f)
	{
		traced_per_run = last_run_ms > kReflectionRunMs ? std::max(1, traced_per_run - 1)
			: last_run_ms < 0.6f * kReflectionRunMs		? std::min(kTracedPerRunMax, traced_per_run + 1)
														: traced_per_run;
		g_stats.traced_per_run = traced_per_run;
	}
	const Region* region = g_scene.region >= 0 ? &g_scene.baked.regions[g_scene.region] : nullptr;
	const Region* coarse = g_scene.baked.coarse.batch ? &g_scene.baked.coarse : nullptr;
	ValidatePathCoverage(region, coarse, shared.listener.origin);
	const bool paths = Cfg().pathing && (region || coarse);
	// Paths for the voices hidden from the listener (an emitter's source renders reflections only).
	// new_only: one that has had no pathing run since it was hidden.
	const auto wants_path = [](SimShared& sim, bool new_only)
	{
		std::lock_guard<std::mutex> guard(sim.lock);
		return !sim.listener_reverb && !sim.wants_reflections && sim.path_covered && sim.direct_valid && !(new_only && sim.pathing) &&
			sim.direct.occlusion < (sim.pathing ? 0.999f : 0.97f);
	};
	// Pathing runs every kSlowTicks; a voice newly hidden (one that just started behind something) has none yet, and it
	// gets a run within two ticks instead, so its sound round the obstacle comes with it.
	bool path_waiting = false;
	if (paths && tick % 2 == 0)
		for (auto& sim : g_scene.sources)
			if (sim->source && wants_path(*sim, true))
			{
				path_waiting = true;
				break;
			}
	const bool run_pathing = paths && (tick % kSlowTicks == kSlowTicks / 2 || path_waiting);
	// A run is handed over at each tick that starts with none in flight.
	const bool run_reflections = Cfg().reflections && idle;
	// The room reverb from the baked probes where the listener is within one; traced where not.
	const bool baked_room = Cfg().baked_reverb && ReverbCovered(g_scene.reflection_listener);
	// Simulation thread only: the per-tick lists keep their storage.
	static xr_vector<std::shared_ptr<SimShared>> reflected; // emptied after the reflections run: holds no source past the tick
	static xr_vector<WarmObject> facings; // where nearby objects face (SetWarmObjects): directivity
	{
		std::lock_guard<std::mutex> guard(g_warm_mutex);
		facings = g_warm;
	}
	// Which sources this run re-traces: the stale ones (moved, listener moved, new geometry, a longer duration, or a door
	// or vehicle changed near it or the listener), at most kTracedPerRun besides the room reverb, never-traced and
	// oldest first. Every
	// re-traced response is partitioned for its convolution on this thread, and that is most of a run.
	if (run_reflections)
	{
		static xr_vector<SimShared*> stale;
		stale.clear();
		for (auto& sim : g_scene.sources)
		{
			sim->trace_now = false;
			const bool reflect = Cfg().reflections && sim->source && !sim->distant && (sim->listener_reverb || sim->wants_reflections);
			if (!reflect)
				continue;
			IPLVector3 position;
			{
				std::lock_guard<std::mutex> guard(sim->lock);
				position = sim->listener_reverb ? g_scene.reflection_listener : sim->position;
			}
			if (!sim->listener_reverb)
			{
				std::lock_guard<std::mutex> guard(sim->lock);
				HoldReflectionPoint(sim->reflection_position, sim->reflection_position_valid, position);
			}
			const IPLVector3 at = sim->listener_reverb ? position : sim->reflection_position;
			const bool is_stale = !sim->simulated || !sim->reflections_ready.load() || Distance(at, sim->simulated_at) > 0.01f ||
				Distance(g_scene.reflection_listener, sim->simulated_listener) > 0.01f ||
				sim->simulated_generation != g_model_generation.load() ||
				ChangedNear(sim->simulated_revision, at, g_scene.reflection_listener) || shared.duration > sim->simulated_duration + 0.01f;
			// A baked room is looked up again when the listener moves (is_stale) or it switches between baked and traced.
			if (sim->listener_reverb)
				sim->trace_now = is_stale || sim->simulated_baked != baked_room;
			else if (is_stale)
			{
				if (sim->stale_since == Clock::time_point{})
					sim->stale_since = Clock::now();
				stale.push_back(sim.get());
			}
			else
				sim->stale_since = {};
		}
		std::sort(stale.begin(), stale.end(),
			[](const SimShared* a, const SimShared* b)
			{
				if (a->simulated != b->simulated)
					return !a->simulated;
				if (!a->simulated && a->prewarm != b->prewarm)
					return a->prewarm;
				return a->simulated_time < b->simulated_time;
			});
		// Keep one oldest/never-traced slot for fairness; the rest of the budget goes to the responses that are most wrong:
		// loud, and traced farthest from where the source and the listener are now. In a firefight the budget re-traces a
		// few of some twenty moving emitters per run: an NPC that ran outdoors must not keep its indoor response for
		// seconds while one that shifted a metre is re-traced.
		// The fairness slot: the one that has waited longest, new or re-traced before (new ones also lead the order below).
		SimShared* oldest = stale.empty() ? nullptr
			: *std::min_element(stale.begin(), stale.end(), [](const SimShared* a, const SimShared* b) { return a->stale_since < b->stale_since; });
		// Scored once before the sort: the audio threads change the loudness meanwhile, and a sort whose order changes
		// under it runs past its range.
		static xr_vector<std::pair<float, SimShared*>> scored;
		scored.clear();
		for (SimShared* sim : stale)
		{
			const float moved = Distance(sim->reflection_position, sim->simulated_at) +
				Distance(g_scene.reflection_listener, sim->simulated_listener);
			scored.emplace_back(sim->simulated ? sim->loudness.load(std::memory_order_relaxed) * (1.f + moved) : flt_max, sim);
		}
		std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
		for (size_t i = 0; i < scored.size(); ++i)
			stale[i] = scored[i].second;
		int selected = 0;
		if (oldest)
			oldest->trace_now = true, ++selected;
		for (SimShared* sim : stale)
		{
			if (selected >= traced_per_run)
				break;
			if (sim == oldest)
				continue;
			sim->trace_now = true;
			++selected;
		}
		g_stats.reflections_kept += std::max(int(stale.size()) - traced_per_run, 0); // stale, waiting for a later run
	}
	for (auto& sim : g_scene.sources)
	{
		if (!sim->source)
			continue;
		IPLVector3 position;
		u32 restarts;
		if (sim->listener_reverb)
		{
			position = g_scene.reflection_listener;
			std::lock_guard<std::mutex> guard(sim->lock);
			sim->position = position;
			restarts = sim->restarts;
		}
		else
		{
			std::lock_guard<std::mutex> guard(sim->lock);
			position = sim->position;
			restarts = sim->restarts;
		}
		sim->direct_restarts = restarts;

		IPLSimulationInputs in{};
		int flags = sim->listener_reverb ? 0 : IPL_SIMULATIONFLAGS_DIRECT;
		// Reflections for the sources that use them; RunReflections re-traces only the ones chosen for this tick. A source
		// left out keeps its outputs (simulation_manager.cpp skips it).
		const bool reflect = Cfg().reflections && !sim->distant && (sim->listener_reverb || sim->wants_reflections);
		const IPLVector3 reflect_at = sim->listener_reverb ? position : sim->reflection_position;
		const bool trace = reflect && run_reflections && sim->trace_now;
		if (reflect && (!run_reflections || trace))
			flags |= IPL_SIMULATIONFLAGS_REFLECTIONS;
		if (trace)
		{
			// SDK listener/scene history is global, but we trace only a subset of emitters.
			// A skipped emitter must not average the previous room into this response.
			// Own emitters are omni: rotating their orthonormal frame changes no radiation,
			// but makes SDK hasSourceChanged reset this source's accumulator (4.8.1).
			if (!sim->listener_reverb && sim->simulated &&
				(Distance(g_scene.reflection_listener, sim->simulated_listener) > 0.01f ||
					sim->simulated_generation != g_model_generation.load() ||
					ChangedNear(sim->simulated_revision, reflect_at, g_scene.reflection_listener) ||
					std::abs(shared.duration - sim->simulated_duration) > 0.01f))
			{
				sim->reflection_flip = !sim->reflection_flip;
				++g_stats.history_resets;
			}
			reflected.push_back(sim);
			sim->simulated_generation = g_model_generation.load();
			sim->simulated_revision = g_acoustic_revision;
			sim->simulated_baked = sim->listener_reverb && baked_room;
			sim->simulated_duration = shared.duration;
			std::lock_guard<std::mutex> guard(sim->lock); // the mixer's dump trace reads these
			sim->simulated = true;
			sim->stale_since = {};
			sim->simulated_at = reflect_at;
			sim->simulated_listener = g_scene.reflection_listener;
			sim->simulated_time = Clock::now();
		}

		// Paths only where the direct sound is blocked, from the batch ValidatePathCoverage chose. A margin either way,
		// so a source at the edge of a wall does not switch its path on and off.
		const bool pathing = paths && wants_path(*sim, false);
		in.flags = IPLSimulationFlags(flags);
		in.directFlags = IPLDirectSimulationFlags(
			IPL_DIRECTSIMULATIONFLAGS_OCCLUSION | IPL_DIRECTSIMULATIONFLAGS_TRANSMISSION | IPL_DIRECTSIMULATIONFLAGS_AIRABSORPTION);
		in.source.origin = position;
		in.source.ahead = IPLVector3{ 0.f, 0.f, -1.f };
		in.source.up = IPLVector3{ 0.f, 1.f, 0.f };
		in.source.right = IPLVector3{ 1.f, 0.f, 0.f };
		// A voice that radiates forward, from an object whose facing is known: Steam Audio's directivity on its direct
		// sound (its emitter's reflections stay omni: one emitter serves an object's voice, shots and steps alike).
		bool directional = false;
		if (sim->directivity_weight > 0.f && sim->object)
			for (const WarmObject& o : facings)
			{
				if (o.object != sim->object || o.forward.square_magnitude() < 0.5f)
					continue;
				const IPLVector3 ahead = ToSteam(o.forward);
				IPLVector3 right = Cross(ahead, IPLVector3{ 0.f, 1.f, 0.f });
				const float r = Distance(right, IPLVector3{});
				if (r > 1e-3f)
				{
					right = IPLVector3{ right.x / r, right.y / r, right.z / r };
					in.source.ahead = ahead;
					in.source.right = right;
					in.source.up = Cross(right, ahead);
					in.directivity.dipoleWeight = sim->directivity_weight;
					in.directivity.dipolePower = sim->directivity_power;
					in.directFlags = IPLDirectSimulationFlags(in.directFlags | IPL_DIRECTSIMULATIONFLAGS_DIRECTIVITY);
					directional = true;
				}
				break;
			}
		{
			std::lock_guard<std::mutex> guard(sim->lock);
			sim->directional = directional;
		}
		in.distanceAttenuationModel.type = IPL_DISTANCEATTENUATIONTYPE_DEFAULT;
		in.airAbsorptionModel.type = IPL_AIRABSORPTIONTYPE_DEFAULT;
		in.occlusionType = IPL_OCCLUSIONTYPE_VOLUMETRIC;
		in.occlusionRadius = std::clamp(Cfg().occlusion_radius, 0.1f, 4.f);
		in.numOcclusionSamples = std::clamp(Cfg().occlusion_samples, 1, 32);
		in.numTransmissionRays = 3;
		// Never another reverbScale: it rescales the accumulated energy field in place, so on a real-time source it
		// compounds every run (simulation_manager.cpp estimateReverb).
		in.reverbScale[0] = in.reverbScale[1] = in.reverbScale[2] = 1.f;
		// The hybrid estimator fades and zeroes a response after its transition (hybrid_reverb_estimator.cpp). The room
		// reverb is hybrid; an emitter's is convolved whole, so its transition is the whole response with no overlap:
		// nothing is cut, and its decay is still estimated (it sizes the simulated duration).
		in.hybridReverbTransitionTime = sim->listener_reverb ? std::clamp(Cfg().transition, 0.05f, shared.duration) : shared.duration;
		in.hybridReverbOverlapPercent = sim->listener_reverb ? 0.25f : 0.f;
		in.baked = sim->listener_reverb && baked_room ? IPL_TRUE : IPL_FALSE;
		if (in.baked)
			in.bakedDataIdentifier = ReverbIdentifier();
		// The full mask: a part left out of it keeps its old inputs, still enabled (api_simulator.cpp), and a
		// pathing source would then look up a region that may be gone. Pathing stays off and holds no batch here.
		api.iplSourceSetInputs(sim->source,
			IPLSimulationFlags(IPL_SIMULATIONFLAGS_DIRECT | IPL_SIMULATIONFLAGS_PATHING | (idle ? IPL_SIMULATIONFLAGS_REFLECTIONS : 0)), &in);
		// Its pathing is enabled only for its turn in a run, with these inputs.
		sim->path_ready = pathing && run_pathing;
		if (sim->path_ready)
		{
			IPLSimulationInputs& p = sim->path_inputs;
			p = in;
			p.flags = IPL_SIMULATIONFLAGS_PATHING;
			p.bakedDataIdentifier = PathingIdentifier();
			p.pathingProbes = sim->path_batch;
			p.visRadius = g_config.quality.vis_radius;
			p.visThreshold = g_config.quality.vis_threshold;
			p.visRange = g_config.quality.vis_range;
			p.pathingOrder = g_order;
			p.enableValidation = IPL_TRUE;
			// A route a body, door or vehicle now blocks is dropped; the routes through the other nearby probes still
			// carry the sound. Steam Audio's search for a replacement walks the whole batch per blocked route: up to
			// 400 ms a run in a firefight near the listener, and no more sound reached the listener with it.
			p.findAlternatePaths = IPL_FALSE;
			sim->path_restarts = restarts;
		}
		// The reflections hear a moving source from a held point too.
		if (reflect && !sim->listener_reverb && idle)
		{
			in.source.origin = sim->reflection_position;
			const float sign = sim->reflection_flip ? -1.f : 1.f;
			in.source.ahead = IPLVector3{ 0.f, 0.f, -sign };
			in.source.right = IPLVector3{ sign, 0.f, 0.f };
			in.source.up = IPLVector3{ 0.f, 1.f, 0.f };
			api.iplSourceSetInputs(sim->source, IPL_SIMULATIONFLAGS_REFLECTIONS, &in);
		}
		if (!pathing)
		{
			std::lock_guard<std::mutex> guard(sim->lock);
			sim->pathing = false;
		}
	}

	Clock::time_point start = Clock::now();
	SimStep("direct");
	api.iplSimulatorRunDirect(g_scene.simulator);
	{
		const Fvector heard_at = FromSteam(shared.listener.origin);
		for (auto& sim : g_scene.sources)
		{
			if (!sim->source || sim->listener_reverb)
				continue;
			IPLSimulationOutputs outputs{};
			api.iplSourceGetOutputs(sim->source, IPL_SIMULATIONFLAGS_DIRECT, &outputs);
			std::lock_guard<std::mutex> guard(sim->lock);
			if (sim->restarts != sim->direct_restarts)
				continue; // started over (SeedDirect) since its inputs: its seed stands until the next tick
			const Fvector at = FromSteam(sim->position);
			// The trace's seed check: a seed far from the first result started its sound wrong.
			if (Cfg().dump && !sim->direct_simulated && sim->seed_occlusion >= 0.f &&
				std::fabs(sim->seed_occlusion - outputs.direct.occlusion) > 0.3f)
			{
				Msg("[STEAM-AUDIO] seed %s seed=%.2f sim=%.2f reused=%d at=%.2f,%.2f,%.2f listener=%.2f,%.2f,%.2f", sim->name.c_str(),
					sim->seed_occlusion, outputs.direct.occlusion, int(sim->seed_reused), at.x, at.y, at.z, heard_at.x, heard_at.y,
					heard_at.z);
			}
			sim->direct = outputs.direct;
			sim->direct_valid = true;
			sim->direct_simulated = true;
		}
	}
	direct_ms += MsSince(start);
	// Doors and vehicles after the direct sound, so new voices never wait for them; before the reflections and paths.
	SimStep("doors and vehicles");
	if (idle)
		SyncDynamicGeometry();
	if (tick % kSlowTicks == 1) // wall transmission is independent of the outdoor switch
	{
		SimStep("local propagation");
		UpdateLocal(shared.listener.origin);
	}
	if (run_reflections && !reflected.empty())
	{
		{
			std::lock_guard<std::mutex> lock(g_run.mutex);
			g_run.batch.swap(reflected);
			g_run.pending = true;
		}
		g_run.start.notify_one();
	}
	reflected.clear();
	// A hidden source keeps its paths for up to kPathMaxAge while it, the listener, its batch and the geometry stay as
	// they were. The others are found again a few at a time until the run has taken kPathRunMs (a long run holds back the
	// next tick, and the direct sound of new voices with it), in the order they would be heard without them: a new sound
	// once its wave arrives, distance / 343 m/s after it began; one still on older paths a run after they went stale.
	// After the direct sound and the doors, so both are this tick's.
	static xr_vector<SimShared*> path_order;
	path_order.clear();
	const u32 generation = g_model_generation.load();
	if (run_pathing)
	{
		struct Stale
		{
			SimShared* sim;
			Clock::time_point due;
		};
		static xr_vector<Stale> stale;
		stale.clear();
		int kept = 0;
		const Clock::time_point now = Clock::now();
		const auto seconds = [](float s) { return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(s)); };
		for (auto& sim : g_scene.sources)
		{
			if (!sim->source)
				continue; // between voices: its wait goes on
			if (!sim->path_ready || !wants_path(*sim, false))
			{
				sim->path_pending = {};
				continue;
			}
			bool none;
			Clock::time_point sound_start;
			{
				std::lock_guard<std::mutex> guard(sim->lock);
				none = !sim->pathing;
				sound_start = sim->sound_start;
			}
			const IPLVector3& position = sim->path_inputs.source.origin;
			if (!none && Distance(position, sim->path_found_at) <= 0.01f &&
				Distance(shared.listener.origin, sim->path_found_listener) <= 0.01f && sim->path_found_batch == sim->path_batch &&
				sim->path_generation == generation && sim->path_revision == g_acoustic_revision &&
				now - sim->path_found_time <= seconds(kPathMaxAge))
			{
				++kept;
				continue;
			}
			if (sim->path_pending == Clock::time_point{})
				sim->path_pending = now;
			const float travel = Cfg().propagation ? Distance(position, shared.listener.origin) / kSpeedOfSound : 0.f;
			stale.push_back({ sim.get(), none ? sound_start + seconds(travel) : sim->path_pending + seconds(kSlowTicks * kSimPeriod) });
		}
		std::sort(stale.begin(), stale.end(), [](const Stale& a, const Stale& b) { return a.due < b.due; });
		for (const Stale& c : stale)
			path_order.push_back(c.sim);
		g_stats.paths_kept += kept;
	}
	bool pathed = false;
	if (!path_order.empty())
	{
		start = Clock::now();
		g_capture_debug_segments = Cfg().debug != 0;
		ClearRunSegments(false);
		SimStep("pathing");
		size_t next = 0;
		while (next < path_order.size() && (next == 0 || MsSince(start) < kPathRunMs))
		{
			const size_t end = std::min<size_t>(path_order.size(), next + kPathsPerStep);
			for (size_t i = next; i < end; ++i)
				api.iplSourceSetInputs(path_order[i]->source, IPL_SIMULATIONFLAGS_PATHING, &path_order[i]->path_inputs);
			api.iplSimulatorRunPathing(g_scene.simulator);
			for (size_t i = next; i < end; ++i)
			{
				SimShared* sim = path_order[i];
				IPLSimulationInputs off = sim->path_inputs;
				off.flags = IPLSimulationFlags(0);
				off.pathingProbes = nullptr; // holds no region past its turn
				api.iplSourceSetInputs(sim->source, IPL_SIMULATIONFLAGS_PATHING, &off);
				// The audio thread uses copies: RunPathing rewrites the outputs in place.
				IPLSimulationOutputs outputs{};
				api.iplSourceGetOutputs(sim->source, IPL_SIMULATIONFLAGS_PATHING, &outputs);
				std::lock_guard<std::mutex> guard(sim->lock);
				AtomicMax(g_stats.path_wait_max, MsSince(sim->path_pending));
				if (sim->restarts != sim->path_restarts || g_model_generation.load() != generation)
					continue; // started over (SeedDirect) or a new level since its inputs: not its paths
				float eq_max = 0.f;
				for (int b = 0; b < IPL_NUM_BANDS; ++b)
				{
					sim->path_eq[b] = outputs.pathing.eqCoeffs[b];
					eq_max = std::max(eq_max, sim->path_eq[b]);
				}
				float sh_energy = 0.f;
				if (outputs.pathing.shCoeffs)
					for (int c = 0; c < g_channels; ++c)
						sh_energy += outputs.pathing.shCoeffs[c] * outputs.pathing.shCoeffs[c];
				sim->path_valid = outputs.pathing.shCoeffs != nullptr && eq_max > 1e-6f && sh_energy > 1e-12f;
				if (sim->path_valid)
					memcpy(sim->path_sh, outputs.pathing.shCoeffs, sizeof(float) * g_channels);
				sim->pathing = true;
				sim->path_found_at = sim->path_inputs.source.origin;
				sim->path_found_listener = shared.listener.origin;
				sim->path_found_batch = sim->path_inputs.pathingProbes;
				sim->path_generation = generation;
				sim->path_revision = g_acoustic_revision;
				sim->path_found_time = Clock::now();
				sim->path_pending = {};
				++g_stats.paths_found;
			}
			next = end;
		}
		const float run_ms = MsSince(start);
		if (run_ms > pathing_ms)
			g_stats.path_slowest_sources = int(next);
		pathing_ms = std::max(pathing_ms, run_ms);
		g_stats.paths_waiting += int(path_order.size() - next);
		for (size_t i = next; i < path_order.size(); ++i)
			AtomicMax(g_stats.path_wait_max, MsSince(path_order[i]->path_pending));
		pathed = true;
	}
	static bool debug_was_on = false;
	static u32 debug_published = 0;
	if (Cfg().debug && (!debug_was_on || NowMs() - debug_published >= 200))
	{
		PublishDebug(shared.listener, pathed);
		debug_published = NowMs();
	}
	else if (!Cfg().debug && debug_was_on)
	{
		{
			std::lock_guard<std::mutex> lock(g_debug_mutex);
			g_debug = DebugSnapshot{};
		}
		ClearRunSegments(true);
	}
	debug_was_on = Cfg().debug != 0;
	SimStep("idle");
}

// A sound placed on a wall (a megaphone, a radio on a shelf) sits on or just inside that surface, and Steam Audio
// then hears it from behind the wall. Move it kClearance off the nearest surface, twice for a corner. A sound in front
// of the surface (the side its face looks to, by more than kOnSurface) stays on that side: never pushed through a thin
// wall. One on it or behind it goes to its object's side (a step on the ground goes up to the player who made it), or,
// where what it plays on faces (an anomaly's up: the ground is stored twice, facing up and down), or, with neither known
// or a surface along that up, to the side with more open space (the room or the street, not the inside of the wall).
// Rays against the engine's collision model. Sound thread. The baker ports it for fixed sources (SourceClearance in
// steam_audio_bake.cpp): keep the two alike.
constexpr float kClearance = 0.4f;
constexpr float kOnSurface = 0.02f;
constexpr float kOpenRange = 30.f;
constexpr float kFaces = 0.5f; // an up within 60 degrees of a surface's normal tells its side

// Nearest acoustic (non-passable, non-skipped) triangle along 26 directions within kClearance.
bool NearestSurface(CDB::COLLIDER& collider, const Fvector& p, float& range, int& tri)
{
	range = flt_max;
	tri = -1;
	for (int x = -1; x <= 1; ++x)
		for (int y = -1; y <= 1; ++y)
			for (int z = -1; z <= 1; ++z)
			{
				if (!x && !y && !z)
					continue;
				Fvector dir{ float(x), float(y), float(z) };
				dir.normalize();
				AcousticHit hit;
				if (FirstAcousticStaticHit(collider, g_model, p, dir, std::min(kClearance, range), hit, true) && hit.distance < range)
					range = hit.distance, tri = hit.tri;
			}
	return tri >= 0;
}

// Nearest acoustic hit distance along `dir` up to `max_range` (or `max_range` if clear).
float AcousticRayDist(CDB::COLLIDER& collider, const Fvector& origin, const Fvector& dir, float max_range)
{
	AcousticHit hit;
	return FirstAcousticStaticHit(collider, g_model, origin, dir, max_range, hit) ? hit.distance : max_range;
}

// Mean free distance over a hemisphere of rays from just off the plane (acoustic triangles only).
float Openness(CDB::COLLIDER& collider, const Fvector& p, const Fvector& n)
{
	Fvector t1, t2;
	t1.crossproduct(n, _abs(n.y) < 0.9f ? Fvector{ 0.f, 1.f, 0.f } : Fvector{ 1.f, 0.f, 0.f }).normalize();
	t2.crossproduct(n, t1);
	Fvector start;
	start.mad(p, n, 0.05f);
	float sum = 0.f;
	for (int a = -1; a <= 1; ++a)
		for (int b = -1; b <= 1; ++b)
		{
			Fvector dir;
			dir.mul(n, 1.f).mad(t1, 0.8f * a).mad(t2, 0.8f * b).normalize();
			sum += AcousticRayDist(collider, start, dir, kOpenRange);
		}
	return sum / 9.f;
}

// Whether the side along n, `away` past p, has a floor below within kOpenRange. The void under a terrain is as open as
// the sky, so a sound on the ground could be pushed into it; a side with nothing below is outside the level.
bool Grounded(CDB::COLLIDER& collider, const Fvector& p, const Fvector& n, float away)
{
	Fvector start;
	start.mad(p, n, away);
	return AcousticRayDist(collider, start, Fvector{ 0.f, -1.f, 0.f }, kOpenRange) < kOpenRange;
}

// Whether a sound on or behind a surface (side: its distance along the normal n) belongs on the side against n: a
// grounded side beats one with nothing below, else the more open side, both sides seen from the surface (from behind
// it, both cones would start on the same side).
bool OtherSide(CDB::COLLIDER& collider, const Fvector& p, const Fvector& n, float side)
{
	Fvector minus_n, on_surface;
	minus_n.invert(n);
	on_surface.mad(p, n, -side);
	const bool here = Grounded(collider, p, n, std::max(-side, 0.f) + 0.05f), there = Grounded(collider, p, minus_n, std::max(side, 0.f) + 0.05f);
	return here != there ? there : Openness(collider, on_surface, minus_n) > Openness(collider, on_surface, n);
}
} // namespace

void SimulationThread()
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
	int tick = 0;
	float direct_ms = 0.f;
	float pathing_ms = 0.f;
	g_run.quit = false;
	std::thread reflection_thread(ReflectionThread);
	int direct_runs = 0;
	float tick_max = 0.f; // the longest tick: over kSimPeriod delays the direct sound of new voices
	int ticks_over = 0;
	Clock::time_point stats_start = Clock::now();
	while (!g_quit)
	{
		RefreshSettings();
		const Clock::time_point start = Clock::now();
		u32 generation;
		bool have_model;
		{
			std::shared_lock<std::shared_mutex> guard(g_geometry_mutex);
			generation = g_model_generation;
			have_model = g_model != nullptr;
		}
		if (generation != g_scene.generation)
		{
			WaitReflections();
			TeardownScene();
			g_scene.generation = generation;
			g_scene.attempted = false;
		}
		if (!g_scene.attempted && have_model && Cfg().enabled)
		{
			g_scene.attempted = true;
			BuildScene();
		}
		// Switched off, nothing is simulated (the emitters retire and go, AssignReflections).
		if (g_scene_ready && Cfg().enabled)
		{
			SimulationTick(tick++, direct_ms, pathing_ms);
			++direct_runs;
			const float tick_ms = MsSince(start);
			tick_max = std::max(tick_max, tick_ms);
			ticks_over += tick_ms > kSimPeriod * 1000.f;
		}
		else if (g_scene_ready)
		{
			WaitReflections();
			if (UpdateSimulationSources(false, true))
				api.iplSimulatorCommit(g_scene.simulator);
		}
		if (MsSince(stats_start) >= 1000.f)
		{
			const int frames = g_stats.frames.exchange(0);
			const float audio_ms = g_stats.audio_ms.exchange(0.f);
			const float audio_max = g_stats.audio_max_ms.exchange(0.f);
			{
				const float frame_ms = 1000.f * kFrame / kRate;
				const float average = frames ? audio_ms / frames : 0.f;
				int budget = g_own_budget.load();
				if (average > 0.4f * frame_ms || audio_max > 0.8f * frame_ms)
					budget = std::max(8, budget - 4);
				else if (average < 0.25f * frame_ms && audio_max < 0.6f * frame_ms)
					budget = std::min(kReflectionPool, budget + 2);
				g_own_budget = budget;
			}
			if (Cfg().stats && g_scene_ready)
			{
				Msg("[STEAM-AUDIO] reflection_cache idle_prepared=%d history_resets=%d", g_stats.idle_prepared.exchange(0),
					g_stats.history_resets.exchange(0));
				Msg(
					"[STEAM-AUDIO] stats voices=%d world=%d body=%d dry=%d own_reflections=%d "
					"skipped=%d sources=%d regions=%d refused=%d "
					"direct_ms=%.2f reflections_ms=%.1f pathing_ms=%.1f audio_frames=%d audio_ms=%.3f audio_max_ms=%.3f "
					"underruns=%d bus_restarts=%d room_in=%.3f room_out=%.3f room_missing=%d room_rt=%.2f "
					"indoor=%.2f sim_duration=%.2f own_budget=%d stages_max=%.1f,%.1f,%.1f,%.1f,%.1f voice_max=%.2f "
					"emitter_max=%.2f shots_own=%d shots_room=%d traced=%d kept=%d paths=%d paths_kept=%d paths_waiting=%d path_wait_max=%.0f path_slowest_sources=%d lock_wait_max=%.1f dynamic=%d "
					"hook_ms=%.1f,%.1f,%.1f,%.1f commit_ms=%.1f,%.1f per_run=%d start_mix_ms=%.1f,%.1f queue=%d "
					"queue_left_ms=%.1f queue_grown=%d tails_dropped=%d stolen=%d tick_max_ms=%.1f ticks_over=%d",
					g_voice_count.load(), g_stats.world.load(), g_stats.body.load(), g_stats.dry.load(), g_stats.own.load(), g_stats.skipped.exchange(0),
					int(std::count_if(g_scene.sources.begin(), g_scene.sources.end(), [](const auto& sim) { return sim->source != nullptr; })),
					g_regions.load(), g_stats.refused.exchange(0), direct_runs ? direct_ms / direct_runs : 0.f,
					s_reflections_ms.exchange(0.f), pathing_ms, frames, frames ? audio_ms / frames : 0.f, audio_max, g_stats.underruns.exchange(0),
					g_stats.bus_restarts.exchange(0), g_stats.room_in.exchange(0.f), g_stats.room_out.exchange(0.f), g_stats.room_missing.exchange(0),
					g_stats.room_rt.load(), g_listener_indoor.load(), g_sim_duration.load(), g_own_budget.load(), g_stats.stage_max[0].exchange(0.f),
					g_stats.stage_max[1].exchange(0.f), g_stats.stage_max[2].exchange(0.f), g_stats.stage_max[3].exchange(0.f), g_stats.stage_max[4].exchange(0.f),
					g_stats.voice_max.exchange(0.f), g_stats.emitter_max.exchange(0.f), g_stats.shots_own.exchange(0), g_stats.shots_room.exchange(0),
					g_stats.reflections_traced.exchange(0), g_stats.reflections_kept.exchange(0), g_stats.paths_found.exchange(0), g_stats.paths_kept.exchange(0), g_stats.paths_waiting.exchange(0), g_stats.path_wait_max.exchange(0.f), g_stats.path_slowest_sources.exchange(0), g_stats.lock_wait_max.exchange(0.f), g_stats.dynamic.load(),
					g_stats.hook_ms[0].exchange(0.f), g_stats.hook_ms[1].exchange(0.f), g_stats.hook_ms[2].exchange(0.f), g_stats.hook_ms[3].exchange(0.f),
					g_stats.scene_commit_ms.exchange(0.f), g_stats.sim_commit_ms.exchange(0.f), g_stats.traced_per_run.load(),
					[]
					{
						const int n = g_stats.start_mix_count.exchange(0);
						const float sum = g_stats.start_mix_ms.exchange(0.f);
						return n ? sum / n : 0.f;
					}(),
					g_stats.start_mix_max.exchange(0.f), g_bus_count.load(),
					[]
					{
						const float m = g_stats.queue_left_min.exchange(1e9f);
						return m < 1e8f ? m : -1.f;
					}(),
					g_stats.queue_grown.exchange(0), g_stats.tails_dropped.exchange(0), g_stats.stolen.exchange(0), tick_max, ticks_over);
				{
					const int waiting = g_stats.stock_waiting.exchange(0);
					const int format = g_stats.stock_format.exchange(0);
					const int scope = g_stats.stock_scope.exchange(0);
					xr_string names;
					{
						std::lock_guard<std::mutex> guard(g_stats.stock_mutex);
						for (const xr_string& n : g_stats.stock_names)
							names += (names.empty() ? "" : ";") + n;
						g_stats.stock_names.clear();
					}
					if (!names.empty())
						Msg("[STEAM-AUDIO] stock waiting=%d format=%d scope=%d names=%s", waiting, format, scope, names.c_str());
				}
				LogVoices();
			}
			direct_ms = pathing_ms = tick_max = 0.f;
			direct_runs = ticks_over = 0;
			stats_start = Clock::now();
		}
		const float elapsed = MsSince(start) / 1000.f;
		if (elapsed < kSimPeriod)
			std::this_thread::sleep_for(std::chrono::duration<float>(kSimPeriod - elapsed));
	}
	{
		std::lock_guard<std::mutex> lock(g_run.mutex);
		g_run.quit = true;
	}
	g_run.start.notify_one();
	reflection_thread.join(); // publishes a run in flight first
	TeardownScene();
	// A restart (snd_steam_audio_restart, a sound device switch) builds the level's scene again.
	g_scene.attempted = false;
}

Fvector Clearance(const Fvector& position, float& nearest, const Fvector* owner, const Fvector& up)
{
	nearest = flt_max;
	std::shared_lock<std::shared_mutex> guard(g_geometry_mutex);
	if (!g_model)
		return Fvector{ 0.f, 0.f, 0.f };
	thread_local CDB::COLLIDER collider;
	collider.ray_options(0);
	Fvector p = position;
	Fvector pass1_n{ 0.f, 0.f, 0.f };
	bool has_pass1 = false;
	for (int pass = 0; pass < 2; ++pass)
	{
		float range;
		int tri;
		if (!NearestSurface(collider, p, range, tri))
			break;
		if (pass == 0)
			nearest = range;
		const CDB::TRI& t = g_model->get_tris()[tri];
		const Fvector* v = g_model->get_verts();
		Fvector n;
		n.mknormal(v[t.verts[0]], v[t.verts[1]], v[t.verts[2]]);
		Fvector rel;
		rel.sub(p, v[t.verts[0]]);
		const float side = rel.dotproduct(n);
		Fvector minus_n;
		minus_n.invert(n);
		const float faces = up.dotproduct(n);
		if (side <= kOnSurface &&
			(owner ? Fvector().sub(*owner, p).dotproduct(n) < 0.f
				: _abs(faces) > kFaces ? faces < 0.f : OtherSide(collider, p, n, side)))
			n = minus_n;
		Fvector push_dir = n;
		// In pass 2 (acute corner), project push_dir so it never pushes back into wall 1.
		if (has_pass1)
		{
			const float back = push_dir.dotproduct(pass1_n);
			if (back < 0.f)
			{
				push_dir.mad(pass1_n, -back);
				const float len = push_dir.magnitude();
				if (len < 1e-4f)
					break;
				push_dir.div(len);
			}
		}
		const float side_n = rel.dotproduct(n);
		float push = kClearance - side_n;
		if (push > 0.f)
		{
			// Never push through an opposing wall or thin partition along push_dir. A source behind the surface it is
			// pushed off (a step sound under the floor) looks for that wall from just past the surface, which it crosses.
			const float behind = side_n < 0.f ? -side_n / std::max(push_dir.dotproduct(n), 0.1f) + 0.005f : 0.f;
			Fvector from;
			from.mad(p, push_dir, behind);
			const float reach = push + 0.05f;
			const float free_dist = behind + AcousticRayDist(collider, from, push_dir, std::max(reach - behind, 0.f));
			if (free_dist < reach)
				push = std::max(0.f, free_dist * 0.5f);
			if (push > 0.f)
				p.mad(push_dir, push);
		}
		if (pass == 0)
			pass1_n = n, has_pass1 = true;
	}
	Fvector offset;
	offset.sub(p, position);
	return offset;
}

// A world voice's direct sound until the simulation's next result. The direct simulation runs between the game's frames at
// 15-30 Hz, so a voice starting between its ticks would play unoccluded until one comes (a hidden NPC's first words
// clear, then muffled). Rays from the listener as the simulation's volumetric occlusion takes them (the centre and six
// points on its sphere, the share clear), the centre's (or else the first blocked one's) first hit giving the
// transmission. False with no listener or level. Game thread.
bool TraceSeed(const Fvector& at, IPLDirectEffectParams& d)
{
	d = IPLDirectEffectParams{};
	d.occlusion = 1.f, d.directivity = 1.f;
	for (int b = 0; b < IPL_NUM_BANDS; ++b)
		d.transmission[b] = d.airAbsorption[b] = 1.f;
	Fvector listener;
	{
		std::lock_guard<std::mutex> guard(g_listener_mutex);
		if (!g_listener_valid)
			return false;
		listener = FromSteam(g_listener.origin);
	}
	std::shared_lock<std::shared_mutex> geometry(g_geometry_mutex);
	if (!g_model || listener.distance_to(at) < 1e-3f)
		return false;
	thread_local CDB::COLLIDER collider;
	// The acoustic material of the first hit on the way to `to`, -1 if clear.
	const auto blocker = [&](const Fvector& to)
	{
		Fvector dir;
		dir.sub(to, listener);
		const float length = dir.magnitude();
		if (length < 1e-3f)
			return -1;
		dir.div(length);
		AcousticHit hit;
		if (FirstAcousticStaticHit(collider, g_model, listener, dir, length, hit, true) && size_t(hit.material) < g_config.materials.size())
			return hit.material;
		return -1;
	};
	const float radius = std::clamp(Cfg().occlusion_radius, 0.1f, 4.f);
	const Fvector offsets[7] = { { 0.f, 0.f, 0.f }, { radius, 0.f, 0.f }, { -radius, 0.f, 0.f }, { 0.f, radius, 0.f },
		{ 0.f, -radius, 0.f }, { 0.f, 0.f, radius }, { 0.f, 0.f, -radius } };
	int clear = 0;
	int material = -1;
	for (int i = 0; i < 7; ++i)
	{
		const int m = blocker(Fvector().add(at, offsets[i]));
		if (m < 0)
			++clear;
		else if (material < 0)
			material = m;
	}
	d.occlusion = clear / 7.f;
	if (material >= 0)
		for (int b = 0; b < IPL_NUM_BANDS; ++b)
			d.transmission[b] = g_config.materials[size_t(material)].material.transmission[b];
	return true;
}

// The voice's seed against its source's results (TraceSeed at its start). kept: its source's results still hold (same
// acoustic place, SameAcousticPlace); a source woken from silence then takes its next result whole, as a new voice does.
// Otherwise it starts over on the seed, with no path until its first pathing run. Game thread.
void SeedDirect(SimShared& sim, const IPLDirectEffectParams& d, bool traced, bool kept, bool woken)
{
	std::lock_guard<std::mutex> guard(sim.lock);
	if (!sim.source) // no voice of it is simulated: this one begins its sound
		sim.sound_start = Clock::now();
	sim.last_seed = traced ? d.occlusion : -1.f;
	if (kept)
	{
		if (woken)
			sim.direct_simulated = false, sim.seed_occlusion = sim.direct.occlusion, sim.seed_reused = true;
		return;
	}
	// Its earlier results were for another acoustic place.
	++sim.restarts;
	sim.pathing = sim.path_valid = false;
	sim.thick_valid = false;
	for (float& g : sim.outdoor)
		g = 1.f;
	sim.echoes = 0;
	sim.echoes_found = false;
	sim.direct_simulated = false;
	sim.seed_reused = false;
	sim.direct_valid = traced;
	sim.direct = d;
	sim.seed_occlusion = traced ? d.occlusion : -1.f;
}
} // namespace SteamAudio
