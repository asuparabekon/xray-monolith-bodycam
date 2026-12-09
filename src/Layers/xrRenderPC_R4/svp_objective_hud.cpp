#include "stdafx.h"
#include "../xrRender/FBasicVisual.h"
#include "../xrRender/SkeletonX.h"
#include "svp_optics.h"
#include "svp_camera.h"

#if defined(USE_DX11)
struct SSvpObjectiveHudState
{
	u32 frame = u32(-1);
	u32 session = 0;
	u32 items = 0;
	u32 skinned = 0;
	u32 drawn = 0;
	u32 roots_missing = 0;
	u32 bones_missing = 0;
	bool active = false;
	Fmatrix view;
	Fmatrix projection;
	Fmatrix previous_view;
	Fmatrix previous_projection;
};

static SSvpObjectiveHudState s_svp_objective_hud;

static bool svp_objective_hud_role(u8 role)
{
	return role == IDSGraphManager::hud_hands || role == IDSGraphManager::hud_primary_item || role == IDSGraphManager::hud_offhand_item ||
		role == IDSGraphManager::hud_optic;
}

bool svp_objective_hud_current()
{
	auto& vp = Device.m_SecondViewport;
	return s_svp_objective_hud.active && s_svp_objective_hud.frame == Device.dwFrame && s_svp_objective_hud.session == vp.GetSVPSession() &&
		vp.svp_camera_frame == Device.dwFrame && vp.svp_camera_session == s_svp_objective_hud.session;
}

void svp_objective_hud_note_draw(u8 role)
{
	if (svp_objective_hud_current() && svp_objective_hud_role(role))
		++s_svp_objective_hud.drawn;
}

static void svp_objective_hud_bypass(LPCSTR reason)
{
	s_svp_objective_hud.active = false;
	s_svp_objective_hud.frame = u32(-1);
	static u32 s_bypass_diag_ms = 0;
	if (ps_r__svp_cop_diag && Device.dwTimeGlobal - s_bypass_diag_ms > 1000)
	{
		s_bypass_diag_ms = Device.dwTimeGlobal;
		PipMsg("[SVP-CONT] frame=%u path=native-objective pose=live pupil=centered reason=%s", Device.dwFrame, reason);
	}
}

void CRenderTarget::svp_objective_hud_prepare(bool svp_follows)
{
	const auto previous = s_svp_objective_hud;
	s_svp_objective_hud = SSvpObjectiveHudState();

	auto& vp = Device.m_SecondViewport;
	if (!svp_follows || scope_svp_enabled < 2 || !Device.true_pip_on || !vp.IsSVPActive())
		return;
	if (!svp_optic_eye_coupled())
	{
		svp_objective_hud_bypass("sensor-display");
		return;
	}
	if (this != RImplementation.TargetMain)
	{
		svp_objective_hud_bypass("target-owner");
		return;
	}
	if (vp.svp_camera_frame != Device.dwFrame)
	{
		svp_objective_hud_bypass("camera-frame");
		return;
	}
	const u32 session = vp.GetSVPSession();
	if (vp.svp_camera_session != session)
	{
		svp_objective_hud_bypass("camera-session");
		return;
	}
	if (vp.eyepiece.radius <= EPS)
	{
		svp_objective_hud_bypass("eyepiece");
		return;
	}
	if (vp.svp_front_use_m <= EPS)
	{
		svp_objective_hud_bypass("objective-camera");
		return;
	}

	u32 queued = 0;
	auto inspect = [&](auto& graph)
	{
		queued += (u32)graph.size();
		for (auto& item : graph)
		{
			if (!svp_objective_hud_role(item.hud_role))
				continue;
			if (!item.pVisual || !item.pMatrix || !item.pSE)
			{
				++s_svp_objective_hud.roots_missing;
				continue;
			}
			if (RImplementation.GMBase.svp_pose_of(item.pMatrix) == item.pMatrix)
				++s_svp_objective_hud.roots_missing;
			++s_svp_objective_hud.items;
			CSkeletonX* skeleton = fast_dynamic_cast<CSkeletonX*>(item.pVisual);
			if (skeleton)
			{
				++s_svp_objective_hud.skinned;
				if (!skeleton->SVP_BoneSnapshotReady())
					++s_svp_objective_hud.bones_missing;
			}
		}
	};
	auto& graph = RImplementation.GMBase.RGraph;
	inspect(graph.mapHUD);
	inspect(graph.mapHUDSorted.Sorted);
	inspect(graph.mapHUDSorted.Wmark);
	inspect(graph.mapHUDSorted.Emissive);
	inspect(graph.mapHUDSorted.Distort);
	if (!queued)
	{
		svp_objective_hud_bypass("hud-empty");
		return;
	}
	if (!s_svp_objective_hud.items)
	{
		svp_objective_hud_bypass("weapon-empty");
		return;
	}

	// Keep the world/tunnel capture independent. The captured weapon must see
	// the eye's lateral displacement, otherwise a scope-mounted camera keeps
	// every barrel vertex at a constant angle and erases perspective skew.
	// F8: this view draws HUD-frame matrices, so the eye and the camera are taken in the HUD frame; the camera
	// build measured its near plane through this same view
	extern Fvector g_svp_cam_pos_hud;
	svp_objective_hud_view(Device.matrices[1].mProject, g_svp_cam_pos_hud, s_svp_objective_hud.view, s_svp_objective_hud.projection);
	// The weapon is part of the sight, as the reticle is: it maps through the authored lens chart and so
	// grows and shrinks with the glass at every ADS closeness, while the world image keeps its magnification.
	s_svp_objective_hud.projection._11 /= vp.svp_reticle_scale;
	s_svp_objective_hud.projection._22 /= vp.svp_reticle_scale;

	// last frame's view is in last frame's HUD frame, as are the SVP slot's Matrix_Prev it pairs with
	const bool consecutive = previous.active && previous.frame + 1 == Device.dwFrame && previous.session == session;
	s_svp_objective_hud.previous_view = consecutive ? previous.view : s_svp_objective_hud.view;
	s_svp_objective_hud.previous_projection = consecutive ? previous.projection : s_svp_objective_hud.projection;
	s_svp_objective_hud.frame = Device.dwFrame;
	s_svp_objective_hud.session = session;
	s_svp_objective_hud.active = true;
}

