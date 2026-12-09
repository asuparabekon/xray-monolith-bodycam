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

// x yaw, y pitch, radians.
struct AimState
{
	bool active = false;
	Classic::HandlingSpring aim, short_by;
};

// Moves the aim after the engine's head and returns it. The aim trails the head with the settle spring, as
// Camera Decoupling's gun trails the camera, and never turns faster than max_speed (rad/s), so it is never
// closer to the target than the engine's own head. It also stays short of the head by turn_error times the
// head's remaining turn to its target; that shortfall follows with the same spring, so the error is largest
// during and right after a turn and decays over the settle time once the head has arrived.
inline Classic::Vec3 UpdateAim(
	AimState& state, Classic::Vec3 head, Classic::Vec3 target, double settle_time, double turn_error, double max_speed, double dt)
{
	if (!state.active)
	{
		state.active = true;
		state.aim = { head, {} };
		state.short_by = {};
	}
	const double rate = kSettleTimeConstants / std::max(settle_time, kMinSettleTime);
	// The head unwrapped next to the aim, so a turn through +-pi takes the short way.
	const Classic::Vec3 at{ state.aim.value.x + WrapRadians(head.x - state.aim.value.x),
		state.aim.value.y + WrapRadians(head.y - state.aim.value.y), 0 };
	const Classic::Vec3 remaining{ WrapRadians(target.x - head.x), WrapRadians(target.y - head.y), 0 };
	Classic::Follow(state.short_by, Classic::Scale(remaining, turn_error), rate, dt);
	const Classic::Vec3 from = state.aim.value;
	Classic::Follow(state.aim, Classic::Sub(at, state.short_by.value), rate, dt);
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
