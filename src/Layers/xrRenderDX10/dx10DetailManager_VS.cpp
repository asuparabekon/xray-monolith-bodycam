#include "stdafx.h"
#include "../xrRender/DetailManager.h"
#include "../../xrCore/perf_slow_event.h"

#include "../../xrEngine/igame_persistent.h"
#include "../../xrEngine/environment.h"

#include "../xrRenderDX10/dx10BufferUtils.h"

// Vars to store wind prev frame data ( Motion vectors )
static u32 prev_frame = -1;
static float prev_time = 0;
static Fvector4	prev_dir1 = { 0, 0, 0 }, prev_dir2 = { 0, 0, 0 };

const int quant = 16384;
const int c_hdr = 10;
const int c_size = 4;

static D3DVERTEXELEMENT9 dwDecl[] =
{
	{0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0}, // pos
	{0, 12, D3DDECLTYPE_SHORT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0}, // uv
	D3DDECL_END()
};

#pragma pack(push,1)
struct vertHW
{
	float x, y, z;
	short u, v, t, mid;
};
#pragma pack(pop)

short QC(float v);
//{
//	int t=iFloor(v*float(quant)); clamp(t,-32768,32767);
//	return short(t&0xffff);
//}

float GoToValue(float& current, float go_to)
{
	float diff = abs(current - go_to);

	float r_value = Device.fTimeDelta;

	if (diff - r_value <= 0)
	{
		current = go_to;
		return 0;
	}

	return current < go_to ? r_value : -r_value;
}

void CDetailManager::hw_Load_Shaders()
{
	// Create shader to access constant storage
	ref_shader S;
	S.create("details\\set");
	R_constant_table& T0 = *(S->E[0]->passes[0]->constants);
	R_constant_table& T1 = *(S->E[1]->passes[0]->constants);
	hwc_consts = T0.get("consts");
	hwc_wave = T0.get("wave");
	hwc_wind = T0.get("dir2D");
	hwc_array = T0.get("array");
	hwc_s_consts = T1.get("consts");
	hwc_s_xform = T1.get("xform");
	hwc_s_array = T1.get("array");
}

// pip adds one pass worth of cull counts to the stats overlay counters
static void cull_Publish(const CDetailManager::CullStats& c, u32& tested, u32& kept, u32& runs, u32& dropped,
                         u32& draws, u32& run_max)
{
	tested += c.tested;
	kept += c.kept;
	runs += c.runs;
	dropped += c.dropped;
	draws += c.draws;
	run_max = _max(run_max, c.run_max);
}

