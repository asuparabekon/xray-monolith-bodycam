#include "stdafx.h"
#include "bodycam_npc_handling.h"
#include "bodycam_npc_rules.h"
#include "bodycam_reference_assets.h"
#include "bodycam_reference_host.h"
#include "bodycam_reference/control.h"
#include "bodycam_reference/recoil_asset.h"
#include "bodycam_settings.h"
#include "bodycam_smoothing.h"
#include "ai/stalker/ai_stalker.h"
#include "character_rank.h"
#include "CharacterPhysicsSupport.h"
#include "detail_path_manager.h"
#include "enemy_manager.h"
#include "Hit.h"
#include "inventory.h"
#include "memory_manager.h"
#include "PHMovementControl.h"
#include "sight_action.h"
#include "sight_manager.h"
#include "visual_memory_manager.h"
#include "stalker_combat_planner.h"
#include "stalker_decision_space.h"
#include "stalker_movement_manager_smart_cover.h"
#include "stalker_planner.h"
#include "weapon.h"
#include "../Include/xrRender/Kinematics.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>

// The engine's "head is on the enemy" angle (stalker_combat_action_base.cpp, ai_aim_fire_angle).
extern float g_ai_aim_fire_angle;

namespace Bodycam
{
namespace
{
// Gun movement of Movement-linked handling turns into spread over this lever (metres).
constexpr double kSpreadLever = .5;
// The head's turn rate adds the angle it turns in this time to the spread (seconds); tune from the probe.
constexpr float kTurnSpreadTime = .02f;

// [F9-NPC] probe history.
constexpr u32 kSamples = 16;
struct Sample
{
	u32 time;
	float head_yaw, head_pitch, body_yaw;
};
struct ProbeState
{
	u32 reported = 0; // The acquisition (NpcState::acquired) the probe last reported.
	bool fire_wanted = false; // The fire gate was asked about this enemy (ev=want_fire).
	bool held = false; // Whether the fire gate last held (ev=path).
	u32 run_end = 0, last_shot = 0, burst = 0; // run_end: running on a path, sprinting or not.
	bool first_shot = false, first_hit = false;
	int pending = -1; // the movement path not completed, last frame (ev=path)
	int action = -2; // the combat planner's action, last frame (ev=action)
	Sample ring[kSamples];
	u32 next = 0, count = 0;
};

// One per NPC, from its first rule or probe update until CAI_Stalker::net_Destroy (NpcForget).
struct NpcState
{
	u16 enemy = u16(-1);
	u32 acquired = 0, sprint_end = 0, reload_end = 0;
	// The engine's head angles after its turn, and the aim offset the rules add to them (shot and pose only).
	bool head_known = false;
	float engine_yaw = 0.f, engine_pitch = 0.f, offset_yaw = 0.f, offset_pitch = 0.f;
	float turn_rate = 0.f; // rad/s
	bool aim_settled = false; // The settle aim drives the shot and pose this frame (aim settle on, strength above 0).
	u32 aim_frame = 0; // Frame of the last aim update.
	// The selected enemy's bearing from the eye last frame (head angles, radians), for the aim's target motion.
	u16 bearing_enemy = u16(-1);
	float bearing_yaw = 0.f, bearing_pitch = 0.f;
	NpcRules::AimState aim;
	BodycamReference::ControllerRecoil recoil;
	Classic::HandlingState handling;
	float handling_spread = 0.f; // radians
	float kick = 0.f; // recoil pitch on the aim (degrees, up; probe: kick)
	ProbeState probe;
};

xr_map<u16, NpcState> g_npcs;
// Last frame npc_enable was seen off; an aim last updated before it is stale. Atomic: NpcHandlingActive also runs on
// the scheduler thread (g_fireParams), so it only stamps the frame and the main thread's NpcAimEnd does the reset.
std::atomic<u32> g_disabled_frame{ 0 };

// Seconds since a recorded time; a time that never happened is long ago.
float SecondsSince(u32 now, u32 time)
{
	return time ? float(now - time) / 1000.f : flt_max;
}

// A rule under Match player takes the player feature's settings while that feature is on.
bool MatchPlayer(bool player_feature)
{
	return GetConfig().npc.match_player && player_feature;
}

float RankScale(const CAI_Stalker& npc)
{
	const NpcSettings& settings = GetConfig().npc;
	const int top = CHARACTER_RANK::GetMaxIndex();
	const double fraction = top > 0 ? double(npc.CharacterInfo().Rank().index()) / double(top) : 0.;
	return float(NpcRules::RuleScale(settings.strength / 100., settings.rank_scale / 100., fraction));
}

// Camera Decoupling's hip follow reaches 5 % of a step in ln 20 / rate. A follow speed of 0 would freeze the aim.
float AimSettleTime()
{
	const RuntimeConfig& config = GetConfig();
	const float rate = FollowRate(config.camera.hip.follow_speed, config.camera.hip.follow_damping);
	return MatchPlayer(config.camera.enable) && rate > 0.f ? std::log(20.f) / rate : config.npc.aim_settle_time;
}

float SprintExitTime()
{
	const RuntimeConfig& config = GetConfig();
	return MatchPlayer(config.sim.sprint.enable) ? config.sim.sprint.exit_time : config.npc.sprint_exit_time;
}

float RecoilStrength(bool aiming)
{
	const RuntimeConfig& config = GetConfig();
	return MatchPlayer(config.recoil.enable) ? (aiming ? config.recoil.ads : config.recoil.hip) : config.npc.recoil_strength / 100.f;
}

// The controller recoil of the character recoil asset the Classic recoil loads, read once.
const BodycamReference::ControllerRecoilConfig* RecoilConfig()
{
	static std::optional<BodycamReference::ControllerRecoilConfig> config;
	static bool attempted = false;
	if (!attempted)
	{
		attempted = true;
		try
		{
			config = BodycamReference::LoadRecoilSetup(
				BodycamReference::ReadEngineReferencePacket(
					BodycamReference::ReadEngineReferenceSetting(BodycamReference::kCharacterSection, "recoil")))
						 .controller;
		}
		catch (const std::exception& e)
		{
			Msg("! [F9-NPC] NPC recoil unavailable: %s", e.what());
		}
	}
	return config ? &*config : nullptr;
}

CWeapon* ActiveWeapon(CAI_Stalker& npc)
{
	return smart_cast<CWeapon*>(npc.inventory().ActiveItem());
}

// Sprinting is running without the weapon raised (not the danger state); a combat run can still fire, like the
// player's hip fire while running.
bool Sprinting(CAI_Stalker& npc)
{
	auto& movement = npc.movement();
	return movement.movement_type() == MonsterSpace::eMovementTypeRun && movement.mental_state() != MonsterSpace::eMentalStateDanger &&
		!movement.path_completed();
}

// The facts the rules and the probe share. Idempotent within a moment, so both may call it each frame.
void Observe(CAI_Stalker& npc, NpcState& state, u32 now)
{
	if (Sprinting(npc))
		state.sprint_end = now;
	const CWeapon* weapon = ActiveWeapon(npc);
	if (weapon && weapon->GetState() == CWeapon::eReload)
		state.reload_end = now;
	const CEntityAlive* enemy = npc.memory().enemy().selected();
	const u16 enemy_id = enemy ? enemy->ID() : u16(-1);
	if (enemy_id != state.enemy)
	{
		state.enemy = enemy_id;
		state.acquired = now;
		state.probe.fire_wanted = false;
	}
}
} // namespace

bool NpcHandlingActive()
{
	const bool enabled = GetConfig().npc.enable;
	if (!enabled)
		g_disabled_frame.store(Device.dwFrame, std::memory_order_relaxed);
	return enabled;
}

void NpcAimEnd(CAI_Stalker& npc, const MonsterSpace::SBoneRotation& head, float head_speed, float dt)
{
	const u32 now = Device.dwTimeGlobal;
	NpcState& state = g_npcs[npc.ID()];
	const NpcSettings& settings = GetConfig().npc;

	Observe(npc, state, now);
	CWeapon* weapon = ActiveWeapon(npc);
	if (state.aim_frame <= g_disabled_frame.load(std::memory_order_relaxed))
	{
		// First update since npc_enable was switched back on (or ever).
		state.aim = {};
		state.bearing_enemy = u16(-1);
	}
	state.aim_frame = Device.dwFrame;
	// The head's own move since last frame.
	const Classic::Vec3 head_moved{ state.head_known ? angle_normalize_signed(head.current.yaw - state.engine_yaw) : 0.,
		state.head_known ? angle_normalize_signed(head.current.pitch - state.engine_pitch) : 0., 0 };
	if (dt > 0.f && state.head_known)
	{
		const float yaw_turn = angle_difference(head.current.yaw, state.engine_yaw);
		const float pitch_turn = angle_difference(head.current.pitch, state.engine_pitch);
		state.turn_rate = _sqrt(yaw_turn * yaw_turn + pitch_turn * pitch_turn) / dt;
	}
	state.head_known = true;
	state.engine_yaw = head.current.yaw;
	state.engine_pitch = head.current.pitch;

	const float scale = RankScale(npc);
	float yaw = head.current.yaw, pitch = head.current.pitch;
	// Aim settle: the aim turns to the head's target with the settle spring, capped by the head's speed, in place
	// of the engine's fine-aim approach (select_speed), so a fast engine lock-on cannot reach the shot. With an enemy
	// it aims at the head's target; without one it follows the head itself, carried by the head's own move, so an
	// idle NPC's aim is its head (look as stock) and after the enemy is lost the offset eases back to 0 with the
	// spring, never cut. The aim is never restarted at the head when an enemy is (re)selected: that would take the
	// engine's lock-on with it.
	state.aim_settled = false;
	if (settings.aim_settle && scale > 0.f)
	{
		const CEntityAlive* enemy = npc.memory().enemy().selected();
		Classic::Vec3 target{ head.current.yaw, head.current.pitch, 0 }, motion = head_moved;
		double turn_error = 0.;
		if (enemy)
		{
			target = { head.target.yaw, head.target.pitch, 0 };
			turn_error = settings.turn_error / 100.f * scale;
			motion = {};
			// The enemy's bearing change seen from the eye (its movement and the NPC's), while the head target is on
			// it and the NPC sees it: the bearing moves every frame, while the head target follows the AI's memory
			// of the enemy in steps. A hidden enemy's true position never moves the aim.
			Fvector centre, line;
			enemy->Center(centre);
			float h, p;
			line.sub(centre, npc.eye_matrix.c).getHP(h, p);
			const float yaw = -h, pitch = -p;
			if (state.bearing_enemy == enemy->ID() && angle_difference(yaw, head.target.yaw) <= g_ai_aim_fire_angle &&
				npc.memory().visual().visible_now(enemy))
				motion = { angle_normalize_signed(yaw - state.bearing_yaw), angle_normalize_signed(pitch - state.bearing_pitch), 0 };
			state.bearing_yaw = yaw;
			state.bearing_pitch = pitch;
		}
		state.bearing_enemy = enemy ? enemy->ID() : u16(-1);
		const Classic::Vec3 aim = NpcRules::UpdateAim(state.aim, { head.current.yaw, head.current.pitch, 0 }, target, motion,
			AimSettleTime() * scale, turn_error, head_speed, dt);
		state.aim_settled = true;
		yaw = float(aim.x);
		pitch = float(aim.y);
	}
	else
	{
		state.aim = {};
		state.bearing_enemy = u16(-1);
	}

	// Recoil: the controller recoil the Classic player recoil computes and drops moves the NPC's aim. The NPC
	// pulls against it at the rate the recoil itself recovers after a burst (the asset's damping), over the rank
	// factor, so rank sets how well it holds a burst on the target.
	if (state.recoil.State().firingActive && !(weapon && weapon->GetState() == CWeapon::eFire))
		state.recoil.Stop();
	if (dt > 0.f)
	{
		const BodycamReference::ControllerRecoilConfig* config = RecoilConfig();
		NpcRules::UpdateRecoil(state.recoil, config && scale > 0.f ? config->damping / scale : 0., dt);
	}
	state.kick = 0.f;
	if (settings.recoil)
	{
		const std::array<double, 2> left = NpcRules::RecoilLeft(state.recoil.State());
		const BodycamReference::Rotation kick = BodycamReference::ControllerDeltas(left[0], left[1]);
		// Library yaw is the head yaw; library pitch is up, head pitch is down (both degrees there).
		yaw += deg2rad(float(kick.yaw));
		pitch -= deg2rad(float(kick.pitch));
		state.kick = float(kick.pitch);
	}

	// Movement-linked spread: the handling spring on the NPC's measured velocity.
	if (settings.movement_spread && dt > 0.f)
	{
		Classic::HandlingInput input;
		input.dt = dt;
		input.enabled = true;
		const Fvector& velocity = npc.character_physics_support()->movement()->GetVelocity();
		input.world_velocity = { velocity.x, velocity.y, velocity.z };
		state.handling_spread = float(Classic::Length(Classic::Update(state.handling, input)) / kSpreadLever);
	}

	// The offset stays in the rule state: the engine's head, which vision, sight targets and the body turn read,
	// stays stock. NpcAimDirection adds it where the shot and the aim pose are produced.
	state.offset_yaw = angle_normalize_signed(yaw - head.current.yaw);
	state.offset_pitch = angle_normalize_signed(pitch - head.current.pitch);
}

bool NpcAimSettled(const CAI_Stalker& npc)
{
	const auto found = g_npcs.find(npc.ID());
	return found != g_npcs.end() && found->second.aim_settled;
}

bool NpcAimOffset(const CAI_Stalker& npc, float& yaw, float& pitch)
{
	const auto found = g_npcs.find(npc.ID());
	if (found == g_npcs.end())
		return false;
	yaw = found->second.offset_yaw;
	pitch = found->second.offset_pitch;
	return yaw != 0.f || pitch != 0.f;
}

void NpcAimDirection(const CAI_Stalker& npc, Fvector& direction)
{
	float yaw, pitch;
	if (!NpcAimOffset(npc, yaw, pitch))
		return;
	// Directions take the head angles negated (setHP(-yaw, -pitch)).
	float h, p;
	direction.getHP(h, p);
	const float length = direction.magnitude();
	direction.setHP(h - yaw, p - pitch).mul(length);
}

bool NpcMayFire(CAI_Stalker& npc)
{
	const auto found = g_npcs.find(npc.ID());
	if (found == g_npcs.end())
		return true;
	NpcState& state = found->second;
	const NpcSettings& settings = GetConfig().npc;
	const u32 now = Device.dwTimeGlobal;
	const float scale = RankScale(npc);
	float after_acquire = 0.f;
	bool held = false;
	if (settings.reaction)
		after_acquire += settings.reaction_time * scale;
	if (settings.raise)
	{
		const CWeapon* weapon = ActiveWeapon(npc);
		const float raise = weapon ? weapon->GetAimBlendTime() * scale : 0.f;
		after_acquire += raise;
		// A sprinting NPC keeps its run end at now, so it holds fire until it has stopped sprinting this long.
		held = SecondsSince(now, state.reload_end) < raise || SecondsSince(now, state.sprint_end) < raise + SprintExitTime() * scale;
	}
	held = held || SecondsSince(now, state.acquired) < after_acquire;
	// The gate is a floor from acquisition; the probe logs when the engine first asks to fire at this enemy, so a
	// run shows whether the engine's own delay already covers reaction and raise.
	if (NpcProbeEnabled() && !state.probe.fire_wanted && state.acquired)
	{
		state.probe.fire_wanted = true;
		Msg("[F9-NPC] ev=want_fire t=%u npc=%u enemy=%u ms=%u held=%d", now, npc.ID(), state.enemy, now - state.acquired, held ? 1 : 0);
	}
	state.probe.held = held;
	return !held;
}

bool NpcShot(CAI_Stalker& npc, CWeapon& weapon)
{
	if (!GetConfig().npc.recoil)
		return false;
	const BodycamReference::ControllerRecoilConfig* config = RecoilConfig();
	const float scale = RankScale(npc);
	if (!config || !(scale > 0.f))
		return false;
	const bool aiming = npc.zoom_state();
	// The same per-weapon gun recoil scale the Classic recoil latches per shot.
	const float strength = RecoilStrength(aiming) * scale *
		float(BodycamReference::BuildRecoilPolicy(BodycamReference::EngineRecoilMetadata(weapon)).GunPoseScale(aiming));
	BodycamReference::ControllerRecoilConfig shot = *config;
	shot.scale = { shot.scale[0] * strength, shot.scale[1] * strength };
	NpcState& state = g_npcs[npc.ID()];
	state.recoil.Configure(shot);
	state.recoil.Fire({ ::Random.randF(0.f, 1.f), ::Random.randF(0.f, 1.f) });
	return true;
}

float NpcAccuracy(const CAI_Stalker& npc, float base)
{
	if (!GetConfig().npc.movement_spread)
		return base;
	const auto found = g_npcs.find(npc.ID());
	if (found == g_npcs.end())
		return base;
	const NpcState& state = found->second;
	return base + RankScale(npc) * (state.handling_spread + state.turn_rate * kTurnSpreadTime);
}

void NpcForget(u16 id)
{
	g_npcs.erase(id);
}

int g_npc_probe = 0;

namespace
{
constexpr u32 kSampleStepMs = 20; // 16 samples 20 ms apart reach back past the turn-rate window.
constexpr u32 kRateWindowMs = 250;
constexpr u32 kBurstGapMs = 400; // A shot this soon after the last continues the burst.

// Milliseconds since a recorded time; -1 when it never happened.
int Since(u32 now, u32 time)
{
	return time ? int(now - time) : -1;
}

// The combat planner's current action (StalkerDecisionSpace operator id), -1 outside the engine's combat planner.
int CombatAction(CAI_Stalker& npc)
{
	CStalkerPlanner& brain = npc.brain();
	if (!brain.initialized() || brain.current_action_id() != StalkerDecisionSpace::eWorldOperatorCombatPlanner)
		return -1;
	const auto* combat = smart_cast<CStalkerCombatPlanner*>(&brain.current_action());
	return combat && combat->initialized() ? int(combat->current_action_id()) : -1;
}

LPCSTR StanceName(u32 body)
{
	return body == MonsterSpace::eBodyStateCrouch ? "crouch" : "stand";
}

LPCSTR MoveName(u32 type)
{
	return type == MonsterSpace::eMovementTypeWalk ? "walk" : type == MonsterSpace::eMovementTypeRun ? "run" : "stand";
}

// The point stalkers aim at on a person (the sight manager's head bone), else the centre.
Fvector TargetPoint(const CObject& target)
{
	Fvector point;
	target.Center(point);
	if (IKinematics* kinematics = smart_cast<IKinematics*>(target.Visual()))
	{
		const u16 head = kinematics->LL_BoneID("bip01_head");
		if (head != BI_NONE)
			kinematics->LL_GetBoneWorldPosition(head, target.XFORM(), point);
	}
	return point;
}

// Angle in degrees between a direction and the line from `from` to `to`.
float AngleTo(const Fvector& direction, const Fvector& from, const Fvector& to)
{
	Fvector line;
	line.sub(to, from).normalize_safe();
	Fvector d = direction;
	d.normalize_safe();
	return rad2deg(acosf(clampr(d.dotproduct(line), -1.f, 1.f)));
}

// Head (yaw and pitch) and body (yaw) turn rates in degrees per second over the last 250 ms.
void TurnRates(const ProbeState& track, CAI_Stalker& npc, u32 now, float& head, float& body)
{
	head = body = 0.f;
	const Sample* from = nullptr;
	for (u32 i = 0; i < track.count; ++i)
	{
		from = &track.ring[(track.next + kSamples - 1 - i) % kSamples];
		if (now - from->time >= kRateWindowMs)
			break;
	}
	if (!from || from->time == now)
		return;
	const float seconds = float(now - from->time) / 1000.f;
	const auto& movement = npc.movement();
	const float yaw = angle_difference(movement.m_head.current.yaw, from->head_yaw);
	const float pitch = angle_difference(movement.m_head.current.pitch, from->head_pitch);
	head = rad2deg(_sqrt(yaw * yaw + pitch * pitch)) / seconds;
	body = rad2deg(angle_difference(movement.m_body.current.yaw, from->body_yaw)) / seconds;
}
} // namespace

void NpcProbeFrame(CAI_Stalker& npc)
{
	const u32 now = Device.dwTimeGlobal;
	NpcState& state = g_npcs[npc.ID()];
	ProbeState& track = state.probe;
	Observe(npc, state, now);

	auto& movement = npc.movement();
	if (movement.movement_type() == MonsterSpace::eMovementTypeRun && !movement.path_completed())
		track.run_end = now;
	const CWeapon* weapon = ActiveWeapon(npc);
	// A change of the path state moves a standing NPC between GetWeaponAccuracy's spread branches.
	const int pending = movement.path_completed() ? 0 : 1;
	// The combat action decides the movement (GetReadyToKill walks to cover, KillEnemy and HoldPosition stand).
	const int action = CombatAction(npc);
	if (action != track.action && track.action != -2)
		Msg("[F9-NPC] ev=action t=%u npc=%u from=%d to=%d pending=%d stance=%s move=%s reload=%d", now, npc.ID(), track.action, action,
			pending, StanceName(movement.body_state()), MoveName(movement.movement_type()), Since(now, state.reload_end));
	track.action = action;
	if (pending != track.pending && track.pending >= 0)
	{
		const Fvector& velocity = npc.character_physics_support()->movement()->GetVelocity();
		Msg("[F9-NPC] ev=path t=%u npc=%u pending=%d cur=%.3f phys=%.3f stance=%s move=%s hold=%d wpn_state=%d "
			"reload=%d held=%d act=%d",
			now, npc.ID(), pending, npc.m_fCurSpeed, std::hypot(velocity.x, velocity.z),
			StanceName(movement.body_state()), MoveName(movement.movement_type()), npc.movement_hold() ? 1 : 0,
			weapon ? int(weapon->GetState()) : -1, Since(now, state.reload_end), track.held ? 1 : 0,
			action);
	}
	track.pending = pending;
	if (!track.count || now - track.ring[(track.next + kSamples - 1) % kSamples].time >= kSampleStepMs)
	{
		track.ring[track.next] = { now, movement.m_head.current.yaw, movement.m_head.current.pitch, movement.m_body.current.yaw };
		track.next = (track.next + 1) % kSamples;
		track.count = std::min(track.count + 1, kSamples);
	}

	if (state.acquired == track.reported)
		return;
	track.reported = state.acquired;
	track.first_shot = track.first_hit = false;
	track.burst = 0;
	if (state.enemy == u16(-1))
	{
		Msg("[F9-NPC] ev=lost t=%u npc=%u", now, npc.ID());
		return;
	}
	Fvector look;
	look.setHP(-movement.m_head.current.yaw, -movement.m_head.current.pitch);
	const Fvector eye = npc.eye_matrix.c;
	const CEntityAlive* enemy = npc.memory().enemy().selected();
	Msg("[F9-NPC] ev=acquire t=%u npc=%u rank=%d enemy=%u dist=%.2f turn=%.2f", now, npc.ID(), npc.Rank(), state.enemy,
		eye.distance_to(TargetPoint(*enemy)), AngleTo(look, eye, TargetPoint(*enemy)));
}

void NpcProbeShot(CWeapon& weapon, const Fvector& position, const Fvector& direction, float dispersion, u32 first_bullet, int pellets)
{
	CAI_Stalker* npc = weapon.H_Parent() ? weapon.H_Parent()->cast_stalker() : nullptr;
	if (!npc)
		return;
	const u32 now = Device.dwTimeGlobal;
	NpcState& state = g_npcs[npc->ID()];
	ProbeState& track = state.probe;
	track.burst = track.last_shot && now - track.last_shot < kBurstGapMs ? track.burst + 1 : 1;
	track.last_shot = now;

	const CEntityAlive* enemy = npc->memory().enemy().selected();
	float distance = -1.f, error = -1.f, error_yaw = -1.f, error_pitch = 0.f, centre_error = -1.f;
	if (enemy)
	{
		const Fvector head = TargetPoint(*enemy);
		Fvector centre;
		enemy->Center(centre);
		distance = position.distance_to(head);
		error = AngleTo(direction, position, head);
		centre_error = AngleTo(direction, position, centre);
		Fvector line;
		line.sub(head, position);
		float aim_yaw, aim_pitch, line_yaw, line_pitch;
		direction.getHP(aim_yaw, aim_pitch);
		line.getHP(line_yaw, line_pitch);
		error_yaw = rad2deg(angle_difference(aim_yaw, line_yaw));
		error_pitch = rad2deg(aim_pitch - line_pitch); // Positive aims above the head.
	}
	float head_rate, body_rate;
	TurnRates(track, *npc, now, head_rate, body_rate);
	auto& movement = npc->movement();
	// The NPC recoil the shot carries (g_fireParams adds the rules' aim offset, NpcAimDirection).
	const float kick = state.kick;
	// The engine head's remaining turn to its target, and the rules' aim offset on top of the head (degrees).
	const float to_yaw = rad2deg(angle_normalize_signed(movement.m_head.target.yaw - movement.m_head.current.yaw));
	const float to_pitch = rad2deg(angle_normalize_signed(movement.m_head.target.pitch - movement.m_head.current.pitch));
	float offset_yaw = 0.f, offset_pitch = 0.f;
	NpcAimOffset(*npc, offset_yaw, offset_pitch);
	Msg("[F9-NPC] ev=shot t=%u npc=%u rank=%d wpn=%s enemy=%d dist=%.2f err=%.3f eyaw=%.3f epitch=%.3f cerr=%.3f "
		"disp=%.4f own=%.4f speed=%.2f head_rate=%.1f body_rate=%.1f acq=%d run=%d reload=%d burst=%u bid=%u pellets=%d "
		"stance=%s move=%s zoom=%d scale=%.3f sprint=%d kick=%.3f pending=%d cur=%.2f tyaw=%.3f tpitch=%.3f oyaw=%.3f opitch=%.3f "
		"sight=%d",
		now, npc->ID(), npc->Rank(), weapon.cNameSect().c_str(), enemy ? int(enemy->ID()) : -1, distance, error, error_yaw, error_pitch,
		centre_error, rad2deg(dispersion), rad2deg(npc->GetWeaponAccuracy()), movement.speed(npc->character_physics_support()->movement()),
		head_rate, body_rate, Since(now, state.acquired), Since(now, track.run_end), Since(now, state.reload_end), track.burst,
		first_bullet, pellets, StanceName(movement.body_state()), MoveName(movement.movement_type()), npc->zoom_state() ? 1 : 0,
		RankScale(*npc), Since(now, state.sprint_end), kick, movement.path_completed() ? 0 : 1, npc->m_fCurSpeed, to_yaw, to_pitch,
		rad2deg(offset_yaw), rad2deg(offset_pitch), int(npc->sight().current_action().sight_type()));
	if (enemy && enemy->ID() == state.enemy && !track.first_shot)
	{
		track.first_shot = true;
		Msg("[F9-NPC] ev=first_shot t=%u npc=%u enemy=%u ms=%d", now, npc->ID(), state.enemy, Since(now, state.acquired));
	}
}

void NpcProbeHit(const CAI_Stalker& victim, const SHit& hit)
{
	if (hit.hit_type != ALife::eHitTypeFireWound)
		return;
	const u32 now = Device.dwTimeGlobal;
	Msg("[F9-NPC] ev=hit t=%u victim=%u who=%u bid=%u bone=%u", now, victim.ID(), hit.whoID, hit.BulletID, hit.boneID);
	const auto shooter = g_npcs.find(hit.whoID);
	if (shooter == g_npcs.end() || shooter->second.enemy != victim.ID() || shooter->second.probe.first_hit)
		return;
	shooter->second.probe.first_hit = true;
	Msg("[F9-NPC] ev=first_hit t=%u npc=%u enemy=%u ms=%d", now, hit.whoID, victim.ID(), Since(now, shooter->second.acquired));
}
} // namespace Bodycam
