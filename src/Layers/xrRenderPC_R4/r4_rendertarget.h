#pragma once

#include <wrl/client.h>

#include "../xrRender/reticle_glow_settings.h"
#include <functional> // pip draw_scope phase bind callback
#include "../xrRender/ColorMapManager.h"
#include "../xrRender/light_db.h"
#include "svp_reference_packet.h"
#include "svp_reference_material_lifetime.h"
#include "svp_reference_sky_capture.h"
#include "../../xrEngine/shader_bus.h"
class light;
class dxRender_Visual;

//#define DU_SPHERE_NUMVERTEX 92
//#define DU_SPHERE_NUMFACES	180
//#define DU_CONE_NUMVERTEX	18
//#define DU_CONE_NUMFACES	32
//	no less than 2
#define	VOLUMETRIC_SLICES	100

class CRenderTarget : public IRender_Target
{
private:
	u32 dwWidth;
	u32 dwHeight;
	u32 dwAccumulatorClearMark;
public:
	enum eStencilOptimizeMode
	{
		SO_Light = 0,
		//	Default
		SO_Combine,
		//	Default
	};

	u32 dwLightMarkerID;
	//
	IBlender* b_occq;
	IBlender* b_accum_mask;
	IBlender* b_accum_direct;
	IBlender* b_accum_point;
	IBlender* b_accum_spot;
	IBlender* b_accum_reflected;
	IBlender* b_bloom;
	IBlender* b_luminance;
	IBlender* b_combine;
	IBlender* b_sunshafts;
	IBlender* b_postprocess_msaa;
	IBlender* b_bloom_msaa;
	IBlender* b_combine_msaa[8];
	IBlender* b_accum_mask_msaa[8];
	IBlender* b_accum_spot_msaa[8];
	IBlender* b_accum_direct_msaa[8];
	IBlender* b_accum_direct_volumetric_msaa[8];
	IBlender* b_accum_direct_volumetric_sun_msaa[8];
	IBlender* b_accum_volumetric_msaa[8];
	IBlender* b_accum_point_msaa[8];
	IBlender* b_accum_reflected_msaa[8];
	IBlender* b_ssao;
	IBlender* b_ssao_msaa[8];

	IBlender* b_hdr10_bloom_downsample;
	IBlender* b_hdr10_bloom_blur;
	IBlender* b_hdr10_bloom_upsample;
	
	IBlender* b_hdr10_lens_flare_downsample;
	IBlender* b_hdr10_lens_flare_fgen;
	IBlender* b_hdr10_lens_flare_blur;
	IBlender* b_hdr10_lens_flare_upsample;

	IBlender* b_blur;
	IBlender* b_dof;
	IBlender* b_pp_bloom;
	IBlender* b_gasmask_drops;
	IBlender* b_gasmask_dudv;
	IBlender* b_nightvision;
	IBlender* b_fakescope; //crookr
	IBlender* b_heatvision; //--DSR-- HeatVision
	IBlender* b_lut;
	IBlender* b_smaa;
	// compute shader for hdao
	IBlender* b_hdao_cs;
	IBlender* b_hdao_msaa_cs;

	// [SSS Stuff]
	IBlender* b_ssfx_fog_scattering;
	IBlender* b_ssfx_motion_blur;
	IBlender* b_ssfx_taa;
	IBlender* b_ssfx_rain;
	IBlender* b_ssfx_water_blur;
	IBlender* b_ssfx_bloom_downsample;
	IBlender* b_ssfx_bloom_upsample;
	IBlender* b_ssfx_bloom;
	IBlender* b_ssfx_bloom_lens;
	IBlender* b_ssfx_sss_ext;
	IBlender* b_ssfx_sss;
	IBlender* b_ssfx_ssr;
	IBlender* b_ssfx_volumetric_blur;
	IBlender* b_ssfx_ao;
	IBlender* b_ssfx_dlss;
    IBlender* b_ssfx_terrain;

#ifdef DEBUG
	struct		dbg_line_t		{
		Fvector	P0,P1;
		u32		color;
	};
	xr_vector<std::pair<Fsphere,Fcolor> >		dbg_spheres;
	xr_vector<dbg_line_t>										dbg_lines;
	xr_vector<Fplane>												dbg_planes;
#endif

	// PiP base RT/ZB, main = HW.secret_pBaseRT, SVP renders into its own rt_baseRT/baseZB
	ID3D11RenderTargetView* baseRT;
	ID3D11DepthStencilView* baseZB;
	ref_rt rt_baseRT;
	ref_rt rt_baseZB;
	// SVP RTs are created $svp-suffixed and remapped over the stock names in SetActive
	// view = the stock texture's view of surface, kept so a switch rebinds it instead of creating one
	struct RenderTargetRemap
	{
		ref_texture texture;
		ref_rt rt;
		ID3DBaseTexture* surface = nullptr;
		Microsoft::WRL::ComPtr<ID3DShaderResourceView> view;
	};
	xr_vector<RenderTargetRemap> RenderTargetRemaps;
	LPCSTR m_name = nullptr; // the SVP target's RT name suffix, nullptr for the main target
	bool m_sized_targets_built = false;
	ref_rt create_unique(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount = 1, bool uav = false);
	void create_sized_targets();

