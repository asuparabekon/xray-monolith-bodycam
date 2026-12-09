#include "stdafx.h"
#include "../xrSound/steam_audio.h"
#include "gunfire_tails.h"
#include "../xrEngine/GameMtlLib.h"
#include "../xrEngine/xr_ioconsole.h"
#include "../xrEngine/xr_ioc_cmd.h"
#include "Level.h"
#include "entity_alive.h"
#include "Car.h"
#include "GamePersistent.h"
#include "../xrEngine/Environment.h"
#include "../Include/xrRender/RenderVisual.h"
#include "../Include/xrRender/Kinematics.h"
#include "../xrEngine/bone.h"

#include <algorithm>

// Console settings of the Steam Audio renderer (src/xrSound/steam_audio.cpp), the game material lookup it needs
// for the level geometry, and the living things near the camera it keeps warm reflection emitters for.
namespace SteamAudio
{
namespace
{
bool ResolveMaterial(u16 index, SteamAudio::MaterialInfo& out)
{
	if (index >= GMLib.CountMaterial())
		return false;
	const SGameMtl* material = GMLib.GetMaterialByIdx(index);
	out.name = material->m_Name.c_str();
	out.passable = !!material->Flags.test(SGameMtl::flPassable);
	return true;
}
// Test-only values: never written to user.ltx.
class CCC_SteamAudioUnsaved : public CCC_Integer
{
public:
	CCC_SteamAudioUnsaved(LPCSTR N, int* value, int min, int max) : CCC_Integer(N, value, min, max) {}
	void Save(IWriter*) override {}
};

// Test only: stops Steam Audio whole, as a sound device switch does (SoundRender_CoreA.cpp); it starts again on the next
// sound update.
class CCC_SteamAudioRestart : public IConsole_Command
{
public:
	CCC_SteamAudioRestart(LPCSTR N) : IConsole_Command(N) { bEmptyArgsHandled = true; }
	void Execute(LPCSTR) override { SteamAudio::Shutdown(); }
	void Save(IWriter*) override {}
};

// A movable occluder for the acoustic scene: a door or gate (by its visual's name: the level's physics doors) or a
// vehicle. Its acoustic material comes from its bones' game materials (AddOccluderBoxes).
bool Occluder(CObject* o)
{
	if (!o->Visual())
		return false;
	if (smart_cast<CCar*>(o))
		return true;
	string_path name;
	xr_strcpy(name, o->cNameVisual().c_str() ? o->cNameVisual().c_str() : "");
	xr_strlwr(name);
	return strstr(name, "door") || strstr(name, "gate") || strstr(name, "dver") || strstr(name, "vorota");
}

// The boxes of a door, gate or vehicle under its current transform. A visual of several bones (a frame and a leaf)
// gives a box per bone but the root, each bone's box under the bone's pose, so the leaf swings and the opening stays
// clear; a visual of one bone (a leaf on its own) gives its bounds under the object's transform. Each box takes the
// acoustic material of its bone's game material; a visual without bones has none and is left out.
void AddOccluderBoxes(CObject* o, xr_vector<SteamAudio::DynamicBox>& out, bool log)
{
	IKinematics* k = PKinematics(o->Visual());
	const u16 bones = k ? k->LL_BoneCount() : 0;
	if (log)
		Msg("[STEAM-AUDIO] occluder %s visual=%s bones=%d", o->cName().c_str(), o->cNameVisual().c_str(), int(bones));
	if (bones == 0)
		return;
	const auto material = [k](u16 bone) { return SteamAudio::AcousticMaterialIndex(k->LL_GetData(bone).game_mtl_idx); };
	if (bones == 1)
	{
		out.push_back({ o, -1, o->XFORM(), o->Visual()->getVisData().box, material(0), false });
		return;
	}
	const u16 root = k->LL_GetBoneRoot();
	for (u16 b = 0; b < bones; ++b)
	{
		const Fobb& obb = k->LL_GetData(b).obb;
		if (log)
			Msg("[STEAM-AUDIO] occluder bone %d %s root=%d half=%.2f,%.2f,%.2f material=%d", int(b), k->LL_BoneName_dbg(b), int(b == root),
				obb.m_halfsize.x, obb.m_halfsize.y, obb.m_halfsize.z, material(b));
		if (b == root || obb.m_halfsize.x * obb.m_halfsize.y * obb.m_halfsize.z < 1e-4f)
			continue;
		Fmatrix local, bone;
		obb.xform_get(local);
		bone.mul_43(o->XFORM(), k->LL_GetTransform(b));
		Fmatrix world;
		world.mul_43(bone, local);
		Fbox bounds;
		bounds.set(Fvector().set(obb.m_halfsize).invert(), obb.m_halfsize);
		out.push_back({ o, int(b), world, bounds, material(b), false });
	}
}

// A few times a second with Steam Audio on: the living NPCs and creatures within kWarmRange of the camera, nearest
// first, at about chest height (their shots, steps and voices play from there); and the occluders. A door or gate stays
// in the scene from when it first comes within kOccluderRange until the level changes (a few hundred at most, and a
// door far off still blocks a long path); a vehicle comes in at kOccluderRange and goes beyond kVehicleLeave, so
// walking past one does not add and remove it.
constexpr float kWarmRange = 60.f;
constexpr float kOccluderRange = 40.f;
constexpr float kVehicleLeave = 58.f;
constexpr float kBodyRange = 25.f;
constexpr int kBodiesMax = 24;
// The nearest kWarmMax go to the renderer: the first few are kept warm, all give their facing for directivity.
constexpr int kWarmMax = 48;
constexpr int kDoorsMax = 256;
constexpr int kVehiclesMax = 32;
struct WarmTracker : public pureFrame
{
	u32 next = 0;
	Fvector last_eye{};
	bool eye_valid = false;
	const void* level = nullptr;
	xr_vector<u16> doors, vehicles; // object IDs
	xr_vector<u16> logged;
	xr_vector<CObject*> nearest;
	xr_vector<SteamAudio::WarmObject> warm;
	xr_vector<SteamAudio::DynamicBox> boxes;
	void _BCL OnFrame() override
	{
		// Refresh promptly after listener movement; a timer-only snapshot can miss an arriving NPC.
		const bool moved = SteamAudio::g_settings.enabled && g_pGameLevel && g_pGameLevel->bReady &&
			(!eye_valid || last_eye.distance_to_sqr(Device.vCameraPosition) > 1.f);
		if (Device.dwTimeGlobal < next && !moved && level == g_pGameLevel)
			return;
		next = Device.dwTimeGlobal + 300;
		warm.clear();
		boxes.clear();
		if (level != g_pGameLevel)
		{
			level = g_pGameLevel;
			eye_valid = false;
			doors.clear();
			vehicles.clear();
			logged.clear();
		}
		if (SteamAudio::g_settings.enabled && g_pGameLevel && g_pGameLevel->bReady)
		{
			const Fvector& eye = Device.vCameraPosition;
			last_eye = eye;
			eye_valid = true;
			nearest.clear();
			int bodies = 0;
			g_pGameLevel->ObjectSpace.GetNearest(nearest, eye, kWarmRange, nullptr);
			for (CObject* o : nearest)
			{
				if (o->Position().distance_to(eye) < kOccluderRange && Occluder(o))
				{
					xr_vector<u16>& set = smart_cast<CCar*>(o) ? vehicles : doors;
					const size_t cap = &set == &vehicles ? kVehiclesMax : kDoorsMax;
					if (std::find(set.begin(), set.end(), o->ID()) == set.end() && set.size() < cap)
						set.push_back(o->ID());
				}
				const CEntityAlive* alive = smart_cast<const CEntityAlive*>(o);
				if (!alive || !alive->g_Alive())
					continue;
				// Bodies near the listener stand in the way of other sounds, softly; the player's own does not.
				if (o != Level().CurrentEntity() && bodies < kBodiesMax && o->Visual() && o->Position().distance_to(eye) < kBodyRange && SteamAudio::g_settings.bodies)
				{
					boxes.push_back({ o, -2, o->XFORM(), o->Visual()->getVisData().box, -1, true });
					++bodies;
				}
				warm.push_back({ o, Fvector().add(o->Position(), Fvector().set(0.f, 1.4f, 0.f)), o->XFORM().k });
			}
			std::sort(warm.begin(), warm.end(),
				[&eye](const auto& a, const auto& b) { return a.position.distance_to_sqr(eye) < b.position.distance_to_sqr(eye); });
			if (warm.size() > kWarmMax)
				warm.resize(kWarmMax);
			const auto refresh = [&](xr_vector<u16>& set, float leave)
			{
				for (size_t i = set.size(); i-- > 0;)
				{
					CObject* o = Level().Objects.net_Find(set[i]);
					if (!o || o->getDestroy() || !Occluder(o) || o->Position().distance_to(eye) > leave)
					{
						set.erase(set.begin() + i);
						continue;
					}
					const bool log = SteamAudio::g_settings.stats && std::find(logged.begin(), logged.end(), set[i]) == logged.end();
					if (log)
						logged.push_back(set[i]);
					AddOccluderBoxes(o, boxes, log);
				}
			};
			refresh(doors, flt_max);
			refresh(vehicles, kVehicleLeave);
		}
		// The weather's wind, horizontal (wind_direction is a heading, radians).
		Fvector wind{};
		if (g_pGamePersistent && GamePersistent().Environment().CurrentEnv)
		{
			const CEnvDescriptor& env = *GamePersistent().Environment().CurrentEnv;
			wind.setHP(env.wind_direction, 0.f).mul(env.wind_velocity);
		}
		SteamAudio::SetWind(wind);
		SteamAudio::SetWarmObjects(warm.data(), int(warm.size()));
		SteamAudio::SetDynamicBoxes(boxes.data(), int(boxes.size()));
	}
};
WarmTracker g_warm_tracker;
} // namespace

void RegisterConsoleCommands()
{
	SteamAudio::SetMaterialResolver(ResolveMaterial);
	GunfireTails::Start();
	Device.seqFrame.Add(&g_warm_tracker, REG_PRIORITY_LOW);
	SteamAudio::Settings& s = SteamAudio::g_settings;
	CMD4(CCC_Integer, "snd_steam_audio", &s.enabled, 0, 1);
	CMD4(CCC_Integer, "snd_steam_audio_scope", &s.scope, 0, 2);
	CMD4(CCC_Integer, "snd_steam_audio_full_voices", &s.full_voices, 0, 40);
	CMD4(CCC_Float, "snd_steam_audio_body_send", &s.body_send, 0.f, 2.f);
	CMD4(CCC_Integer, "snd_steam_audio_doppler", &s.doppler, 0, 1);
	CMD4(CCC_Integer, "snd_steam_audio_propagation", &s.propagation, 0, 1);
	CMD4(CCC_Integer, "snd_steam_audio_outdoor", &s.outdoor, 0, 1);
	CMD4(CCC_Integer, "snd_steam_audio_near_field", &s.near_field, 0, 1);
	CMD4(CCC_Integer, "snd_steam_audio_bodies", &s.bodies, 0, 1);
	CMD4(CCC_Integer, "snd_steam_audio_echoes", &s.echoes, 0, 2);
	CMD3(CCC_String, "snd_steam_audio_hrtf", s.hrtf, sizeof(s.hrtf));
	CMD4(CCC_Integer, "snd_steam_audio_order", &s.order, 1, 2);
	CMD4(CCC_Integer, "snd_steam_audio_reflections", &s.reflections, 0, 1);
	CMD4(CCC_Integer, "snd_steam_audio_pathing", &s.pathing, 0, 1);
	CMD4(CCC_Float, "snd_steam_audio_direct_gain", &s.direct_gain, 0.f, 4.f);
	CMD4(CCC_Float, "snd_steam_audio_reflections_gain", &s.reflections_gain, 0.f, 4.f);
	CMD4(CCC_Float, "snd_steam_audio_pathing_gain", &s.pathing_gain, 0.f, 4.f);
	CMD4(CCC_Integer, "snd_steam_audio_rays", &s.rays, 256, 4096);
	CMD4(CCC_Integer, "snd_steam_audio_bounces", &s.bounces, 1, 256);
	CMD4(CCC_Float, "snd_steam_audio_duration", &s.duration, 0.1f, 1.5f);
	CMD4(CCC_Float, "snd_steam_audio_transition", &s.transition, 0.05f, 2.f);
	CMD4(CCC_Integer, "snd_steam_audio_keep_tails", &s.keep_tails, 0, 1);
	CMD4(CCC_Integer, "snd_steam_audio_workers", &s.workers, 1, 4);
	CMD4(CCC_Integer, "snd_steam_audio_queue", &s.queue, 2, 4);
	CMD4(CCC_Integer, "snd_steam_audio_flat_stock", &s.flat_stock, 0, 1);
	CMD4(CCC_Float, "snd_steam_audio_gunfire_gain", &s.gunfire_gain, 0.f, 16.f);
	CMD4(CCC_Float, "snd_steam_audio_indoor_room", &s.indoor_room, 0.f, 4.f);
	CMD4(CCC_Integer, "snd_indoor_tails", &GunfireTails::g_enabled, 0, 1);
	CMD4(CCC_Integer, "snd_npc_tails", &GunfireTails::g_npc_enabled, 0, 1);
	CMD4(CCC_Float, "snd_indoor_shot_boost", &GunfireTails::g_shot_boost_db, 0.f, 12.f);
	CMD4(CCC_Integer, "snd_steam_audio_occlusion_samples", &s.occlusion_samples, 1, 32);
	CMD4(CCC_Float, "snd_steam_audio_occlusion_radius", &s.occlusion_radius, 0.1f, 4.f);
	CMD4(CCC_Integer, "snd_steam_audio_baked_reverb", &s.baked_reverb, 0, 1);
	CMD4(CCC_Integer, "snd_steam_audio_stats", &s.stats, 0, 1);
	CMD4(CCC_SteamAudioUnsaved, "snd_steam_audio_debug", &s.debug, 0, 1);
	CMD4(CCC_SteamAudioUnsaved, "snd_steam_audio_dump", &s.dump, 0, 999);
	CMD4(CCC_SteamAudioUnsaved, "snd_steam_audio_loudspeaker", &s.loudspeaker, 0, 1);
	CMD4(CCC_SteamAudioUnsaved, "snd_steam_audio_status", &s.status, 0, 1 << 20);
	CMD1(CCC_SteamAudioRestart, "snd_steam_audio_restart");
}
} // namespace SteamAudio
