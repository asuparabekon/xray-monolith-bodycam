#pragma once

// Steam Audio: renders the game's sounds through Steam Audio (phonon.dll, loaded at run time) when
// snd_steam_audio is on: occlusion and transmission through the level geometry, real-time reflections, pathing
// around corners and the room reverb from data baked per level (-steam_audio_bake), binaural output.
// snd_steam_audio_scope picks which sounds; the rest, and every sound while it is off, play exactly as before. The
// engine reaches this module only through the hooks below (docs/STEAM_AUDIO.md).

#include <mutex>

class CSoundRender_TargetA;
class CSoundRender_Emitter;
namespace CDB
{
class MODEL;
}

namespace SteamAudio
{
struct Settings
{
	int enabled = 1; // snd_steam_audio
	int scope = 2; // snd_steam_audio_scope: 0 the listed sources, 1 every world sound, 2 every sound
	int full_voices = 32; // snd_steam_audio_full_voices: the loudest world sounds with their own reflections
	float body_send = 0.5f; // snd_steam_audio_body_send: the player's own 2D sounds into the room reverb
	int doppler = 1; // snd_steam_audio_doppler: the stock Doppler formula, with snd_steam_audio_propagation 0 only
	// snd_steam_audio_propagation: world sounds arrive distance / 343 m/s late (a shot 300 m away 0.9 s after it), and
	// their Doppler shift comes from that delay changing.
	int propagation = 1;
	// snd_steam_audio_outdoor: far sounds dip over soft ground (the ground's reflection interfering) and carry less
	// upwind, a little further downwind.
	int outdoor = 1;
	// snd_steam_audio_near_field: a sound within a metre shadows the far ear more than at a distance.
	int near_field = 1;
	int bodies = 1; // snd_steam_audio_bodies: NPC and creature bodies within 25 m dim the sounds behind them
	// snd_steam_audio_echoes: gunfire and explosions outdoors thrown back by buildings, cliffs and tree lines 40-600 m
	// away, long after the traced reflections end. 1: only with snd_steam_audio_keep_tails 0 (the recorded tails have
	// their echoes in them), 2: always, 0: never.
	int echoes = 1;
	// snd_steam_audio_hrtf: a SOFA file (SimpleFreeFieldHRIR, a gamedata path or a full path) instead of Steam Audio's
	// own HRTF, "default" for that. Taken when Steam Audio starts (snd_steam_audio_restart); a file that fails to load
	// falls back to the default.
	char hrtf[256] = "default";
	// snd_steam_audio_order: the Ambisonic order of reflections and paths, 1 or 2 (sharper directions; about 2.25 times
	// their convolution cost and some 450 MB more memory). Taken when Steam Audio starts (snd_steam_audio_restart).
	int order = 1;
	int reflections = 1; // snd_steam_audio_reflections
	int pathing = 1; // snd_steam_audio_pathing
	float direct_gain = 1.f; // snd_steam_audio_direct_gain
	float reflections_gain = 1.f; // snd_steam_audio_reflections_gain
	float pathing_gain = 1.f; // snd_steam_audio_pathing_gain
	int rays = 2048; // snd_steam_audio_rays
	int bounces = 128; // snd_steam_audio_bounces: a small room needs many to keep its tail (8 lose it in 0.1 s)
	float duration = 1.5f; // snd_steam_audio_duration: the longest reflection response simulated, seconds (at most 1.5)
	float transition = 1.f; // snd_steam_audio_transition: seconds of traced reflections before the smooth reverb tail
	float gunfire_gain = 1.f; // snd_steam_audio_gunfire_gain: gunfire and explosions into their reflections and the room reverb
	// snd_steam_audio_keep_tails: 1 plays the recorded room, echo and tail layers ([steam_audio] tails), and
	// the player's own gunfire then stays out of the room reverb; 0 mutes them and the reflections make the room.
	int keep_tails = 1;
	int workers = 4; // snd_steam_audio_workers: audio threads rendering the voices, 1..4
	// snd_steam_audio_queue: the fewest mix frames (23 ms each) queued ahead in OpenAL, 2..4: the latency over the
	// stock renderer (2: ~35 ms). When the queue runs nearly dry it grows a frame at once, up to 4 (gapless: the mix
	// plays later from then on); it goes back to this when the mix goes idle.
	int queue = 2;
	// snd_steam_audio_flat_stock: sounds played as authored (the player's own, music, stereo world sounds) stay on the
	// stock path, with no added latency; Steam Audio takes a copy of the player's own for their room reverb only.
	// Taken when a sound starts.
	int flat_stock = 1;
	int loudspeaker = 1; // source-side PA coloration for Rostok broadcasts; unsaved A/B switch
	// snd_steam_audio_indoor_room: indoors (snd_indoor_tails), the player's gunfire also goes into the room reverb at this
	// share of body_send, scaled by how far indoors the listener is: the packs' indoor takes are a short slap only.
	float indoor_room = 1.f;
	int occlusion_samples = 16; // snd_steam_audio_occlusion_samples
	// snd_steam_audio_occlusion_radius: the sphere round a source the direct sound is traced to, metres: only softens
	// the step where the line to it is just blocked. The sound round the obstacle uses baked paths; a wide sphere dims a source in plain
	// view. Samples behind a wall the source itself sits against do
	// not count.
	float occlusion_radius = 0.2f;
	int baked_reverb = 1; // snd_steam_audio_baked_reverb: the room reverb from the baked probes where there are any (else traced)
	int stats = 0; // snd_steam_audio_stats: one [STEAM-AUDIO] line per second, and one per voice
	int debug = 0; // snd_steam_audio_debug: path overlay (steam_audio_debug.cpp) and path log lines
	int dump = 0; // snd_steam_audio_dump N: records the mix to appdata steam_audio_dump_N.raw (float32 stereo 44.1 kHz)
	int status = 0; // snd_steam_audio_status, read only: 1 scene ready, 2 mix bus, 4 x baked pathing regions
	// (what is loaded, not whether it renders: snd_steam_audio 0 keeps the scene and bus, so the value stays)
};
extern Settings g_settings;
// How far indoors the listener is, 0..1 (gunfire_tails.cpp, every frame): the room reverb's decay, and the
// room reverb the player's gunfire gets with keep_tails 1.
void SetListenerIndoor(float share);
// The weather's wind (m/s, engine coordinates, horizontal), a few times a second.
void SetWind(const Fvector& velocity);
// Game objects that may sound soon (NPCs near the listener, the game module sends them a few times a second): their
// reflection emitters are made and traced before their first sound, so even a first shot rings from where it is.
// object: the CObject a sound of theirs plays with (ref_sound g_object); position: where they would sound from.
struct WarmObject
{
	const void* object;
	Fvector position;
	Fvector forward; // where it faces (unit): its sounds' directivity
};
void SetWarmObjects(const WarmObject* objects, int count);
// Movable occluders near the listener (doors, gates, vehicles), sent by the game module a few times a second: each a box
// (its local bounds under its transform, engine coordinates) of the object's own acoustic material, placed in the acoustic
// scene and moved with the object, so a shut door blocks and reflects and an open one does not. Bodies (NPCs, creatures)
// are boxes too: soft ([steam_audio_materials] flesh), mostly let through, and never re-trace the reflections.
struct DynamicBox
{
	const void* object;
	int part; // which box of the object: a door leaf's bone, or -1 for the whole object
	Fmatrix xform;
	Fbox bounds;
	int material; // AcousticMaterial of the object's game material; a box left out when negative; unused for a body
	bool body;
	Fmatrix inv_xform{}; // pre-inverted once in SetDynamicBoxes for fast OutsideOwnBody
};
// The [steam_audio_materials] entry a game material (its index in the game material library) gets, as the level's
// triangles do; -1 when it is left out (passable, skip_materials) or Steam Audio has not started. Any thread.
int AcousticMaterialIndex(u16 game_material);
void SetDynamicBoxes(const DynamicBox* boxes, int count);

// Game material of a level triangle, resolved by the game module (the sound module has no material library).
struct MaterialInfo
{
	const char* name = nullptr;
	bool passable = false;
};
typedef bool (*MaterialResolver)(u16 index, MaterialInfo& out);
void SetMaterialResolver(MaterialResolver resolver);
// mod_system_steam_audio.ltx helpers, shared with the game module (gunfire_tails.cpp). Any thread.
// A comma separated list, trimmed and lower case.
xr_vector<xr_string> SplitList(LPCSTR text);
// name starts with pattern, in which * stands for one path part (a weapon's folder). Both lower case.
bool MatchesPattern(LPCSTR name, LPCSTR pattern);
// A lower-case game material name contains a [steam_audio] skip_materials part: left out of the acoustic geometry.
bool SkipsMaterial(LPCSTR name);

// What the simulation decided, for the debug overlay. Engine coordinates.
struct DebugSegment
{
	Fvector from, to;
	bool occluded; // the path validation found this probe-to-probe hop blocked
};
struct DebugVoice
{
	string64 name;
	Fvector emitter; // where the game plays it
	Fvector source; // where Steam Audio hears it from (after Clearance)
	float occlusion; // 1 = in view
	float transmission[3];
	bool pathing;
	bool own_reflections; // its own reflections, not the room reverb
	bool reflections_known = false;
	float path_eq[3];
};
struct DebugSnapshot
{
	bool valid = false;
	u32 updated = 0;
	Fvector listener{};
	Fvector listener_dir{};
	xr_vector<DebugVoice> voices;
	xr_vector<DebugSegment> segments; // every probe hop tested in the last pathing run, all voices
};
bool DebugActive();
void GetDebugSnapshot(DebugSnapshot& out);

// Baked level data comes from the baker (-steam_audio_bake, BakeLevel): the probes with their paths and the listener's
// room reverb there, per level, in appdata steam_audio_cache\<level>.bin or shipped in gamedata\steam_audio\. The game
// loads a level's file and never bakes while it plays.

// Level static geometry (set_geometry_occ). The model stays valid until the next call.
void OnGeometry(CDB::MODEL* model);
// Once per sound update, after the listener moved. velocity: the core's smoothed listener velocity (Doppler).
void OnFrame(const Fvector& position, const Fvector& direction, const Fvector& up, const Fvector& velocity);
// The emitter is rendered here: the engine occlusion is not applied to it.
bool Owns(const CSoundRender_Emitter* emitter);
// Every world sound is rendered here with its propagation delay (snd_steam_audio_propagation): the engine's own
// distance delay at a sound's start would come on top of it. Sound thread.
bool DelaysWorldSounds();
// World sounds play through Steam Audio now: switched on, started, with the level's scene and the bus. Any thread.
XRSOUND_API bool RendersWorldSounds();

// -steam_audio_bake <level>: bakes the level's paths and room reverb into appdata\steam_audio_cache\<level>.bin and its
// coarse path layer into <level>.coarse.bin (docs/STEAM_AUDIO.md), before the engine starts; coarse_only
// (-steam_audio_bake_coarse) bakes only the coarse layer. library: the game material library in its own order. Returns
// the process exit code: 0 baked, 1 not.
struct BakeMaterial
{
	u32 id;
	LPCSTR name;
	bool passable;
	bool dynamic;
};
XRSOUND_API int BakeLevel(LPCSTR level, bool coarse_only, const BakeMaterial* library, u32 count);

// Target hooks. A true return means the target is rendered here and the stock code is skipped.
void TargetStart(CSoundRender_TargetA* target, CSoundRender_Emitter* emitter);
bool TargetRender(CSoundRender_TargetA* target);
bool TargetUpdate(CSoundRender_TargetA* target);
bool TargetFillParameters(CSoundRender_TargetA* target);
bool TargetRewind(CSoundRender_TargetA* target);
void TargetBlock(CSoundRender_TargetA* target, const void* data, u32 bytes);
void TargetStop(CSoundRender_TargetA* target);
// The target's OpenAL objects are about to be destroyed (device change, shutdown).
void TargetDestroy(CSoundRender_TargetA* target);
// Held for a whole engine sound update. Between updates the audio thread decodes ahead for voices the update left
// short (a long game frame), so a game stall cannot starve a playing sound; the emitters' decode state is the
// update's while it runs.
std::unique_lock<std::recursive_mutex> EngineUpdateLock();
// Before the OpenAL context goes away.
void Shutdown();
} // namespace SteamAudio
