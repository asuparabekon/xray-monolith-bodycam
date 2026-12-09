#include "stdafx.h"
#pragma hdrstop

#include "steam_audio_internal.h"

// Reflection emitters: which voices and objects get their own reflections, and the warm ones made before they sound.
namespace SteamAudio
{
// How many emitters may render reflections at once, by the audio load: the simulation thread lowers it while frames
// average over 40% of their time and raises it again under 25%.
std::atomic<int> g_own_budget{ kReflectionPool };

// Objects to keep warm (SetWarmObjects): a few nearest each ranking.
std::mutex g_warm_mutex;
xr_vector<WarmObject> g_warm;
std::atomic<u32> g_warm_updated{ 0 };

namespace
{
// An emitter serves the sounds of one game object within kEmitterRange of where it plays, or of one spot (sounds with
// no object) within kSpotRange. Idle, it is kept kLinger ms for the next sound, its response simulated meanwhile.
constexpr float kEmitterRange = 3.f;
constexpr float kSpotRange = 1.f;
// Area emitters: quiet sounds without an emitter of their own, in another space than the listener (blocked, or more
// than kAreaDistance away), share one per kAreaCell cell and floor, traced from the loudest of them. So a radio in the
// next room gets that room's reflections, not the listener's room reverb. An approximation: a cell can span a wall.
constexpr float kAreaCell = 8.f;
constexpr float kAreaFloor = 3.f;
constexpr float kAreaDistance = 12.f;
bool IsArea(const void* key)
{
	return (reinterpret_cast<uintptr_t>(key) & 1u) != 0;
}
const void* AreaKey(const Fvector& at)
{
	const u32 x = u32(iFloor(at.x / kAreaCell) + 4096) & 0x3FFFu;
	const u32 y = u32(iFloor(at.y / kAreaFloor) + 512) & 0xFFFu;
	const u32 z = u32(iFloor(at.z / kAreaCell) + 4096) & 0x1FFFFFu;
	return reinterpret_cast<const void*>((uintptr_t(x) << 34 | uintptr_t(y) << 22 | uintptr_t(z) << 1) | 1u);
}
constexpr u32 kLinger = 15000;

// The emitter of an object (or spot) at a place: its own if it has one, else a new one if the load allows. prewarm: made
// before the object sounds (WarmEmitters); evict: the longest idle emitter may be taken over when none is free. -1 when
// none. Audio thread, with g_voices_mutex held.
int AcquireEmitter(const void* object, const Fvector& at, const IPLVector3& source_at, const xr_string& name, bool prewarm, bool evict)
{
	const float range = IsArea(object) ? kAreaCell : object ? kEmitterRange : kSpotRange;
	int active = 0;
	int free_slot = -1;
	int idle_slot = -1;
	for (int i = 0; i < kReflectionPool; ++i)
	{
		ReflectionSlot& e = g_reflection_slots[i];
		if (!e.sim)
		{
			if (!e.effect)
				continue; // its effect failed at Start: never usable
			free_slot = free_slot < 0 ? i : free_slot;
			continue;
		}
		if (!e.life.Retired() && e.generation == g_model_generation.load() && e.object == object && at.distance_to(e.position) < range)
			return i;
		active += e.life.Voices() > 0 || e.Active();
		if (!e.life.Voices() && !e.Active() && (idle_slot < 0 || e.life.LastUsed() < g_reflection_slots[idle_slot].life.LastUsed()))
			idle_slot = i;
	}
	if (active >= std::min(Cfg().full_voices, g_own_budget.load(std::memory_order_relaxed)))
		return -1; // the audio load allows no more: the room reverb
	const int i = free_slot >= 0 ? free_slot : evict ? idle_slot : -1;
	if (i < 0)
		return -1;
	ReflectionSlot& e = g_reflection_slots[i];
	// No reset: a free or idle emitter's tail has rung out, so its effect holds only silence (and a reset writes
	// some 5 MB).
	FreeEmitter(e);
	e.sim = std::make_shared<SimShared>();
	e.sim->name = "emitter " + name;
	e.sim->prewarm = prewarm;
	e.sim->position = source_at;
	e.sim->emitter_position = at;
	e.sim->wants_reflections = true;
	e.object = object;
	e.position = at;
	e.generation = g_model_generation.load();
	e.life.Reset(NowMs());
	e.level = 0.f;
	{
		std::lock_guard<std::mutex> pending(g_pending_mutex);
		g_pending.push_back(e.sim);
	}
	return i;
}
constexpr int kMaxWarm = 12;
} // namespace

void FreeEmitter(ReflectionSlot& e)
{
	if (e.sim)
		e.sim->released = true;
	e.sim.reset();
	e.response_consumed = {};
	e.object = nullptr;
	e.life.Reset();
}

// Puts the voice on its object's emitter, or a new one if the load allows.
void AttachEmitter(Voice& v, bool evict)
{
	if (v.reflection_slot >= 0 || !Cfg().reflections || Cfg().full_voices <= 0)
		return;
	Fvector at;
	IPLVector3 source_at;
	{
		std::lock_guard<std::mutex> guard(v.sim->lock);
		at = v.emitter_position;
		source_at = v.position;
	}
	const int i = AcquireEmitter(v.object, at, source_at, v.name, false, evict);
	if (i < 0)
		return;
	g_reflection_slots[i].life.Attach(NowMs());
	v.reflection_slot = i;
}

void WarmEmitters()
{
	static xr_vector<WarmObject> warm; // audio thread only; kept to reuse its storage
	{
		std::lock_guard<std::mutex> guard(g_warm_mutex);
		warm.assign(g_warm.begin(), g_warm.end());
	}
	int made = 0;
	for (const WarmObject& o : warm)
	{
		if (made >= kMaxWarm)
			break;
		const int i = AcquireEmitter(o.object, o.position, ToSteam(o.position), "warm", true, true);
		if (i < 0)
			continue;
		++made;
		ReflectionSlot& e = g_reflection_slots[i];
		e.life.Touch(NowMs());
		if (!e.life.Voices()) // follows the object while silent; its sounds move it once they play
		{
			std::lock_guard<std::mutex> guard(e.sim->lock);
			e.sim->position = ToSteam(o.position);
			e.sim->emitter_position = e.position = o.position;
		}
	}
}

// Any other new sound of an object whose emitter has a response joins it at once too (never making one): an NPC's next
// footstep otherwise starts in the listener's room reverb and fades over to its own, its reverb changing every step.
void JoinReadyEmitter(Voice& v)
{
	const void* object = v.object;
	if (v.reflection_slot >= 0 || !object || !Cfg().reflections || Cfg().full_voices <= 0)
		return;
	Fvector at;
	{
		std::lock_guard<std::mutex> guard(v.sim->lock);
		at = v.emitter_position;
	}
	for (int i = 0; i < kReflectionPool; ++i)
	{
		ReflectionSlot& e = g_reflection_slots[i];
		if (e.sim && !e.life.Retired() && e.generation == g_model_generation.load() && e.object == object &&
			e.sim->reflections_ready.load() && at.distance_to(e.position) < kEmitterRange)
		{
			e.life.Attach(NowMs());
			v.reflection_slot = i;
			return;
		}
	}
}

// The loudest world voices join emitters; each emitter follows its loudest voice; idle ones go after kLinger. Audio
// thread, a few times a second.
void AssignReflections()
{
	// Gains are snapshot first: the sound thread changes them while we sort. The lists are kept to reuse their storage
	// (audio thread only).
	static xr_vector<std::pair<float, Voice*>> world;
	world.clear();
	for (Voice* v : g_voices)
		if (v->kind == Kind::World && v->target && v->sim && !v->sim->distant)
			world.emplace_back(v->gain_priority.load(std::memory_order_relaxed), v);
	std::sort(world.begin(), world.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
	const int wanted = Cfg().enabled ? std::clamp(Cfg().full_voices, 0, kReflectionPool) : 0;
	if (Cfg().reflections && wanted > 0)
		WarmEmitters();
	float loudest[kReflectionPool] = {};
	for (size_t i = 0; i < world.size(); ++i)
	{
		Voice& v = *world[i].second;
		if (int(i) < wanted && world[i].first > 0.01f)
			AttachEmitter(v, true);
		if (v.reflection_slot < 0 || world[i].first <= loudest[v.reflection_slot])
			continue;
		loudest[v.reflection_slot] = world[i].first;
		ReflectionSlot& e = g_reflection_slots[v.reflection_slot];
		if (IsArea(e.object) && e.life.Voices() > 1)
			continue; // an area emitter stays where it was made, for every sound in it
		std::lock_guard<std::mutex> from(v.sim->lock);
		std::lock_guard<std::mutex> to(e.sim->lock);
		e.sim->position = v.position;
		e.sim->emitter_position = e.position = v.emitter_position;
	}
	// The rest that sound from another space join their area's emitter (never evicting).
	for (const auto& entry : world)
	{
		Voice& v = *entry.second;
		const bool elsewhere = v.smooth_valid && (v.smooth.occlusion < 0.5f || v.delay > kAreaDistance / kSpeedOfSound * kRate);
		if (v.reflection_slot >= 0 || !elsewhere || entry.first < 1e-3f || !Cfg().reflections || wanted <= 0)
			continue;
		Fvector at;
		IPLVector3 source_at;
		{
			std::lock_guard<std::mutex> guard(v.sim->lock);
			at = v.emitter_position;
			source_at = v.position;
		}
		const int i = AcquireEmitter(AreaKey(at), at, source_at, "area", false, false);
		if (i < 0)
			continue;
		g_reflection_slots[i].life.Attach(NowMs());
		v.reflection_slot = i;
	}
	// Over the limit (snd_steam_audio_full_voices, or the load budget): the quietest emitters retire. From an older
	// level: all of them. A retired emitter's voices fade to the room reverb and leave it; it is freed once silent.
	const int limit = std::min(wanted, g_own_budget.load(std::memory_order_relaxed));
	static xr_vector<std::pair<float, ReflectionSlot*>> live;
	live.clear();
	for (ReflectionSlot& e : g_reflection_slots)
	{
		if (!e.sim || e.life.Retired())
			continue;
		if (e.generation != g_model_generation.load() || !Cfg().enabled)
			e.life.Retire();
		else if (e.life.Voices() > 0 || e.Active())
			live.emplace_back(e.level, &e);
	}
	if (int(live.size()) > limit)
	{
		std::sort(live.begin(), live.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
		for (size_t i = size_t(std::max(limit, 0)); i < live.size(); ++i)
			live[i].second->life.Retire();
	}
	for (Voice* v : g_voices)
		if (v->reflection_slot >= 0 && g_reflection_slots[v->reflection_slot].life.Retired() && v->own_mix <= 0.f)
			DetachEmitter(*v);
	for (ReflectionSlot& e : g_reflection_slots)
		if (e.sim && e.life.Releasable(e.Active(), NowMs(), kLinger))
			FreeEmitter(e);
}
} // namespace SteamAudio