void CDetailManager::hw_Render(light* L)
{
	PROF_EVENT("CDetailManager::hw_Render", PROF_CAT(Rendering));
	// Render-prepare
	//	Update timer
	//	Can't use Device.fTimeDelta since it is smoothed! Don't know why, but smoothed value looks more choppy!
	float fDelta = Device.fTimeGlobal - m_global_time_old;
	if ((fDelta < 0) || (fDelta > 1)) fDelta = 0.03;
	m_global_time_old = Device.fTimeGlobal;

	m_time_rot_1 += (PI_MUL_2 * fDelta / swing_current.rot1);
	m_time_rot_2 += (PI_MUL_2 * fDelta / swing_current.rot2);
	m_time_pos += fDelta * swing_current.speed;

	//float		tm_rot1		= (PI_MUL_2*Device.fTimeGlobal/swing_current.rot1);
	//float		tm_rot2		= (PI_MUL_2*Device.fTimeGlobal/swing_current.rot2);
	float tm_rot1 = m_time_rot_1;
	float tm_rot2 = m_time_rot_2;

#ifdef USE_DX11
	if (m_res_cap && m_res_frame != Device.dwFrame && !res_On())
		res_Release();

	if (m_occ_cap && !ps_r__detail_occ)
		occ_Release();

	// pip only the main view builds, a scope pass after a failed build must not step the alpha again
	const bool main_view = RImplementation.phase == CRender::PHASE_NORMAL && !m_svp_pass;

	if (ps_r__detail_inst && main_view && m_inst_frame != Device.dwFrame && !m_inst_twins.empty())
	{
		{
			PERF_SCOPE("grass_inst_build", "inst_Build");
			inst_Build();
		}

		const float start = ps_r__detail_thin_start;
		const float keep = ps_r__detail_thin_keep;
		m_thin_on = ps_r__detail_thin && keep < 1 && !m_merge.empty();
		if (m_thin_on)
		{
			const Fvector& cam = Device.vCameraPosition;
			m_thin_c[0].set(cam.x, cam.y, cam.z, start);
			m_thin_c[1].set(keep, ps_r__detail_thin_band, (dm_fade - start) / (1.f - keep), 0.f);
		}
	}

	if (ps_r__detail_occ && !m_occ_off && main_view)
	{
		LPCSTR reason = nullptr;
		if (occ_On(reason))
		{
			if (m_occ_frame != Device.dwFrame && occ_Create(m_inst_total, u32(m_inst_spans.size())))
				occ_Build();
		}
		else if (xr_strcmp(reason, "frame"))
		{
			if (!m_occ_logged)
				Msg("[DT-OCC] off reason=%s", reason);
			m_occ_logged = true;
			occ_Release();
		}
	}
#endif

	Fvector4 dir1, dir2;
	dir1.set(_sin(tm_rot1), 0, _cos(tm_rot1), 0).normalize().mul(swing_current.amp1);
	dir2.set(_sin(tm_rot2), 0, _cos(tm_rot2), 0).normalize().mul(swing_current.amp2);

	// Setup geometry and DMA
	RCache.set_CullMode(CULL_NONE);
	RCache.set_xform_world(Fidentity);
	RCache.set_Geometry(hw_Geom);
	m_cull_stats = {};
	float scale = 1.f / float(quant);
	Fvector4 wave, prev_wave;
	Fvector4 consts;

#ifdef USE_DX11
	m_occ_first = m_occ_frame == Device.dwFrame && m_occ_first_on && m_occ_var[2][1] && main_view;
	if (m_occ_first)
	{
		occ_Dispatch(0, m_occ_var[2][1], 0, u32(-1));

		// Same constants as the main draw below, the still wave divided twice
		Fvector4 wave_consts, still_consts, wave1, prev_wave1, wave2, prev_wave2, wave0, prev_wave0;
		wave_consts.set(scale, scale, ps_r__Detail_l_aniso, ps_r__Detail_l_ambient);
		still_consts.set(scale, scale, scale, 1.f);
		wave1.set(1.f / 5.f, 1.f / 7.f, 1.f / 3.f, m_time_pos);
		prev_wave1.set(1.f / 5.f, 1.f / 7.f, 1.f / 3.f, prev_time);
		wave2.set(1.f / 3.f, 1.f / 7.f, 1.f / 5.f, m_time_pos);
		prev_wave2.set(1.f / 3.f, 1.f / 7.f, 1.f / 5.f, prev_time);
		wave2.div(PI_MUL_2);
		prev_wave2.div(PI_MUL_2);
		wave0.set(wave2);
		prev_wave0.set(prev_wave2);

		m_occ_first_group = true;
		hw_Render_dump(wave_consts, wave1.div(PI_MUL_2), dir1, prev_wave1.div(PI_MUL_2), prev_dir1, 1, 0, L);
		hw_Render_dump(wave_consts, wave2, dir2, prev_wave2, prev_dir2, 2, 0, L);
		hw_Render_dump(still_consts, wave0.div(PI_MUL_2), dir2, prev_wave0.div(PI_MUL_2), prev_dir2, 0, 1, L);
		m_occ_first_group = false;
	}
#endif

	// Wave0
	consts.set(scale, scale, ps_r__Detail_l_aniso, ps_r__Detail_l_ambient);
	//wave.set				(1.f/5.f,		1.f/7.f,	1.f/3.f,	Device.fTimeGlobal*swing_current.speed);
	wave.set(1.f / 5.f, 1.f / 7.f, 1.f / 3.f, m_time_pos);
	prev_wave.set(1.f / 5.f, 1.f / 7.f, 1.f / 3.f, prev_time);
	//RCache.set_c			(&*hwc_consts,	scale,		scale,		ps_r__Detail_l_aniso,	ps_r__Detail_l_ambient);				// consts
	//RCache.set_c			(&*hwc_wave,	wave.div(PI_MUL_2));	// wave
	//RCache.set_c			(&*hwc_wind,	dir1);																					// wind-dir
	//hw_Render_dump			(&*hwc_array,	1, 0, c_hdr );
	hw_Render_dump(consts, wave.div(PI_MUL_2), dir1, prev_wave.div(PI_MUL_2), prev_dir1, 1, 0, L);

	// Wave1
	//wave.set				(1.f/3.f,		1.f/7.f,	1.f/5.f,	Device.fTimeGlobal*swing_current.speed);
	wave.set(1.f / 3.f, 1.f / 7.f, 1.f / 5.f, m_time_pos);
	prev_wave.set(1.f / 3.f, 1.f / 7.f, 1.f / 5.f, prev_time);
	//RCache.set_c			(&*hwc_wave,	wave.div(PI_MUL_2));	// wave
	//RCache.set_c			(&*hwc_wind,	dir2);																					// wind-dir
	//hw_Render_dump			(&*hwc_array,	2, 0, c_hdr );
	hw_Render_dump(consts, wave.div(PI_MUL_2), dir2, prev_wave.div(PI_MUL_2), prev_dir2, 2, 0, L);

	// Still
	consts.set(scale, scale, scale, 1.f);
	//RCache.set_c			(&*hwc_s_consts,scale,		scale,		scale,				1.f);
	//RCache.set_c			(&*hwc_s_xform,	Device.mFullTransform);
	//hw_Render_dump			(&*hwc_s_array,	0, 1, c_hdr );
	hw_Render_dump(consts, wave.div(PI_MUL_2), dir2, prev_wave.div(PI_MUL_2), prev_dir2, 0, 1, L);

#ifdef USE_DX11
	if (m_inst_frame == Device.dwFrame)
	{
		for (u32 k = 0; k < 4; k++)
		{
			if (m_inst_bound[k] < 0)
				continue;
			ID3D11ShaderResourceView* none = nullptr;
			HW.pContext->VSSetShaderResources(m_inst_bound[k], 1, &none);
			m_inst_bound[k] = -1;
		}
	}
#endif

	if (prev_frame != Device.dwFrame) 
	{
		prev_frame = Device.dwFrame;
		
		// Prev Frame swing time
		prev_time = m_time_pos;

		// Prev frame dir
		prev_dir1.set(dir1);
		prev_dir2.set(dir2);
	}

	// pip stats, the sun cascades fill the main grass counters and the scope pass its own
	if (ps_r__svp_stats && m_sun_cull)
		cull_Publish(m_cull_stats, svp_counters.grass_slots, svp_counters.grass_keep, svp_counters.grass_runs,
		             svp_counters.grass_drop, svp_counters.grass_draws, svp_counters.grass_run_max);
	else if (ps_r__svp_stats && m_svp_cull)
		cull_Publish(m_cull_stats, svp_counters.grass_svp_slots, svp_counters.grass_svp_keep, svp_counters.grass_svp_runs,
		             svp_counters.grass_svp_drop, svp_counters.grass_svp_draws, svp_counters.grass_svp_run_max);
	if (m_svp_cull && m_cull_stats.dropped)
		svp_ledger_grass_cull = 1;

	RCache.set_CullMode(CULL_CCW);
}