	// MRT-path
	ref_rt rt_Depth; // Z-buffer like - initial depth
	ref_rt rt_MSAADepth; // z-buffer for MSAA deferred shading
	ref_rt rt_Generic_0_r; // MRT generic 0
	ref_rt rt_Generic_1_r; // MRT generic 1
	ref_rt rt_Generic;
	ref_rt rt_Position; // 64bit,	fat	(x,y,z,?)				(eye-space)
	ref_rt rt_Color; // 64/32bit,fat	(r,g,b,specular-gloss)	(or decompressed MET-8-8-8-8)

	//--DSR-- HeatVision_start
	ref_rt rt_Heat;
	//--DSR-- HeatVision_end

	//
	ref_rt rt_Accumulator; // 64bit		(r,g,b,specular)
	ref_rt rt_Accumulator_temp; // only for HW which doesn't feature fp16 blend
	ref_rt rt_sunshafts_0; // ss0
	ref_rt rt_sunshafts_1; // ss1
	ref_rt rt_Generic_0; // 32bit		(r,g,b,a)				// post-process, intermidiate results, etc.
	ref_rt rt_Generic_1; // 32bit		(r,g,b,a)				// post-process, intermidiate results, etc.

	resptr_core<CRT, resptrcode_crt> rt_Generic_temp;

	ref_rt rt_secondVP;	// 32bit		(r,g,b,a) --//#SM+#-- +SecondVP+
	ID3DTexture2D* m_svp_nb_mip_surf = nullptr; // pip mip-prefiltered svp color for near-blur
	ref_texture m_svp_nb_mip_tex; // pip holds the all-mip srv for GenerateMips
	ref_rt rt_svp_nb_reach[2]; // pip near-blur per-tile CoC reach, ping-pong for the dilation
	ref_rt rt_svp_nb_z; // pip near-blur depth, the exact fp16 z of rt_Position


	ref_rt rt_fakescope;	// crookr fakescope

	ref_rt rt_dof;
	ref_rt rt_ui_pda;
	ref_rt rt_ui_3d_icons;
	ref_rt rt_ui_3d_icons_raw;
	ref_rt rt_ui_3d_icons_raw_msaa;
	ref_rt rt_ui_3d_icons_depth;

	ref_rt rt_blur_h_2;
	ref_rt rt_blur_2;

	ref_rt rt_blur_h_4;
	ref_rt rt_blur_4;

	ref_rt rt_blur_h_8;
	ref_rt rt_blur_8;

	ref_rt rt_pp_bloom;

	ref_rt rt_smaa_edgetex;
	ref_rt rt_smaa_blendtex;

	//	Igor: for volumetric lights
	ref_rt rt_Generic_2; // 32bit		(r,g,b,a)				// post-process, intermidiate results, etc.
	ref_rt rt_Bloom_1; // 32bit, dim/4	(r,g,b,?)
	ref_rt rt_Bloom_2; // 32bit, dim/4	(r,g,b,?)
	ref_rt rt_LUM_64; // 64bit, 64x64,	log-average in all components
	ref_rt rt_LUM_8; // 64bit, 8x8,		log-average in all components

	ref_rt rt_LUM_pool[2]; // 1xfp32,1x1,		exp-result -> scaler
	ref_texture t_LUM_src; // source
	ref_texture t_LUM_dest; // destination & usage for current frame

	// HDR10
	ref_rt rt_HDR10_HalfRes[2];

	// env
	ref_texture t_envmap_0; // env-0
	ref_texture t_envmap_1; // env-1
	ref_texture t_reticle; // pip per-lens reticle art bound for the scope color shader ($user$reticle)

	// smap
	ref_rt rt_smap_surf; // 32bit,		color
	ref_rt rt_smap_depth; // 24(32) bit,	depth
	ref_rt rt_smap_depth_minmax; //	is used for min/max sm
	
	ref_rt rt_sun_smap_depth[3];

	//	TODO: DX10: CHeck if we need old-style SMAP
	//	IDirect3DSurface9*			rt_smap_ZB;		//

	// Screen Space Shaders Stuff
	ref_rt rt_sceneAA;
	ref_rt rt_sceneFinal;
    ref_rt rt_upscaled_pos;
    ref_rt rt_upscaled_heat;
    ref_rt rt_upscaled_pos_pv;
    ref_rt rt_upscaled_data_pv;
    ref_rt rt_upscaled_glass_tags; // the G-buffer glass tags at the output size, for the late passes when upscaled
    u32 upscaled_glass_tags_frame = 0;

	ref_rt rt_ssfx;
	ref_rt rt_ssfx_temp;
	ref_rt rt_ssfx_temp2;
	ref_rt rt_ssfx_temp3;

    ref_rt rt_ssfx_pos_special;
    ref_rt rt_ssfx_terrain_height;
	ref_rt rt_ssfx_accum;
	//ref_rt rt_ssfx_hud; // DEPRECATED
	ref_rt rt_ssfx_ssr;
	ref_rt rt_ssfx_water;
	ref_rt rt_ssfx_water_waves;
	ref_rt rt_ssfx_water_waves_tmp;
		
	ref_rt rt_ssfx_ao;
	ref_rt rt_ssfx_il;