bool svp_objective_hud_camera(Fmatrix& view, Fmatrix& projection, Fmatrix& previous_view, Fmatrix& previous_projection)
{
	if (!svp_objective_hud_current())
		return false;
	view = s_svp_objective_hud.view;
	projection = s_svp_objective_hud.projection;
	previous_view = s_svp_objective_hud.previous_view;
	previous_projection = s_svp_objective_hud.previous_projection;
	return true;
}

void CRenderTarget::svp_objective_hud_report()
{
	if (!svp_objective_hud_current())
		return;
	static u32 s_diag_ms = 0;
	if (ps_r__svp_cop_diag && Device.dwTimeGlobal - s_diag_ms > 1000)
	{
		s_diag_ms = Device.dwTimeGlobal;
		if (ps_r__svp_cop_diag >= 2)
		{
			CSecondVPParams::WeaponPoseSnapshot pose;
			if (Device.m_SecondViewport.ReadWeaponPose(pose))
			{
				const auto& vp = Device.m_SecondViewport;
				Fmatrix weapon_vp, old_vp;
				weapon_vp.mul(s_svp_objective_hud.projection, s_svp_objective_hud.view);
				old_vp.mul(Device.matrices[1].mProject, Device.matrices[1].mView);
				Fvector near_point, far_point;
				near_point.mad(pose.muzzle_pos, vp.eyepiece.m_W.k, -.1f);
				far_point.mad(pose.muzzle_pos, vp.eyepiece.m_W.k, .3f);
				auto project = [](const Fmatrix& vp, const Fvector& p)
				{
					Fvector result;
					vp.transform(result, p);
					return result;
				};
				// F8: the muzzle snapshot is world, the weapon view is in the HUD frame
				const Fvector a = project(weapon_vp, Device.world_to_hud_frame(near_point));
				const Fvector b = project(weapon_vp, Device.world_to_hud_frame(far_point));
				const Fvector old_a = project(old_vp, near_point);
				const Fvector old_b = project(old_vp, far_point);
				const Fvector aim = project(old_vp, pose.fire_ray_target);
				PipMsg("[SVP-BARREL] frame=%u near=(%.5f,%.5f) far=(%.5f,%.5f) worldNear=(%.5f,%.5f) "
					   "worldFar=(%.5f,%.5f) aim=(%.5f,%.5f) weaponPrincipal=(%.5f,%.5f)",
					Device.dwFrame, a.x, a.y, b.x, b.y, old_a.x, old_a.y, old_b.x, old_b.y, aim.x, aim.y,
					s_svp_objective_hud.projection._31, s_svp_objective_hud.projection._32);
			}
		}
		const bool exact = !s_svp_objective_hud.roots_missing && !s_svp_objective_hud.bones_missing;
		PipMsg("[SVP-CONT] frame=%u path=eye-perspective pose=%s capture=weapon-view mapping=geometry "
			   "depth=shared items=%u skinned=%u drawn=%u missing=%u/%u near=%.2fcm",
			Device.dwFrame, exact ? "same-frame" : "partial", s_svp_objective_hud.items, s_svp_objective_hud.skinned,
			s_svp_objective_hud.drawn, s_svp_objective_hud.roots_missing, s_svp_objective_hud.bones_missing,
			Device.m_SecondViewport.svp_near * 100.f);
	}
}

#endif
