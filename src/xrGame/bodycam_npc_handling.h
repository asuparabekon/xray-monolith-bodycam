#pragma once
// NPC handling (F9): NPCs follow the Classic rules (aim settle, raise and ADS time, recoil,
// movement-linked spread, reaction delay); NpcSettings in bodycam_settings.h.
// Every engine hook is `if (Bodycam::NpcHandlingActive()) ...`, so with the feature off the engine
// runs as before. The [F9-NPC] probe logs every NPC shot, hit and target change while
// bodycam_npc_probe is 1 (off by default, not saved).
class CAI_Stalker;
class CWeapon;
struct SHit;
namespace MonsterSpace
{
struct SBoneRotation;
}

namespace Bodycam
{
// The NPC feature switch (npc_enable).
bool NpcHandlingActive();
// CSightManager::Exec_Look, after the head turns: the per-frame rules (timers, aim settle, recoil recovery,
// movement-linked spread). head_speed is the turn speed the engine used (rad/s). The resulting aim offset stays in
// the rule state; the engine's head is left as the engine turned it.
void NpcAimEnd(CAI_Stalker& npc, const MonsterSpace::SBoneRotation& head, float head_speed, float dt);
// True while the settle aim drives the NPC's shot and pose (aim settle on, strength above 0).
bool NpcAimSettled(const CAI_Stalker& npc);
// The aim offset (head yaw and pitch, radians) on top of the engine's head; false when there is none.
bool NpcAimOffset(const CAI_Stalker& npc, float& yaw, float& pitch);
// Turns a direction by the aim offset: CAI_Stalker::g_fireParams (the shot and the line-of-fire check) and CSightManager
// (the aim pose).
void NpcAimDirection(const CAI_Stalker& npc, Fvector& direction);
// CStalkerActionCombatBase::fire: false while reaction, raise or sprint exit holds fire.
bool NpcMayFire(CAI_Stalker& npc);
// CAI_Stalker::on_weapon_shot_start: true when the NPC recoil takes the shot, so the engine's
// weapon_shot_effector must not kick it as well.
bool NpcShot(CAI_Stalker& npc, CWeapon& weapon);
// CAI_Stalker::GetWeaponAccuracy, before the script hook: the spread (radians) with the movement-linked share.
float NpcAccuracy(const CAI_Stalker& npc, float base);
// CAI_Stalker::net_Destroy.
void NpcForget(u16 id);

extern int g_npc_probe;
inline bool NpcProbeEnabled()
{
	return g_npc_probe != 0;
}
// Per frame for each live stalker: target changes, turn history, run and reload ends.
void NpcProbeFrame(CAI_Stalker& npc);
// Before the bullets of one shot leave: direction before dispersion, the dispersion (radians),
// and the id the first bullet will take; its pellets take the ids after it.
void NpcProbeShot(CWeapon& weapon, const Fvector& position, const Fvector& direction, float dispersion, u32 first_bullet, int pellets);
// A stalker takes a hit.
void NpcProbeHit(const CAI_Stalker& victim, const SHit& hit);
} // namespace Bodycam
