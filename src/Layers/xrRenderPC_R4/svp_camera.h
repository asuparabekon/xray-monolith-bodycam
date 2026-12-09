#ifndef svp_cameraH
#define svp_cameraH
#pragma once

// pip build Device.matrices[1] (the SVP camera) from the captured lens and the weapon zoom,
// called from renderGBuffer after the hud derive
bool svpCamera();

// pip snapshot HUD geometry centers into the module's geomscan list before render_hud clears
// the lists, the caller keeps its gate inline
void svp_snapshot_hud_geom();

// the eye-perspective weapon view (HUD frame) for a scope camera at camera_pos_hud with camera_project
void svp_objective_hud_view(const Fmatrix& camera_project, const Fvector& camera_pos_hud, Fmatrix& view, Fmatrix& projection);

#endif