	ref_rt rt_ssfx_sss;
	ref_rt rt_ssfx_sss_ext;
	ref_rt rt_ssfx_sss_ext2;
	ref_rt rt_ssfx_sss_tmp;
	ref_rt rt_ssfx_bloom1;
	ref_rt rt_ssfx_bloom_emissive;
	ref_rt rt_ssfx_bloom_lens;
	ref_rt rt_ssfx_rain;
	ref_rt rt_ssfx_rain_ripples;
    ref_rt rt_ssfx_rain_ripples_prev;
	ref_rt rt_ssfx_volumetric;
	ref_rt rt_ssfx_volumetric_tmp;

	ref_rt rt_ssfx_bloom_tmp2;
	ref_rt rt_ssfx_bloom_tmp4;
	ref_rt rt_ssfx_bloom_tmp8;
	ref_rt rt_ssfx_bloom_tmp16;
	ref_rt rt_ssfx_bloom_tmp32;
	ref_rt rt_ssfx_bloom_tmp64;

	ref_rt rt_ssfx_bloom_tmp32_2;
	ref_rt rt_ssfx_bloom_tmp16_2;
	ref_rt rt_ssfx_bloom_tmp8_2;
	ref_rt rt_ssfx_bloom_tmp4_2;

	//ref_rt rt_ssfx_taa;
	ref_rt rt_ssfx_taa_pv_frame;
	ref_rt rt_ssfx_motion_vectors;
    ref_rt rt_ssfx_taa_data;

	ref_rt rt_ssfx_prevPos;
    ref_rt rt_ssfx_3dssmask;

    ref_shader s_ssfx_3dss_mask;
    ref_shader s_ssfx_3dss_edge;
	ref_shader s_ssfx_dlss;
	ref_shader s_ssfx_ice;
    ref_shader s_ssfx_terrain;
	ref_shader s_ssfx_water;
	ref_shader s_ssfx_water_blur;
	ref_shader s_ssfx_water_ssr;
	ref_shader s_ssfx_ao;
	ref_shader s_ssfx_hud[5]; // SSS24

	Fmatrix Matrix_previous, Matrix_current, Matrix_Prev_to_Cur;
	//Fmatrix Matrix_HUD_previous, Matrix_HUD_current;
	Fvector3 Position_previous;
	//bool RVelocity;

	ref_rt rt_tempzb; // Redotix99: for 3D Shader Based Scopes
	// The frame the passes after anti-aliasing draw on: under SSS the output-size image, its upscaled position and
	// the full-resolution HUD depth, else the scene targets.
	ref_rt& late_image();
	ref_rt& late_position();
	ID3DDepthStencilView* late_depth();
	void late_bind();
	ref_rt rt_bus_mask; // shader bus mask, R32F, tag times 2^-24
	ref_rt rt_bus_object_id; // shader bus object ids, R32F, id + 1 times 2^-24
	ref_rt rt_bus_mask_layer; // shader bus mask layer, R32F, layer bits times 2^-24
	ref_rt rt_bus_particle_mask; // shader bus particle tags, R32F, tag times 2^-24
	ref_rt rt_bus_cover_mask; // shader bus forward and hidden coverage tags, R32F, tag times 2^-24
	ref_rt rt_bus_cover_object_id; // shader bus forward and hidden coverage ids, R32F, id + 1 times 2^-24
	ref_rt rt_bus_cover_layer; // shader bus forward and hidden coverage layer, R32F, layer bits times 2^-24
	ref_rt rt_bus_hidden_depth; // shader bus hidden coverage depth, D24S8, the scene depth and hidden tagged objects
	ref_shader s_bus_hidden_resolve; // the scene depth into the hidden coverage depth inside a rectangle
	ref_geom& bus_quad() { return g_combine; } // the screen quad geometry, for the bus passes drawn outside the target
	ref_ps s_bus_mask;
	ref_ps s_bus_mask_particle;
	ref_ps s_bus_mask_particle_add;
	ref_ps s_bus_mask_particle_alpha_add;
	ref_ps s_bus_mask_cutout;
	ref_ps s_bus_mask_blend;
	ID3DBlendState* bs_bus_mask = nullptr;

	ref_shader s_ssfx_dumb;

