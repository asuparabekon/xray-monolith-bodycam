#pragma once
// Engine-free math of the NPC rules (F9, bodycam_npc_handling.cpp): the rank scale, the aim settle and the
// recoil control. The aim uses the critically damped spring of Movement-linked handling (classic_handling.h).
#include "classic_handling.h"
#include "bodycam_reference/recoil_controller.h"

#include <algorithm>
#include <cmath>

namespace Bodycam
{
namespace NpcRules
{
// A critically damped spring is within 5 % of a step after this many time constants: (1 + x) e^-x = 0.05.
constexpr double kSettleTimeConstants = 4.7439;
// The shortest settle time; strength 0 would otherwise divide by zero.
constexpr double kMinSettleTime = 1e-3;
constexpr double kTwoPi = 6.283185307179586;

// Factor on every NPC time and error: strength (1 = 100 %) times the rank share. A novice (fraction 0)
// gets 1 + rank_scale, a legend (fraction 1) 1 - rank_scale / 2.
inline double RuleScale(double strength, double rank_scale, double rank_fraction)
{
	return strength * (1 + rank_scale - 1.5 * rank_scale * std::clamp(rank_fraction, 0., 1.));
}

inline double WrapRadians(double angle)
{
	return std::remainder(angle, kTwoPi);
}

// x yaw, y pitch, radians. target: the head target last frame.
struct AimState
{
	bool active = false;
	Classic::Vec3 target;
	Classic::HandlingSpring aim, short_by;
};

// Moves the aim toward the engine's head target and returns it; it replaces the engine's fine-aim slowdown
// (select_speed) for the shot and the pose.
// - `motion` is how far the target itself moved this frame (the enemy's bearing change seen from the eye, continuous
//   even when the head target follows it in steps): the aim moves with it, so a moving target is tracked without
//   lag. It is capped at the head speed, so a jumpy bearing (an enemy right above) cannot fling the aim.
// - The rest of the target's move is a turn: the aim turns with the settle spring, as Camera Decoupling's gun follows
//   the camera, and with no turn error comes within 5 % of a turn in settle_time. A turn also puts the aim short of
//   the target by turn_error of it; the shortfall decays with the same spring, so it is largest right after a turn
//   and gone about a settle time later (at 15 %, within 5 % of the turn after 1.2 settle times). The shortfall comes
//   from the target alone, never from the aim, so the aim converges for any turn_error; above 1 it would turn the
//   aim away from the target, so it is capped there (the aim then waits for the shortfall to decay).
// The aim never turns faster than max_speed (rad/s, the head's own turn speed), so it is never closer to the target
// than a head turning at full speed without fine-aim. `start` is where the aim begins (its first turn is from there).
inline Classic::Vec3 UpdateAim(AimState& state, Classic::Vec3 start, Classic::Vec3 target, Classic::Vec3 motion,
	double settle_time, double turn_error, double max_speed, double dt)
{
	if (!state.active)
	{
		state.active = true;
		state.aim = { start, {} };
		state.target = start;
		state.short_by = {};
	}
	const double rate = kSettleTimeConstants / std::max(settle_time, kMinSettleTime);
	const double share = std::clamp(turn_error, 0., 1.);
	// Angles unwrapped next to the aim, so a turn through +-pi takes the short way.
	motion = { WrapRadians(motion.x), WrapRadians(motion.y), 0 };
	const double motion_by = Classic::Length(motion);
	if (motion_by > max_speed * dt)
		motion = Classic::Scale(motion, max_speed * dt / motion_by);
	const Classic::Vec3 moved{ WrapRadians(target.x - state.target.x), WrapRadians(target.y - state.target.y), 0 };
	state.target = target;
	state.short_by.value = Classic::Add(state.short_by.value, Classic::Scale(Classic::Sub(moved, motion), share));
	Classic::Follow(state.short_by, {}, rate, dt);
	const Classic::Vec3 from = state.aim.value;
	state.aim.value = Classic::Add(from, motion);
	const Classic::Vec3 remaining{ WrapRadians(target.x - state.aim.value.x), WrapRadians(target.y - state.aim.value.y), 0 };
	Classic::Follow(state.aim, Classic::Add(state.aim.value, Classic::Sub(remaining, state.short_by.value)), rate, dt);
	const double step = Classic::Length(Classic::Sub(state.aim.value, from));
	const double cap = max_speed * dt;
	if (step > cap)
	{
		state.aim.value = Classic::Add(from, Classic::Scale(Classic::Sub(state.aim.value, from), cap / step));
		state.aim.velocity = Classic::Limit(state.aim.velocity, max_speed);
	}
	state.aim.value.x = WrapRadians(state.aim.value.x);
	return state.aim.value;
}

// Advances the recoil one frame with the NPC's recoil control: during a burst the NPC pulls against the kick as a
// player pulls the mouse. Its correction goes into the controller as mouse input and closes on the opposite of the
// kick at `rate` (1/s; 0: none), so a climbing burst levels off at about the climb per second / rate above the aim.
// The kick moves first, so a shot fired since the last frame is already corrected for this frame's dt. The
// controller's Stop folds the correction into the kick (the asset's compensation is 1), so the recovery after the
// burst returns only what the correction left.
inline void UpdateRecoil(BodycamReference::ControllerRecoil& recoil, double rate, double dt)
{
	recoil.Update(dt);
	const BodycamReference::ControllerRecoilState& s = recoil.State();
	const double pull = 1 - std::exp(-rate * dt);
	// Mouse x turns the aim as the kick's horizontal axis does; mouse y is the kick's vertical axis reversed.
	recoil.AccumulateMouse((-s.current[0] - s.inputCompensation[0]) * pull, (s.current[1] - s.inputCompensation[1]) * pull);
}

// The kick left on the aim (horizontal, vertical; the controller's units): during a burst, the kick less the
// correction so far.
inline std::array<double, 2> RecoilLeft(const BodycamReference::ControllerRecoilState& s)
{
	if (!s.firingActive)
		return s.current;
	return { s.current[0] + s.inputCompensation[0], s.current[1] - s.inputCompensation[1] };
}
} // namespace NpcRules
} // namespace Bodycam
