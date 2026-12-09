#pragma once

namespace Bodycam
{
// Seconds. USB mice report at 125 Hz or faster (the USB HID default polling rate), so look input arrives at
// least this often while the mouse moves.
constexpr float kSlowestLookInputInterval = 1.f / 125.f;

// Whether the camera has stopped on one axis, for the HUD items' strafe and inertia returns.
// A stop is a fact of the look input, decided by time: when the frame rate is higher than the mouse's report
// rate, frames without a new mouse sample leave the angle unchanged while the camera keeps turning. The
// camera has stopped once the angle stayed unchanged for longer than one missed report
// (2 * kSlowestLookInputInterval) and, at low frame rates, for more than one frame (a turn whose rate
// crosses zero leaves one frame unchanged). Repeated calls in a frame agree.
class CameraStop
{
public:
	bool Update(float magnitude, unsigned frame, float seconds)
	{
		if (magnitude != 0.f)
		{
			moving_frame_ = frame;
			moving_seconds_ = seconds;
		}
		return frame - moving_frame_ > 1 && seconds - moving_seconds_ > 2.f * kSlowestLookInputInterval;
	}

private:
	unsigned moving_frame_ = 0;
	float moving_seconds_ = 0.f;
};

struct CameraStops
{
	bool yaw, pitch;
};

// One state per axis for the one actor camera, shared by every HUD item (weapon, PDA, device), so all
// items agree within a frame and an item that was hidden picks up the camera's motion when it returns.
// `frame` and `seconds`: Device.dwFrame and Device.fTimeGlobal.
inline CameraStops UpdateCameraStops(float yaw_magnitude, float pitch_magnitude, unsigned frame, float seconds)
{
	static CameraStop yaw, pitch;
	return { yaw.Update(yaw_magnitude, frame, seconds), pitch.Update(pitch_magnitude, frame, seconds) };
}
} // namespace Bodycam
