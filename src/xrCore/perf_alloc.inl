// Included once by xrMemory_subst_msvc.cpp; no dynamic allocation inside hooks.
#include "perf_alloc.h"
#include <mmsystem.h>
#include "perf_owner_table.h"
namespace perf_alloc_detail
{
using engine_table = owner_table<8>;
static engine_table engine;
}
#include "perf_heap.inl"
void perf_alloc_start()
{
	perf_alloc_detail::engine.enabled = !!strstr(Core.Params, "-perf_alloc_owners");
	perf_heap_hooks::start();
}
void perf_alloc_refresh()
{
	perf_heap_hooks::refresh();
	if (perf_heap_hooks::requested)
		Msg("[NATIVE-HEAP-COVERAGE] async=%u installed=%u", timeGetTime(), perf_heap_hooks::installed);
}
void perf_alloc_snapshot(const char* phase)
{
	perf_heap_snapshot(phase);
	using namespace perf_alloc_detail;
	if (!engine.enabled || engine.inside)
		return;
	engine.inside = true;
	static engine_table::row output[engine_table::groups];
	unsigned long long live, objects, missed;
	const size_t count = engine.collect(output, live, objects, missed);
	Msg("[ALLOC-OWNERS] phase=%s async=%u live=%llu count=%llu groups=%u dropped=%llu threshold=%u module=%p", phase, timeGetTime(), live,
		objects, unsigned(count), missed, unsigned(engine_table::minimum), GetModuleHandle(nullptr));
	for (size_t i = 0; i < (std::min)(count, size_t(64)); ++i)
	{
		const auto& r = output[i];
		const auto& g = r.value;
		Msg("[ALLOC-OWNER] phase=%s id=%u live=%llu count=%llu allocated=%llu freed=%llu stack=%p,%p,%p,%p,%p,%p,%p,%p", phase, r.id,
			g.live, g.count, g.allocated, g.freed, g.stack[0], g.stack[1], g.stack[2], g.stack[3], g.stack[4], g.stack[5], g.stack[6],
			g.stack[7]);
	}
	engine.inside = false;
}
