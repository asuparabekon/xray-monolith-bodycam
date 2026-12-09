#include "stdafx.h"
#pragma hdrstop

#include "steam_audio_internal.h"

#include <psapi.h>

// Layout of the module:
// - Sound thread (the engine's sound update): claims the targets of every sound it renders (snd_steam_audio_scope),
//   streams their decoded PCM into a ring per voice and publishes position, gains and pitch.
// - Simulation thread: builds the Steam Audio scene from the level collision model and runs the direct simulation
//   (occlusion, transmission, air absorption) for every world sound, real-time reflections for the loudest few and
//   for a source at the listener (the shared room reverb), and pathing through the level's baked probes
//   (-steam_audio_bake). A load thread reads the level's baked files when its scene is built.
// - Audio thread and its helpers: render every voice in 1024-sample frames into one stereo mix and stream it to one
//   OpenAL source, borrowed from an idle engine target. World sounds: direct effect + HRTF, path
//   effect for the part the direct path loses, reflections (their own response for the loudest, the shared room
//   reverb for the rest). 2D sounds: played as authored; the player's own sounds (2D effects) also feed the room
//   reverb. A voice keeps rendering its reverb tail after the engine stops the sound.
// Files, one owner each, sharing steam_audio_internal.h: steam_audio.cpp (settings, configuration, start and shutdown,
// the engine hooks), _mixer and _emitters (audio thread), _simulation (simulation thread), _scene (acoustic scene),
// _baked (baked level data), _local (engine-traced propagation extras), _debug (statistics and the overlay).
namespace SteamAudio
{
Settings g_settings;

// the order in use and its channels, taken at Start
int g_order = 1;
int g_channels = 4;
Api api;

// ---------------------------------------------------------------------------------------------------------------
// Shared state.
MaterialResolver g_resolver = nullptr;

// Guards g_model and its generation: readers share it (the simulation thread, the sound
// thread's Clearance); a level change (OnGeometry) takes it alone.
std::shared_mutex g_geometry_mutex;
CDB::MODEL* g_model = nullptr;
std::atomic<u32> g_model_generation{ 0 };

std::mutex g_listener_mutex;
IPLCoordinateSpace3 g_listener{};
bool g_listener_valid = false;

IPLContext g_context = nullptr;
std::atomic<bool> g_quit{ false };
std::atomic<bool> g_scene_ready{ false };
std::atomic<bool> g_debug_active{ false };
std::vector<std::unique_ptr<float[]>> g_long_blocks;
xr_vector<int> g_long_free;
std::mutex g_long_mutex;
EchoSlot g_echo_slots[kEchoVoices];
xr_vector<int> g_echo_free;
std::mutex g_echo_mutex;

std::mutex g_voices_mutex; // the active voice list, the bus and everything the audio thread renders
std::mutex g_incoming_mutex; // voices started by the sound thread, not yet in the list (TakeIncoming)
xr_vector<Voice*> g_incoming;
xr_vector<Voice*> g_voices;
std::atomic<int> g_voice_count{ 0 };
std::atomic<float> g_listener_indoor{ 0.f }; // SetListenerIndoor

std::mutex g_pool_mutex;
xr_vector<Voice*> g_pool_free;
xr_vector<Voice*> g_pool_all;

// Reflection effects for the loudest world voices, and the room reverb's own. Audio thread.
ReflectionSlot g_reflection_slots[kReflectionPool];
IPLReflectionEffect g_room_reflection = nullptr;
IPLAmbisonicsDecodeEffect g_decode = nullptr;
SteamAudioPathDecode::Stream g_path_decoder;
bool g_path_decode_ready = false;
std::shared_ptr<SimShared> g_room_sim; // the source at the listener

// The mix bus: one OpenAL source of a target the engine lent us.
CSoundRender_TargetA* g_bus_target = nullptr;
ALuint g_bus_source = 0;
ALuint g_bus_buffers[kBusBuffers] = {};
int g_bus_unqueued = 0;
std::atomic<int> g_bus_count{ 2 }; // the buffers in use: snd_steam_audio_queue while the bus is idle, more after a near-underrun
bool g_bus_idle = true;

std::mutex g_pending_mutex;
xr_vector<std::shared_ptr<SimShared>> g_pending; // new sources for the simulation thread
SteamAudioSources::Registry<SimShared> g_sources(kOwnedSources);

namespace
{
// The console writes g_settings on the sound thread (the game's frame). Every thread reads its own copy (Cfg): the sound
// thread publishes one each frame (OnFrame) and the others take it at the start of their frame or tick.
std::mutex g_settings_mutex;
Settings g_settings_published;
thread_local Settings t_settings;
thread_local bool t_settings_valid = false;

void PublishSettings()
{
	g_debug_active.store(g_settings.enabled != 0 && g_settings.debug != 0, std::memory_order_relaxed);
	{
		std::lock_guard<std::mutex> guard(g_settings_mutex);
		g_settings_published = g_settings;
	}
	RefreshSettings();
}

void IPLCALL SteamLog(IPLLogLevel level, const char* message)
{
	Msg("%s [STEAM-AUDIO] steam audio: %s", level == IPL_LOGLEVEL_ERROR ? "!" : "*", message);
}
} // namespace

namespace
{
Fvector g_listener_velocity{}; // engine coordinates, m/s
std::atomic<bool> g_failed{ false };
std::atomic<bool> g_started{ false };
std::thread g_sim_thread;
std::thread g_audio_thread;
SteamAudioPathDecode::Filters g_path_filters;

// Voices attached to an engine target, looked up by target and by emitter. The sound thread claims, feeds,
// publishes and stops; a voice leaves the maps before the audio thread may recycle it.
// A device switch from the console runs on the main thread, hence the lock.
std::recursive_mutex g_map_mutex;
std::unordered_map<const CSoundRender_TargetA*, Voice*> g_by_target;
std::unordered_map<const CSoundRender_Emitter*, Voice*> g_by_emitter;
// Held for each whole engine sound update (EngineUpdateLock). Lock order: this, g_map_mutex, g_voices_mutex.
std::recursive_mutex g_engine_update_mutex;
} // namespace

HMODULE LoadPhonon()
{
	wchar_t path[MAX_PATH];
	const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
	if (!length || length >= MAX_PATH)
		return nullptr;
	wchar_t* slash = wcsrchr(path, L'\\');
	if (!slash || size_t(slash - path) + 12 >= MAX_PATH)
		return nullptr;
	wcscpy(slash + 1, L"phonon.dll");
	return LoadLibraryW(path);
}

namespace
{
bool LoadApi()
{
	api.module = LoadPhonon();
	if (!api.module)
	{
		Msg("! [STEAM-AUDIO] phonon.dll not found next to the engine: Steam Audio is off");
		return false;
	}
#define STEAM_AUDIO_LOAD(name) \
	api.name = reinterpret_cast<decltype(api.name)>(GetProcAddress(api.module, #name)); \
	if (!api.name) \
	{ \
		Msg("! [STEAM-AUDIO] phonon.dll has no %s: Steam Audio is off", #name); \
		FreeLibrary(api.module); \
		api = Api{}; \
		return false; \
	}
	STEAM_AUDIO_API(STEAM_AUDIO_LOAD)
#undef STEAM_AUDIO_LOAD
	return true;
}

// The first context loads phonon.dll.
IPLContext CreateContext()
{
	IPLContextSettings cs{};
	cs.version = STEAMAUDIO_VERSION;
	cs.logCallback = SteamLog;
	cs.simdLevel = IPL_SIMDLEVEL_AVX2;
	IPLContext context = nullptr;
	if ((!api.module && !LoadApi()) || IPL_STATUS_SUCCESS != api.iplContextCreate(&cs, &context))
		return nullptr;
	return context;
}

// First use: the library, context, HRTFs, the voice and effect pools, and the threads.
bool Start()
{
	std::lock_guard<std::recursive_mutex> maps_held(g_map_mutex); // never while a Shutdown runs
	if (g_started)
		return true;
	if (g_failed)
		return false;
	// The bus plays float buffers (RenderBusBuffer); OpenAL Soft has them, another OpenAL would play silence.
	if (!alIsExtensionPresent("AL_EXT_FLOAT32"))
	{
		Msg("! [STEAM-AUDIO] OpenAL has no float buffers (AL_EXT_FLOAT32): Steam Audio stays off");
		g_failed = true;
		return false;
	}
	LoadConfig();
	g_order = std::clamp(g_settings.order, 1, 2);
	g_channels = (g_order + 1) * (g_order + 1);
	IPLAudioSettings audio{ kRate, kFrame };
	IPLHRTFSettings hs{};
	hs.type = IPL_HRTFTYPE_DEFAULT;
	hs.volume = 1.f;
	// RMS-normalised: a sound plays as loud from any direction, and as loud as the stock pan straight ahead.
	hs.normType = IPL_HRTFNORMTYPE_RMS;
	string_path sofa{};
	if (g_settings.hrtf[0] && xr_strcmp(g_settings.hrtf, "default"))
	{
		if (strchr(g_settings.hrtf, ':'))
			xr_strcpy(sofa, g_settings.hrtf);
		else
			FS.update_path(sofa, "$game_data$", g_settings.hrtf);
		hs.type = IPL_HRTFTYPE_SOFA;
		hs.sofaFileName = sofa;
	}
	g_context = CreateContext();
	if (g_context && hs.type == IPL_HRTFTYPE_SOFA && !CreateWorkerHRTFs(audio, hs))
	{
		Msg("! [STEAM-AUDIO] HRTF %s did not load: the default HRTF", sofa);
		for (Worker& w : g_workers)
			if (w.hrtf)
				api.iplHRTFRelease(&w.hrtf);
		hs.type = IPL_HRTFTYPE_DEFAULT;
		hs.sofaFileName = nullptr;
	}
	if (!g_context || (!g_workers[0].hrtf && !CreateWorkerHRTFs(audio, hs)))
	{
		Msg("! [STEAM-AUDIO] Steam Audio could not start");
		Shutdown();
		g_failed = true; // after Shutdown, which clears it
		return false;
	}
	// The audio thread is worker 0: what it renders besides the voices (the decodes) uses that worker's HRTF.
	const IPLHRTF hrtf = g_workers[0].hrtf;
	const float memory_before = ProcessMemoryMB();
	g_echo_free.clear();
	for (int i = 0; i < kEchoVoices; ++i)
	{
		IPLDirectEffectSettings ds{ 1 };
		IPLBinauralEffectSettings bs{ hrtf };
		bool made = true;
		for (int k = 0; k < kMaxEchoes; ++k)
			made = made && IPL_STATUS_SUCCESS == api.iplDirectEffectCreate(g_context, &audio, &ds, &g_echo_slots[i].direct[k]) &&
				IPL_STATUS_SUCCESS == api.iplBinauralEffectCreate(g_context, &audio, &bs, &g_echo_slots[i].binaural[k]);
		if (made)
			g_echo_free.push_back(i);
	}
	// Touched now, so a far source's first use does not fault it in.
	g_long_blocks.clear();
	g_long_free.clear();
	for (int i = 0; i < kLongHistories; ++i)
	{
		g_long_blocks.emplace_back(new float[kLongHistory]());
		g_long_free.push_back(i);
	}
	// One voice per engine target, and as many again for the sounds still travelling to the listener after their target
	// stopped: no sound the engine plays is left without one.
	const size_t voices = 2 * size_t(SoundRender->steam_audio_target_count());
	for (size_t i = 0; i < voices; ++i)
	{
		Voice* v = xr_new<Voice>();
		if (!v->CreateEffects(hrtf))
		{
			v->ReleaseEffects();
			xr_delete(v);
			break;
		}
		g_pool_all.push_back(v);
		g_pool_free.push_back(v);
	}
	// A voice's own reflections are convolved as traced, into its worker's mixer; the room reverb stays hybrid.
	IPLReflectionEffectSettings own{ IPL_REFLECTIONEFFECTTYPE_CONVOLUTION, int(kMaxDuration * kRate), g_channels };
	// Reset once now: it writes all of their buffers, so the first use in a firefight does not fault them in.
	for (ReflectionSlot& slot : g_reflection_slots)
		if (IPL_STATUS_SUCCESS == api.iplReflectionEffectCreate(g_context, &audio, &own, &slot.effect))
			api.iplReflectionEffectReset(slot.effect);
	for (Worker& w : g_workers)
		if (IPL_STATUS_SUCCESS == api.iplReflectionMixerCreate(g_context, &audio, &own, &w.mixer))
			api.iplReflectionMixerReset(w.mixer);
	IPLReflectionEffectSettings rs{ IPL_REFLECTIONEFFECTTYPE_HYBRID, int(kMaxDuration * kRate), g_channels };
	api.iplReflectionEffectCreate(g_context, &audio, &rs, &g_room_reflection);
	IPLAmbisonicsDecodeEffectSettings ds{};
	ds.speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_STEREO;
	ds.hrtf = hrtf;
	ds.maxOrder = g_order;
	api.iplAmbisonicsDecodeEffectCreate(g_context, &audio, &ds, &g_decode);
	const bool mixers_ready =
		std::all_of(std::begin(g_workers), std::end(g_workers), [](const Worker& worker) { return worker.mixer != nullptr; });
	if (!g_decode || !g_room_reflection || !mixers_ready || g_pool_all.empty())
	{
		Msg("! [STEAM-AUDIO] required rendering effects could not be created");
		Shutdown();
		g_failed = true; // after Shutdown, which clears it
		return false;
	}
	g_path_decode_ready = false;
	try
	{
		if (SteamAudioPathDecode::SampleFilters(api, g_context, hrtf, g_order, g_path_filters))
			g_path_decode_ready = g_path_decoder.Init(api, g_context, g_path_filters);
	}
	catch (const std::exception& error)
	{
		Msg("! [STEAM-AUDIO] path decoder initialization: %s", error.what());
	}
	if (!g_path_decode_ready)
		g_path_decoder.Release(api);
	Msg("[STEAM-AUDIO] path decoder=%s order=%d (reflection decoder unchanged)", g_path_decode_ready ? "magnitude-LS" : "SDK fallback",
		g_order);
	g_quit = false;
	g_work_quit = false;
	for (int i = 0; i < kWorkers - 1; ++i)
		g_helpers[i] = std::thread(HelperThread, i + 1);
	g_sim_thread = std::thread(SimulationThread);
	g_audio_thread = std::thread(AudioThread);
	g_started = true;
	Msg("[STEAM-AUDIO] started: Steam Audio %d.%d.%d, voices=%d reflection_slots=%d pools_mb=%.0f", STEAMAUDIO_VERSION_MAJOR,
		STEAMAUDIO_VERSION_MINOR, STEAMAUDIO_VERSION_PATCH, int(g_pool_all.size()), kReflectionPool, ProcessMemoryMB() - memory_before);
	return true;
}

Voice* FindVoice(const CSoundRender_TargetA* target)
{
	if (g_by_target.empty())
		return nullptr;
	auto it = g_by_target.find(target);
	return it == g_by_target.end() ? nullptr : it->second;
}

// Decodes ahead into the ring. Sound thread.
void Feed(Voice& v, u32 chunks = ~0u)
{
	if (v.kind == Kind::Muted)
		return;
	s16 pcm[kFillChunk * 2];
	const u32 ch = u32(v.channels);
	// After a rewind the input before flush_to is dropped: count the room from there, or the ring looks full of what
	// is being dropped and the restarted sound goes silent until the next update.
	auto start = [&v]
	{
		const u32 read = v.read.load(std::memory_order_acquire);
		const u32 flush = v.flush_to.load(std::memory_order_relaxed);
		return s32(flush - read) > 0 ? flush : read;
	};
	if (v.stock)
	{
		// What the stock path decoded, as the ring has room (the stock path decodes 1.2 s ahead).
		while (chunks-- && v.write.load(std::memory_order_relaxed) - start() + kFillChunk <= kRingAhead &&
			v.stock_pcm.size() - v.stock_read >= kFillChunk * ch)
		{
			const u32 base = v.write.load(std::memory_order_relaxed);
			const s16* from = v.stock_pcm.data() + v.stock_read;
			for (u32 i = 0; i < kFillChunk; ++i)
				for (u32 c = 0; c < ch; ++c)
					v.ring[((base + i) & (kRingFrames - 1)) * ch + c] = from[i * ch + c] * (1.f / 32768.f);
			v.write.store(base + kFillChunk, std::memory_order_release);
			v.stock_read += kFillChunk * ch;
		}
		if (v.stock_read * 2 > v.stock_pcm.size())
		{
			v.stock_pcm.erase(v.stock_pcm.begin(), v.stock_pcm.begin() + v.stock_read);
			v.stock_read = 0;
		}
		v.last_feed = Clock::now();
		return;
	}
	while (chunks-- && v.write.load(std::memory_order_relaxed) - start() + kFillChunk <= kRingAhead)
	{
		v.emitter->fill_block(pcm, kFillChunk * ch * sizeof(s16));
		const u32 base = v.write.load(std::memory_order_relaxed);
		for (u32 i = 0; i < kFillChunk; ++i)
			for (u32 c = 0; c < ch; ++c)
				v.ring[((base + i) & (kRingFrames - 1)) * ch + c] = pcm[i * ch + c] * (1.f / 32768.f);
		v.write.store(base + kFillChunk, std::memory_order_release);
	}
	v.last_feed = Clock::now();
}

// The engine's per-sound gains and pitch (SoundRender_Emitter_FSM.cpp), plus doppler, which OpenAL did for it.
void PublishParameters(Voice& v)
{
	CSoundRender_Emitter& e = *v.emitter;
	const Settings& cfg = Cfg();
	const SteamAudioGains::GainConfig gain_cfg{
		cfg.direct_gain,
		cfg.pathing_gain,
		cfg.reflections_gain,
		cfg.gunfire_gain,
		cfg.body_send,
		cfg.indoor_room,
		cfg.keep_tails != 0,
	};
	const float volume = e.r.s_type == st_Effect ? psSoundVEffects * psSoundVFactor : psSoundVMusic * psSoundVMusicFactor;
	float pitch = std::clamp(e.r.p_source.freq * psSpeedOfSound, EPS_L, 2.f);
	if (v.kind != Kind::World)
	{
		SteamAudioGains::FlatInput in{};
		in.smooth_volume = e.smooth_volume;
		in.listener_indoor = g_listener_indoor.load(std::memory_order_relaxed);
		in.is_body = v.kind == Kind::Body;
		in.loud = v.loud;
		in.tail = v.tail;
		const SteamAudioGains::VoiceGains g = SteamAudioGains::ComputeFlat(in, gain_cfg);
		v.gain_direct.store(g.direct, std::memory_order_relaxed);
		v.gain_own.store(g.own_refl, std::memory_order_relaxed);
		v.gain_path.store(g.path, std::memory_order_relaxed);
		v.gain_path_level.store(g.path_level, std::memory_order_relaxed);
		v.gain_send.store(g.room_send, std::memory_order_relaxed);
		v.gain_path_send.store(g.path_room_send, std::memory_order_relaxed);
		v.gain_path_fallback.store(g.path_room_fallback, std::memory_order_relaxed);
		v.gain_priority.store(g.priority, std::memory_order_relaxed);
		v.pitch.store(pitch, std::memory_order_relaxed);
		return;
	}
	const Fvector& listener = SoundRender->render_listener_position();
	const float dist = listener.distance_to(e.r.p_source.position);
	SteamAudioGains::WorldInput in{};
	in.dist = dist;
	in.min_distance = e.r.p_source.min_distance;
	in.max_distance = e.r.p_source.max_distance;
	in.source_volume = e.r.p_source.volume;
	in.base_volume = e.r.p_source.base_volume;
	in.mixer_volume = volume;
	in.fade_volume = e.r.fade_volume;
	in.rolloff = psSoundRolloff;
	in.loud = v.loud;
	in.distant = v.sim && v.sim->distant;
	const SteamAudioGains::VoiceGains g = SteamAudioGains::ComputeWorld(in, gain_cfg);
	v.gain_direct.store(g.direct, std::memory_order_relaxed);
	v.gain_path.store(g.path, std::memory_order_relaxed);
	v.gain_path_level.store(g.path_level, std::memory_order_relaxed);
	v.gain_own.store(g.own_refl, std::memory_order_relaxed);
	v.gain_send.store(g.room_send, std::memory_order_relaxed);
	v.gain_path_send.store(g.path_room_send, std::memory_order_relaxed);
	v.gain_path_fallback.store(g.path_room_fallback, std::memory_order_relaxed);
	v.gain_priority.store(g.priority, std::memory_order_relaxed);
	// The Doppler shift of world voices comes from their propagation delay gliding (Propagate); this is the stock
	// formula for when that is off.
	if (Cfg().doppler && !Cfg().propagation && dist > 0.5f)
	{
		Fvector velocity;
		{
			std::lock_guard<std::mutex> guard(g_listener_mutex);
			velocity = g_listener_velocity;
		}
		// OpenAL's formula, with the source-to-listener direction.
		Fvector sl;
		sl.sub(listener, e.r.p_source.position).div(dist);
		const float vls = std::min(sl.dotproduct(velocity), kSpeedOfSound * 0.5f);
		const float vss = std::min(sl.dotproduct(e.r.p_source.velocity), kSpeedOfSound * 0.5f);
		pitch *= std::clamp((kSpeedOfSound - vls) / (kSpeedOfSound - vss), 0.5f, 2.f);
	}
	v.pitch = pitch;
	Fvector position;
	position.add(e.r.p_source.position, v.clearance);
	const Fvector simulated = OutsideOwnBody(v.object, position);
	std::lock_guard<std::mutex> guard(v.sim->lock);
	v.position = ToSteam(position);
	v.emitter_position = e.r.p_source.position;
	// The newest voice places the source; when it has ended, one still playing takes over.
	if (!v.sim->placed_by)
		v.sim->placed_by = &v;
	if (v.sim->placed_by == &v)
		v.sim->position = ToSteam(simulated), v.sim->emitter_position = v.emitter_position;
}
} // namespace

std::unique_lock<std::recursive_mutex> EngineUpdateLock()
{
	return std::unique_lock<std::recursive_mutex>(g_engine_update_mutex);
}

// The sound thread feeds once per game frame; a frame longer than kRingAhead would starve every sound still being
// decoded (a long one: music, a guitar) while short ones, already decoded, play on. Audio thread, each frame: tops up
// the voices below half the decode-ahead, only between engine updates, so no emitter is decoded by two threads.
void RefillStarved()
{
	if (!g_voice_count.load(std::memory_order_relaxed))
		return;
	std::unique_lock<std::recursive_mutex> engine(g_engine_update_mutex, std::try_to_lock);
	if (!engine.owns_lock())
		return; // an update is running and feeds them itself
	// Never waits: Shutdown holds the maps while it joins this thread.
	std::unique_lock<std::recursive_mutex> maps(g_map_mutex, std::try_to_lock);
	if (!maps.owns_lock() || !g_started)
		return;
	for (auto& kv : g_by_target)
		if (kv.second->Available() < kRingAhead / 2)
			Feed(*kv.second, 1); // one chunk per voice and pass (more than a frame plays) keeps the update's wait short
}

void RefreshSettings()
{
	std::lock_guard<std::mutex> guard(g_settings_mutex);
	t_settings = g_settings_published;
	t_settings_valid = true;
}

const Settings& Cfg()
{
	if (!t_settings_valid)
		RefreshSettings();
	return t_settings;
}

// Committed memory of the process (Wine fills PagefileUsage; PrivateUsage can read 0).
float ProcessMemoryMB()
{
	PROCESS_MEMORY_COUNTERS counters{};
	counters.cb = sizeof(counters);
	if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
		return 0.f;
	return std::max(counters.PagefileUsage, counters.WorkingSetSize) / 1048576.f;
}

void SetMaterialResolver(MaterialResolver resolver)
{
	g_resolver = resolver;
}

void SetDynamicBoxes(const DynamicBox* boxes, int count)
{
	std::lock_guard<std::mutex> guard(g_boxes_mutex);
	if (boxes && count > 0)
	{
		g_boxes.assign(boxes, boxes + count);
		for (DynamicBox& b : g_boxes)
			b.inv_xform.invert(b.xform);
	}
	else
		g_boxes.clear();
}

// Where a nearby object is (SetWarmObjects): the side of a surface its sounds belong on (Clearance).
static bool WarmPosition(const void* object, Fvector& position)
{
	std::lock_guard<std::mutex> guard(g_warm_mutex);
	for (const WarmObject& w : g_warm)
		if (w.object == object)
		{
			position = w.position;
			return true;
		}
	return false;
}

void SetWarmObjects(const WarmObject* objects, int count)
{
	std::lock_guard<std::mutex> guard(g_warm_mutex);
	if (objects && count > 0)
		g_warm.assign(objects, objects + count);
	else
		g_warm.clear();
	g_warm_updated = NowMs();
	WakeAudio();
}

void SetWind(const Fvector& velocity)
{
	std::lock_guard<std::mutex> guard(g_wind_mutex);
	g_wind = velocity;
}

void SetListenerIndoor(float share)
{
	g_listener_indoor.store(std::clamp(share, 0.f, 1.f), std::memory_order_relaxed);
}

void OnGeometry(CDB::MODEL* model)
{
	if (model)
		model->syncronize();
	std::unique_lock<std::shared_mutex> guard(g_geometry_mutex);
	g_model = model;
	++g_model_generation;
}

void OnFrame(const Fvector& position, const Fvector& direction, const Fvector& up, const Fvector& velocity)
{
	const HookTimer timer(3);
	PublishSettings();
	{
		static u32 reported = 0;
		const u32 since = g_sim_step_ms.load(std::memory_order_relaxed);
		if (Cfg().stats && since && since != reported && GetTickCount() - since > 2000 && strcmp(g_sim_step.load(), "idle"))
		{
			reported = since;
			Msg("! [STEAM-AUDIO] the simulation thread has been in %s for %u ms", g_sim_step.load(), GetTickCount() - since);
		}
	}
	IPLCoordinateSpace3 space;
	space.origin = ToSteam(position);
	space.ahead = ToSteam(direction);
	space.up = ToSteam(up);
	space.right = Cross(space.ahead, space.up);
	{
		std::lock_guard<std::mutex> guard(g_listener_mutex);
		g_listener = space;
		g_listener_valid = true;
		g_listener_velocity = velocity;
	}
	if (Cfg().enabled && !g_started && !g_failed)
		Start();
	// Switched off: the sounds playing here go back to the engine at once, where they are (looped ones would stay).
	if (!Cfg().enabled && g_voice_count.load())
	{
		xr_vector<std::pair<CSoundRender_TargetA*, bool>> attached;
		{
			std::lock_guard<std::recursive_mutex> maps(g_map_mutex);
			for (auto& kv : g_by_target)
				attached.push_back({ const_cast<CSoundRender_TargetA*>(kv.first), kv.second && kv.second->stock });
		}
		for (const auto& entry : attached)
		{
			CSoundRender_TargetA* t = entry.first;
			const bool was_stock = entry.second;
			const bool rendering = t->get_Rendering();
			TargetStop(t);
			// flat_stock voices are already queued and playing natively on t->pSource; re-calling t->render() double-queues buffers.
			if (!was_stock && rendering && t->get_emitter())
				t->render(); // the stock path now: queues and plays the emitter's OpenAL source
		}
	}
	g_settings.status = (g_scene_ready ? 1 : 0) | (g_bus_source ? 2 : 0) | (g_regions.load() << 2);
	// Outside the engine's target loops: borrowing a target changes the target list.
	if (g_started && g_scene_ready && !g_bus_source)
	{
		std::lock_guard<std::mutex> guard(g_voices_mutex);
		static bool waiting = false;
		const bool acquired = AcquireBus();
		if (!acquired && !waiting)
			Msg("! [STEAM-AUDIO] no idle target for the mix bus");
		waiting = !acquired;
	}
}

int AcousticMaterialIndex(u16 game_material)
{
	return g_started ? MaterialIndex(game_material) : -1; // before Start the material table is not loaded
}

bool RendersWorldSounds()
{
	return g_settings.enabled && g_settings.scope >= 1 && (g_settings.status & 3) == 3;
}

bool DelaysWorldSounds()
{
	return Cfg().enabled && Cfg().propagation && Cfg().scope >= 1 && g_started && g_scene_ready && g_bus_source;
}

bool Owns(const CSoundRender_Emitter* emitter)
{
	if (!g_voice_count.load(std::memory_order_relaxed))
		return false;
	std::lock_guard<std::recursive_mutex> maps(g_map_mutex);
	return g_by_emitter.count(emitter) != 0;
}

void TargetStart(CSoundRender_TargetA* target, CSoundRender_Emitter* emitter)
{
	const HookTimer timer(0);
	CSoundRender_Source* source = emitter->source();
	if (!Cfg().enabled || emitter->r.bIntro)
		return;
	if (!g_started || !g_scene_ready || !g_bus_source)
	{
		NoteStock(g_stats.stock_waiting, "waiting", source ? source->file_name() : nullptr);
		return;
	}
	if (!source || source->channels_num() < 1 || source->channels_num() > 2)
	{
		NoteStock(g_stats.stock_format, "format", source ? source->file_name() : nullptr);
		return;
	}
	LPCSTR file = source->file_name();
	// Which sounds, and how.
	Kind kind;
	const bool listed = MatchesPrefix(file, g_config.sources);
	if (Cfg().scope <= 0 && !listed)
	{
		NoteStock(g_stats.stock_scope, "scope", file);
		return;
	}
	const bool tail = MatchesPrefix(file, g_config.tails);
	// A recorded tail in the world (an NPC's shot, gunfire_tails.cpp) is folded to mono and placed at the
	// shooter; a stereo sound in the world otherwise plays as authored.
	const bool folded = tail && !emitter->r.b2D && source->channels_num() == 2;
	if (!Cfg().keep_tails && Cfg().reflections && tail)
		kind = Kind::Muted;
	else if (!emitter->r.b2D && (source->channels_num() == 1 || folded))
		kind = Kind::World;
	else if (Cfg().scope < 2 && !listed)
	{
		NoteStock(g_stats.stock_scope, "scope", file);
		return; // scope 1: world sounds only
	}
	else if (emitter->r.s_type == st_Music || MatchesPrefix(file, g_config.dry))
		kind = Kind::Dry;
	else
		kind = emitter->r.b2D ? Kind::Body : Kind::Dry; // a stereo sound in the world plays as authored
	std::lock_guard<std::recursive_mutex> maps(g_map_mutex);
	Voice* v = nullptr;
	// Every engine target has a voice, and the pool holds as many again for sounds still travelling to the listener after
	// their target stopped; the audio thread keeps voices free by letting go of the quietest of those (StealTravelling).
	const bool speech = MatchesPrefix(file, g_config.voice);
	{
		std::lock_guard<std::mutex> guard(g_pool_mutex);
		if (!g_pool_free.empty())
			v = g_pool_free.back(), g_pool_free.pop_back();
	}
	if (!v)
	{
		NoteStock(g_stats.refused, "refused", file);
		// The stock path would play a stereo tail at the shooter at full level at any distance: silent instead.
		if (folded)
			emitter->r.p_source.volume = 0.f, emitter->r.out_volume_zero = true, ++g_stats.tails_dropped; // the game half too (take_render_results)
		return;
	}
	v->target = target;
	v->emitter = emitter;
	v->stopping = false;
	v->started = Clock::now();
	v->object = emitter->r.g_object;
	v->kind = kind;
	v->loudspeaker = Cfg().loudspeaker && kind == Kind::World && MatchesPrefix(file, g_config.loudspeaker);
	if (v->loudspeaker)
		v->loudspeaker_effect.Reset(float(kRate));
	v->stock = Cfg().flat_stock && (kind == Kind::Body || kind == Kind::Dry);
	v->channels = source->channels_num();
	v->name = file;
	const u32 type = u32(emitter->r.g_type);
	v->loud = (type & kTypeGunfire) == kTypeGunfire || (type & kTypeExploding) == kTypeExploding;
	v->ambient = type == SOUND_TYPE_WORLD_AMBIENT;
	v->tail = tail;
	if (kind == Kind::World)
	{
		// A recorded tail is the room already: no reflections or air absorption on top, like a layer recorded far away.
		const bool distant = folded || MatchesPrefix(file, g_config.distant);
		// How it radiates: 1 gunfire, 2 speech, 0 omni.
		const int radiates = v->loud && (type & kTypeGunfire) == kTypeGunfire ? 1 : speech ? 2 : 0;
		float nearest = flt_max;
		Fvector owner;
		// Push outside own body first, then apply wall Clearance so OutsideOwnBody never pushes a cleared source into a wall.
		const Fvector body_out = OutsideOwnBody(v->object, emitter->r.p_source.position);
		// Sound-thread cache (under g_map_mutex): repeated shots/steps from the same owned object in open space
		// reuse zero clearance instead of firing 52-70 CDB raycasts per sound start.
		// Near-surface hits and ownerless impacts always recompute so thin walls and owner push direction stay exact.
		Fvector body_clearance;
		if (v->object)
		{
			struct ClearanceCacheEntry
			{
				u32 generation = 0;
				const void* object = nullptr;
				Fvector pos{};
				Fvector up{};
				bool valid = false;
			};
			static ClearanceCacheEntry s_clearance_cache[128];
			const u32 cur_gen = g_model_generation.load(std::memory_order_relaxed);
			const size_t obj_hash = reinterpret_cast<uintptr_t>(v->object) >> 4;
			const size_t hx = size_t(u32(iFloor(body_out.x * 4.f))) * 73856093u;
			const size_t hy = size_t(u32(iFloor(body_out.y * 4.f))) * 19349663u;
			const size_t hz = size_t(u32(iFloor(body_out.z * 4.f))) * 83492791u;
			ClearanceCacheEntry& entry = s_clearance_cache[(obj_hash ^ hx ^ hy ^ hz) & 127u];
			if (entry.valid && entry.generation == cur_gen && entry.object == v->object &&
				entry.pos.distance_to_sqr(body_out) < (0.25f * 0.25f) && entry.up.dotproduct(emitter->r.up) > 0.95f)
			{
				body_clearance.set(0.f, 0.f, 0.f);
			}
			else
			{
				body_clearance = Clearance(body_out, nearest, WarmPosition(v->object, owner) ? &owner : nullptr, emitter->r.up);
				if (body_clearance.square_magnitude() <= 1e-6f)
					entry = { cur_gen, v->object, body_out, emitter->r.up, true };
				else if (entry.object == v->object)
					entry.valid = false;
			}
		}
		else
		{
			body_clearance = Clearance(body_out, nearest, nullptr, emitter->r.up);
		}
		Fvector at;
		at.add(body_out, body_clearance);
		v->clearance.sub(at, emitter->r.p_source.position);
		// Its object's source for sounds like it (the simulation treats them alike), or a new one, there.
		const auto place = [&](SimShared& sim)
		{
			sim.position = ToSteam(at);
			sim.emitter_position = emitter->r.p_source.position;
			sim.name = file;
			sim.placed_by = v;
		};
		// A source follows its newest voice (each voice keeps its own position for HRTF and delay); its results go only
		// when the voice is in another acoustic place, and a playing source then leaves that voice a source of its own.
		IPLDirectEffectParams seed;
		const bool traced = TraceSeed(at, seed);
		bool kept = false;
		const auto claim = [&](SimShared& sim, bool live)
		{
			std::lock_guard<std::mutex> guard(sim.lock);
			kept = SameAcousticPlace(sim, traced, seed.occlusion);
			if (live && !kept && sim.direct_valid)
				return false;
			place(sim);
			return true;
		};
		const auto make = [&]
		{
			auto sim = std::make_shared<SimShared>();
			sim->voiced = true;
			sim->distant = distant;
			sim->object = v->object;
			sim->loud = v->loud;
			if (radiates == 1)
				sim->directivity_weight = g_config.gunfire_weight, sim->directivity_power = g_config.gunfire_power;
			else if (radiates == 2)
				sim->directivity_weight = g_config.voice_weight, sim->directivity_power = g_config.voice_power;
			place(*sim);
			return sim;
		};
		SteamAudioSources::Start how;
		v->sim = g_sources.Attach(SteamAudioSources::Key{ v->object, radiates | (v->loud ? 4 : 0) | (distant ? 8 : 0) }, claim, make,
			[](SimShared& sim) { sim.released = true; }, how);
		SeedDirect(*v->sim, seed, traced, kept, how == SteamAudioSources::Start::Woken);
		PublishParameters(*v);
		if (how == SteamAudioSources::Start::Fresh)
		{
			std::lock_guard<std::mutex> pending(g_pending_mutex);
			g_pending.push_back(v->sim);
		}
	}
	else
		PublishParameters(*v);
	g_by_target[target] = v;
	g_by_emitter[emitter] = v;
	{
		// Handed to the audio thread, which takes it into the mix at its next frame: the game never waits for a mix.
		const Clock::time_point wait = Clock::now();
		std::lock_guard<std::mutex> guard(g_incoming_mutex);
		AtomicMax(g_stats.lock_wait_max, MsSince(wait));
		g_incoming.push_back(v);
		++g_voice_count;
	}
	WakeAudio();
	if (Cfg().stats)
		Msg("[STEAM-AUDIO] voice start %s kind=%s loud=%d pos=%.2f,%.2f,%.2f clearance=%.2f,%.2f,%.2f", file,
			kind == Kind::World		  ? (v->sim->distant ? "distant" : "world")
				: kind == Kind::Body  ? "body"
				: kind == Kind::Muted ? "muted"
									  : "dry",
			int(v->loud), emitter->r.p_source.position.x, emitter->r.p_source.position.y, emitter->r.p_source.position.z, v->clearance.x,
			v->clearance.y, v->clearance.z);
}

bool TargetRender(CSoundRender_TargetA* target)
{
	if (!g_voice_count.load(std::memory_order_relaxed))
		return false;
	std::lock_guard<std::recursive_mutex> maps(g_map_mutex);
	Voice* v = FindVoice(target);
	if (!v)
		return false;
	Feed(*v);
	v->rendering = true;
	return !v->stock;
}

bool TargetUpdate(CSoundRender_TargetA* target)
{
	const HookTimer timer(1);
	if (!g_voice_count.load(std::memory_order_relaxed))
		return false;
	std::lock_guard<std::recursive_mutex> maps(g_map_mutex);
	Voice* v = FindVoice(target);
	if (!v)
		return false;
	Feed(*v);
	return !v->stock;
}

bool TargetFillParameters(CSoundRender_TargetA* target)
{
	const HookTimer timer(2);
	if (!g_voice_count.load(std::memory_order_relaxed))
		return false;
	std::lock_guard<std::recursive_mutex> maps(g_map_mutex);
	Voice* v = FindVoice(target);
	if (!v)
		return false;
	PublishParameters(*v);
	// The stock path sets its source as for any sound, but Steam Audio is the reverb: no EFX send on top.
	if (v->stock)
		alSource3i(target->pSource, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, 0, AL_FILTER_NULL);
	return !v->stock;
}

bool TargetRewind(CSoundRender_TargetA* target)
{
	if (!g_voice_count.load(std::memory_order_relaxed))
		return false;
	std::lock_guard<std::recursive_mutex> maps(g_map_mutex);
	Voice* v = FindVoice(target);
	if (!v)
		return false;
	// The emitter's cursor is back at the start: drop what was decoded ahead and decode again.
	v->flush_to = v->write.load();
	++v->flush_seq;
	if (v->stock)
	{
		// The stock path decodes it again next (TargetBlock).
		v->stock_pcm.clear();
		v->stock_read = 0;
		return false;
	}
	Feed(*v);
	return true;
}

// A block the stock path decoded for a sound it plays itself (SoundRender_TargetA::fill_block): kept for the room
// reverb when the sound has one. Sound thread.
void TargetBlock(CSoundRender_TargetA* target, const void* data, u32 bytes)
{
	if (!g_voice_count.load(std::memory_order_relaxed))
		return;
	std::lock_guard<std::recursive_mutex> maps(g_map_mutex);
	Voice* v = FindVoice(target);
	if (!v || !v->stock || v->kind != Kind::Body)
		return;
	const s16* pcm = static_cast<const s16*>(data);
	v->stock_pcm.insert(v->stock_pcm.end(), pcm, pcm + bytes / sizeof(s16));
	Feed(*v);
}

void TargetStop(CSoundRender_TargetA* target)
{
	if (!g_voice_count.load(std::memory_order_relaxed))
		return;
	std::lock_guard<std::recursive_mutex> maps(g_map_mutex);
	Voice* v = FindVoice(target);
	if (!v)
		return;
	g_by_target.erase(target);
	g_by_emitter.erase(v->emitter);
	// Played to its end on the engine's clock: what is decoded ahead is the rest of the sound, which the engine's
	// clock runs ahead of (the decode-ahead and the bus queue), so it plays out. Stopped early (stop(), culling,
	// pause): it is cut at once, as OpenAL does. No voices lock: the audio thread reads these atomics; stopping keeps
	// the input running out from counting as an underrun, and the target goes last (the audio thread recycles a voice
	// only once it is null and its input has run out).
	const bool ended = SoundRender->r_timer_value >= v->emitter->r.fTimeToStop;
	v->stopping = true;
	if (!ended)
	{
		v->flush_to = v->write.load();
		++v->flush_seq;
		v->stock_pcm.clear();
		v->stock_read = 0;
	}
	if (v->sim)
	{
		std::lock_guard<std::mutex> guard(v->sim->lock);
		if (v->sim->placed_by == v)
			v->sim->placed_by = nullptr;
	}
	v->emitter = nullptr;
	v->target.store(nullptr, std::memory_order_release);
}

void TargetDestroy(CSoundRender_TargetA* target)
{
	TargetStop(target);
	if (!g_started)
		return;
	// Only release the mix bus when the bus's own target is destroyed (not when an unrelated voice target restarts).
	std::lock_guard<std::mutex> guard(g_voices_mutex);
	if (target == g_bus_target)
		ReleaseBus();
}

void Shutdown()
{
	// Under the voice maps lock throughout: a start, update or stop the sound thread is in finishes first, and with
	// g_started cleared no new voice is taken while the pool goes (a console restart or a device switch runs this
	// while the sound thread keeps updating).
	// The engine's targets and render state first (a console restart runs this beside the audio thread); lock order
	// render -> maps, as in a render (SoundRender_Core::render_update).
	std::unique_lock<std::recursive_mutex> render;
	if (SoundRender)
		render = std::unique_lock<std::recursive_mutex>(SoundRender->render_mutex);
	std::lock_guard<std::recursive_mutex> maps_held(g_map_mutex);
	g_failed = false;
	// Start can fail after allocating effects but before launching any threads.
	if (!g_started && !g_context)
		return;
	g_started = false;
	g_quit = true;
	if (g_sim_thread.joinable())
		g_sim_thread.join();
	if (g_audio_thread.joinable())
		g_audio_thread.join();
	{
		std::lock_guard<std::mutex> guard(g_work_mutex);
		g_work_quit = true;
	}
	for (std::condition_variable& start : g_work_start)
		start.notify_all();
	for (std::thread& t : g_helpers)
		if (t.joinable())
			t.join();
	xr_vector<const CSoundRender_TargetA*> attached;
	{
		std::lock_guard<std::recursive_mutex> maps(g_map_mutex);
		for (auto& kv : g_by_target)
			attached.push_back(kv.first);
	}
	for (const CSoundRender_TargetA* t : attached)
		TargetStop(const_cast<CSoundRender_TargetA*>(t));
	{
		std::lock_guard<std::mutex> guard(g_voices_mutex);
		TakeIncoming();
		for (Voice* v : g_voices)
			RecycleVoice(v);
		g_voices.clear();
		ReleaseBus();
	}
	// The objects' kept sources go too; the next start makes new ones.
	g_sources.Clear([](SimShared& sim) { sim.released = true; });
	UpdateDump(0); // Audio workers are joined; flush diagnostic files on shutdown.
	for (Voice* v : g_pool_all)
	{
		v->ReleaseEffects();
		xr_delete(v);
	}
	g_pool_all.clear();
	g_pool_free.clear();
	for (ReflectionSlot& slot : g_reflection_slots)
	{
		FreeEmitter(slot);
		if (slot.effect)
			api.iplReflectionEffectRelease(&slot.effect);
	}
	if (g_room_reflection)
		api.iplReflectionEffectRelease(&g_room_reflection);
	for (Worker& w : g_workers)
		if (w.mixer)
			api.iplReflectionMixerRelease(&w.mixer);
	g_path_decoder.Release(api);
	g_path_decode_ready = false;
	if (g_decode)
		api.iplAmbisonicsDecodeEffectRelease(&g_decode);
	for (EchoSlot& e : g_echo_slots)
		for (int k = 0; k < kMaxEchoes; ++k)
		{
			if (e.direct[k])
				api.iplDirectEffectRelease(&e.direct[k]);
			if (e.binaural[k])
				api.iplBinauralEffectRelease(&e.binaural[k]);
		}
	g_echo_free.clear();
	g_long_blocks.clear();
	g_long_free.clear();
	std::atomic_store(&g_room_sim, std::shared_ptr<SimShared>());
	for (Worker& w : g_workers)
		if (w.hrtf)
			api.iplHRTFRelease(&w.hrtf);
	if (g_context)
		api.iplContextRelease(&g_context);
}
} // namespace SteamAudio