	// pip scope lens glue shaders, created lazily (never at init) so a setup without the PiP mod is unaffected
	ref_shader s_scope_color_write;
    ref_shader s_scope_reference_weapon_dof, s_scope_reference_weapon_dof_blur[2];
    ref_rt rt_scope_reference_weapon_dof_blur[2];
    ref_rt rt_scope_reference_weapon_dof;
    u32 scope_reference_weapon_dof_frame = u32(-1);
    ref_shader s_scope_reference_filter;
    ref_rt rt_scope_reference_filter[4]; // highlights, horizontal blur, vertical blur, dispersion
    ref_texture t_scope_reference_filter_source;
    ref_texture t_scope_reference_composite[3]; // capture, translucent dirt, opaque dirt
    SvpReferencePacket scope_reference_packet;
    ref_texture scope_reference_glass_materials[2];
    ref_texture t_scope_reference_glass_inputs[2];
    ref_texture scope_reference_materials[2]; // keeps the loaded textures when a packet is rejected
    SvpReferenceMaterials::QualifiedSurface<ID3DBaseTexture> scope_reference_material_checks[4]; // materials, then glass materials
    ref_rt rt_scope_reference_raw, rt_scope_reference_sky_raw, rt_scope_reference_ocular, rt_scope_reference_inside;
    ref_texture t_scope_reference_main_meter;
    ref_shader s_scope_reference_glyph;
    ref_shader s_scope_reference_capture, s_scope_reference_mesh, s_scope_reference_tonemap;
    ref_shader s_scope_reference_distortion, s_scope_reference_scene;
    ref_shader s_scope_reference_fog, s_scope_reference_fog_blur;
    ref_rt rt_scope_reference_fog[2];
    ref_texture t_scope_reference_fog_blur;
    ref_rt rt_scope_reference_scene_temp;
    ref_rt rt_scope_reference_baseline;
    ref_texture t_scope_reference_scene_source, t_scope_reference_scene;
    ref_shader s_scope_reference_reticle;
    ref_shader s_scope_reference_reticle_deferred;
    SvpReferenceSkyCapture scope_reference_sky;
    u32 scope_reference_sky_frame = u32(-1);
    u32 scope_reference_camera_frame = u32(-1);
    ref_texture t_scope_reference_ocular;
    u32 scope_reference_raw_frame = u32(-1);
    SvpReferenceStamp scope_reference_raw_stamp;
    u32 scope_reference_composited_frame = u32(-1);
    u32 scope_glass_deferred_frame = u32(-1);
    IRenderable* scope_glass_deferred_owner = nullptr; // valid while scope_glass_deferred_current()
    ref_shader s_reflex_glass_tint[6];
    ref_shader s_scope_glass_deferred[6]; // by skinning mode -1..4; -1 is the soft-skinned shader
    bool scope_glass_deferred_current() const { return scope_glass_deferred_frame == Device.dwFrame; }
    void phase_scope_glass_deferred();
    // Lens glass shading (svp_optics.cpp, scope_glass_shading.h): the glass mesh drawn again over its own
    // depth after the installed combine, or under night vision into its light buffer before it.
    ref_shader s_scope_glass_shade[3][6]; // [shade, night vision, edge][skinning mode -1..4]
    bool scope_glass_shade_compiles = false;
    void scope_glass_shade_create();
    ref_shader& scope_glass_material(ScopeGlassPass pass, int skinning, bool hud);
    void scope_glass_shade_bind();
    void phase_scope_glass_shade(bool night_vision);
    void phase_scope_glass_edge();
    u32 combine_quad();
    void combine_bind(const ref_shader& shader);
    void combine_constants();
    // The late forward glass layer draws the lens only without deferred glass.
    bool scope_glass_forward_layer_allowed() const;
    ref_shader s_scope_glass_fallback;
	ref_shader s_scope_depth_write;
	ref_shader s_scope_debug; // pip r__scope_debug on-screen multi-view inspector overlay
	ref_shader s_svp_nearblur; // pip near-field defocus on the scope image (svpscope 2)
	ref_shader s_svp_nb_z, s_svp_nb_tile, s_svp_nb_dilate; // pip near-blur tile CoC and reach dilation
	ref_shader s_svp_distort_stamp; // pip neutral distort-mask stamp over the composited lens
	ref_shader s_svp_taa_stamp; // pip raw taa skip mask over the composited lens
	ref_shader s_svp_lens_stencil; // pip 3DSS lens stencil (254) stamp under the late-pass overlays
	ref_shader s_svp_glass_tags; // point copy of the motion vectors (glass tags in w) to the output size
	ref_shader s_svp_lens_stencil_glass; // pip the same stamp where deferred physical glass is the visible lens
	bool m_scope_shaders_ready = false;
	// taa history seeds from the current frame on the next resolve, true at creation and on scope edges
	bool m_taa_seed_history = true;
	// lean gate one-shot clear, the water reflection buffer gets wiped once on entering the skip
	bool m_lean_water_cleared = false;
	void EnsureScopeShaders();
	void phase_scope_debug(); // pip draw the scope debug overlay (main+SVP views, ssfx, smap), main only

	//	Igor: for async screenshots
	ID3DTexture2D* t_ss_async; //32bit		(r,g,b,a) is situated in the system memory

	// Textures
	ID3DTexture3D* t_material_surf = nullptr;
	ref_texture t_material;

	ID3DTexture2D* t_noise_surf [TEX_jitter_count] = {};
	ref_texture t_noise [TEX_jitter_count];
	ID3DTexture2D* t_noise_surf_mipped = nullptr;
	ref_texture t_noise_mipped;
private:
	// OCCq

	ref_shader s_occq;
	ref_shader s_sunshafts;
	// SSAO
	ref_rt rt_ssao_temp;
	ref_rt rt_half_depth;
	ref_shader s_ssao;
	ref_shader s_ssao_msaa[8];
	ref_shader s_hdao_cs;
	ref_shader s_hdao_cs_msaa;



