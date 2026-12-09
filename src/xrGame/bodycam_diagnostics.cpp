#include "stdafx.h"
#include "bodycam_diagnostics.h"
#include <cmath>

// The scope renderer's svp_cop_diag console level: one switch covers both.
ENGINE_API extern int ps_r__svp_cop_diag;

namespace Bodycam
{
bool DiagnosticsEnabled(int level)
{
	return ps_r__svp_cop_diag >= level;
}

int g_hud_precision_probe = 0;
int g_hud_relative = 1;

// The primary HUD item's camera-space pose from the exact float matrices its HUD draw binds
// (Device.mViewHud and the item transform, read by pointer at draw time), once per frame. Both are in the
// HUD frame (F8), so the camera is the HUD-frame eye; with bodycam_hud_relative 0 that frame is the world.
//   p   = R_V * (W.c - camera) in double: the game-side relative position (metres)
//   hpb = R_V * R_W in double: camera-space rotation (radians)
//   dv  = (V * W in double) - p: rounding of the view matrix translation (micrometres)
//   dr  = (V * W in float, as R_xforms::set_W builds it) - (V * W in double): renderer multiply (micrometres)
// p11/p22 are the HUD projection scales, for pixel conversion; cam/item are world distances from the
// level origin and o is the HUD origin's.
void ProbeHudPrecision(const Fmatrix& W)
{
	static u32 last_frame = u32(-1);
	if (last_frame == Device.dwFrame || Device.m_SecondViewport.IsSVPFrame())
		return;
	last_frame = Device.dwFrame;

	const Fmatrix& V = Device.mViewHud;
	const Fvector& camera = Device.vCameraPositionHud;
	Fmatrix wv;
	wv.mul_43(V, W); // xrGame and the renderer both build with /fp:strict: same float result
	double p[3], t[3], r[3][3];
	for (int a = 0; a < 3; ++a)
	{
		p[a] = (double(W.m[3][0]) - camera.x) * V.m[0][a] + (double(W.m[3][1]) - camera.y) * V.m[1][a] +
			(double(W.m[3][2]) - camera.z) * V.m[2][a];
		t[a] = double(W.m[3][0]) * V.m[0][a] + double(W.m[3][1]) * V.m[1][a] + double(W.m[3][2]) * V.m[2][a] + V.m[3][a];
		for (int row = 0; row < 3; ++row)
			r[row][a] = double(W.m[row][0]) * V.m[0][a] + double(W.m[row][1]) * V.m[1][a] + double(W.m[row][2]) * V.m[2][a];
	}
	// Fmatrix::getHPB on the double rows i = r[0], j = r[1], k = r[2].
	const double h = -std::atan2(r[2][0], r[2][2]);
	const double pitch = -std::atan2(-r[2][1], std::sqrt(r[1][1] * r[1][1] + r[0][1] * r[0][1]));
	const double b = -std::atan2(r[0][1], r[1][1]);
	Msg("[F8-HUD] f=%u t=%.5f cam=%.3f item=%.3f p=%.7f,%.7f,%.7f hpb=%.8f,%.8f,%.8f dv=%.3f,%.3f,%.3f dr=%.3f,%.3f,%.3f "
		"p11=%.5f p22=%.5f o=%.3f",
		Device.dwFrame, Device.fTimeGlobal, Device.vCameraPosition.magnitude(), Device.hud_frame_to_world(W.c).magnitude(), p[0],
		p[1], p[2], h, pitch, b,
		(t[0] - p[0]) * 1e6, (t[1] - p[1]) * 1e6, (t[2] - p[2]) * 1e6, (wv.m[3][0] - t[0]) * 1e6, (wv.m[3][1] - t[1]) * 1e6,
		(wv.m[3][2] - t[2]) * 1e6, Device.mProjectHud._11, Device.mProjectHud._22, Device.vHudOrigin.magnitude());
}
}
