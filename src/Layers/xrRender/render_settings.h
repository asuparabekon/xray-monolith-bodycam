#ifndef render_settingsH
#define render_settingsH
#pragma once

// Console settings of the main renderer that are not the scope's; definitions and registration in render_settings.cpp

// main-view post gate, lossless skips for post passes with nothing to do
extern ECORE_API int ps_r__pp_lean;
extern ECORE_API int ps_r__cp_scale_region;
extern ECORE_API int ps_r__ssfx_ssr_enable;
extern ECORE_API int ps_r__ssfx_bloom_hud;

// occlusion
extern ECORE_API int ps_r__hom_engine; // 0 legacy raster, 1 masked rasterizer
extern ECORE_API int ps_r__hom_moc_res; // masked buffer preset, 0 256x144, 1 384x216, 2 512x288, 3 768x432
extern ECORE_API int ps_r__hom_terrain; // 0 skips the load scan and every per frame cost

// called once from xrRender_initconsole
extern void render_settings_init();

#endif