	// Accum
	ref_shader s_accum_mask;
	ref_shader s_accum_direct;
	ref_shader s_accum_direct_volumetric;
	ref_shader s_accum_direct_volumetric_minmax;
	ref_shader s_accum_point;
	ref_shader s_accum_spot;
	ref_shader s_accum_reflected;
	ref_shader s_accum_volume;
	// Shadow bindings expire with the target and its shaders.
	ref_selement m_sun_volume_binding, m_spot_volume_binding;
	u32 m_sun_volume_sub_phase = u32(-1);
	ref_shader s_blur;
	ref_shader s_dof;
	ref_shader s_pp_bloom;
	ref_shader s_gasmask_drops;
	ref_shader s_gasmask_dudv;
	ref_shader s_nightvision;
	ref_shader s_fakescope; //crookr
	ref_shader s_heatvision; //--DSR-- HeatVision
	ref_shader s_smaa;

	ref_shader s_lut;
	//	generate min/max
	ref_shader s_create_minmax_sm;

	//	DX10 Rain
	ref_shader s_rain;

	ref_shader s_rain_msaa[8]; // up to 8 shaders for DX10.0 support
	ref_shader s_accum_direct_volumetric_msaa[8];
	ref_shader s_accum_mask_msaa[8];
	ref_shader s_accum_direct_msaa[8];
	ref_shader s_mark_msaa_edges;
	ref_shader s_accum_point_msaa[8];
	ref_shader s_accum_spot_msaa[8];
	ref_shader s_accum_reflected_msaa[8];
	ref_shader s_accum_volume_msaa[8];

	// Screen Space Shaders Stuff
    ref_shader s_ssfx_special_pos;
	ref_shader s_ssfx_fog_scattering;
	ref_shader s_ssfx_motion_blur;
	ref_shader s_ssfx_taa;
	ref_shader s_ssfx_rain;
	ref_shader s_ssfx_bloom;
	ref_shader s_ssfx_bloom_lens;
	ref_shader s_ssfx_bloom_upsample;
	ref_shader s_ssfx_bloom_downsample;
	ref_shader s_ssfx_sss_ext;
	ref_shader s_ssfx_sss;

	ref_shader s_ssfx_ssr;
	ref_shader s_ssfx_volumetric_blur;

	ref_geom g_accum_point;
	ref_geom g_accum_spot;
	ref_geom g_accum_omnipart;
	ref_geom g_accum_volumetric;

	ID3DVertexBuffer* g_accum_point_vb;
	ID3DIndexBuffer* g_accum_point_ib;

	ID3DVertexBuffer* g_accum_omnip_vb;
	ID3DIndexBuffer* g_accum_omnip_ib;

	ID3DVertexBuffer* g_accum_spot_vb;
	ID3DIndexBuffer* g_accum_spot_ib;

	ID3DVertexBuffer* g_accum_volumetric_vb;
	ID3DIndexBuffer* g_accum_volumetric_ib;

	// Bloom
	ref_geom g_bloom_build;
	ref_geom g_bloom_filter;
	ref_shader s_bloom_dbg_1;
	ref_shader s_bloom_dbg_2;
	ref_shader s_bloom;
	ref_shader s_bloom_msaa;
	float f_bloom_factor;

	// HDR10
	ref_shader s_hdr10_bloom_downsample;
	ref_shader s_hdr10_bloom_blur;
	ref_shader s_hdr10_bloom_upsample;
	
	ref_shader s_hdr10_lens_flare_downsample;
	ref_shader s_hdr10_lens_flare_fgen;
	ref_shader s_hdr10_lens_flare_blur;
	ref_shader s_hdr10_lens_flare_upsample;

	// Luminance
	ref_shader s_luminance;
	float f_luminance_adapt;

	// Combine
	ref_geom g_KD;
	ref_geom g_combine;
	ref_geom g_combine_VP; // xy=p,zw=tc
	ref_geom g_combine_2UV;
	ref_geom g_combine_cuboid;
	ref_geom g_aa_blur;
	ref_geom g_aa_AA;
	ref_shader s_combine_dbg_0;
	ref_shader s_combine_dbg_1;
	ref_shader s_combine_dbg_Accumulator;
	ref_shader s_combine;
	ref_shader s_combine_msaa[8];
	ref_shader s_combine_volumetric;
public:
	ref_shader s_postprocess;
	ref_shader s_postprocess_msaa;
	ref_geom g_postprocess;
	ref_shader s_menu;
	ref_geom g_menu;
	ref_shader s_ui_icons[6];
	ref_shader s_ui_3d_icons_postprocess;
private:
	float im_noise_time;
	u32 im_noise_shift_w;
	u32 im_noise_shift_h;

	float param_blur;
	float param_gray;
	float param_duality_h;
	float param_duality_v;
	float param_noise;
	float param_noise_scale;
	float param_noise_fps;
	u32 param_color_base;
	u32 param_color_gray;
	Fvector param_color_add;

	//	Color mapping
	float param_color_map_influence;
	float param_color_map_interpolate;
	ColorMapManager color_map_manager;

	//	Igor: used for volumetric lights
	bool m_bHasActiveVolumetric;
	bool m_bHasActiveVolumetric_spot;
public:
	// the SVP target is square so svpCamera reads these for its aspect; resize() changes them
	u32 Width;
	u32 Height;
	// size of the post stage, which draws the scope image and reticles
	u32 PostWidth;
	u32 PostHeight;

