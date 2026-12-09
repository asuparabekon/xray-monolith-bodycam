#ifndef render_countersH
#define render_countersH
#pragma once
#include <atomic>

// Frame-cost counters of the whole renderer, shown by the stats overlay (svp_stats) and the fps audit

extern ECORE_API int ps_r__svp_stats; // per-viewport render stats overlay (0 off, 1 compact, 2 breakdown, 3 lean main view)

// tracked copy categories, hist is the closed temporal publishes, tail the back-copies, scene the alias
// publishes, pass the volumetric sss and scope position publishes the other three never counted
enum svp_copy_cat_e
{
	SVP_CP_HIST = 0,
	SVP_CP_TAIL,
	SVP_CP_SCENE,
	SVP_CP_PASS,
	SVP_CP_COUNT
};
// brackets one tracked full-frame copy, self-gated so it costs an int compare when the overlay is off
extern ECORE_API void svp_copy_begin(u32 cat, u32 bytes);
extern ECORE_API void svp_copy_end(u32 cat);
// gpu timer hook, the r4 stats module installs it, null on the renderers without a query pool
extern ECORE_API void (*svp_copy_timer_hook)(u32 cat, bool begin);

// late fps audit timings, written after frame_end (join_ms by xrEngine) and reset per frame
extern ECORE_API float svp_stats_join_ms; // secondary task join wait, ms, this frame
// sun sub timer ids, order matches SEC_SUN_SMAP through SEC_SUN_SVP
enum
{
	SUN_SUB_SMAP = 0,
	SUN_SUB_GRASS,
	SUN_SUB_MINMAX,
	SUN_SUB_ACCUM,
	SUN_SUB_VOL,
	SUN_SUB_SVP
};
extern void svp_stats_sun_sub_begin(u32 sub);
extern void svp_stats_sun_sub_end(u32 sub);
extern ECORE_API float svp_stats_present_ms; // swapchain Present wall clock, ms, this frame