void CDetailManager::svp_Begin(Fmatrix& full_xform)
{
	m_svp_pass = true;
	if (!ps_r__svp_grass_cull)
		return;
	// lateral planes and a far plane, no near plane, same build the scope world cull uses
	m_svp_cull_frustum.CreateFromMatrix(full_xform, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);
	m_svp_cull = &m_svp_cull_frustum;
}

void CDetailManager::svp_End()
{
	m_svp_pass = false;
	m_svp_cull = nullptr;
}

// True when a slot sphere falls outside the light, sun cascade or scope view
bool CDetailManager::cull_Span(Fsphere b, light* L, float grow, bool frustum, u32 count)
{
	bool culled;
	if (L)
	{
		culled = L->position.distance_to_sqr(b.P) >= _sqr(L->range);
		if (!culled && fade_distance <= -1)
			culled = 1.0f - b.P.distance_to_xz_sqr(light_position) * 0.005f <= 0;
		if (!culled && frustum)
			culled = !L->X.S.frustum.testSphere_dirty(b.P, b.R * grow);
	}
	else
		culled = !(m_sun_cull ? m_sun_cull : m_svp_cull)->testSphere_dirty(b.P, b.R * grow);
	m_cull_stats.tested++;
	if (culled)
		m_cull_stats.dropped += count;
	else
		m_cull_stats.kept++;
	return culled;
}