	CRenderTarget();
	CRenderTarget(LPCSTR name, u32 width, u32 height, u32 post_width, u32 post_height);
	// new surfaces for the size-dependent targets; blenders and shaders stay, so a scope size change rebuilds no shader
	void resize(u32 width, u32 height, u32 post_width, u32 post_height);
	~CRenderTarget();
	void SetActive(bool force = false);
	void RemapTextures();
	void accum_point_geom_create();
	void accum_point_geom_destroy();
	void accum_omnip_geom_create();
	void accum_omnip_geom_destroy();
	void accum_spot_geom_create();
	void accum_spot_geom_destroy();
	//	Igor: used for volumetric lights
	void accum_volumetric_geom_create();
	void accum_volumetric_geom_destroy();

	void u_stencil_optimize(eStencilOptimizeMode eSOM = SO_Light);
	void u_compute_texgen_screen(Fmatrix& dest);
	void u_compute_texgen_jitter(Fmatrix& dest);
	void u_setrt(const ref_rt& _1, const ref_rt& _2, const ref_rt& _3, const ref_rt& _4, ID3DDepthStencilView* zb);
	void u_setrt(const ref_rt& _1, const ref_rt& _2, const ref_rt& _3, ID3DDepthStencilView* zb);
	void u_setrt(const ref_rt& _1, const ref_rt& _2, ID3DDepthStencilView* zb);
	void u_setrt(u32 W, u32 H, ID3DRenderTargetView* _1, ID3DRenderTargetView* _2, ID3DRenderTargetView* _3,
	             ID3DDepthStencilView* zb);
	void u_calc_tc_noise(Fvector2& p0, Fvector2& p1);
	void u_calc_tc_duality_ss(Fvector2& r0, Fvector2& r1, Fvector2& l0, Fvector2& l1);
	BOOL u_need_PP();
	bool u_need_CM();
	void phase_sunshafts();
	void phase_blur();
	void phase_pp_bloom();
	void phase_dof();
	void phase_gasmask_drops();
	void phase_gasmask_dudv();
	void phase_nightvision();
	bool svp_nvg_pass();
	void phase_fakescope(); //crookr
	void phase_heatvision(); //--DSR-- HeatVision
	void phase_scope_object_lens(); // PiP object lens, early in the forward pass
	void phase_3DSSReticle(); // image, reticle and depth overlays, late
	void ensure_lens_shaders();
	void draw_reticle_deferred();
	void draw_pip_lens(const ref_shader& scope_image_shader, bool referenceImage, bool svp);
	void draw_pip_image(const ref_shader& scope_image_shader);
	void draw_reference_image(bool reflex_in_svp);
	void draw_pip_reticle(const ref_shader& scope_image_shader, bool svp);
	void draw_stock_reticles();
	// 3DSS reticle glow, drawn into its own targets and added after bloom and tone mapping
	// (r4_rendertarget_phase_3dss_reticle.cpp)
	ref_rt rt_tube_source;
	ref_texture t_tube_reticle;
	ref_shader s_tube_illumination;
	u32 tube_source_frame = u32(-1);
	u32 tube_composed_frame = u32(-1);
	void tube_illumination_composite(const ref_rt& target, bool night_vision);
	ref_rt rt_reticle_emission, rt_reticle_glow_source; // illumination and fibre emission
	ref_rt rt_reticle_image_emission, rt_reticle_image_glow; // both as the lenses copy the frame
	ref_rt rt_reticle_glow_full, rt_reticle_glow_half[2], rt_reticle_glow_quarter[2]; // the glow lobes
	ref_rt rt_reticle_fibre_full, rt_reticle_fibre_half[2], rt_reticle_fibre_quarter[2];
	ref_shader s_reticle_fibre, s_reticle_fibre_final;
	ref_shader s_reticle_glow, s_reticle_glow_final; // their passes, and the tight lobe with the composite
	ref_rt rt_reticle_glow_mask[2]; // per 16 px tile, the lobes any glow source reaches (and the dilation spare)
	ref_rt rt_reticle_glow_quad; // per 4 px block, any glow source: the tile mask's first step
	ref_shader s_reticle_glow_mask;
	u32 reticle_glow_frame = u32(-1);
	u32 reticle_glow_composed_frame = u32(-1); // composited before night vision this frame
	u32 reticle_glow_full_frame = u32(-1); // a glow source other than the PiP lens drew this frame: no clip
	bool reticle_glow_clip(Irect& r) const; // the eyepiece box plus the glow reach, false: full screen
	bool reticle_glow_dirty = false;
	void reticle_glow_create();
	void reticle_glow_targets(); // the glow targets, created on the first glow frame
	void reticle_glow_begin();
	void render_3DSS_reticles();
	void reticle_glow_compose();
	void reticle_glow_compose_before_nightvision();
	void reticle_glow_composite(const ref_rt& target, bool night_vision);
	ReticleGlowFrame reticle_glow_settings;
	void reticle_glow_note(dxRender_Visual* visual);
	void tube_illumination_note(dxRender_Visual* visual);
	void reticle_fibre_create();
	void phase_svp_capture(); // pip copy the SVP combined color into rt_secondVP for the lens to sample
	const ref_rt& scope_reference_image() const
	{
		return scope_reference_weapon_dof_frame == Device.dwFrame ? rt_scope_reference_weapon_dof : rt_scope_reference_raw;
	}
	void phase_scope_reference_weapon_dof();
	void phase_scope_reference_filters(const ref_rt& source, float threshold, float range, float contrast);
	bool scope_reference_submit(const SvpReferencePacket& packet);
	bool prepare_scope_physical_glass();
	void bind_scope_physical_glass(bool enabled);
	void scope_reference_refresh();
	bool scope_reference_prepare_capture();
	bool scope_reference_current() const;
	bool scope_reference_material_current() const;
	bool scope_reference_capture_admitted() const;
	bool scope_reference_capture_begin();
	bool phase_scope_reference_sky();
	bool scope_reference_sky_shaders();
	void scope_reference_sky_draw(bool capture);
	void scope_reference_sky_compare();
	bool scope_reference_sky_qualified();
	void scope_reference_capture_end();
	void scope_reference_capture_baseline();
	void scope_reference_capture_scene();
	void scope_reference_capture_fog();
	void scope_reference_capture_distortion();
	bool phase_scope_reference_ocular();
	bool phase_scope_reference_composite(
		const ref_rt& destination, ID3DDepthStencilView* depth, const Fvector4 (&constants)[SvpReferenceOpticsFrame::ConstantCount]);
	bool svp_nearblur_pass(const ref_rt& destination); // pip near-field defocus dispatch, true when it ran else the caller copies
	void draw_scope(const ref_shader& se, const std::function<void()>& bind, bool objective = false); // pip render the ocular or physical objective lens
	void svp_objective_hud_prepare(bool svp_follows); // pip validate one native objective weapon draw
	void svp_objective_hud_report(); // pip report the native objective draw
	u32 draw_reflex(bool svp = false, bool reticle_light = true,
		bool tint_only =
			false); // pip render captured reflex materials with their own shaders (reticle_light false: without the atlas reticle light)
	// pip atlas reticle glow of the PiP and Reference lenses and of a reflex in the capture (svp_reticle_emission.cpp)
	ref_shader s_reticle_emission_pip, s_reticle_emission_glass;
	ref_shader s_reticle_emission_reference, s_reticle_emission_reference_deferred;
	ref_rt rt_reticle_capture_emission, rt_reticle_capture_glow; // a hybrid reflex's glow in capture space
	ref_rt rt_reticle_capture_light; // a hybrid reflex in capture space, shown over the Reference image
	u32 reticle_capture_frame = u32(-1);
	u32 reticle_capture_light_frame = u32(-1);
	ref_rt rt_scope_reference_capture_tc; // where the Reference image takes the capture
	ref_shader s_scope_reference_capture_light;
	void draw_reticle_emission(const ref_shader& shader, ID3DDepthStencilView* depth);
	void reticle_capture_begin(bool light);
	bool reticle_capture_light_current() const;
	void draw_reference_capture_light();
	void reticle_atlas_image(const ref_rt& image);
	void draw_scope_overlays(ID3DDepthStencilView* zb, bool stamp_lens, bool refresh_scene); // pip 3DSS non-lens late-pass meshes
	void scope_overlay_scene_copy(); // pip scene copy the late-pass overlays blur
	bool draw_hybrid_reflex(); // pip render an engaged magnifier reflex through the objective camera
	void phase_lut();
	void phase_smaa();
	void phase_scene_prepare();
	void phase_scene_begin();
	void phase_scene_end();
	void phase_occq();
	void phase_ssao();
	void phase_hdao();
	void phase_bus(u32 stage);
	void phase_downsamp();
	void phase_wallmarks();
	void phase_smap_direct(light* L, u32 sub_phase);
	void phase_smap_direct_tsh(light* L, u32 sub_phase);
	void phase_smap_direct_record(u32 sub_phase); // phase_smap_direct(sun, sub_phase) for a recorder thread
	const ref_rt& sun_smap(u32 sub_phase) const;
	void phase_smap_spot_clear();
	void phase_smap_spot(light* L);
	void phase_smap_spot_record(light* L); // phase_smap_spot on a recorder
	void phase_smap_spot_tsh(light* L);
	void phase_accumulator();
	void phase_vol_accumulator();
	void shadow_direct(light* L, u32 dls_phase);

