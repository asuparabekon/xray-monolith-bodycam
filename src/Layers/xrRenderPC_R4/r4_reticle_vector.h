#pragma once
#include "../xrRender/reticle_glow_settings.h"

// Vector reticles from SVG: a reticle texture `name` is built in memory (src/Layers/xrRender/reticle_vector) into
// the atlas 3DSS draws via shaders/r3/reticle_atlas.h, when it has a drawing and its settings:
//   1. the player's own, appdata\reticles\<name>.svg + <name>.reticle.ini, ahead of everything;
//   2. else gamedata\textures\<name>.svg + <name>.reticle.ini: a level or save .dds wins as always, then a .dds in
//      gamedata\textures unless r__reticle_svg is 1; an .svg with no .dds is always built.
//
// Reticle studio: r__reticle_edit rebuilds a loaded reticle with settings from another file and swaps it in live,
// r__reticle_reload loads one again from its sources, r__reticle_edit_status reports the last result,
// r__reticle_source tells what a texture is drawn from and r__reticle_inspect magnifies the view.

extern int ps_r__reticle_svg; // 1 = <name>.svg before <name>.dds (authoring), 0 = only when there is no .dds

// The built texture (RGBA8, one mip, immutable) with its glow settings and source in `metadata`, or nullptr to
// load the texture as usual.
ID3DBaseTexture* reticle_vector_texture_load(LPCSTR name, u32& memory, ReticleGlowMetadata& metadata);

void reticle_vector_console_init();

// Applies the queued studio edits; the render thread calls it once per frame (reticle_glow_begin).
void reticle_vector_edit_apply();
