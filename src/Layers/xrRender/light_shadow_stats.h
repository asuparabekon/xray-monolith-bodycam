#pragma once
// Perf trace only (-perf_trace): what each shadowed light face draws into its shadow map, to size a static
// shadow cache and single-pass cube shadows. One row per render_lights call in bodycam_perf_shadow.csv.
// Render thread only.
#include "../../xrCore/perf_capture.h"
#include "FBasicVisual.h"
#include "../../xrEngine/Fmesh.h"
#include <set>
#include <utility>

class light_shadow_stats
{
	u32 faces = 0, static_packets = 0, static_trees = 0, static_textured = 0, dynamic_packets = 0, grass_faces = 0;
	u32 static_draws = 0, dynamic_draws = 0, grass_draws = 0;
	// point lights: casters summed over their faces vs distinct casters (what one pass for all faces would draw)
	xr_map<light*, std::pair<u32, std::set<std::pair<const void*, const void*>>>> omni;

	// render_lights wall time by stage, ms: lap(stage) charges the time since the previous lap to that stage
	float stage_ms[5] = {};
	CTimer timer;
	// inside the shadow-map stage, per face: gathering casters, target and transforms, static draws, dynamic draws
	float face_ms[5] = {};
	CTimer face_timer;

public:
	enum Stage { VIS, LAYOUT, SMAP, ACCUM, UNSHADOWED };
	enum FaceStep { F_OTHER, F_CAPTURE, F_SETUP, F_STATIC, F_DYNAMIC };
	light_shadow_stats() { timer.Start(), face_timer.Start(); }
	void face_lap(FaceStep s) { face_ms[s] += face_timer.GetElapsed_sec() * 1000.f, face_timer.Start(); }
	static bool on() { return perf_capture::enabled(); }
	void lap(Stage s) { stage_ms[s] += timer.GetElapsed_sec() * 1000.f, timer.Start(); }

	// after the face's static and dynamic queues are captured, before they are drawn
	void face(light* L)
	{
		++faces;
		auto* omni_entry = L->m_parent && L->flags.type == IRender_Light::OMNIPART ? &omni[L->m_parent] : nullptr;
		for (auto& queue : L->GMLight.RGraph.mapStaticPasses[0])
			for (auto& packet : queue)
			{
				++static_packets;
				const u32 type = packet.item.pVisual ? packet.item.pVisual->Type : 0;
				static_trees += type == MT_TREE_ST || type == MT_TREE_PM;
				static_textured += packet.pTextures && !packet.pTextures->empty();
				if (omni_entry)
				{
					++omni_entry->first;
					omni_entry->second.emplace(packet.item.pVisual, packet.item.pSE);
				}
			}
		for (auto& queue : L->GMLight.RGraph.mapDynamicPasses[0])
			dynamic_packets += u32(queue.size());
	}
	void drew_static(u32 calls) { static_draws += calls; }
	void drew_dynamic(u32 calls) { dynamic_draws += calls; }
	void drew_grass(u32 calls) { grass_draws += calls, ++grass_faces; }

	void write()
	{
		static perf_capture::stream file("bodycam_perf_shadow.csv",
			"frame,faces,static_packets,static_trees,static_textured,dynamic_packets,grass_faces,static_draws,"
			"dynamic_draws,grass_draws,omni_lights,omni_face_packets,omni_distinct_packets,vis_ms,layout_ms,smap_ms,accum_ms,unshadowed_ms,face_capture_ms,face_setup_ms,face_static_ms,face_dynamic_ms\n");
		u32 face_packets = 0, distinct = 0;
		for (auto& e : omni)
			face_packets += e.second.first, distinct += u32(e.second.second.size());
		file.row("%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n", Device.dwFrame, faces,
			static_packets, static_trees, static_textured, dynamic_packets, grass_faces, static_draws, dynamic_draws, grass_draws,
			u32(omni.size()), face_packets, distinct, stage_ms[VIS], stage_ms[LAYOUT], stage_ms[SMAP], stage_ms[ACCUM],
			stage_ms[UNSHADOWED], face_ms[F_CAPTURE], face_ms[F_SETUP], face_ms[F_STATIC], face_ms[F_DYNAMIC]);
	}
};
