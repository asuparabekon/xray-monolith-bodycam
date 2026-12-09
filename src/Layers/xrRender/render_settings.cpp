#include "stdafx.h"
#pragma hdrstop

#include "render_settings.h"
#include "../../xrEngine/xr_ioconsole.h"
#include "../../xrEngine/xr_ioc_cmd.h"

int ps_r__pp_lean = 1; // master gate for the idle post-pass skips in phase_combine (0 = stock, every pass runs)
int ps_r__cp_scale_region = 1; // history copies move only the scaled box the pass wrote plus a filter margin (0 = whole surface)
int ps_r__ssfx_ssr_enable = 1; // ssfx screen space reflections master switch, the shader-presence flag has no off (1 = on)
int ps_r__ssfx_bloom_hud = 0; // hud sorted glass in the bloom emissive buffer (0 = excluded, 1 = counted twice)

int ps_r__hom_engine = 1; // occlusion engine, 0 legacy raster, 1 masked rasterizer
int ps_r__hom_moc_res = 3; // masked buffer preset, 0 256x144, 1 384x216, 2 512x288, 3 768x432
int ps_r__hom_terrain = 1; // cform ground occluders, 0 skips the load scan and every per frame cost

void render_settings_init()
{
#if defined(USE_DX11)
	CMD4(CCC_Integer, "r__pp_lean", &ps_r__pp_lean, 0, 1); // skip idle post passes (0 = stock)
	CMD4(CCC_Integer, "r__cp_scale_region", &ps_r__cp_scale_region, 0, 1); // history copies move the written box only (0 = whole surface)
	CMD4(CCC_Integer, "r__ssfx_ssr_enable", &ps_r__ssfx_ssr_enable, 0, 1); // ssfx ssr master switch (1 = on)
	CMD4(CCC_Integer, "r__ssfx_bloom_hud", &ps_r__ssfx_bloom_hud, 0, 1); // hud glass in the bloom emissive buffer (0 = fixed)
	CMD4(CCC_Integer, "r__hom_engine", &ps_r__hom_engine, 0, 1); // occlusion engine (0 legacy, 1 masked)
	CMD4(CCC_Integer, "r__hom_moc_res", &ps_r__hom_moc_res, 0, 3); // masked buffer preset (0 256x144, 1 384x216, 2 512x288, 3 768x432)
	CMD4(CCC_Integer, "r__hom_terrain", &ps_r__hom_terrain, 0, 1); // cform ground as masked occluders, scans lazily when flipped on
#endif
}
