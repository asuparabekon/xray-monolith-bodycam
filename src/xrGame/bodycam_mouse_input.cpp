#if !defined(BODYCAM_STANDALONE)
#include "stdafx.h"
#endif
#include "bodycam_mouse_input.h"
#include "bodycam_simulation.h"

namespace Bodycam
{
void ResetMouseAim(MouseAimState& state, float yaw, float pitch)
{
	state = MouseAimState();
	state.yaw = NormalizeAngle(yaw);
	state.pitch = NormalizeAngle(pitch);
	state.initialized = true;
}

void AddMouseAimDelta(MouseAimState& state, float yaw_delta, float pitch_delta)
{
	state.pending_yaw += yaw_delta;
	state.pending_pitch += pitch_delta;
}

void RebaseMouseAim(MouseAimState& state, float yaw_delta, float pitch_delta)
{
	if (!state.initialized)
		return;

	state.yaw = NormalizeAngle(state.yaw + yaw_delta);
	state.pitch = NormalizeAngle(state.pitch + pitch_delta);
}

MouseAim ResolveMouseAim(MouseAimState& state, float camera_yaw, float camera_pitch)
{
	if (!state.initialized)
		ResetMouseAim(state, camera_yaw, camera_pitch);

	state.yaw = NormalizeAngle(state.yaw + state.pending_yaw);
	state.pitch = NormalizeAngle(state.pitch + state.pending_pitch);
	state.pending_yaw = 0.f;
	state.pending_pitch = 0.f;
	return { state.yaw, state.pitch };
}
} // namespace Bodycam
