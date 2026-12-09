#pragma once
#include "perf_capture.h"
#include <atomic>
#include <mmsystem.h>

namespace perf_capture
{
// Every scope's time, before the logging threshold, when the engine installs a sink (perf trace frame breakdown).
XRCORE_API extern void (*scope_sink)(const char* kind, float ms);

// Sparse, thread-safe [PERF-SLOW] log events for targeted attribution. The name is
// not copied: it must stay valid until the scope ends (hold a shared_str for object names).

// Events shorter than this are not logged. -perf_slow_ms N lowers it for attribution runs (0 = all).
inline float threshold_ms()
{
	static const float value = [] {
		const char* arg = strstr(Core.Params, "-perf_slow_ms ");
		return arg ? float(atof(arg + sizeof("-perf_slow_ms ") - 1)) : 5.f;
	}();
	return value;
}

class slow_event
{
	bool active_;
	CTimer timer_;
	const char* kind_;
	const char* name_;
	unsigned id_;

public:
	slow_event(const char* kind, const char* name, unsigned id = 0) : active_(enabled()), kind_(kind), name_(name), id_(id)
	{
		if (active_)
			timer_.Start();
	}
	~slow_event()
	{
		if (!active_)
			return;
		const float elapsed = timer_.GetElapsed_ms_f();
		if (scope_sink)
			scope_sink(kind_, elapsed);
		if (elapsed < threshold_ms())
			return;
		static std::atomic<unsigned> count{ 0 };
		const unsigned index = count.fetch_add(1, std::memory_order_relaxed);
		// Attribution runs (-perf_slow_ms below the default) log every load event across several loads.
		const unsigned limit = threshold_ms() < 5.f ? 2000000 : 50000;
		if (index >= limit)
		{
			if (index == limit)
				Msg("! [PERF-SLOW] record limit reached; later slow events omitted");
			return;
		}
		Msg("[PERF-SLOW] async=%u thread=%u kind=%s id=%u ms=%.6f name=%s", timeGetTime(), GetCurrentThreadId(), kind_, id_, elapsed,
			name_ ? name_ : "");
	}
};
}

// Times the rest of the enclosing block: PERF_SCOPE(kind, name[, id]). Keeps engine hooks to one token.
#define PERF_SCOPE_JOIN2(a, b) a##b
#define PERF_SCOPE_JOIN(a, b) PERF_SCOPE_JOIN2(a, b)
#define PERF_SCOPE(...) perf_capture::slow_event PERF_SCOPE_JOIN(perf_scope_, __LINE__)(__VA_ARGS__)
