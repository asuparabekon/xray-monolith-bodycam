#include "stdafx.h"
#include "gunfire_tails.h"
#include "Level.h"
#include "../xrEngine/GameMtlLib.h"
#include "../xrSound/steam_audio.h"
#include "ai_sounds.h"

#include <array>
#include <atomic>
#include <cmath>

extern float psHUDSoundVolume;

namespace GunfireTails
{
int g_enabled = 1;
int g_npc_enabled = 1;
float g_shot_boost_db = 5.f;

namespace
{
// [gunfire_tails] in mod_system_steam_audio.ltx.
struct Config
{
	xr_vector<xr_string> outdoor; // folders of the outdoor tail classes: <folder><class>\reflector_<n>
	xr_string indoor; // folder of the indoor takes: <indoor><class>\reflector_int_<n>
	xr_vector<std::pair<xr_string, xr_string>> borrow; // class without an indoor take -> class whose take it uses
	xr_vector<xr_string> npc; // layers an NPC's shot borrows from the player sounds (* is one folder)
	xr_vector<xr_string> echo; // outdoor echo layers, which the packs' indoor variants leave out
	Fvector2 npc_range{}; // their distances: the tails are made for the player (1..5 m in the files)
	bool loaded = false;
};
Config g_config;

void LoadConfig()
{
	if (g_config.loaded)
		return;
	g_config.loaded = true;
	LPCSTR section = "gunfire_tails";
	g_config.outdoor = SteamAudio::SplitList(pSettings->r_string(section, "outdoor"));
	const xr_vector<xr_string> indoor_list = SteamAudio::SplitList(pSettings->r_string(section, "indoor"));
	g_config.indoor = indoor_list.empty() ? "" : indoor_list.front();
	g_config.npc = SteamAudio::SplitList(pSettings->r_string(section, "npc"));
	g_config.echo = SteamAudio::SplitList(pSettings->r_string(section, "echo"));
	g_config.npc_range = pSettings->r_fvector2(section, "npc_range");
	for (const xr_string& pair : SteamAudio::SplitList(pSettings->r_string(section, "borrow")))
	{
		const size_t colon = pair.find(':');
		if (colon != xr_string::npos)
			g_config.borrow.emplace_back(pair.substr(0, colon), pair.substr(colon + 1));
	}
}

bool SoundExists(const xr_string& name)
{
	return !!FS.exist("$game_sounds$", (name + ".ogg").c_str());
}

// The indoor take of a tail class, variant n, or the class's first when it has fewer.
xr_string IndoorTake(const xr_string& tail_class, int n)
{
	const xr_string base = g_config.indoor + tail_class + "\\reflector_int_";
	if (SoundExists(base + std::to_string(n).c_str()))
		return base + std::to_string(n).c_str();
	if (SoundExists(base + "1"))
		return base + "1";
	return "";
}

// --- Enclosure: rays round the camera against the static geometry.
// Whether the rays stop at a game material. Its flags and the skip list do not change once loaded, so each material
// is worked out once (the rays hit thousands of triangles a frame). Any thread.
bool Solid(u16 index)
{
	static std::array<std::atomic<s8>, 1u << 14> known{}; // 0 not yet, 1 solid, 2 left out; CDB::TRI::material is 14 bits
	if (index >= known.size() || index >= GMLib.CountMaterial())
		return false;
	s8 value = known[index].load(std::memory_order_relaxed);
	if (!value)
	{
		const SGameMtl* material = GMLib.GetMaterialByIdx(index);
		if (!material)
			return false;
		string256 name;
		xr_strcpy(name, material->m_Name.c_str());
		xr_strlwr(name);
		value = material->Flags.is(SGameMtl::flPassable) || SteamAudio::SkipsMaterial(name) ? 2 : 1;
		known[index].store(value, std::memory_order_relaxed);
	}
	return value == 1;
}

BOOL NearestSolid(collide::rq_result& result, LPVOID params)
{
	if (result.O)
		return TRUE;
	const CDB::TRI* tri = Level().ObjectSpace.GetStaticTris() + result.element;
	if (!Solid(u16(tri->material)))
		return TRUE;
	float& nearest = *static_cast<float*>(params);
	nearest = std::min(nearest, result.range);
	return TRUE;
}

float Cast(const Fvector& from, const Fvector& dir, float range)
{
	thread_local collide::rq_results results;
	collide::ray_defs rd(from, dir, range, 0, collide::rqtStatic);
	float nearest = range;
	Level().ObjectSpace.RayQuery(results, rd, NearestSolid, &nearest, nullptr, nullptr);
	return nearest;
}

constexpr float kUpRange = 60.f;
constexpr float kAroundRange = 30.f;

float Measure(const Fvector& p)
{
	// Up: straight up and a ring 30 degrees off it; a roof blocks them. Around: a ring just above level; walls
	// close by close it.
	int up_hits = 0;
	int up_rays = 0;
	float around = 0.f;
	Fvector dir;
	up_rays++, up_hits += Cast(p, dir.set(0.f, 1.f, 0.f), kUpRange) < kUpRange;
	for (int i = 0; i < 8; ++i)
	{
		dir.setHP(PI_MUL_2 * i / 8.f, deg2rad(60.f));
		up_rays++, up_hits += Cast(p, dir, kUpRange) < kUpRange;
	}
	for (int i = 0; i < 12; ++i)
	{
		dir.setHP(PI_MUL_2 * i / 12.f, deg2rad(10.f));
		around += 1.f - Cast(p, dir, kAroundRange) / kAroundRange;
	}
	return 0.7f * up_hits / up_rays + 0.3f * around / 12.f;
}

// 0 under open sky, 1 enclosed, round the camera; re-measured only when the camera moves >= 0.5 m or level changes.
float Enclosure()
{
	static float value = 0.f;
	static Fvector last_pos{};
	static const void* last_level = nullptr;
	static const void* last_model = nullptr;
	static shared_str last_name;
	if (!g_pGameLevel)
		return 0.f;
	const void* model = g_pGameLevel->ObjectSpace.GetStaticModel();
	const shared_str& name = g_pGameLevel->name();
	const Fvector& p = Device.frame_camera.position;
	if (last_level != g_pGameLevel || last_model != model || last_name != name ||
		last_pos.distance_to_sqr(p) >= 0.5f * 0.5f)
	{
		value = Measure(p);
		last_pos = p;
		last_level = g_pGameLevel;
		last_model = model;
		last_name = name;
	}
	return value;
}

// How much of the indoor take a tail plays at that enclosure, 0..1: outdoor below 0.5, indoor above 0.7, like the
// packs' indoor variants.
float IndoorShare(float enclosure)
{
	return std::clamp((enclosure - 0.5f) / 0.2f, 0.f, 1.f);
}

// Every frame with Steam Audio on: how far indoors the listener is, for the room reverb (its decay, and the player's
// gunfire in it).
struct IndoorTracker : public pureFrame
{
	void _BCL OnFrame() override
	{
		// Not while the level loads: its geometry is not there for the rays yet.
		const CDB::MODEL* model = g_pGameLevel ? g_pGameLevel->ObjectSpace.GetStaticModel() : nullptr;
		const bool on = SteamAudio::g_settings.enabled && g_pGameLevel && g_pGameLevel->bReady &&
			model && model->get_tris_count() > 0;
		SteamAudio::SetListenerIndoor(on && g_enabled ? IndoorShare(Enclosure()) : 0.f);
	}
};
IndoorTracker g_tracker;
} // namespace

void Start()
{
	Device.seqFrame.Add(&g_tracker, REG_PRIORITY_LOW);
}

void OnLoad(HUD_SOUND_ITEM::SSnd& s, LPCSTR section, LPCSTR line, int type)
{
	LoadConfig();
	string512 file;
	_GetItem(pSettings->r_string(section, line), 0, file);
	xr_strlwr(file);
	for (const xr_string& pattern : g_config.npc)
		s.is_tail = s.is_tail || SteamAudio::MatchesPattern(file, pattern.c_str());
	for (const xr_string& pattern : g_config.echo)
		s.is_echo = s.is_echo || SteamAudio::MatchesPattern(file, pattern.c_str());
	for (const xr_string& folder : g_config.outdoor)
	{
		if (0 != strncmp(file, folder.c_str(), folder.size()))
			continue;
		// <class>\reflector_<n>, not already an indoor take.
		LPCSTR rest = file + folder.size();
		LPCSTR slash = strchr(rest, '\\');
		int n = 0;
		if (!slash || 1 != sscanf(slash + 1, "reflector_%d", &n) || n <= 0)
			return;
		const xr_string tail_class(rest, slash - rest);
		xr_string take = IndoorTake(tail_class, n);
		for (const auto& b : g_config.borrow)
			if (take.empty() && b.first == tail_class)
				take = IndoorTake(b.second, n);
		if (!take.empty())
			s.indoor_take.create(take.c_str(), st_Effect, type);
		return;
	}
}

float Play(const HUD_SOUND_ITEM& item, HUD_SOUND_ITEM::SSnd& s, const CObject* parent, u32 flags, const Fvector& position,
	float volume_mult, float frequency, float delay, Fvector2* range, float enclosure)
{
	if (!g_enabled)
		return 1.f;
	const bool tail = !!s.indoor_take._handle();
	// The player's own shot (a 2D layer of a shooting sound that is not a tail or an echo): the dry blast and the bass.
	const bool own_shot = (flags & sm_2D) && (u32(item.m_type) & SOUND_TYPE_WEAPON_SHOOTING) == SOUND_TYPE_WEAPON_SHOOTING &&
		!s.is_tail && !s.is_echo;
	if (!tail && !s.is_echo && !own_shot)
		return 1.f;
	if (enclosure < 0.f)
		enclosure = Enclosure();
	const float indoor = IndoorShare(enclosure);
	if (SteamAudio::g_settings.stats)
		Msg("[GUNFIRE-TAIL] enclosure=%.2f indoor=%.2f %s%s", enclosure, indoor, tail ? "tail" : s.is_echo ? "echo" : "shot",
			range ? " npc" : "");
	// Indoors the walls throw the blast straight back onto the shot: it hits harder. The packs leave it unchanged.
	const float shot_gain = 1.f + (std::pow(10.f, g_shot_boost_db / 20.f) - 1.f) * indoor;
	if (own_shot)
		return shot_gain;
	// The long outdoor echo has no place in a room (the packs' indoor variants leave it out).
	if (!tail)
		return 1.f - indoor;
	if (indoor <= 0.f)
		return 1.f;
	// Preserve the player's dry-shot/indoor-tail balance when applying the indoor shot boost.
	// NPC tails are positional and keep their authored level.
	const float tail_boost = (flags & sm_2D) ? shot_gain : 1.f;
	float volume = (item.m_b_exclusive && (flags & sm_2D) ? psHUDSoundVolume : 1.f) * volume_mult * std::sqrt(indoor) * tail_boost;
	if (SteamAudio::g_settings.stats)
		Msg("[GUNFIRE-TAIL] indoor_gain=%.6f indoor_volume=%.6f player=%d", tail_boost, volume, int(!!(flags & sm_2D)));
	Fvector at = flags & sm_2D ? Fvector().set(0.f, 0.f, 0.f) : position;
	float freq = frequency;
	s.indoor_take.play_no_feedback(const_cast<CObject*>(parent), flags, delay, &at, &volume, frequency != 1.f ? &freq : nullptr, range);
	return std::sqrt(1.f - indoor);
}
void PlayShooterTails(const HUD_SOUND_COLLECTION_LAYERED& sounds, LPCSTR shot, const Fvector& position, const CObject* parent)
{
	// Steam Audio folds them to mono at the shooter with the shot's distance loss; the stock path would play a stereo
	// tail at the same level at any distance.
	if (!g_npc_enabled || !SteamAudio::RendersWorldSounds() || !SteamAudio::g_settings.keep_tails)
		return;
	// Its tail is the shooter's surroundings, wherever the listener is: a shot in the street rings like the street.
	const float enclosure = g_enabled ? Measure(position) : 0.f;
	string128 alias;
	strconcat(sizeof(alias), alias, shot, "Actor");
	for (const HUD_SOUND_COLLECTION& layer : sounds.sound_items())
	{
		if (layer.m_alias != alias)
			continue;
		for (const HUD_SOUND_ITEM& item : layer.m_sound_items)
		{
			if (item.sounds.empty() || !item.sounds.front().is_tail)
				continue;
			HUD_SOUND_ITEM::SSnd& s = const_cast<HUD_SOUND_ITEM::SSnd&>(item.sounds[Random.randI(item.sounds.size())]);
			// The engine makes a stereo sound 2D unless asked to keep it in the world (SoundRender_Core.cpp).
			Fvector2 range = g_config.npc_range;
			const float outdoor = Play(item, s, parent, sm_SteamAudioWorld, position, 1.f, 1.f, s.delay, &range, enclosure);
			float volume = (item.m_b_exclusive ? s.volume : 1.f) * outdoor;
			Fvector at = position;
			if (volume > 0.f)
				s.snd.play_no_feedback(const_cast<CObject*>(parent), sm_SteamAudioWorld, s.delay, &at, &volume, nullptr, &range);
		}
	}
}
} // namespace GunfireTails
