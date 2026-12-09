#pragma once
#include "constants.h"
#include "control.h"

namespace BodycamReference
{
// Look input per second is divided by this to give the yaw and pitch rates.
constexpr double kLookRateScale = 50;
Rotation InterpolateControlRotation(Rotation current, Rotation target, double delta, double speed);
struct CameraInput
{
	Rotation control;
	double worldDelta = 0;
	double lookX = 0;
	double lookY = 0;
	double moveX = 0;
	double speedCm = 0;
	bool aiming = false;
	bool leaningPressed = false;
	int rotationMode = 2;
};
// The displayed camera's lag and the control smoothing. Classic follow tunes
// them; Reference keeps these values.
struct CameraMotionTuning
{
	// The camera lag speed rises from cameraLagSlowSpeed to cameraLagFastSpeed with the summed absolute rates.
	double cameraLagSlowSpeed = 2;
	double cameraLagFastSpeed = 16;
	double cameraLagRate = 5;
	double controlSmoothSpeed = 25;
};
struct CameraState
{
	Rotation smoothControl, armsEndpoint, cameraEndpoint;
	double yaw = 0;
	double pitch = 0;
	double displayRoll = 0;
	double finalYaw = 0;
	double finalPitch = 0;
	double finalRoll = 0;
	double currentLeanRoll = 0;
	double roll = 0;
	double leanTarget = 0;
	double leanAlpha = 0;
	double yawRate = 0;
	double pitchRate = 0;
	double armsLagSpeed = 20;
	double lagSpeed = 1;
};
class CameraMotion
{
public:
	const CameraState& Update(const CameraInput& input);
	void SetTuning(const CameraMotionTuning& tuning) { tuning_ = tuning; }
	const CameraState& State() const { return state_; }
	void Reset() { state_ = {}; }
	void SeedControl(Rotation control)
	{
		state_ = {};
		state_.smoothControl = state_.armsEndpoint = state_.cameraEndpoint = control;
		state_.yaw = control.yaw * kPi / 180;
		state_.pitch = control.pitch * kPi / 180;
		state_.finalYaw = state_.yaw;
		state_.finalPitch = state_.pitch;
		state_.roll = state_.displayRoll = state_.finalRoll = control.roll;
	}

private:
	CameraState state_;
	CameraMotionTuning tuning_;
};
}
