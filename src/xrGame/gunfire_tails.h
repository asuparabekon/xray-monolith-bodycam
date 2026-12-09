#pragma once
#include "HudSound.h"

// Recorded gunshot tails. The weapon sound packs layer a dry shot with a recorded tail ("reflector") per weapon
// class and echo layers, and ship an indoor take of most classes' tails. A tail layer gets its class's indoor take (or
// a borrowed class's, [gunfire_tails]), and each shot crossfades the two by how enclosed the listener is (rays
// against the level's static geometry). An NPC's shot has no tail layers of its own: it plays those of the weapon's
// player sounds at the muzzle, which Steam Audio places at the shooter. HudSound.cpp and WeaponMagazined.cpp reach it
// through the calls below.
namespace GunfireTails
{
extern int g_enabled; // snd_indoor_tails
extern int g_npc_enabled; // snd_npc_tails
extern float g_shot_boost_db; // snd_indoor_shot_boost: the player's shot and indoor tail when enclosed, dB
// After a layer variant is loaded: gives it its indoor take when it is an outdoor tail.
void OnLoad(HUD_SOUND_ITEM::SSnd& s, LPCSTR section, LPCSTR line, int type);
// Before the variant plays: starts a tail's indoor take, and returns the gain for the variant itself: a tail's outdoor
// share, an echo faded out indoors, the player's shot louder indoors, 1 for any other sound. range: the indoor take's
// distances (an NPC's tail); enclosure: where it plays (the shooter's for an NPC's tail), negative for the listener's.
float Play(const HUD_SOUND_ITEM& item, HUD_SOUND_ITEM::SSnd& s, const CObject* parent, u32 flags, const Fvector& position,
	float volume_mult, float frequency, float delay, Fvector2* range = nullptr, float enclosure = -1.f);
// Keeps Steam Audio told how far indoors the listener is, every frame (steam_audio_console.cpp starts it).
void Start();
// After an NPC's shot: the tail and echo layers of <shot>Actor (the weapon's player sounds), at the muzzle.
void PlayShooterTails(const HUD_SOUND_COLLECTION_LAYERED& sounds, LPCSTR shot, const Fvector& position, const CObject* parent);
} // namespace GunfireTails
