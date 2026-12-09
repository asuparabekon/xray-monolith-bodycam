#include "stdafx.h"

#include "CHudInitializer.h"

void CHudInitializer::set(int setup)
{
	b_auto_setup = setup;

	mView_saved = Device.mView;
	mProject_saved = Device.mProject;
	mFullTransform_saved = Device.mFullTransform;
	mInvView_saved = Device.mInvView;
	mInvProject_saved = Device.mInvProject;
	camera_position_saved = Device.vCameraPosition;
	hud_frame_active_saved = Device.hud_frame_active;
}

CHudInitializer::CHudInitializer(bool setup)
{
	set(setup);
	if (!b_auto_setup) return;

	SetHudMode();
}

CHudInitializer::CHudInitializer(int setup)
{
	set(setup);
	if (!b_auto_setup) return;

	switch (b_auto_setup)
	{
		case 1:
			SetHudMode();
			break;
		case SvpWeapon:
			SetSvpHudMode();
			break;
		case 2:
			SetCamMode();
			break;
	}
}

CHudInitializer::~CHudInitializer()
{
	if (!b_auto_setup) return;

	SetDefaultMode();
}

void CHudInitializer::SetHudMode()
{
	Device.mView.set(Device.mViewHud);
	Device.mProject.set(Device.mProjectHud);
	Device.mFullTransform.set(Device.mFullTransformHud);
	Device.mInvView.invert(Device.mView);
	Device.mInvProject.invert(Device.mProject);

	Device.m_pRender->SetCacheXform(Device.mView, Device.mProject);
	Device.m_pRender->SetCacheXform_prev(Device.mViewHud_prev, Device.mProjectHud_prev);
	if (Device.hud_frame_relative())
	{
		// F8: eye_position and fog_plane pair with HUD-frame w_P; rebind them even for an unchanged material
		if (!hud_eye_saved)
			hud_camera_position_saved = Device.vCameraPosition;
		hud_eye_saved = true;
		Device.vCameraPosition = Device.vCameraPositionHud;
		Device.hud_frame_active = true;
		RCache.reload_Constants();
	}
}

bool CHudInitializer::restore_hud_eye()
{
	if (!hud_eye_saved)
		return false;
	Device.vCameraPosition = hud_camera_position_saved;
	Device.hud_frame_active = false;
	hud_eye_saved = false;
	return true;
}

void CHudInitializer::SetCamMode()
{
	const bool eye_restored = restore_hud_eye(); // F8: camera-attached items stay in world space
	Device.hud_frame_active = false;
	Device.mView.set(Device.mViewCam);
	Device.mProject.set(Device.mProjectCam);
	Device.mFullTransform.set(Device.mFullTransformCam);
	Device.mInvView.invert(Device.mView);
	Device.mInvProject.invert(Device.mProject);

	Device.m_pRender->SetCacheXform(Device.mView, Device.mProject);
	Device.m_pRender->SetCacheXform_prev(Device.mViewCam_prev, Device.mProjectCam_prev);
	if (eye_restored)
		RCache.reload_Constants();
}

void CHudInitializer::SetDefaultMode()
{
	Device.mView.set(mView_saved);
	Device.mProject.set(mProject_saved);
	Device.mFullTransform.set(mFullTransform_saved);
	Device.mInvView.set(mInvView_saved);
	Device.mInvProject.set(mInvProject_saved);
	const bool eye_restored = restore_hud_eye();
	Device.vCameraPosition = camera_position_saved;
	Device.hud_frame_active = hud_frame_active_saved;

	Device.m_pRender->SetCacheXform(Device.mView, Device.mProject);
	Device.m_pRender->SetCacheXform_prev(Device.mView_prev, Device.mProject_prev);
	if (eye_restored || b_auto_setup == SvpWeapon)
		RCache.reload_Constants();
}

void CHudInitializer::SetSvpHudMode()
{
#if RENDER == R_R4
	extern bool svp_objective_hud_camera(Fmatrix&, Fmatrix&, Fmatrix&, Fmatrix&);
	Fmatrix previous_view, previous_projection;
	if (svp_objective_hud_camera(Device.mView, Device.mProject, previous_view, previous_projection))
	{
		Device.mFullTransform.mul(Device.mProject, Device.mView);
		Device.mInvView.invert(Device.mView);
		Device.mInvProject.invert(Device.mProject);
		Device.vCameraPosition = Device.mInvView.c;
		Device.hud_frame_active = true; // the objective weapon view is in the HUD frame
		Device.m_pRender->SetCacheXform(Device.mView, Device.mProject);
		Device.m_pRender->SetCacheXform_prev(previous_view, previous_projection);
		// Camera-dependent loaders must run even when the next draw reuses the
		// same material as the world pass. Restore reloads them too.
		RCache.reload_Constants();
	}
	else if (Device.hud_frame_relative())
	{
		// F8: without the objective camera the drained HUD items, still in the HUD frame, take the SVP view
		// moved into that frame; the prev view goes into last frame's frame, where the bones' prev matrices are
		Device.mView = Device.hud_frame_view(Device.mView, Device.vCameraPosition);
		Device.mFullTransform.mul(Device.mProject, Device.mView);
		Device.mInvView.invert(Device.mView);
		Device.vCameraPosition = Device.hud_frame_eye(Device.vCameraPosition);
		Device.hud_frame_active = true;
		Device.m_pRender->SetCacheXform(Device.mView, Device.mProject);
		previous_view = Fmatrix().invert(Device.mView_prev);
		previous_view = Device.hud_frame_view_at(Device.mView_prev, previous_view.c, Device.vHudOriginPrev);
		Device.m_pRender->SetCacheXform_prev(previous_view, Device.mProject_prev);
		RCache.reload_Constants();
	}
#endif
}
