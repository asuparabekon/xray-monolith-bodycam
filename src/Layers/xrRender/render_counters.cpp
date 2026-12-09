#include "stdafx.h"
#pragma hdrstop

#include "render_counters.h"

int ps_r__svp_stats = 0; // per-viewport render stats overlay, 0 off, 1 compact table, 2 adds the per-section breakdown, 3 lean main view

svp_frame_counters svp_counters = {};
void (*svp_copy_timer_hook)(u32 cat, bool begin) = nullptr;

void svp_copy_begin(u32 cat, u32 bytes)
{
	if (ps_r__svp_stats == 0)
		return;
	++svp_counters.copies;
	const u32 kb = bytes >> 10;
	svp_counters.copy_kb += kb;
	if (cat < SVP_CP_COUNT)
		svp_counters.copy_kb_cat[cat] += kb;
	if (svp_copy_timer_hook)
		svp_copy_timer_hook(cat, true);
}

void svp_copy_end(u32 cat)
{
	if (ps_r__svp_stats == 0 || !svp_copy_timer_hook)
		return;
	svp_copy_timer_hook(cat, false);
}

// engine-wide render cost tallies for the fps audit overlay, defined here per the cross-module counter style
float svp_stats_join_ms = 0.f;
float svp_stats_present_ms = 0.f;
u32 svp_stats_detail_main_thread = 0;
u32 svp_stats_hom_main_thread = 0;
u32 svp_stats_hom_tested = 0;
u32 svp_stats_hom_rejected = 0;

u32 svp_stats_hom_engine = 0;
u32 svp_stats_hom_res_w = 0;
u32 svp_stats_hom_res_h = 0;
u32 svp_stats_hom_tris_in = 0;
u32 svp_stats_hom_tris_emitted = 0;
u32 svp_stats_hom_render_us = 0;
std::atomic<u64> svp_stats_hom_test_ticks = 0;
u32 svp_stats_moc_ret = 0;
u32 svp_stats_moc_fill_pct = 0;

u32 svp_stats_hom_terr_cells = 0;
u32 svp_stats_hom_terr_emitted = 0;
u32 svp_stats_hom_terr_capped = 0;
