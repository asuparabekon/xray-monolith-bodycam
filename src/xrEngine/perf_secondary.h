#pragma once
#include "../xrCore/perf_capture.h"
namespace perf_capture
{
enum secondary_stage
{
	RAIN,
	PARTICLES,
	POST_TRANSFORMS,
	BONES,
	HUD,
	SOUND_DISPATCH,
	SCHEDULER,
	PARALLEL,
	FRAME_MT,
	LUA_GC,
	SECONDARY_COUNT
};
// Each slot has one writer. Main resets before launching work and reads only
// after secondary_tasks.wait(); stages may overlap, so do not sum them.
extern float secondary_ms[SECONDARY_COUNT];
class secondary_timer
{
	bool active_;
	secondary_stage stage_;
	CTimer timer_;

public:
	explicit secondary_timer(secondary_stage stage) : active_(enabled()), stage_(stage)
	{
		if (active_)
			timer_.Start();
	}
	~secondary_timer()
	{
		if (active_)
			secondary_ms[stage_] = timer_.GetElapsed_ms_f();
	}
};
}