	// SSS Stuff
    void phase_ssfx_build_terrain();
    void phase_ssfx_special_pos();
    void phase_ssfx_upscale_pos();
	void phase_ssfx_dlss_sharp();
	void init_ssfx_dlss();
	void phase_ssfx_dlss();
	void init_ssfx_fsr();
	void phase_ssfx_fsr();

    void phase_ssfx_pos_prev();
	void phase_ssfx_taa();
	void phase_ssfx_motion_blur();
	void phase_ssfx_fog_scattering();
	void phase_ssfx_rain(); // Bloom PP
	void phase_ssfx_rain_ripples();
	void phase_ssfx_bloom(); // Bloom PP
	void phase_ssfx_sss(); // SSS
	void phase_ssfx_sss_ext(light_Package& LP); // SSS Spot lights

	void phase_ssfx_ssr(); // SSR Phase
	void phase_ssfx_volumetric_blur(); // Volumetric Blur
	void phase_ssfx_water_blur(); // Water Blur
	void phase_ssfx_water_waves(); // Water Waves
	void phase_ssfx_ao(); // AO
	void phase_ssfx_il(); // IL
	void set_viewport_size(ID3DDeviceContext* dev, float w, float h);

	// HDR10
	void phase_hdr10_bloom();
	void phase_hdr10_lens_flare();

