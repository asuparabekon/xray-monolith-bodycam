#pragma once
// The look input alone: the sum of the mouse deltas handed to the camera,
// started from the camera's aim. Mouse speed is its frame-to-frame
// difference. Recoil, script cameras and other camera motion are not look
// input and never enter it; it is not kept equal to the camera's aim.

namespace Bodycam
{
struct MouseAimState
{
	float yaw = 0.f;
	float pitch = 0.f;
	float pending_yaw = 0.f;
	float pending_pitch = 0.f;
	bool initialized = false;
};

struct MouseAim
{
	float yaw = 0.f;
	float pitch = 0.f;
};

void ResetMouseAim(MouseAimState& state, float yaw, float pitch);
void AddMouseAimDelta(MouseAimState& state, float yaw_delta, float pitch_delta);
void RebaseMouseAim(MouseAimState& state, float yaw_delta, float pitch_delta);
// The camera's aim starts the sum when the state has not been reset yet.
MouseAim ResolveMouseAim(MouseAimState& state, float camera_yaw, float camera_pitch);
} // namespace Bodycam
