#pragma once
#include "../xrRender/reticle_glow_settings.h"

class CTexture;
// The texture's reticle atlas glow settings, read once; nullptr until loaded or when it is not a current atlas.
const ReticleGlowSettings* reticle_atlas_glow(CTexture* texture);
