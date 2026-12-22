#pragma once

#include "bodycam_camera_rig.h"
#include "bodycam_simulation.h"
#include "bodycam_reference/motion_mode.h"
#include "bodycam_reference/regrip_actions.h"
#include "../xrPhysics/bodycam_movement_physics.h"

namespace Bodycam
{
// Each feature owns one settings struct with its own enable flag. The
// simulation features live in SimulationSettings (bodycam_simulation.h), the
// camera features in bodycam_camera_rig.h.

struct RegripSettings
{
	bool enable = true;
	float intensity[4] = { .52f, .3f, .55f, .54f };
	// Chance per action, in regrip_actions.inc order.
	BodycamReference::RegripActionSettings actions{ { { true, 1.f }, { true, .3f }, { true, 1.f }, { true, .4f }, { true, .6f },
		{ true, .65f }, { true, .5f } } };
};

struct RecoilSettings
{
	bool enable = true;
	float hip = .2f;
	float ads = .45f;
	// Fire Impulse strength kept while Reference recoil owns the gun kick.
	float fire_impulse_share = .5f;
};

// Two independent arm handling features.
struct HandlingSettings
{
	bool directional_weapon_inertia = true; // The elbows settle after mouse movement.
	bool movement_linked_handling = true; // The weapon moves with acceleration, stops and footsteps.
};

// The gun's step bob through the sprint start; the enable flag is the
// Sprint Transition's (sim.sprint.enable).
struct SprintStartSettings
{
	float gun_bob = 0.15f; // 0..1; 1 is the strong end.
};

struct MovementInertiaSettings
{
	bool enable = true;
	bool disable_ads = true;
	float accel_time = 0.42f; // Seconds to reach the target speed.
	float decel_time = 0.38f;
	float turn_response = 0.55f; // Extra time for a reversal, as a share of the time.
	float stop_response = 0.45f; // Scale on the time of a full stop.
	float sprint_speed_scale = 1.f; // Divides the acceleration time while sprinting.
};

struct MouseSmoothingSettings
{
	bool enable = true;
	float time_ms = 30.5f; // Low-pass response time; zero bypasses smoothing.
};

// NPCs follow the Classic rules (bodycam_npc_handling.*). Under match_player a rule takes the player
// feature's settings while that feature is on, else its own value here. Percent values are 0..100 (200).
struct NpcSettings
{
	bool enable = true;
	bool match_player = true;
	float strength = 100.f; // %, scales every time and error; 0 leaves the engine's own NPC aim.
	float rank_scale = 50.f; // %, a novice gets 1 + scale times the times and errors, a legend 1 - scale / 2.
	bool aim_settle = true;
	float aim_settle_time = .45f; // Seconds to within 5 % of a turn, with no turn error.
	float turn_error = 15.f; // %, share of a turn the aim starts short of; decays over the settle time.
	bool raise = true; // Raise and ADS time; the weapon's own aim blend time.
	float sprint_exit_time = .48f; // Seconds.
	bool recoil = true;
	float recoil_strength = 30.f; // %
	bool movement_spread = true;
	bool reaction = true;
	float reaction_time = .25f; // Seconds before the first aimed shot at a new target.
};

struct ReferenceFeatureSettings
{
	bool movement = true;
	bool camera_shake = true;
	bool weapon_sway = true;
	bool stress = true;
	bool sight_regrip = true;
};

struct RuntimeConfig
{
	ReferenceFeatureSettings reference;
	// Classic features.
	SimulationSettings sim; // Sprint sway, lowering, fire impulse, arm IK.
	CameraDecouplingSettings camera;
	HeadMotionSettings head;
	FootstepCameraSettings footstep;
	RegripSettings regrip;
	RecoilSettings recoil;
	HandlingSettings handling;
	MouseSmoothingSettings mouse_smoothing;
	MovementInertiaSettings movement_inertia;
	BodycamMovementPhysics::Settings movement_physics; // read by the character controller in xrPhysics
	SprintStartSettings sprint_start;
	NpcSettings npc;
};

struct FloatBinding
{
	LPCSTR name;
	LPCSTR console_name;
	float* value;
	float default_value;
	float min_value;
	float max_value;
};

struct BoolBinding
{
	LPCSTR name;
	LPCSTR console_name;
	bool* value;
	bool default_value;
	// The engine's console reads integers; this mirrors value for it.
	int console_value;
};

// Authoritative neutral Reference weapon positions in camera-relative metres.
// +X right, +Y up, +Z forward. Scope variants keep their own section keys.
struct ReferenceWeaponPosition
{
	Fvector hip{};
	Fvector ads{};
};
const ReferenceWeaponPosition& GetReferenceWeaponPosition(LPCSTR section);
// Sets the baseline a weapon's Reference binding supplies. Saved positions and
// manual previews win over it. Until a baseline exists only the saved endpoints
// are set and the others read as zero: check HasReferenceWeaponPositionBaseline first.
bool SeedReferenceWeaponPosition(LPCSTR section, const ReferenceWeaponPosition& baseline);
const ReferenceWeaponPosition& GetReferenceWeaponPositionBaseline(LPCSTR section);
bool HasReferenceWeaponPositionBaseline(LPCSTR section);
bool RestoreReferenceWeaponPosition(LPCSTR section); // Preview only; Save persists.
bool SetReferenceWeaponPosition(LPCSTR section, bool ads, const Fvector& metres);
bool SaveReferenceWeaponPosition(LPCSTR section);

RuntimeConfig& GetConfig();
BodycamReference::MotionSelection& GetMotionSelection();
// Requests a motion mode (0 Classic, 1 Reference) and keeps bodycam_motion_mode's value equal to it;
// request modes through here rather than GetMotionSelection().Request.
bool RequestMotionMode(int mode);
int* MotionModeConsoleValue();
// The motion mode in effect this frame.
bool ClassicActive();
// The local actor's movement input this frame, for Movement Physics.
BodycamMovementPhysics::Input MovementInput();
bool ReferenceActive();
// Reference is active and moves the actor at its own gait speeds.
bool ReferenceMovementActive();
const FloatBinding* GetFloatBindings(u32& count);
BoolBinding* GetBoolBindings(u32& count);
void DumpConfigBindings();
bool FootstepCameraEnabled();
// One toggle: the sprint start presentation and the sprint camera sway.
bool SprintTransitionEnabled();
// The Sprint Transition's gun step bob.
bool SprintBobEnabled();
bool AnyEffectEnabled();
// 0 off, 1 balanced, 2 the shipped defaults.
constexpr int kDefaultPreset = 2;
void ApplyPreset(int preset);
bool GetFloat(LPCSTR name, float& value);
bool SetFloat(LPCSTR name, float value);
bool GetBool(LPCSTR name, bool& value);
bool SetBool(LPCSTR name, bool value);
// The Reticle Editor's inspection magnification of scene and HUD projection; 1 = off.
float ReticleInspectZoom();
} // namespace Bodycam