void CDetailManager::hw_Render_dump(const Fvector4& consts, const Fvector4& wave, const Fvector4& wind, 
									const Fvector4& prev_wave, const Fvector4& prev_wind, u32 var_id, u32 lod_id, light* L)
{
	if (RImplementation.phase == CRender::PHASE_SMAP && var_id == 0)
		return;

	bool inst_on = false;
#ifdef USE_DX11
	inst_on = m_inst_frame == Device.dwFrame;
#endif

	static shared_str strConsts("consts");
	static shared_str strWave("wave");
	static shared_str strDir2D("dir2D");
	static shared_str strArray("array");
	static shared_str strXForm("xform");

	// Vanilla grass/trees wind
	static shared_str strWavePrev("wave_prev");
	static shared_str strDir2DPrev("dir2D_prev");

	// Grass Benders
	static shared_str strPrevPos("benders_prevpos");
	static shared_str strPos("benders_pos");
	static shared_str strGrassSetup("benders_setup");

	static shared_str strExData("exdata");
	static shared_str strGrassAlign("grass_align");

	// Grass benders data
	IGame_Persistent::grass_data& GData = g_pGamePersistent->grass_shader_data;
	Fvector4 player_pos = { 0, 0, 0, 0 };
	int BendersQty = _min(16, ps_ssfx_grass_interactive.y + 1);

	// Add Player?
	if (ps_ssfx_grass_interactive.x > 0)
		player_pos.set(Device.vCameraPosition.x, Device.vCameraPosition.y, Device.vCameraPosition.z, -1);

	Device.Statistic->RenderDUMP_DT_Count = 0;

	// Matrices and offsets
	u32 vOffset = 0;
	u32 iOffset = 0;

	vis_list& list = m_visibles[var_id];

	CEnvDescriptor& desc = *g_pGamePersistent->Environment().CurrentEnv;
	Fvector c_sun, c_ambient, c_hemi;
	c_sun.set(desc.sun_color.x, desc.sun_color.y, desc.sun_color.z);
	c_sun.mul(.5f);
	c_ambient.set(desc.ambient.x, desc.ambient.y, desc.ambient.z);
	c_hemi.set(desc.hemi_color.x, desc.hemi_color.y, desc.hemi_color.z);

	// pip the main-pass drain keeps the visible set when the SVP pass draws the scope grass second
	extern bool g_svp_defer_detail_clear;

	const bool rows_on = ps_r__detail_rows != 0;
	if (rows_on && !(Device.fTimeDelta >= 0) && !m_occ_first_group)
		m_rows_epoch++;

	const bool use_rows =
		rows_on && m_vis_rows_frame == Device.dwFrame && m_vis_rows[var_id].size() == list.size() && Device.fTimeDelta >= 0;

	bool sector_visible = RImplementation.GMBase.is_sector_visible(RImplementation.pOutdoorSector);
	if (sector_visible && RImplementation.phase == CRender::PHASE_SMAP && L)
		sector_visible = L->GMLight.is_sector_visible(RImplementation.pOutdoorSector);

	// Prefetch spans SlotItem from the matrix to alpha_target
	const int prefetch_ahead = 8;
	const size_t prefetch_first = offsetof(SlotItem, mRotY_calculated);
	const size_t prefetch_last = offsetof(SlotItem, alpha_target) + sizeof(float) - 1;

	// pip the scope pass draws after the main one in the same frame, the alpha already stepped
	const bool alpha_step = RImplementation.phase == CRender::PHASE_NORMAL && !m_svp_pass;

	const bool cull = (RImplementation.phase == CRender::PHASE_SMAP ? (L ? ps_r__detail_shadow_cull != 0 : m_sun_cull != nullptr)
																	: m_svp_cull != nullptr) &&
		m_vis_bounds_frame == Device.dwFrame && m_vis_bounds[var_id].size() == list.size();
	float cull_grow = 1.f;
	bool cull_frustum = false;
	if (cull)
	{
		cull_grow = 1.f + 4.f * _sqrt(wind.x * wind.x + wind.z * wind.z);
		cull_frustum = L && (L->flags.type == IRender_Light::SPOT || L->flags.type == IRender_Light::OMNIPART);
	}

#ifdef USE_DX11
	const bool cb_direct_on = rows_on;

	// pip the occlusion results come from the main camera's depth, the scope pass draws without them
	const bool occ_on = inst_on && m_occ_frame == Device.dwFrame && RImplementation.phase == CRender::PHASE_NORMAL && !m_svp_pass;
	if (occ_on && sector_visible && !m_occ_first_group)
	{
		occ_Test(var_id);
		occ_Dispatch(m_occ_var[var_id][0], m_occ_var[var_id][1], m_occ_first ? 2 : 0, m_occ_stamp);
	}
#endif

	// Iterate
	for (u32 O = 0; O < objects.size(); O++)
	{
		CDetail& Object = *objects[O];
		xr_vector<SlotItemVec*>& vis = list[O];
		if (!vis.empty() || m_occ_first_group)
		{
			ShaderElement* element = Object.shader->E[lod_id]._get();
#ifdef USE_DX11
			const InstTwin* twin = inst_on && m_inst_twins[O * 2 + lod_id].E ? &m_inst_twins[O * 2 + lod_id] : nullptr;
			if (twin)
				element = twin->E._get();

			const MergeTwin* merge = nullptr;
			if (twin && ps_r__detail_merge && !m_merge.empty() && m_merge_first[O] != u32(-1))
			{
				auto it = m_merge.find(element);
				if (it != m_merge.end())
				{
					merge = &it->second;
					element = m_thin_on && !m_svp_pass && it->second.thin ? it->second.thin._get() : it->second.E._get();
				}
			}

			const OccRec* occ =
				occ_on && merge && m_occ_rec[var_id * objects.size() + O].on ? &m_occ_rec[var_id * objects.size() + O] : nullptr;
			if (occ)
				element = m_thin_on && merge->occ_thin ? merge->occ_thin._get() : merge->occ._get();

			// The first group draws occ records only, their lists may already be cleared
			if (m_occ_first_group && !occ)
				continue;

			if (m_occ_first_group && !occ->forced)
				continue;
#endif
			for (u32 iPass = 0; iPass < element->passes.size(); ++iPass)
			{
				// Setup matrices + colors (and flush it as necessary)
				//RCache.set_Element				(Object.shader->E[lod_id]);
				RCache.set_Element(element, iPass);
				RImplementation.apply_lmaterial();

				//	This could be cached in the corresponding consatant buffer
				//	as it is done for DX9
				RCache.set_c(strConsts, consts);
				RCache.set_c(strWave, wave);
				RCache.set_c(strDir2D, wind);
				RCache.set_c(strXForm, Device.mFullTransform);
				RCache.set_c(strGrassAlign, ps_ssfx_terrain_grass_align);

				RCache.set_c(strWavePrev, prev_wave);
				RCache.set_c(strDir2DPrev, prev_wind);

				if (ps_ssfx_grass_interactive.y > 0)
				{
					RCache.set_c(strGrassSetup, ps_ssfx_int_grass_params_1);

					Fvector4* c_grass;
					{
						void* GrassData;
						RCache.get_ConstantDirect(strPos, BendersQty * sizeof(Fvector4) * 2, &GrassData, 0, 0);
						c_grass = (Fvector4*)GrassData;
					}
					VERIFY(c_grass);

					if (c_grass)
					{
						c_grass[0].set(player_pos);
						c_grass[16].set(0.0f, -99.0f, 0.0f, 1.0f);

						for (int Bend = 1; Bend < BendersQty; Bend++)
						{
							c_grass[Bend].set(GData.pos[Bend].x, GData.pos[Bend].y, GData.pos[Bend].z, GData.radius_curr[Bend]);
							c_grass[Bend + 16].set(GData.dir[Bend].x, GData.dir[Bend].y, GData.dir[Bend].z, GData.str[Bend]);
						}
					}

					Fvector4* c_prev_grass;
					{
						void* prev_GrassData;
						RCache.get_ConstantDirect(strPrevPos, BendersQty * sizeof(Fvector4) * 2, &prev_GrassData, 0, 0);
						c_prev_grass = (Fvector4*)prev_GrassData;
					}
					VERIFY(c_prev_grass);

					if (c_prev_grass)
					{
						for (int Bend = 0; Bend < BendersQty; Bend++)
						{
							c_prev_grass[Bend].set(GData.prev_pos[Bend]);
							c_prev_grass[Bend + 16].set(GData.prev_dir[Bend]);
						}
					}
				}

#ifdef USE_DX11
				if (twin)
				{
					if (sector_visible)
						inst_Draw(Object, O, var_id, *twin, merge, occ, L, cull, cull_grow, cull_frustum, vOffset, iOffset);
					continue;
				}
#endif

				Fvector4* c_ExData = 0;
				{
					void* pExtraData;
					RCache.get_ConstantDirect(strExData, hw_BatchSize * sizeof(Fvector4), &pExtraData, 0, 0);
					c_ExData = (Fvector4*)pExtraData;
				}
				VERIFY(c_ExData);

				if (rows_on && c_ExData && !m_rows_ex)
				{
					m_rows_ex = true;
					m_rows_epoch++;
				}

				//ref_constant constArray = RCache.get_c(strArray);
				//VERIFY(constArray);

				//u32			c_base				= x_array->vs.index;
				//Fvector4*	c_storage			= RCache.get_ConstantCache_Vertex().get_array_f().access(c_base);
				Fvector4* c_storage = 0;
				u32 dwBatch = 0;

#ifdef USE_DX11
				dx10ConstantBuffer* const direct = cb_direct_on ? cb_direct_begin(strArray, strExData, c_ExData) : nullptr;
				bool mapped = false;

				auto map_direct = [&]()
				{
					u8* image = cb_direct_map();
					c_storage = (Fvector4*)(image + m_cb_direct_array_off);
					if (m_cb_direct_ex_off != u32(-1))
						c_ExData = (Fvector4*)(image + m_cb_direct_ex_off);
					mapped = true;
				};
#endif

				auto map_array = [&]()
				{
					void* pVData;
					RCache.get_ConstantDirect(strArray,
					                          hw_BatchSize * sizeof(Fvector4) * 4,
					                          &pVData, 0, 0);
					c_storage = (Fvector4*)pVData;
				};

				auto submit = [&]()
				{
					Device.Statistic->RenderDUMP_DT_Count += dwBatch;
					u32 dwCNT_verts = dwBatch * Object.number_vertices;
					u32 dwCNT_prims = (dwBatch * Object.number_indices) / 3;
					//RCache.get_ConstantCache_Vertex().b_dirty				=	TRUE;
					//RCache.get_ConstantCache_Vertex().get_array_f().dirty	(c_base,c_base+dwBatch*4);
#ifdef USE_DX11
					if (mapped)
					{
						cb_direct_submit();
						mapped = false;
					}
#endif
					RCache.Render(D3DPT_TRIANGLELIST, vOffset, 0, dwCNT_verts, iOffset, dwCNT_prims);
					RCache.stat.r.s_details.add(dwCNT_verts);
					// pip stats, a culled pass counts each batch as one run
					if (cull)
					{
						m_cull_stats.runs++;
						m_cull_stats.run_max = _max(m_cull_stats.run_max, dwBatch);
						m_cull_stats.draws++;
					}
				};

				//	Map constants to memory directly
				map_array();
				VERIFY(c_storage);

				xr_vector<SlotItemVec*>::iterator _vI = vis.begin();
				xr_vector<SlotItemVec*>::iterator _vE = vis.end();
				if (!sector_visible)
					_vI = _vE;
				const bool cull_obj = cull && m_vis_bounds[var_id][O].size() == vis.size();
				const bool rows_obj = use_rows && m_vis_rows[var_id][O].size() == vis.size();
				for (; _vI != _vE; _vI++)
				{
					SlotItemVec* items = *_vI;

					if (cull_obj && cull_Span(m_vis_bounds[var_id][O][_vI - vis.begin()], L, cull_grow, cull_frustum, u32(items->size())))
						continue;

					if (rows_obj)
					{
						const u32 id = m_vis_rows[var_id][O][_vI - vis.begin()];
						const u32 j = id % (dm_obj_in_slot * 3);
						SlotRows& R = m_rows[id / (dm_obj_in_slot * 3)];
						if ((R.ready >> j & 1) && R.epoch == m_rows_epoch)
						{
							if (RImplementation.phase == CRender::PHASE_SMAP && L && L->position.distance_to_sqr(R.P) >= _sqr(L->range))
								continue;

							float scale = 1.f;
							if (fade_distance <= -1)
								scale *= 1.0f - R.P.distance_to_xz_sqr(light_position) * 0.005f;
							else if (R.distance > fade_distance)
								scale *= 1.0f - abs(R.distance - fade_distance) * 0.005f;
							if (scale <= 0)
								continue;

							for (u32 i = R.first[j], end = R.first[j + 1]; i < end;)
							{
#ifdef USE_DX11
								if (direct && !mapped)
									map_direct();
#endif
								const u32 take = _min(end - i, hw_BatchSize - dwBatch);
								const Fvector4* src = &R.rows[i * 4];
								Fvector4* dst = c_storage + dwBatch * 4;

								// w keeps the unscaled source value
								const __m128 s4 = _mm_set1_ps(scale);
								const __m128 w_mask = _mm_castsi128_ps(_mm_set_epi32(-1, 0, 0, 0));
								for (u32 t = 0; t < take; t++, src += 4, dst += 4)
								{
									for (u32 r = 0; r < 3; r++)
									{
										const __m128 v = _mm_loadu_ps(&src[r].x);
										_mm_storeu_ps(
											&dst[r].x, _mm_or_ps(_mm_andnot_ps(w_mask, _mm_mul_ps(v, s4)), _mm_and_ps(w_mask, v)));
									}
									_mm_storeu_ps(&dst[3].x, _mm_loadu_ps(&src[3].x));
								}
								if (c_ExData)
									CopyMemory(c_ExData + dwBatch, &R.ex[i], take * sizeof(Fvector4));
								dwBatch += take;
								i += take;
								if (dwBatch == hw_BatchSize)
								{
									submit();
									dwBatch = 0;
									map_array();
									VERIFY(c_storage);
								}
							}
							continue;
						}
					}

					SlotItemVecIt _iI = items->begin();
					SlotItemVecIt _iE = items->end();
					for (; _iI != _iE; _iI++)
					{
						if (_iE - _iI > prefetch_ahead)
						{
							const char* P = (const char*)*(_iI + prefetch_ahead);
							_mm_prefetch(P + prefetch_first, _MM_HINT_T0);
							_mm_prefetch(P + prefetch_first + 64, _MM_HINT_T0);
							_mm_prefetch(P + prefetch_last, _MM_HINT_T0);
						}

						SlotItem& Instance = **_iI;

						if (RImplementation.phase == CRender::PHASE_SMAP && L)
						{
							if (L->position.distance_to_sqr(Instance.position) >= _sqr(L->range))
								continue;
						}

						u32 base = dwBatch * 4;

						if (alpha_step)
							Instance.alpha += GoToValue(Instance.alpha, Instance.alpha_target);

						float scale = 1.f;

						// Sort of fade using the scale
						// fade_distance == -1 use light_position to define "fade", anything else uses fade_distance
						if (fade_distance <= -1)
							scale *= 1.0f - Instance.position.distance_to_xz_sqr(light_position) * 0.005f;
						else if (Instance.distance > fade_distance)
							scale *= 1.0f - abs(Instance.distance - fade_distance) * 0.005f;

						if (scale <= 0 || Instance.alpha <= 0)
							continue;

#ifdef USE_DX11
						if (direct && !mapped)
							map_direct();
#endif
						// Build matrix ( 3x4 matrix, last row - color )
						Fmatrix& M = Instance.mRotY_calculated;
						c_storage[base + 0].set(M._11 * scale, M._21 * scale, M._31 * scale, M._41);
						c_storage[base + 1].set(M._12 * scale, M._22 * scale, M._32 * scale, M._42);
						c_storage[base + 2].set(M._13 * scale, M._23 * scale, M._33 * scale, M._43);
						//RCache.set_ca(&*constArray, base+0, M._11*scale,	M._21*scale,	M._31*scale,	M._41	);
						//RCache.set_ca(&*constArray, base+1, M._12*scale,	M._22*scale,	M._32*scale,	M._42	);
						//RCache.set_ca(&*constArray, base+2, M._13*scale,	M._23*scale,	M._33*scale,	M._43	);

						// Build color
						// R2 only needs hemisphere
						float h = Instance.c_hemi;
						float s = Instance.c_sun;
						c_storage[base + 3].set(s, s, s, h);

						if (c_ExData)
							c_ExData[dwBatch].set(Instance.normal.x, Instance.normal.y, Instance.normal.z, Instance.alpha);

						//RCache.set_ca(&*constArray, base+3, s,				s,				s,				h		);
						dwBatch ++;
						if (dwBatch == hw_BatchSize)
						{
							// flush
							submit();

							// restart
							dwBatch = 0;

							//	Remap constants to memory directly (just in case anything goes wrong)
							map_array();
							VERIFY(c_storage);
						}
					}
				}
				// flush if nessecary
				if (dwBatch)
					submit();
			}
			// Clean up
			// KD: we must not clear vis on r2 since we want details shadows
			// pip the deferred clear keeps the set alive for the SVP drain, its own pass clears after
			if (ps_ssfx_grass_shadows.x <= 0 && !m_occ_first_group && !g_svp_defer_detail_clear)
			{
				if (!psDeviceFlags2.test(rsGrassShadow) || RImplementation.PHASE_NORMAL == RImplementation.phase) // phase normal without shadows
					vis.clear_not_free();
			}
		}
		vOffset += hw_BatchSize * Object.number_vertices;
		iOffset += hw_BatchSize * Object.number_indices;
	}
}
