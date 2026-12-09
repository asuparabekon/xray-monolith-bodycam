#pragma once
#include "perf_capture.h"

namespace perf_character
{
struct counters
{
	unsigned calls[4]{};
	double ms[4]{};
	bool active = false;
};
inline counters& current()
{
	static thread_local counters value;
	return value;
}
// Aggregate tiny profile-initialization operations instead of logging 5,000 rows.
class part
{
	bool active_;
	unsigned slot_;
	CTimer timer_;

public:
	explicit part(unsigned slot) : active_(perf_capture::enabled() && current().active), slot_(slot)
	{
		if (active_)
			timer_.Start();
	}
	~part()
	{
		if (active_)
		{
			++current().calls[slot_];
			current().ms[slot_] += timer_.GetElapsed_ms_f();
		}
	}
};
class scan
{
	bool active_;
	const char* name_;
	counters previous_;

public:
	explicit scan(const char* name) : active_(perf_capture::enabled()), name_(name)
	{
		if (active_)
		{
			previous_ = current();
			current() = counters{};
			current().active = true;
		}
	}
	~scan()
	{
		if (!active_)
			return;
		const counters measured = current();
		current() = previous_;
		if (measured.ms[0] >= 5.)
			Msg("[PERF-CHARACTER] class=%s loads=%u load_ms=%.6f xml_lookups=%u xml_ms=%.6f lua_bridges=%u "
				"lua_bridge_ms=%.6f lua_calls=%u lua_call_ms=%.6f",
				name_, measured.calls[0], measured.ms[0], measured.calls[1], measured.ms[1], measured.calls[2], measured.ms[2],
				measured.calls[3], measured.ms[3]);
	}
};
}
