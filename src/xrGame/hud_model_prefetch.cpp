#include "pch_script.h"
#include "hud_model_prefetch.h"
#include "../xrCore/perf_slow_event.h"

namespace
{
concurrency::task_group s_tasks;
}

LPCSTR hud_model_of(const shared_str& item_section)
{
	if (!item_section.size() || !pSettings->line_exist(item_section, "hud"))
		return nullptr;
	LPCSTR hud = pSettings->r_string(item_section, "hud");
	return pSettings->section_exist(hud) && pSettings->line_exist(hud, "item_visual") ? pSettings->r_string(hud, "item_visual") : nullptr;
}

void hud_model_load(LPCSTR visual)
{
	PERF_SCOPE("hud_model_prefetch", visual);
	const bool hud = ::Render->hud_loading;
	::Render->hud_loading = true; // attachable_hud_item::load creates HUD models with HUD shaders
	::Render->models_PrefetchOne(visual, false);
	::Render->hud_loading = hud;
}

void hud_model_prefetch_async(const shared_str& item_section)
{
	if (LPCSTR visual = hud_model_of(item_section))
	{
		const xr_string name = visual;
		s_tasks.run([name] { hud_model_load(name.c_str()); });
	}
}

void hud_model_prefetch_wait()
{
	s_tasks.wait();
}
