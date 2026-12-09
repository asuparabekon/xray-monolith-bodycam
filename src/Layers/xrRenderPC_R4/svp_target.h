#ifndef svp_targetH
#define svp_targetH
#pragma once

// Learn the settled lens diameter for next-frame adaptive target sizing.
void svp_track_disc(u32 width, u32 height);

// Optic epoch the learned disc belongs to.
u32 svp_disc_epoch();
float svp_panel_vcrop();

#endif
