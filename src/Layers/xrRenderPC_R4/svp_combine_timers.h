#pragma once
#include "../../xrCore/perf_slow_event.h"
#include "svp_stats.h"

namespace svp_stats
{
// Combine sub timers run on the main pass only, so the scope pass never splits the bucket;
// -perf_pip_subtimers times the scope pass instead (diagnostic). The pass that is not timed logs its slow
// sections while the perf capture runs.
class combine_timers
{
	const bool timed_;
	const bool trace_;
	CTimer timers_[SEC_COUNT];

	static bool times_this_pass()
	{
		static const bool pip_sub = strstr(Core.Params, "-perf_pip_subtimers") != nullptr;
		return Device.m_SecondViewport.m_render_pass_is_svp == pip_sub;
	}

public:
	combine_timers() : timed_(times_this_pass()), trace_(perf_capture::enabled() && !timed_) {}

	void begin(section_e section)
	{
		if (timed_)
			section_begin(section);
		if (trace_)
			timers_[section].Start();
	}

	void end(section_e section)
	{
		if (timed_)
			section_end(section);
		if (!trace_)
			return;
		const float ms = timers_[section].GetElapsed_ms_f();
		static unsigned count = 0;
		if (ms >= 5.f && count++ < 50000)
			Msg("[PERF-PIP-COMBINE] frame=%u async=%u section=%u cpu_ms=%.6f", Device.dwFrame, Device.TimerAsync_MMT(),
				unsigned(section), ms);
	}
};
}
