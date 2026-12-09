#pragma once

// Steam Audio's internals shared by its translation units (steam_audio*.cpp), one owner each. Not for the engine:
// the engine reaches the module only through steam_audio.h.
#include "steam_audio.h"
#include <memory>
#include "steam_audio_bake_identity.h"
#include "steam_audio_gains.h"
#include "steam_audio_slots.h"
#include "steam_audio_sources.h"
#include "steam_audio_physics.h"
#include "steam_audio_path_decode_sdk.h"
#include "steam_audio_loudspeaker.h"
#include "steam_audio_probe_grid.h"
#include "SoundRender_Core.h"
#include "SoundRender_CoreA.h"
#include "SoundRender_Emitter.h"
#include "SoundRender_Source.h"
#include "SoundRender_TargetA.h"
#include "../xrServerEntities/ai_sounds.h" // the game's sound type bits (header only)
#include <AL/alext.h>
#include <steamaudio/phonon.h>

#include <xmmintrin.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <condition_variable>
#include <mutex>
#include <shared_mutex>
#include <array>
#include <thread>
#include <unordered_map>

namespace SteamAudio
{

void RefreshSettings();
const Settings& Cfg();
void LoadConfig(); // mod_system_steam_audio.ltx into g_config, once; any thread
u64 ConfigHash(); // the settings a baked file was made with (steam_audio_bake_identity.h)
u64 CoarseConfigHash(); // the same for the coarse path layer's file
void BakedPath(string_path& path, LPCSTR level); // appdata\steam_audio_cache\<level>.bin
HMODULE LoadPhonon(); // phonon.dll next to the engine; null when it is missing

constexpr int kRate = 44100; // every game sound plays at 44.1 kHz, resampled as decoded when not (SoundRender_Source_loader.cpp)
constexpr int kFrame = 1024;
constexpr int kBusBuffers = 4; // at most queued in OpenAL, 23 ms each (snd_steam_audio_queue and its growth)
constexpr u32 kRingFrames = 1u << 15; // per channel, a power of two; room for kRingAhead past a rewind point too
constexpr u32 kRingAhead = 12288; // frames decoded ahead by the sound thread (279 ms: a long game frame in a firefight)
constexpr u32 kFillChunk = 2048;
// Voices kept free for the sounds about to start (StealTravelling): a burst's starts within one audio frame.
constexpr size_t kFreeHeadroom = 16;
constexpr int kReflectionPool = 40; // voices with their own reflections, at most: snd_steam_audio_full_voices and those fading out
constexpr int kMaxAmbisonicChannels = 9; // order 2 at most (snd_steam_audio_order): what arrays hold
extern int g_order, g_channels; // the order in use and its channels, taken at Start
constexpr float kMaxDuration = 1.5f; // the convolution and the IR partitioning cost scale with it: 3 s cost 22% fps in a fight, 1.5 s 6%
constexpr int kMaxRays = 4096;
constexpr float kSimPeriod = 1.f / 30.f; // direct sound each tick; paths every kSlowTicks; reflections on their own thread
constexpr int kSlowTicks = 4;
constexpr float kPathRunMs = 4.f; // a pathing run stops starting sources after this
constexpr float kReflectionRunMs = 50.f; // a reflection run's target length (its own thread)
constexpr int kTracedPerRunMax = 32; // sources one reflection run re-traces at most
// Kept paths are found again after this: a body moving into or out of a route changes no revision (bodies move all the
// time), so this is how soon such a change is heard.
constexpr float kPathMaxAge = 1.f; // s
constexpr size_t kPathsPerStep = 4; // sources a pathing run finds between its time checks
namespace Physics = SteamAudioPhysics;
constexpr float kSpeedOfSound = Physics::kSpeedOfSound;
constexpr float kOcclusionFall = 0.08f; // per frame: smoothing when the direct path becomes occluded
constexpr int kMaxEchoes = 4; // distant echoes rendered per loud sound
constexpr int kEchoVoices = 8; // loud sounds with echoes at once
constexpr int kVisSamples = 4; // visibility samples round a probe: the bake's and the simulator's alike
// The reflections hear from points that move only in steps of this: Steam Audio averages its responses over runs
// only while neither end moves (simulation_manager.cpp), and a single run is noisy.
constexpr float kReflectionHold = 0.5f;
// Game sound types: a shot, and an explosion.
constexpr u32 kTypeGunfire = SOUND_TYPE_WEAPON_SHOOTING;
constexpr u32 kTypeExploding = SOUND_TYPE_WORLD_OBJECT_EXPLODING;

// clang-format off
#define STEAM_AUDIO_API(X) \
	X(iplContextCreate) \
	X(iplContextRelease) \
	X(iplHRTFCreate) \
	X(iplHRTFRelease) \
	X(iplEmbreeDeviceCreate) \
	X(iplEmbreeDeviceRelease) \
	X(iplSceneCreate) \
	X(iplSceneRelease) \
	X(iplSceneCommit) \
	X(iplStaticMeshCreate) \
	X(iplStaticMeshRelease) \
	X(iplStaticMeshRemove) \
	X(iplStaticMeshAdd) \
	X(iplInstancedMeshCreate) \
	X(iplInstancedMeshRelease) \
	X(iplInstancedMeshAdd) \
	X(iplInstancedMeshRemove) \
	X(iplInstancedMeshUpdateTransform) \
	X(iplSimulatorCreate) \
	X(iplSimulatorRelease) \
	X(iplSimulatorSetScene) \
	X(iplSimulatorAddProbeBatch) \
	X(iplSimulatorRemoveProbeBatch) \
	X(iplSimulatorCommit) \
	X(iplSimulatorSetSharedInputs) \
	X(iplSimulatorRunDirect) \
	X(iplSimulatorRunReflections) \
	X(iplSimulatorRunPathing) \
	X(iplSourceCreate) \
	X(iplSourceRelease) \
	X(iplSourceAdd) \
	X(iplSourceRemove) \
	X(iplSourceSetInputs) \
	X(iplSourceGetOutputs) \
	X(iplDirectEffectCreate) \
	X(iplDirectEffectRelease) \
	X(iplDirectEffectApply) \
	X(iplDirectEffectReset) \
	X(iplBinauralEffectCreate) \
	X(iplBinauralEffectRelease) \
	X(iplBinauralEffectApply) \
	X(iplBinauralEffectReset) \
	X(iplReflectionEffectCreate) \
	X(iplReflectionEffectRelease) \
	X(iplReflectionEffectApply) \
	X(iplReflectionEffectReset) \
	X(iplReflectionMixerCreate) \
	X(iplReflectionMixerRelease) \
	X(iplReflectionMixerApply) \
	X(iplReflectionMixerReset) \
	X(iplAmbisonicsDecodeEffectCreate) \
	X(iplAmbisonicsDecodeEffectRelease) \
	X(iplAmbisonicsDecodeEffectApply) \
	X(iplAmbisonicsEncodeEffectCreate) \
	X(iplAmbisonicsEncodeEffectRelease) \
	X(iplAmbisonicsEncodeEffectApply) \
	X(iplAmbisonicsRotationEffectCreate) \
	X(iplAmbisonicsRotationEffectReset) \
	X(iplAmbisonicsRotationEffectRelease) \
	X(iplAmbisonicsRotationEffectApply) \
	X(iplPathEffectCreate) \
	X(iplPathEffectRelease) \
	X(iplPathEffectApply) \
	X(iplPathEffectReset) \
	X(iplProbeBatchRelease) \
	X(iplProbeBatchCommit) \
	X(iplProbeBatchGetNumProbes) \
	X(iplProbeBatchGetDataSize) \
	X(iplProbeBatchLoad) \
	X(iplProbeBatchCopyBakedProbe) \
	X(iplSerializedObjectCreate) \
	X(iplSerializedObjectRelease) \
	X(iplSerializedObjectGetSize) \
	X(iplSerializedObjectGetData) \
	X(iplCalculateRelativeDirection)
// clang-format on

struct Api
{
	HMODULE module = nullptr;
#define STEAM_AUDIO_FIELD(name) decltype(&::name) name = nullptr;
	STEAM_AUDIO_API(STEAM_AUDIO_FIELD)
#undef STEAM_AUDIO_FIELD
};
extern Api api;
float ProcessMemoryMB();

using Clock = std::chrono::steady_clock;
inline float MsSince(Clock::time_point start)
{
	return std::chrono::duration<float, std::milli>(Clock::now() - start).count();
}

// X-Ray is left-handed (z ahead), Steam Audio right-handed (-z ahead), as OpenAL in SoundRender_CoreA.cpp.
inline IPLVector3 ToSteam(const Fvector& v)
{
	return IPLVector3{ v.x, v.y, -v.z };
}

inline Fvector FromSteam(const IPLVector3& v)
{
	return Fvector{ v.x, v.y, -v.z };
}

inline IPLVector3 Cross(const IPLVector3& a, const IPLVector3& b)
{
	return IPLVector3{ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

inline float Distance(const IPLVector3& a, const IPLVector3& b)
{
	const float x = a.x - b.x;
	const float y = a.y - b.y;
	const float z = a.z - b.z;
	return std::sqrt(x * x + y * y + z * z);
}

// ---------------------------------------------------------------------------------------------------------------
// Configuration: [steam_audio] in mod_system_steam_audio.ltx.
struct AcousticMaterial
{
	xr_string key;
	IPLMaterial material;
};

struct Config
{
	xr_vector<xr_string> sources; // snd_steam_audio_scope 0: the only sounds rendered (lower-case path prefixes)
	xr_vector<xr_string> dry; // sounds played as authored with no room: interface, music
	xr_vector<xr_string> tails; // recorded room, echo and tail layers: muted, the reflections make them
	xr_vector<xr_string> distant; // layers recorded far away: no air absorption or reflections on top
	xr_vector<xr_string> loudspeaker; // played through a horn loudspeaker (steam_audio_loudspeaker.h)
	// [steam_audio_directivity]: speech (these prefixes) and gunfire radiate mostly forward; the rest is omni. Steam
	// Audio's weighted dipole, |(1 - weight) + weight cos(angle)| ^ power.
	xr_vector<xr_string> voice;
	float voice_weight = 0.25f;
	float voice_power = 1.f;
	float gunfire_weight = 0.33f;
	float gunfire_power = 2.f;
	xr_vector<xr_string> skip; // material name parts left out of the acoustic mesh
	xr_vector<AcousticMaterial> materials; // "default" first
	xr_vector<Physics::MaterialPhysics> physics; // the same materials for the renderer's own models
	SteamAudioBakeIdentity::Placement bake; // [steam_audio_bake]: where the offline baker put probes
	SteamAudioBakeIdentity::Quality quality;
	SteamAudioBakeIdentity::Coarse coarse; // [steam_audio_bake_coarse]
};
extern Config g_config;
void LoadConfig();
bool MatchesPrefix(LPCSTR file_name, const xr_vector<xr_string>& prefixes);
extern MaterialResolver g_resolver;
extern std::shared_mutex g_geometry_mutex;
extern CDB::MODEL* g_model;
extern std::atomic<u32> g_model_generation;
extern std::mutex g_listener_mutex;
extern IPLCoordinateSpace3 g_listener;
extern bool g_listener_valid;
extern IPLContext g_context;
extern std::atomic<bool> g_quit;
extern std::atomic<bool> g_scene_ready;
extern std::atomic<bool> g_debug_active;

// A voice's first path that comes within this of its start is taken at once, not faded in (RenderWorld):
// a new sound behind something starts as it will sound, not thin and swelling.
constexpr float kStartSnapMs = 300.f;
struct Voice;
// Simulation inputs and outputs of one Steam Audio source; shared between its voices (or a reflection emitter, or the
// room reverb) and the simulation thread, which outlives them by a tick. A voice's source is its object's for that
// class of sound (steam_audio_sources.h), kept between its sounds.
struct SimShared
{
	// --- Immutable after creation ---
	bool voiced = false; // voice-owned source: attached to SDK only while a voice uses it
	bool prewarm = false; // prepare its first response before the object speaks
	bool listener_reverb = false; // listener-anchored room reverb source
	bool distant = false; // pre-recorded distant layer (no own reflections)
	bool loud = false; // gunfire or explosion (eligible for distant echoes)
	const void* object = nullptr; // owning game object, if any
	float directivity_weight = 0.f; // 0 = omni
	float directivity_power = 1.f;

	// --- Cross-thread lock-free atomics ---
	std::atomic<bool> released{ false }; // the voice/emitter is gone
	std::atomic<bool> wants_reflections{ false }; // a reflection emitter's source (AcquireEmitter), not a voice's
	std::atomic<bool> reflections_ready{ false }; // the source's own response has been simulated
	std::atomic<bool> simulated_baked{ false }; // the room reverb was looked up in the baked probes
	std::atomic<float> loudness{ 0.f }; // recent emitter reflection gain (audio thread -> sim thread)

	// --- Registry-guarded / atomic voice membership ---
	SteamAudioSources::Use use; // active voices sharing this source (voiced only; registry mutex + atomic count)

	// --- Cross-thread state guarded by `lock` ---
	std::mutex lock;
	// Created, removed, and released on the simulation thread while holding `lock`; reflection workers read its IR under `lock`.
	IPLSource source = nullptr;
	IPLVector3 position{}; // simulated position (follows newest voice)
	const Voice* placed_by = nullptr;
	Fvector emitter_position{};
	xr_string name; // debug overlay label
	u32 restarts = 0; // bumped when SeedDirect resets state for a new acoustic place
	Clock::time_point sound_start{}; // when voices resumed after silence

	IPLDirectEffectParams direct{};
	bool direct_valid = false;
	bool direct_simulated = false; // true once SDK simulation replaces SeedDirect stand-in
	bool directional = false; // directivity simulated this tick
	float last_seed = -1.f; // latest voice start seed occlusion (-1 = none)
	float seed_occlusion = -1.f;
	bool seed_reused = false;

	bool pathing = false;
	bool path_covered = false; // validated endpoint probe coverage
	IPLProbeBatch path_batch = nullptr;
	float path_eq[IPL_NUM_BANDS] = {};
	float path_sh[kMaxAmbisonicChannels] = {};
	bool path_valid = false;

	// Copied on the simulation thread after each reflection run (scalar outputs are rewritten in place; IR is triple-buffered).
	IPLReflectionEffectParams reflections{};
	Clock::time_point response_published{};
	bool simulated = false; // written on sim thread, read by mixer trace under `lock`
	IPLVector3 simulated_at{};
	IPLVector3 simulated_listener{};
	Clock::time_point simulated_time{};

	bool thick_valid = false;
	float thick[IPL_NUM_BANDS] = { 1.f, 1.f, 1.f };
	float outdoor[IPL_NUM_BANDS] = { 1.f, 1.f, 1.f };
	int echoes = 0;
	IPLVector3 echo_point[kMaxEchoes] = {};
	float echo_delay[kMaxEchoes] = {};
	float echo_gain[kMaxEchoes][IPL_NUM_BANDS] = {};
	bool echoes_found = false;
	Fvector echo_at{}, echo_listener{};

	// --- Simulation-thread only (no external reader/writer) ---
	IPLVector3 reflection_position{};
	bool reflection_position_valid = false;
	bool trace_now = false;
	bool reflection_flip = false; // alternate equivalent omni frames to invalidate per-source SDK history
	u32 simulated_generation = 0;
	u32 simulated_revision = 0;
	float simulated_duration = 0.f;
	Clock::time_point stale_since{};

	IPLVector3 coverage_at{};
	const void* coverage_region = nullptr;
	int coverage_listener = -1;
	u32 coverage_generation = 0, coverage_revision = 0;
	bool coverage_fine = false, coverage_rough = false;

	bool path_ready = false;
	IPLSimulationInputs path_inputs{};
	u32 path_restarts = 0;
	u32 direct_restarts = 0;
	Clock::time_point path_pending{};
	IPLVector3 path_found_at{};
	IPLVector3 path_found_listener{};
	IPLProbeBatch path_found_batch = nullptr;
	u32 path_generation = 0;
	u32 path_revision = 0;
	Clock::time_point path_found_time{};

	bool local_cached = false;
	bool local_blocked = false;
	bool local_outdoor = false;
	u32 local_generation = 0;
	u32 local_revision = 0;
	u32 local_restarts = 0;
	u8 local_stale_ticks = 0;
	Fvector local_at{}, local_listener{}, local_wind{};
	float local_direct_trans[IPL_NUM_BANDS] = { 1.f, 1.f, 1.f };
};

enum class Kind
{
	World, // a 3D sound in the level: the whole Steam Audio chain
	Body, // a 2D effect: the player's own sounds, as authored plus the room reverb
	Dry, // a 2D sound with no room: interface, music
	Muted, // a recorded room, echo or tail layer: the reflections make it instead
};

inline u32 NowMs()
{
	return u32(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());
}

// A reflection emitter: one Steam Audio source and one convolution effect for the sounds of a game object (an NPC's
// shots, steps and voice) or of one spot, kept between them. Its response is ready when the next sound starts, so a
// gunshot's bang goes into reflections from where it is; one convolution serves all of its sounds. A source's
// response feeds one effect only (the effect takes its buffer, overlap_save_convolution_effect.cpp).
struct ReflectionSlot
{
	IPLReflectionEffect effect = nullptr;
	std::shared_ptr<SimShared> sim; // its source; null while the slot is free
	const void* object = nullptr; // the game object of its sounds, null for a spot
	Fvector position{}; // where its loudest sound plays
	SteamAudioSlots::ReflectionLifetime life;
	u32 generation = 0; // the level geometry it was made in
	// The audio threads: this frame's input from its voices, and its tail.
	std::mutex input_lock;
	float input[kFrame] = {};
	bool fed = false;
	Clock::time_point response_consumed{}; // audio thread: last publication applied to this effect
	float level = 0.f; // its loudest voice's gain into reflections, lately
	float traced_out = 0.f; // dump trace: omni energy of its reflections this frame
	// The convolution runs the whole length its effect was made with (overlap_save_convolution_effect.cpp), so the tail
	// drains for all of it: the effect then holds only silence and needs no reset before its next emitter.
	bool Active() const { return sim && life.Ringing(fed, kFrame, int(kMaxDuration * kRate) + kFrame); }
};

// ---- Propagation. A world voice's sound reaches the listener distance / c after it leaves the source, and every
// branch hears it that late: the direct sound, its emitter's reflections (Steam Audio's
// responses start at the direct arrival, reflection_simulator.cpp), the room reverb, its paths. Each voice keeps a
// history of what it emitted and reads it back that much later; the delay glides as the distance changes, which is the
// Doppler shift. A short history lives with each voice; a far voice borrows a long one from a pool that grows as far
// voices need them (up to one per voice, never freed until Shutdown).
constexpr u32 kShortHistory = 1u << 13; // 0.19 s, 63 m
constexpr u32 kLongHistory = 1u << 17; // 2.97 s, a kilometre and its echoes
constexpr int kLongHistories = 32; // made at Start (16 MB); more as far sources need them, up to one per voice, kept
extern std::vector<std::unique_ptr<float[]>> g_long_blocks; // with g_long_mutex
extern xr_vector<Voice*> g_pool_all; // every voice: one per engine target and as many again travelling (Start)
extern xr_vector<int> g_long_free;
extern std::mutex g_long_mutex;

// Distant echoes, for kEchoVoices loud sounds at once.
struct EchoSlot
{
	IPLDirectEffect direct[kMaxEchoes] = {};
	IPLBinauralEffect binaural[kMaxEchoes] = {};
	float delay[kMaxEchoes] = {}; // samples, gliding when an echo's delay is refreshed
};
extern EchoSlot g_echo_slots[kEchoVoices];
extern xr_vector<int> g_echo_free;
extern std::mutex g_echo_mutex;

struct Voice
{
	// Null once the engine stopped the sound: the tail plays out. Written by the sound thread without the voices lock
	// (TargetStop), so atomic; the emitter is the sound thread's alone (other threads use the copies below).
	std::atomic<CSoundRender_TargetA*> target{ nullptr };
	CSoundRender_Emitter* emitter = nullptr;
	std::atomic<bool> stopping{ false }; // TargetStop is dropping its input: not an underrun
	const void* object = nullptr; // the game object it plays with (ref_sound g_object), taken at its start
	Kind kind = Kind::World;
	bool loud = false; // gunfire or an explosion (snd_steam_audio_gunfire_gain)
	// A level ambient (SOUND_TYPE_WORLD_AMBIENT): dropped at a random spot round the listener for the mood, not a
	// thing in the world, so walls do not block it, as the stock engine's occluder skips it
	bool ambient = false;
	SteamAudioSlots::Steal steal = SteamAudioSlots::Steal::None; // StealTravelling's fade (audio threads)
	// Played by the stock path (snd_steam_audio_flat_stock): the engine's own source plays it as authored, and its
	// decoded blocks (TargetBlock) wait in stock_pcm until the ring has room, for the room reverb send only.
	bool stock = false;
	xr_vector<s16> stock_pcm;
	size_t stock_read = 0;
	Clock::time_point started{}; // TargetStart: its wait for the first mix is in the stats (start_mix_ms)
	bool mixed = false;
	bool loudspeaker = false;
	SteamAudioLoudspeaker::Effect loudspeaker_effect;
	bool tail = false; // a recorded room, echo or tail layer ([steam_audio] tails)
	int channels = 1;
	xr_string name;
	std::shared_ptr<SimShared> sim; // world voices only: its object's source, which other voices may share
	// Its own place, under sim->lock: the direction and delay it renders with (sim->position is its source's).
	IPLVector3 position{};
	Fvector emitter_position{};

	// Decoded input, written by the sound thread and read by the audio thread. Interleaved by channel.
	xr_vector<float> ring;
	std::atomic<u32> write{ 0 }; // frames
	std::atomic<u32> read{ 0 };
	double read_fraction = 0.0;
	std::atomic<u32> flush_to{ 0 };
	std::atomic<u32> flush_seq{ 0 };
	u32 flush_seen = 0;

	Fvector clearance{}; // added to the emitter position for the simulation (Clearance)
	// Final linear per-branch gains (computed in SteamAudioGains::ComputeFlat/ComputeWorld).
	std::atomic<float> gain_direct{ 0.f }; // 2D dry or 3D direct HRTF (already scaled by direct_gain for 3D)
	std::atomic<float> gain_own{ 0.f }; // into the voice's own traced reflections (already scaled by reflections_gain)
	std::atomic<float> gain_path{ 0.f }; // into its paths (already scaled by pathing_gain)
	std::atomic<float> gain_path_level{ 0.f }; // heard path level without * dist (for quiet-voice culling)
	std::atomic<float> gain_send{ 0.f }; // into the room reverb (already scaled by reflections_gain)
	std::atomic<float> gain_path_send{ 0.f }; // diffracted path_out[0] into listener room reverb (own_mix == 1)
	std::atomic<float> gain_path_fallback{ 0.f }; // diffracted path_out[0] into listener room reverb (own_mix == 0)
	std::atomic<float> gain_priority{ 0.f }; // heard level with loudness: ranks emitter assignment, retirement, and re-trace order
	std::atomic<float> pitch{ 1.f }; // engine pitch and doppler
	std::atomic<bool> rendering{ false };
	std::atomic<Clock::time_point> last_feed{ Clock::time_point{} };

	// Audio thread.
	IPLDirectEffect direct = nullptr; // pooled with the voice
	IPLBinauralEffect binaural = nullptr;
	IPLPathEffect path = nullptr;
	int reflection_slot = -1; // the reflection emitter it feeds
	float own_mix = 0.f; // 0: the room reverb, 1: its emitter's reflections
	bool fresh = true; // not rendered yet
	IPLDirectEffectParams smooth{};
	bool smooth_valid = false;
	bool direct_simulated = false; // smooth has had a simulation result (not only the seed)
	bool direct_was_silent = false; // direct/binaural bypass state (reset effects once on entry)
	// The path sound fades in and out, and its coefficients glide, instead of jumping at each pathing run.
	float path_mix = 0.f;
	float path_eq[IPL_NUM_BANDS] = {};
	float path_sh[kMaxAmbisonicChannels] = {};
	bool path_smooth_valid = false;
	int tail_frames = 0;
	// Its emission history (Propagation).
	xr_vector<float> history_short;
	float* history = nullptr;
	u32 history_size = 0; // a power of two
	u32 history_write = 0;
	int history_long = -1;
	float delay = 0.f; // samples, the direct sound's
	float delay_tail = 0.f; // samples the longest read goes back: it lives that long after its input ends
	bool delay_fresh = true;
	int echo_slot = -1; // its EchoSlot while it has distant echoes
	// The frame's energy per branch (snd_steam_audio_dump's trace): direct, path, into its emitter, into the room, and its
	// input as it arrives.
	float trace[5] = {};

	// Its frame's input, per channel, scratch and outputs: its worker's buffers while it renders (UseFrame).
	float* in[2] = {};
	float* scratch = nullptr;
	float* direct_out = nullptr;
	float* stereo[2] = {};
	float* path_out[kMaxAmbisonicChannels] = {}; // SDK Ambisonic paths

	Voice()
	{
		ring.resize(kRingFrames * 2, 0.f);
		history_short.resize(kShortHistory, 0.f);
		history = history_short.data();
		history_size = kShortHistory;
	}

	// A frame's buffers hold nothing from one frame to the next: each worker keeps one set for the voice it renders.
	static constexpr int kFrameFloats = kFrame * (6 + kMaxAmbisonicChannels);
	void UseFrame(float* p)
	{
		for (float*& c : in)
			c = p, p += kFrame;
		scratch = p;
		p += kFrame;
		direct_out = p;
		p += kFrame;
		for (float*& c : stereo)
			c = p, p += kFrame;
		for (float*& c : path_out)
			c = p, p += kFrame;
	}

	bool CreateEffects(IPLHRTF hrtf)
	{
		IPLAudioSettings audio{ kRate, kFrame };
		IPLDirectEffectSettings ds{ 1 };
		IPLBinauralEffectSettings bs{ hrtf };
		// Un-spatialized: every voice's paths go into a shared path bus, decoded separately from reflections
		// (a binaural decode per voice cost four HRTF convolutions each).
		IPLPathEffectSettings ps{};
		ps.maxOrder = g_order;
		ps.spatialize = IPL_FALSE;
		return IPL_STATUS_SUCCESS == api.iplDirectEffectCreate(g_context, &audio, &ds, &direct) &&
			IPL_STATUS_SUCCESS == api.iplBinauralEffectCreate(g_context, &audio, &bs, &binaural) &&
			IPL_STATUS_SUCCESS == api.iplPathEffectCreate(g_context, &audio, &ps, &path);
	}

	void ReleaseEffects()
	{
		if (direct)
			api.iplDirectEffectRelease(&direct);
		if (binaural)
			api.iplBinauralEffectRelease(&binaural);
		if (path)
			api.iplPathEffectRelease(&path);
	}

	// Ready for the next sound. The effects are kept.
	void Reset()
	{
		target = nullptr;
		emitter = nullptr;
		stopping = false;
		object = nullptr;
		sim.reset();
		steal = SteamAudioSlots::Steal::None;
		write = read = 0;
		read_fraction = 0.0;
		flush_to = 0;
		flush_seq = 0;
		flush_seen = 0;
		clearance.set(0.f, 0.f, 0.f);
		gain_direct = gain_own = gain_path = gain_path_level = gain_send = gain_path_send = gain_path_fallback = gain_priority = 0.f;
		pitch = 1.f;
		rendering = false;
		reflection_slot = -1;
		own_mix = 0.f;
		fresh = true;
		smooth_valid = false;
		direct_simulated = false;
		direct_was_silent = false;
		path_mix = 0.f;
		path_smooth_valid = false;
		tail_frames = 0;
		ReleaseHistory();
		std::fill(history_short.begin(), history_short.end(), 0.f);
		history_write = 0;
		delay = delay_tail = 0.f;
		delay_fresh = true;
		ReleaseEchoes();
		stock = false;
		stock_pcm.clear();
		stock_read = 0;
		mixed = false;
		loudspeaker = false;
		api.iplDirectEffectReset(direct);
		api.iplBinauralEffectReset(binaural);
		api.iplPathEffectReset(path);
	}

	u32 Available() const { return write.load(std::memory_order_acquire) - read.load(std::memory_order_relaxed); }

	// A long history for a far source, its recent emission carried over.
	bool BorrowHistory()
	{
		float* to;
		{
			std::lock_guard<std::mutex> guard(g_long_mutex);
			if (g_long_free.empty())
			{
				if (g_long_blocks.size() >= g_pool_all.size())
					return false; // every voice already holds one
				g_long_blocks.emplace_back(new float[kLongHistory]);
				g_long_free.push_back(int(g_long_blocks.size()) - 1);
			}
			history_long = g_long_free.back();
			g_long_free.pop_back();
			to = g_long_blocks[history_long].get();
		}
		std::fill(to, to + kLongHistory, 0.f);
		for (u32 k = 0; k < kShortHistory; ++k)
		{
			const u32 index = history_write - kShortHistory + k;
			to[index & (kLongHistory - 1)] = history_short[index & (kShortHistory - 1)];
		}
		history = to;
		history_size = kLongHistory;
		return true;
	}

	void ReleaseHistory()
	{
		if (history_long >= 0)
		{
			std::lock_guard<std::mutex> guard(g_long_mutex);
			g_long_free.push_back(history_long);
		}
		history_long = -1;
		history = history_short.data();
		history_size = kShortHistory;
	}

	float MaxDelay() const { return float(history_size - 2 * kFrame); }

	bool TakeEchoes()
	{
		std::lock_guard<std::mutex> guard(g_echo_mutex);
		if (g_echo_free.empty())
			return false;
		echo_slot = g_echo_free.back();
		g_echo_free.pop_back();
		for (int i = 0; i < kMaxEchoes; ++i)
		{
			api.iplDirectEffectReset(g_echo_slots[echo_slot].direct[i]);
			api.iplBinauralEffectReset(g_echo_slots[echo_slot].binaural[i]);
			g_echo_slots[echo_slot].delay[i] = -1.f; // set on first use
		}
		return true;
	}

	void ReleaseEchoes()
	{
		if (echo_slot < 0)
			return;
		std::lock_guard<std::mutex> guard(g_echo_mutex);
		g_echo_free.push_back(echo_slot);
		echo_slot = -1;
	}

	Physics::DelayLine Line() const { return Physics::DelayLine{ history, history_size, history_write }; }

	void PushHistory(const float* in)
	{
		Physics::DelayLine line = Line();
		line.Push(in, kFrame);
		history_write = line.written;
	}

	// The frame just pushed, `from` samples late at its start gliding to `to` at its end.
	void ReadHistory(float from, float to, float* out) const { Line().Read(from, to, out, kFrame); }
};
extern std::mutex g_voices_mutex; // the active voice list, the bus and everything the audio thread renders
extern std::mutex g_incoming_mutex; // voices started by the sound thread, not yet in the list (TakeIncoming)
extern xr_vector<Voice*> g_incoming;
extern xr_vector<Voice*> g_voices;
extern std::atomic<int> g_voice_count;
extern std::atomic<float> g_listener_indoor; // SetListenerIndoor
extern std::mutex g_pool_mutex;
extern xr_vector<Voice*> g_pool_free;
extern ReflectionSlot g_reflection_slots[kReflectionPool];
extern IPLReflectionEffect g_room_reflection;
extern IPLAmbisonicsDecodeEffect g_decode;
extern SteamAudioPathDecode::Stream g_path_decoder;
extern bool g_path_decode_ready;
extern std::shared_ptr<SimShared> g_room_sim; // the source at the listener
extern CSoundRender_TargetA* g_bus_target;
extern ALuint g_bus_source;
extern ALuint g_bus_buffers[kBusBuffers];
extern int g_bus_unqueued;
extern std::atomic<int> g_bus_count; // the buffers in use: snd_steam_audio_queue while the bus is idle, more after a near-underrun
extern bool g_bus_idle;
extern std::mutex g_pending_mutex;
extern xr_vector<std::shared_ptr<SimShared>> g_pending; // new sources for the simulation thread
// The voices' sources kept between an object's sounds: at most kOwnedSources, each kSourceIdleMs after its last voice.
constexpr size_t kOwnedSources = 128;
constexpr u32 kSourceIdleMs = 3000;
// A voice's source keeps its results, and a playing source takes the voice, unless the voice's seed occlusion crossed
// between clear (at least five of TraceSeed's seven rays) and blocked (at most two); see SteamAudioSources::SameAcousticPlace.
inline bool SameAcousticPlace(const SimShared& sim, bool traced, float seed_occlusion)
{
	return SteamAudioSources::SameAcousticPlace(traced, sim.direct_valid, sim.last_seed, sim.direct.occlusion, seed_occlusion);
}
extern SteamAudioSources::Registry<SimShared> g_sources;
// Per-second runtime telemetry counters (reset on the simulation thread by LogStats).
struct Telemetry
{
	std::atomic<int> frames{ 0 };
	std::atomic<int> underruns{ 0 };
	std::atomic<int> bus_restarts{ 0 };
	std::atomic<int> refused{ 0 };
	std::atomic<int> stolen{ 0 };
	std::atomic<int> tails_dropped{ 0 };
	std::atomic<int> stock_waiting{ 0 };
	std::atomic<int> stock_format{ 0 };
	std::atomic<int> stock_scope{ 0 };
	std::mutex stock_mutex;
	xr_vector<xr_string> stock_names; // guarded by stock_mutex

	std::atomic<float> room_in{ 0.f };
	std::atomic<float> room_out{ 0.f };
	std::atomic<float> room_energy{ 0.f };
	std::atomic<int> room_missing{ 0 };
	std::atomic<float> room_rt{ 0.f };

	std::atomic<float> audio_ms{ 0.f };
	std::atomic<float> audio_max_ms{ 0.f };
	std::atomic<float> voice_max{ 0.f };
	std::atomic<float> emitter_max{ 0.f };
	std::atomic<int> shots_own{ 0 };
	std::atomic<int> shots_room{ 0 };
	std::atomic<int> idle_prepared{ 0 };
	std::atomic<int> history_resets{ 0 };
	std::atomic<int> reflections_traced{ 0 };
	std::atomic<int> reflections_kept{ 0 };
	std::atomic<int> paths_found{ 0 };
	std::atomic<int> paths_kept{ 0 };
	std::atomic<int> paths_waiting{ 0 };
	std::atomic<int> path_slowest_sources{ 0 };
	std::atomic<float> path_wait_max{ 0.f };
	std::atomic<float> hook_ms[4] = {};
	std::atomic<float> lock_wait_max{ 0.f };
	std::atomic<float> stage_max[5] = {};
	std::atomic<int> world{ 0 };
	std::atomic<int> body{ 0 };
	std::atomic<int> dry{ 0 };
	std::atomic<int> own{ 0 };
	std::atomic<int> skipped{ 0 };
	std::atomic<float> start_mix_ms{ 0.f };
	std::atomic<float> start_mix_max{ 0.f };
	std::atomic<int> start_mix_count{ 0 };
	std::atomic<float> queue_left_min{ 1e9f };
	std::atomic<int> queue_grown{ 0 };
	std::atomic<int> dynamic{ 0 };
	std::atomic<float> scene_commit_ms{ 0.f };
	std::atomic<float> sim_commit_ms{ 0.f };
	std::atomic<int> traced_per_run{ 0 };
};
extern Telemetry g_stats;
void NoteStock(std::atomic<int>& why, LPCSTR tag, LPCSTR file);
extern std::atomic<int> g_regions; // the level's baked pathing regions, once one is in the simulator
extern std::atomic<const char*> g_sim_step;
extern std::atomic<u32> g_sim_step_ms;
void SimStep(const char* step);

inline void AtomicAdd(std::atomic<float>& a, float v)
{
	float old = a.load();
	while (!a.compare_exchange_weak(old, old + v))
		;
}

inline void AtomicMax(std::atomic<float>& a, float v)
{
	float old = a.load();
	while (v > old && !a.compare_exchange_weak(old, v))
		;
}

inline void AtomicMin(std::atomic<float>& a, float v)
{
	float old = a.load();
	while (v < old && !a.compare_exchange_weak(old, v))
		;
}

struct HookTimer
{
	int which;
	Clock::time_point start = Clock::now();
	explicit HookTimer(int w) : which(w) {}
	~HookTimer() { AtomicAdd(g_stats.hook_ms[which], MsSince(start)); }
};
void UpdateDump(int wanted);
void WakeAudio(); // the audio thread has work: a voice handed over, warm objects changed
void RefillStarved(); // audio thread, outside g_voices_mutex: decodes ahead for voices a long game frame left short
extern std::atomic<float> g_rt_peak;
extern std::atomic<float> g_sim_duration;
constexpr float kMinSimulated = 1.f;

struct Bus
{
	float l[kFrame], r[kFrame];
	float send[kFrame]; // into the room reverb
	float ambi[kMaxAmbisonicChannels][kFrame]; // reflections, before the decode
	float paths[kMaxAmbisonicChannels][kFrame]; // directional paths, decoded separately from diffuse reverb
	float ambi_tmp[kMaxAmbisonicChannels][kFrame];
	float decoded[2][kFrame];
};

// A frame's voices are rendered by the audio thread and kWorkers - 1 helpers: each takes the next voice and mixes it
// into its own bus and reflection mixer, and the audio thread sums them. A voice and its effects belong to one worker
// for the frame.
constexpr int kWorkers = 4;
struct Worker
{
	Bus bus;
	IPLReflectionMixer mixer = nullptr; // the own reflections of its voices, decoded once
	// Its own HRTF: Steam Audio's HRTF keeps interpolation state, and four threads sharing one turned the mix into noise.
	IPLHRTF hrtf = nullptr;
	float voice_frame[Voice::kFrameFloats]; // the frame buffers of the voice it renders
	bool mixed = false; // a voice went into the mixer this frame
	int world = 0;
	int body = 0;
	int dry = 0;
	int own = 0;
};
extern Worker g_workers[kWorkers];
bool CreateWorkerHRTFs(IPLAudioSettings& audio, IPLHRTFSettings& settings);
void DetachEmitter(Voice& v);
void RecycleVoice(Voice* v);
extern std::atomic<int> g_own_budget;
void FreeEmitter(ReflectionSlot& e);
void AttachEmitter(Voice& v, bool evict);
extern std::mutex g_warm_mutex;
extern xr_vector<WarmObject> g_warm;
extern std::atomic<u32> g_warm_updated;
void WarmEmitters();
void JoinReadyEmitter(Voice& v);
void AssignReflections();
extern std::mutex g_work_mutex;
extern std::condition_variable g_work_start[kWorkers - 1], g_work_done; // one start signal per helper: only the working ones wake
extern bool g_work_quit;
extern std::thread g_helpers[kWorkers - 1];
void HelperThread(int index);
void TakeIncoming();
void AudioThread();
bool AcquireBus();
void ReleaseBus();

// ---------------------------------------------------------------------------------------------------------------
// Baked level data and the acoustic scene.
// A packed batch in the baked file: offset of its packed bytes (O(1) LoadRegion), raw and packed sizes. raw 0 = none.
struct BakedBlob
{
	u64 offset = 0;
	u32 raw = 0;
	u32 bytes = 0;
};
// The level's baked data (-steam_audio_bake; LoadBaked): pathing regions and the room reverb's probes, read on a
// thread of its own once the scene is built. Only the listener's region's batch is loaded and in the simulator
// (UpdateBaked). Nothing is baked while the game plays.
struct Region
{
	// engine x, z: the listener uses the region whose core it is in
	Fvector2 core_min{};
	Fvector2 core_max{};
	float overlap = 0.f; // sources this far outside the core still find paths to a listener in it
	IPLProbeBatch batch = nullptr; // the listener's region only
	xr_vector<IPLSphere> spheres; // Steam coordinates: the debug overlay and coverage tests
	SteamAudioProbeGrid::Grid grid; // which spheres can contain a point
	BakedBlob route; // the region's batch: paths at all its probes
	BakedBlob reverb; // the room reverb at the probes whose home is this region (FindHomes); none in the coarse layer
	xr_vector<SteamAudioBakeIdentity::Home> homes; // where each probe's reverb is, in sphere order
};
// Each region's batch holds its paths and, once loaded, the room reverb at its probes (copied in from the reverb
// batches of their homes: each probe's reverb is stored once per file). The coarse layer holds paths only, over the
// whole level, and stays in the simulator: a blocked source outside the listener's region finds its path there. Our
// Steam Audio build leaves batches without reverb out of the room reverb lookup (probe_manager.cpp); stock 4.8.1
// would read another batch's reverb with their probe indices and fault.
struct Baked
{
	xr_vector<Region> regions;
	Region coarse; // the coarse path layer: its batch loads with the level, null without a file
	xr_string state; // what the load found, for the log
	// Its file: the region loads read it again.
	xr_string level;
	u64 geometry = 0;
	u64 config = 0;
	u32 crc = 0; // the CRC stored in the file the level load checked: a region load reads only that file
};
struct Scene
{
	IPLEmbreeDevice embree = nullptr;
	IPLScene scene = nullptr; // the simulator's: instances only
	IPLScene level_scene = nullptr; // the static level
	IPLStaticMesh mesh = nullptr;
	IPLInstancedMesh level_instance = nullptr;
	IPLSimulator simulator = nullptr;
	IPLSceneType type = IPL_SCENETYPE_DEFAULT;
	u32 generation = 0;
	bool attempted = false; // one build per level
	u64 geometry_hash = 0;
	xr_vector<std::shared_ptr<SimShared>> sources;
	Baked baked;
	int region = -1; // the region paths are looked up in: the one in the simulator, while the listener is within it
	int wanted = -1; // the region the listener is in
	int resident = -1; // the region whose batch is in the simulator
	int failed = -1; // a region whose batch did not load: not tried again until the listener leaves it
	// The load in flight: the level's file (loading_region < 0) or one region's batch.
	std::thread load;
	std::atomic<bool> load_done{ false };
	bool load_running = false;
	Baked loading;
	int loading_region = -1;
	IPLProbeBatch loading_batch = nullptr;
	u32 tick = 0;
	IPLVector3 reflection_listener{}; // where the reflections hear from (HoldReflectionPoint)
	bool reflection_listener_valid = false;
};
extern Scene g_scene;
int MaterialIndex(u16 material);
struct AcousticHit
{
	float distance = flt_max;
	int material = -1;
	int tri = -1;
};
// Nearest non-passable, non-skipped static CDB triangle along `dir` within `max_range`.
// When `inclusive` is true, hits at `r->range == max_range` are accepted; otherwise strict `< max_range` is enforced.
// Caller must hold g_geometry_mutex (shared) and pass a valid `model`.
inline bool FirstAcousticStaticHit(CDB::COLLIDER& collider, const CDB::MODEL* model, const Fvector& origin, const Fvector& dir,
	float max_range, AcousticHit& out, bool inclusive = false)
{
	collider.ray_options(0);
	collider.ray_query(model, origin, dir, max_range);
	const CDB::TRI* tris = model->get_tris();
	out = { inclusive ? flt_max : max_range, -1, -1 };
	for (const CDB::RESULT* r = collider.r_begin(); r != collider.r_end(); ++r)
	{
		if (inclusive ? (r->range > max_range || r->range >= out.distance) : (r->range >= out.distance))
			continue;
		const int m = MaterialIndex(u16(tris[r->id].material));
		if (m < 0)
			continue;
		out = { r->range, m, r->id };
	}
	return out.tri >= 0;
}
IPLBakedDataIdentifier PathingIdentifier();
IPLBakedDataIdentifier ReverbIdentifier();
void ReleaseBaked(Baked& b);
void DropBaked();
void StartLoad();
void JoinLoad();
extern std::mutex g_boxes_mutex;
extern xr_vector<DynamicBox> g_boxes;
struct DynamicInstance
{
	const void* object = nullptr;
	int part = -1;
	int material = 0; // its g_config.materials entry
	bool body = false;
	IPLInstancedMesh mesh = nullptr;
	IPLMatrix4x4 transform{};
	// For EngineRays: the unit box's inverse transform (Steam coordinates) and a bounding sphere.
	float inverse[3][4] = {};
	IPLVector3 centre{};
	float radius = 0.f;

	void Place(const IPLMatrix4x4& m)
	{
		transform = m;
		float a[3][3];
		for (int r = 0; r < 3; ++r)
			for (int c = 0; c < 3; ++c)
				a[r][c] = m.elements[r][c];
		const float det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
			a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
		const float k = std::abs(det) > 1e-12f ? 1.f / det : 0.f;
		float inv[3][3];
		inv[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) * k;
		inv[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * k;
		inv[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * k;
		inv[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) * k;
		inv[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * k;
		inv[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * k;
		inv[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) * k;
		inv[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * k;
		inv[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * k;
		const float t[3] = { m.elements[0][3], m.elements[1][3], m.elements[2][3] };
		for (int r = 0; r < 3; ++r)
		{
			for (int c = 0; c < 3; ++c)
				inverse[r][c] = inv[r][c];
			inverse[r][3] = -(inv[r][0] * t[0] + inv[r][1] * t[1] + inv[r][2] * t[2]);
		}
		centre = IPLVector3{ t[0], t[1], t[2] };
		float r2 = 0.f;
		for (int c = 0; c < 3; ++c)
			r2 += a[0][c] * a[0][c] + a[1][c] * a[1][c] + a[2][c] * a[2][c];
		radius = 0.5f * std::sqrt(r2);
	}
};
extern xr_vector<DynamicInstance> g_dynamic;
int MaterialIndexByKey(LPCSTR key);
extern u32 g_acoustic_revision; // bumped by each door or vehicle change (simulation thread)
bool ChangedNear(u32 since, const IPLVector3& source, const IPLVector3& listener);
void SyncDynamicGeometry();
extern std::mutex g_wind_mutex;
extern Fvector g_wind; // SetWind: m/s, engine coordinates
void UpdateLocal(const IPLVector3& listener_steam);
void TeardownScene();
void BuildScene();
bool InRegion(const Region& r, const IPLVector3& p, float margin);
void UpdateBaked(const IPLVector3& listener, bool& commit);
bool ReverbCovered(const IPLVector3& p);
void ValidatePathCoverage(const Region* region, const Region* coarse, const IPLVector3& listener);
extern xr_vector<DebugSegment> g_run_segments; // the pathing run in progress
extern std::atomic<bool> g_capture_debug_segments;
void IPLCALL PathSegment(IPLVector3 from, IPLVector3 to, IPLbool occluded, void*);
extern std::mutex g_debug_mutex;
extern DebugSnapshot g_debug;
void PublishDebug(const IPLCoordinateSpace3& listener, bool new_paths);
void ClearRunSegments(bool shrink);
void LogVoices();
void SimulationThread();
// owner: where its object is, or null; up: which way what it plays on faces (ref_sound g_up), zero if unknown.
Fvector Clearance(const Fvector& position, float& nearest, const Fvector* owner, const Fvector& up);
Fvector OutsideOwnBody(const void* object, const Fvector& p);
bool TraceSeed(const Fvector& at, IPLDirectEffectParams& d);
void SeedDirect(SimShared& sim, const IPLDirectEffectParams& d, bool traced, bool kept, bool woken);
} // namespace SteamAudio