	//	Generates min/max sm
	void create_minmax_SM();

	void phase_rain();
	void draw_rain(light& RainSetup);

	void mark_msaa_edges();
	void stamp_svp_disc_mask(); // pip near depth outside the eyepiece disc before the scope's G-buffer, so nothing there is drawn or lit

	bool need_to_render_sunshafts();
	bool use_minmax_sm_this_frame();

	BOOL enable_scissor(light* L); // true if intersects near plane
	// conservative screen rect for the light volume, false leaves the draw unscissored
	BOOL compute_light_scissor(light* L, BOOL near_intersect, Irect& R);

	void disable_aniso();

	void draw_volume(light* L);
	void accum_direct(u32 sub_phase);
	void accum_direct_cascade(u32 sub_phase, Fmatrix& xform, Fmatrix& xform_prev, float fBias);
	void accum_direct_f(u32 sub_phase);
	void accum_direct_lum();
	void accum_direct_blend();
	void accum_direct_volumetric(u32 sub_phase, const u32 Offset, const Fmatrix& mShadow);
	void accum_point(light* L);
	void accum_spot(light* L);
	void accum_reflected(light* L);
	//	Igor: for volumetric lights
	void accum_volumetric(light* L);
	void accum_volumetric_lv(light* L);
	void phase_bloom();
	void phase_luminance();
	void rotate_luminance();
	void phase_combine();
	void phase_combine_volumetric();
	void phase_ui_3d_icons_postprocess();
	void phase_pp();

	virtual void set_blur(float f) { param_blur = f; }
	virtual void set_gray(float f) { param_gray = f; }
	virtual void set_duality_h(float f) { param_duality_h = _abs(f); }
	virtual void set_duality_v(float f) { param_duality_v = _abs(f); }
	virtual void set_noise(float f) { param_noise = f; }
	virtual void set_noise_scale(float f) { param_noise_scale = f; }
	virtual void set_noise_fps(float f) { param_noise_fps = _abs(f) + EPS_S; }
	virtual void set_color_base(u32 f) { param_color_base = f; }
	virtual void set_color_gray(u32 f) { param_color_gray = f; }
	virtual void set_color_add(const Fvector& f) { param_color_add = f; }

	virtual u32 get_width() { return dwWidth; }
	virtual u32 get_height() { return dwHeight; }

	virtual void set_cm_imfluence(float f) { param_color_map_influence = f; }
	virtual void set_cm_interpolate(float f) { param_color_map_interpolate = f; }

	virtual void set_cm_textures(const shared_str& tex0, const shared_str& tex1)
	{
		color_map_manager.SetTextures(tex0, tex1);
	}

	//	Need to reset stencil only when marker overflows.
	//	Don't clear when render for the first time
	void reset_light_marker(bool bResetStencil = false);
	void increment_light_marker();

	void DoAsyncScreenshot();

#ifdef DEBUG
	IC void						dbg_addline				(Fvector& P0, Fvector& P1, u32 c)					{
		dbg_lines.push_back		(dbg_line_t());
		dbg_lines.back().P0		= P0;
		dbg_lines.back().P1		= P1;
		dbg_lines.back().color	= c;
	}
	IC void						dbg_addplane			(Fplane& P0,  u32 c)								{
		dbg_planes.push_back(P0);
	}
#else
	IC void dbg_addline(Fvector& P0, Fvector& P1, u32 c)
	{
	}

	IC void dbg_addplane(Fplane& P0, u32 c)
	{
	}
#endif
};

// 3DSS reticle glow: the glow targets at slots 2 and 3 for the reticle draws while it lives, and the reflex shaders
// told to put their reticle light there; a draw with light false is repeated later and leaves that light out
// (r4_rendertarget_phase_3dss_reticle.cpp)
class C3DSSReticleGlow
{
public:
	C3DSSReticleGlow(CRenderTarget* target, bool light = true, bool replace = false); // the main view's glow targets, none: no change
	C3DSSReticleGlow(const ref_rt& core, const ref_rt& glow); // glow targets of another image
	~C3DSSReticleGlow();
	C3DSSReticleGlow(const C3DSSReticleGlow&) = delete;
	C3DSSReticleGlow& operator=(const C3DSSReticleGlow&) = delete;
	bool active() const { return bound; }
	// the sights drawn now set the frame's glow size
	template <class Items> void note(const Items& items) const
	{
		if (bound && owner)
			for (const auto& item : items)
				owner->reticle_glow_note(item.pVisual);
	}
private:
	void hold(ID3DRenderTargetView* core, ID3DRenderTargetView* glow, bool light);
	CRenderTarget* owner = nullptr;
	bool bound = false;   // the glow targets are at slots 2 and 3
	bool changed = false; // the binder flag or the targets differ from the caller's
	float saved_reflex_glow = 0.f;
	u32 saved_emission_mask = 0;
	bool saved_emission_additive = false;
	bool replace_emission = false;
	ID3DRenderTargetView* saved[4] = {}; // the caller's targets, as RCache holds them (not owned)
	ID3DDepthStencilView* depth = nullptr;
};
