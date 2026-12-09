#pragma once

#include <cmath>

namespace Bodycam
{
struct MouseDelta
{
	double yaw = 0.;
	double pitch = 0.;
};

// Filter angular velocity once per frame, after sensitivity conversion. Integrate
// the exponential analytically so response time is in seconds, not frame counts.
// The remaining velocity carries the unapplied rotation into subsequent frames.
// A frame the filter did not step (a pause, focus loss, a mode transition) ends its history: input queued
// before it is dropped, input of the current frame is kept.
class MouseSmoothing
{
public:
	// Clears the filter; `frame` counts as stepped.
	void Reset(unsigned frame)
	{
		Reset();
		frame_ = frame;
	}
	void Add(double yaw, double pitch, unsigned frame)
	{
		Resync(frame);
		pending_.yaw += yaw;
		pending_.pitch += pitch;
	}
	// Once per frame: false (and no output) when this frame was stepped already.
	bool Step(unsigned frame, double dt, double response, MouseDelta& output)
	{
		if (frame == frame_)
			return false;
		Resync(frame);
		frame_ = frame;
		output = Step(dt, response);
		return true;
	}

private:
	void Reset()
	{
		pending_ = {};
		velocity_ = {};
	}
	void Resync(unsigned frame)
	{
		if (frame - frame_ > 1)
			Reset(frame - 1);
	}
	MouseDelta Step(double dt, double response)
	{
		const auto input = pending_;
		pending_ = {};
		if (!(dt > 0.) || !std::isfinite(dt))
		{
			Reset();
			return {};
		}
		// Zero response is a true bypass, with no residual rotation from the previous setting.
		if (!(response > 0.) || !std::isfinite(response))
		{
			Reset();
			return input;
		}
		const double blend = -std::expm1(-dt / response);
		return { Integrate(input.yaw, velocity_.yaw, dt, response, blend), Integrate(input.pitch, velocity_.pitch, dt, response, blend) };
	}
	static double Integrate(double input, double& velocity, double dt, double response, double blend)
	{
		const double target = input / dt;
		const double difference = velocity - target;
		const double output = input + difference * response * blend;
		velocity = target + difference * (1. - blend);
		return output;
	}
	MouseDelta pending_, velocity_;
	unsigned frame_ = unsigned(-1); // the last frame stepped
};
} // namespace Bodycam
