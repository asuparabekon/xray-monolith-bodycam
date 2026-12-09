#pragma once
// Arm Inverse Kinematics chain, engine independent: the spring the shoulders follow the camera with,
// the soft reach that keeps a nearly straight arm from locking, and the clavicle turn that makes up
// the rest.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

namespace BodycamReference
{
// Second-order response: frequency (Hz), damping (1 settles without overshoot, below 1 overshoots
// and settles), response (0 eases in behind the target, 1 moves with it at once).
struct ArmSpringTuning
{
	double frequency = 4;
	double damping = .7;
	double response = 0;
};

// A spring set by feel: settle_seconds is about how long it takes to come to rest, bounce 0..100 how
// much it overshoots on the way (0 none). Tension scales how fast it answers.
inline ArmSpringTuning ArmSpringFromFeel(double settle_seconds, double bounce_percent, double tension = 1, double response = 0)
{
	constexpr double kTwoPi = 6.28318530717958647692;
	// Natural periods (radians) to settle within about 2 %: 4 / damping when bouncy, 5.83 without overshoot.
	constexpr double kSettleCritical = 5.83;
	const double damping = 1 - .006 * std::clamp(bounce_percent, 0., 100.);
	const double periods = std::max(4 / damping, kSettleCritical);
	return { periods / (kTwoPi * std::max(settle_seconds, .01)) * tension, damping, response };
}

constexpr double kArmSpringMinFrequency = .2;
constexpr double kArmSpringMaxFrequency = 30;
constexpr double kArmSpringStep = 1. / 240.; // The integration step: the same feel at any frame rate.
constexpr double kArmSpringMaxFrame = .1; // A longer frame (a hitch, a load) integrates as this long.
constexpr double kArmSpringNoSpeedLimit = std::numeric_limits<double>::infinity();

// A value of N components that follows its target as a damped spring. The target moves in a straight
// line across the frame, so a frame split into several steps sees no jump.
template <std::size_t N>
class ArmSpring
{
public:
	using Value = std::array<double, N>;

	void Reset(const Value& target)
	{
		value_ = target;
		previous_target_ = target;
		velocity_ = {};
		started_ = true;
	}

	// max_speed caps the speed (units per second) of the whole value, so no single frame can jump.
	const Value& Update(const Value& target, const ArmSpringTuning& tuning, double seconds, double max_speed = kArmSpringNoSpeedLimit)
	{
		if (!started_)
			Reset(target);
		seconds = std::clamp(seconds, 0., kArmSpringMaxFrame);
		if (seconds <= 0)
			return value_;
		const double frequency = std::clamp(tuning.frequency, kArmSpringMinFrequency, kArmSpringMaxFrequency);
		const double damping = std::max(tuning.damping, 0.);
		const double omega = 2 * kPi * frequency;
		const double k1 = 2 * damping / omega;
		const double k3 = tuning.response * damping / omega;
		const int steps = std::max(1, int(std::ceil(seconds / kArmSpringStep)));
		const double step = seconds / steps;
		// The smallest stiffness term the explicit step stays stable with.
		const double k2 = std::max({ 1 / (omega * omega), step * step / 2 + step * k1 / 2, step * k1 });
		Value target_velocity;
		for (std::size_t i = 0; i < N; ++i)
			target_velocity[i] = (target[i] - previous_target_[i]) / seconds;
		for (int s = 1; s <= steps; ++s)
		{
			const double along = double(s) / steps;
			for (std::size_t i = 0; i < N; ++i)
			{
				const double x = previous_target_[i] + (target[i] - previous_target_[i]) * along;
				value_[i] += step * velocity_[i];
				velocity_[i] += step * (x + k3 * target_velocity[i] - value_[i] - k1 * velocity_[i]) / k2;
			}
			LimitSpeed(max_speed);
		}
		previous_target_ = target;
		return value_;
	}

	const Value& value() const { return value_; }
	const Value& velocity() const { return velocity_; }

private:
	static constexpr double kPi = 3.14159265358979323846;

	void LimitSpeed(double max_speed)
	{
		if (!(max_speed < kArmSpringNoSpeedLimit))
			return;
		double square = 0;
		for (double v : velocity_)
			square += v * v;
		const double speed = std::sqrt(square);
		if (speed <= max_speed || speed <= 0)
			return;
		for (double& v : velocity_)
			v *= max_speed / speed;
	}

	Value value_{};
	Value velocity_{};
	Value previous_target_{};
	bool started_ = false;
};

// The shoulder-to-hand distance the arm takes for a wanted one: the wanted distance up to
// full - softness, then easing toward full without reaching it, so the elbow straightens smoothly
// instead of locking. The caller moves the shoulder by the rest. Softness 0 is the hard clamp.
inline double ArmSoftReach(double wanted, double full, double softness)
{
	wanted = std::max(wanted, 0.);
	softness = std::clamp(softness, 0., full);
	const double start = full - softness;
	if (softness <= 0 || wanted <= start)
		return std::min(wanted, full);
	return start + softness * (1 - std::exp(-(wanted - start) / softness));
}

// The clavicle turn (radians, at most max_angle) that carries a shoulder at clavicle_length from
// the clavicle pivot the given distance toward the hand; gain is the sine of the angle between the
// clavicle and the shoulder-to-hand line (how much of the turn moves the shoulder toward the hand).
inline double ArmShrugAngle(double shortfall, double clavicle_length, double gain, double max_angle)
{
	const double lever = clavicle_length * gain;
	if (shortfall <= 0 || lever <= 1e-6 || max_angle <= 0)
		return 0;
	return std::min(shortfall / lever, max_angle);
}
} // namespace BodycamReference