// per-frame overlay counters, zeroed whole in svp_stats frame_begin and published whole in frame_end
struct svp_frame_counters
{
	u32 ssa_culled; // svp small-object cull tally, incremented in r__dsgraph_render
	u32 cull_reject; // svp off-cone frustum-reject tally, incremented in r__dsgraph_render
	u32 cull_reject_ident; // svp identity-matrix sorted world statics the cone rejects, incremented in svp_cull_reject
	u32 lights_mirrored; // svp lights the cone cull mirrors into the scope, incremented in lights_render
	u32 lights_skipped; // svp lights the cone cull drops, incremented in lights_render
	u32 taa_stamp; // successful raw taa skip mask draws
	u32 nvg_split; // svp nvg tube split fires, incremented in phase_combine
	u32 lod_scale; // svp lod scale armed frames, incremented in svp_set_lod_scale
	u32 hud_cull_reject; // svp hud drain cone rejects, incremented in svp_hud_latch
	u32 reflex_capture; // svp hybrid reflex draws
	u32 distort_guard; // svp distort guard stamps, incremented in phase_combine
	u32 nvg_sky; // svp nvg sky lum remaps, incremented in phase_combine
	u32 disc_latch; // svp adaptive-res disc latch moves, incremented in phase_3DSSReticle
	u32 fwd_keep; // svp forward-list keeps, incremented in render_forward
	u32 optic_resolve; // svp optics bus resolve fires, incremented in svp_optics_resolve
	u32 lean_flags; // bit per lean skip that fired this frame, decoded by the breakdown panel
	// pipeline-waste tallies for the third overlay box
	u32 copies; // tracked full-frame CopyResource calls, tallied by svp_copy_begin
	u32 copy_kb; // destination kilobytes those tracked copies moved
	u32 tiny; // main-view sorted draws below the lod-out ssa, counted in r__dsgraph_render
	u32 shadow; // sun cascade shadow-map renders, counted in render_sun_cascade
	u32 copy_kb_cat[SVP_CP_COUNT]; // tracked copy kilobytes split by category
	// engine-wide render cost tallies for the fps audit overlay
	u32 state_apply; // dx10State::Apply calls
	u32 sampler_set; // XXSetSamplers issues, every shader stage combined
	u32 cb_flush; // constant buffer Flush calls
	u32 cb_flush_map; // of those, how many actually mapped and copied
	float capture_base_ms; // main graph traverse plus capture, cpu ms
	float capture_cascade_ms[3]; // per sun cascade traverse plus capture, cpu ms
	u32 sort_calls; // render queue sort invocations
	u32 sort_packets; // total packets sorted across those invocations
	u32 layout_hit; // ApplyVertexLayout calls the layout memo can serve
	u32 layout_miss; // of those, the ones that still walk the declaration map
	// grass slot spheres measured against the sun cascade frustums, summed over the cascades of one frame
	u32 grass_slots; // slots tested
	u32 grass_keep; // of those, the ones the frustum keeps
	u32 grass_runs; // stretches of consecutive kept slots
	u32 grass_run_max; // longest single stretch
	u32 grass_drop; // instances the cull left unsubmitted
	u32 grass_draws; // sub range draws the cull issued
	// the same measurements taken on the scope gbuffer pass against the scope cone
	u32 grass_svp_slots;
	u32 grass_svp_keep;
	u32 grass_svp_runs;
	u32 grass_svp_run_max;
	u32 grass_svp_drop;
	u32 grass_svp_draws;
	// static geometry per graph, index = CDSGraphManager::stat_slot (0 main view, 1..3 sun cascades)
	u32 st_hom_query[4]; // static nodes the traversal asked HOM about
	u32 st_hom_skip[4]; // of those, answered visible from the visible-delay memo without a test
	u32 st_hom_reject[4]; // of those, rejected as occluded
	u32 st_leaf_mu[4]; // MU (tree type) leaves queued into the static passes
	u32 st_leaf_plain[4]; // other leaves queued into the static passes
	u32 st_packets[4]; // static packets the render loop drew, outside the scope pass
	u32 st_groups[4]; // distinct (pass pointers, mesh) among those packets, the instanced draw count
};
extern ECORE_API svp_frame_counters svp_counters;

// session-lifetime running totals, never reset, read by the level-load audit summary
extern ECORE_API u32 svp_stats_detail_main_thread; // grass MT_CALC runs that fell back to the calling thread
extern ECORE_API u32 svp_stats_hom_main_thread; // HOM MT_RENDER runs that fell back to the calling thread
extern ECORE_API u32 svp_stats_hom_tested; // detail slots tested against HOM
extern ECORE_API u32 svp_stats_hom_rejected; // of those, how many HOM rejected

// occlusion
extern ECORE_API u32 svp_stats_hom_engine; // engine id the last latch picked
extern ECORE_API u32 svp_stats_hom_res_w; // masked buffer width, zero while the engine is off
extern ECORE_API u32 svp_stats_hom_res_h;
extern ECORE_API u32 svp_stats_hom_tris_in; // occluders reaching the emit loop this frame
extern ECORE_API u32 svp_stats_hom_tris_emitted; // of those, the ones that passed the facing test
extern ECORE_API u32 svp_stats_hom_render_us; // occluder render span, both engines under shadow compare
extern ECORE_API std::atomic<u64> svp_stats_hom_test_ticks; // query time, sampled only while the breakdown panel is up
extern ECORE_API u32 svp_stats_moc_ret; // last masked RenderTriangles result plus one, 0 = never ran
extern ECORE_API u32 svp_stats_moc_fill_pct; // masked buffer occupancy percent from the throttled probe
extern ECORE_API u32 svp_stats_hom_terr_cells; // terrain grid cells the frustum kept this frame
extern ECORE_API u32 svp_stats_hom_terr_emitted; // terrain tris pushed into the masked buffer
extern ECORE_API u32 svp_stats_hom_terr_capped; // 1 when the emit cap stopped the walk

#endif
