// CameraManager.cpp: implementation of the CCameraManager class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include "bodycam_reference_projection.h"
#include "igame_level.h"
#include "igame_persistent.h"

#include "Environment.h"
#include "CameraBase.h"
#include "CameraManager.h"
#include "Effector.h"
#include "EffectorPP.h"

#include "x_ray.h"
#include "gamefont.h"
#include "render.h"

float psCamInert = 0.f;
float psCamSlideInert = 0.25f;

SPPInfo pp_identity;
SPPInfo pp_zero;

SPPInfo& SPPInfo::add(const SPPInfo& ppi)
{
	blur += ppi.blur;
	gray += ppi.gray;
	duality.h += ppi.duality.h;
	duality.v += ppi.duality.v;

	noise.intensity = _max(noise.intensity, ppi.noise.intensity);
	noise.grain = _max(noise.grain, ppi.noise.grain);
	noise.fps = _max(noise.fps, ppi.noise.fps);
	color_base += ppi.color_base;
	color_gray += ppi.color_gray;
	color_add += ppi.color_add;

	if (ppi.cm_tex1.size())
	{
		if (cm_tex1.size())
		{
			cm_tex2 = ppi.cm_tex1;
			cm_interpolate = 1.0f - cm_influence / (cm_influence + ppi.cm_influence);
		}
		else
		{
			cm_tex1 = ppi.cm_tex1;
			cm_influence = ppi.cm_influence;
			cm_interpolate = 0.0f;
		}
		cm_influence = _max(cm_influence, ppi.cm_influence);
	}
	return *this;
}

SPPInfo& SPPInfo::sub(const SPPInfo& ppi)
{
	blur -= ppi.blur;
	gray -= ppi.gray;
	duality.h -= ppi.duality.h;
	duality.v -= ppi.duality.v;
	color_base -= ppi.color_base;
	color_gray -= ppi.color_gray;
	color_add -= ppi.color_add;
	return *this;
}

SPPInfo::SPPInfo()
{
	blur = gray = duality.h = duality.v = 0;
	noise.intensity = 0;
	noise.grain = 1;
	noise.fps = 10;
	color_base.set(.5f, .5f, .5f);
	color_gray.set(.333f, .333f, .333f);
	color_add.set(0.f, 0.f, 0.f);
	cm_influence = 0.0f;
	cm_interpolate = 0.0f;
}

void SPPInfo::normalize()
{
}

void SPPInfo::validate(LPCSTR str)
{
	VERIFY2(_valid(duality.h), str);
	VERIFY2(_valid(duality.v), str);
	VERIFY2(_valid(blur), str);
	VERIFY2(_valid(gray), str);
	VERIFY2(_valid(noise.intensity), str);
	VERIFY2(_valid(noise.grain), str);
	VERIFY2(_valid(noise.fps), str);
	VERIFY2(_valid(color_base.r), str);
	VERIFY2(_valid(color_base.g), str);
	VERIFY2(_valid(color_base.b), str);
	VERIFY2(_valid(color_gray.r), str);
	VERIFY2(_valid(color_gray.g), str);
	VERIFY2(_valid(color_gray.b), str);
	VERIFY2(_valid(color_add.r), str);
	VERIFY2(_valid(color_add.g), str);
	VERIFY2(_valid(color_add.b), str);
}

SPPInfo& SPPInfo::lerp(const SPPInfo& def, const SPPInfo& to, float factor)
{
	VERIFY(_valid(factor));
	SPPInfo& pp = *this;
	clamp(factor, 0.0f, 1.0f);

	pp.duality.h += def.duality.h + (to.duality.h - def.duality.h) * factor;
	pp.duality.v += def.duality.v + (to.duality.v - def.duality.v) * factor;
	pp.gray += def.gray + (to.gray - def.gray) * factor;
	pp.blur += def.blur + (to.blur - def.blur) * factor;
	pp.noise.intensity = to.noise.intensity; // + (to.noise.intensity - def.noise.intensity) * factor;
	pp.noise.grain = to.noise.grain; // + (to.noise.grain - def.noise.grain) * factor;
	pp.noise.fps = to.noise.fps; // + (to.noise.fps - def.noise.fps) * factor;

	pp.color_base.set(
		def.color_base.r + (to.color_base.r - def.color_base.r) * factor,
		def.color_base.g + (to.color_base.g - def.color_base.g) * factor,
		def.color_base.b + (to.color_base.b - def.color_base.b) * factor
	);

	pp.color_gray.set(
		def.color_gray.r + (to.color_gray.r - def.color_gray.r) * factor,
		def.color_gray.g + (to.color_gray.g - def.color_gray.g) * factor,
		def.color_gray.b + (to.color_gray.b - def.color_gray.b) * factor
	);

	pp.color_add.set(
		def.color_add.r + (to.color_add.r - def.color_add.r) * factor,
		def.color_add.g + (to.color_add.g - def.color_add.g) * factor,
		def.color_add.b + (to.color_add.b - def.color_add.b) * factor
	);

	pp.cm_tex1 = to.cm_tex1;
	pp.cm_tex2 = to.cm_tex2;
	pp.cm_influence += def.cm_influence + (to.cm_influence - def.cm_influence) * factor;
	pp.cm_interpolate += def.cm_interpolate + (to.cm_interpolate - def.cm_interpolate) * factor;

	return *this;
}

CCameraManager::CCameraManager(bool bApplyOnUpdate)
{
#ifdef DEBUG
    dbg_upd_frame = 0;
#endif

	m_bAutoApply = bApplyOnUpdate;
	m_base_cam_info_valid = false;

	pp_identity.blur = 0;
	pp_identity.gray = 0;
	pp_identity.duality.h = 0;
	pp_identity.duality.v = 0;
	pp_identity.noise.intensity = 0;
	pp_identity.noise.grain = 1.0f;
	pp_identity.noise.fps = 30;
	pp_identity.color_base.set(.5f, .5f, .5f);
	pp_identity.color_gray.set(.333f, .333f, .333f);
	pp_identity.color_add.set(0, 0, 0);

	pp_zero.blur = pp_zero.gray = pp_zero.duality.h = pp_zero.duality.v = 0.0f;
	pp_zero.noise.intensity = 0;
	pp_zero.noise.grain = 0.0f;
	pp_zero.noise.fps = 0.0f;
	pp_zero.color_base.set(0, 0, 0);
	pp_zero.color_gray.set(0, 0, 0);
	pp_zero.color_add.set(0, 0, 0);

	pp_affected = pp_identity;
}

CCameraManager::~CCameraManager()
{
	for (EffectorCamIt it = m_EffectorsCam.begin(); it != m_EffectorsCam.end(); it++)
		xr_delete(*it);
	for (EffectorPPIt it = m_EffectorsPP.begin(); it != m_EffectorsPP.end(); it++)
		xr_delete(*it);
}

CEffectorCam* CCameraManager::GetCamEffector(ECamEffectorType type)
{
	for (EffectorCamIt it = m_EffectorsCam.begin(); it != m_EffectorsCam.end(); it++)
	{
		if ((*it)->eType == type)
		{
			return *it;
		}
	}
	return 0;
}

CEffectorCam* CCameraManager::AddCamEffector(CEffectorCam* ef)
{
	m_EffectorsCam_added_deffered.push_back(ef);
	return m_EffectorsCam_added_deffered.back();
}

void CCameraManager::UpdateDeffered()
{
	EffectorCamIt it = m_EffectorsCam_added_deffered.begin();
	EffectorCamIt it_e = m_EffectorsCam_added_deffered.end();
	for (; it != it_e; ++it)
	{
		CEffectorCam* Effector = *it;
		RemoveCamEffector(Effector->eType);

		if (Effector->AbsolutePositioning())
			m_EffectorsCam.push_back(Effector);
		else
			m_EffectorsCam.push_front(Effector);
	}

	m_EffectorsCam_added_deffered.clear();
}

void CCameraManager::RemoveCamEffector(ECamEffectorType type)
{
	for (EffectorCamIt it = m_EffectorsCam.begin(); it != m_EffectorsCam.end(); it++)
	{
		if ((*it)->eType == type)
		{
			OnEffectorReleased(*it);
			m_EffectorsCam.erase(it);
			return;
		}
	}
}

// demonized: removecameffector by pointer
void CCameraManager::RemoveCamEffector(CEffectorCam* ef)
{
	for (EffectorCamIt it = m_EffectorsCam.begin(); it != m_EffectorsCam.end(); it++)
	{
		CEffectorCam* cam = (*it);
		if (cam == ef)
		{
			OnEffectorReleased(cam);
			m_EffectorsCam.erase(it);
			return;
		}
	}
}

void CCameraManager::RepositionCamEffector(CEffectorCam* ef)
{
	for (EffectorCamIt it = m_EffectorsCam.begin(); it != m_EffectorsCam.end(); it++)
	{
		if (*it == ef)
		{
			m_EffectorsCam.erase(it);
			if (ef->AbsolutePositioning())
				m_EffectorsCam.push_back(ef);
			else
				m_EffectorsCam.push_front(ef);
			return;
		}
	}
}

void CCameraManager::RemoveHudMotionEffectors()
{
	for (EffectorCamIt it = m_EffectorsCam.begin(); it != m_EffectorsCam.end();)
	{
		if ((*it)->IsHudMotionEffector())
		{
			OnEffectorReleased(*it);
			it = m_EffectorsCam.erase(it);
		}
		else
			++it;
	}

	for (EffectorCamIt it = m_EffectorsCam_added_deffered.begin(); it != m_EffectorsCam_added_deffered.end();)
	{
		if ((*it)->IsHudMotionEffector())
		{
			OnEffectorReleased(*it);
			it = m_EffectorsCam_added_deffered.erase(it);
		}
		else
			++it;
	}
}

CEffectorPP* CCameraManager::GetPPEffector(EEffectorPPType type)
{
	for (EffectorPPIt it = m_EffectorsPP.begin(); it != m_EffectorsPP.end(); it++)
	{
		if ((*it)->Type() == type)
		{
			return *it;
		}
	}
	return 0;
}

ECamEffectorType CCameraManager::RequestCamEffectorId()
{
	ECamEffectorType index;
	for (index = (ECamEffectorType)effCustomEffectorStartID;
	     GetCamEffector(index);
	     index = (ECamEffectorType)(index + 1))
	{
		;
	}
	return index;
}

EEffectorPPType CCameraManager::RequestPPEffectorId()
{
	EEffectorPPType index;
	for (index = (EEffectorPPType)effCustomEffectorStartID;
	     GetPPEffector(index);
	     index = (EEffectorPPType)(index + 1))
	{
		;
	}
	return index;
}

CEffectorPP* CCameraManager::AddPPEffector(CEffectorPP* ef)
{
	RemovePPEffector(ef->Type());
	m_EffectorsPP.push_back(ef);
	return m_EffectorsPP.back();
}

void CCameraManager::RemovePPEffector(EEffectorPPType type)
{
	for (EffectorPPIt it = m_EffectorsPP.begin(); it != m_EffectorsPP.end(); it++)
	{
		if ((*it)->Type() == type)
		{
			if ((*it)->FreeOnRemove())
			{
				OnEffectorReleased(*it);
			}
			m_EffectorsPP.erase(it);
			return;
		}
	}
}

void CCameraManager::OnEffectorReleased(SBaseEffector* e)
{
	if (!e->m_on_b_remove_callback.empty())
		e->m_on_b_remove_callback();

	xr_delete(e);
}

void CCameraManager::UpdateFromCamera(const CCameraBase* C)
{
	Update(C->vPosition, C->vDirection, C->vNormal, C->f_fov, C->f_aspect,
	       g_pGamePersistent->Environment().CurrentEnv->far_plane, C->m_Flags.flags);
}

void CCameraManager::ApplyDeviceOverride(const Fvector& P, const Fvector& D, const Fvector& N, float fFOV, float fASPECT,
	float fFAR, float viewport_near)
{
	m_cam_info.p.set(P);
	m_cam_info.d.set(D);
	m_cam_info.n.set(N);
	m_cam_info.d.normalize();
	m_cam_info.n.normalize();
	m_cam_info.r.crossproduct(m_cam_info.n, m_cam_info.d);
	m_cam_info.n.crossproduct(m_cam_info.d, m_cam_info.r);
	m_cam_info.fFov = fFOV;
	m_cam_info.fAspect = fASPECT;
	m_cam_info.fFar = fFAR;
	m_cam_info.dont_apply = false;
	ApplyDevice(viewport_near);
}

void CCameraManager::Update(const Fvector& P, const Fvector& D, const Fvector& N, float fFOV_Dest, float fASPECT_Dest,
                            float fFAR_Dest, u32 flags)
{
	UpdateInternal(P, D, N, fFOV_Dest, fASPECT_Dest, fFAR_Dest, flags, false);
}

void CCameraManager::UpdateReference(const Fmatrix& cameraWorld, float fFOV, float fASPECT, float fFAR)
{
	VERIFY(_valid(cameraWorld));
	UpdateInternal(cameraWorld.c, cameraWorld.k, cameraWorld.j, fFOV, fASPECT, fFAR,
		CCameraBase::flPositionRigid | CCameraBase::flDirectionRigid, true);
}

void CCameraManager::UpdateInternal(const Fvector& P, const Fvector& D, const Fvector& N,
	float fFOV_Dest, float fASPECT_Dest, float fFAR_Dest, u32 flags, bool reference)
{
#ifdef DEBUG
    if (!Device.Paused())
    {
        VERIFY(dbg_upd_frame != Device.dwFrame);// already updated !!!
        dbg_upd_frame = Device.dwFrame;
    }
#endif // DEBUG
	if (m_base_cam_info_valid)
		m_cam_info = m_base_cam_info;

	// camera
	if (flags & CCameraBase::flPositionRigid)
		m_cam_info.p.set(P);
	else
		m_cam_info.p.inertion(P, psCamInert);
	if (flags & CCameraBase::flDirectionRigid)
	{
		m_cam_info.d.set(D);
		m_cam_info.n.set(N);
	}
	else
	{
		m_cam_info.d.inertion(D, psCamInert);
		m_cam_info.n.inertion(N, psCamInert);
	}

	// Normalize
	m_cam_info.d.normalize();
	m_cam_info.n.normalize();
	m_cam_info.r.crossproduct(m_cam_info.n, m_cam_info.d);
	m_cam_info.n.crossproduct(m_cam_info.d, m_cam_info.r);

	float aspect = Device.fHeight_2 / Device.fWidth_2;
	if (reference)
	{
		m_cam_info.fFov = fFOV_Dest;
		m_cam_info.fFar = fFAR_Dest;
		m_cam_info.fAspect = fASPECT_Dest * aspect;
	}
	else
	{
		float src = 10 * Device.fTimeDelta;
		clamp(src, 0.f, 1.f);
		float dst = 1 - src;
		m_cam_info.fFov = m_cam_info.fFov * dst + fFOV_Dest * src;
		m_cam_info.fFar = m_cam_info.fFar * dst + fFAR_Dest * src;
		m_cam_info.fAspect = m_cam_info.fAspect * dst + (fASPECT_Dest * aspect) * src;
	}
	m_cam_info.dont_apply = false;

	// Native action and stance effectors layer over the solved Reference base.
	UpdateCamEffectors();

	UpdatePPEffectors();

	m_base_cam_info = m_cam_info;
	m_base_cam_info_valid = true;

	if (false == m_cam_info.dont_apply && m_bAutoApply && !reference)
		ApplyDevice(VIEWPORT_NEAR);

	UpdateDeffered();
}

bool CCameraManager::ProcessCameraEffector(CEffectorCam* eff)
{
	if (eff->Valid() && eff->ProcessCam(m_cam_info))
	{
		return true;
	}
	else
	{
		if(eff->AllowProcessingIfInvalid())
		{
			eff->ProcessIfInvalid(m_cam_info);
		}

		return false;
	}
	return true;
}

void CCameraManager::UpdateCamEffectors()
{
	if (m_EffectorsCam.empty()) return;

	for(auto it	= m_EffectorsCam.begin(); it != m_EffectorsCam.end();)
	{
		CEffectorCam* eff = (*it);
		if(!ProcessCameraEffector(eff))
		{
			it = m_EffectorsCam.erase(it);
			OnEffectorReleased(eff);
		}
		else
		{
			++it;
		}
	}

	m_cam_info.d.normalize();
	m_cam_info.n.normalize();
	m_cam_info.r.crossproduct(m_cam_info.n, m_cam_info.d);
	m_cam_info.n.crossproduct(m_cam_info.d, m_cam_info.r);
}

void CCameraManager::UpdatePPEffectors()
{
	pp_affected.validate("before applying pp");

	int _count = 0;
	if (m_EffectorsPP.size())
	{
		bool b = false;
		pp_affected = pp_identity;
		for (int i = m_EffectorsPP.size() - 1; i >= 0; --i)
		{
			CEffectorPP* eff = m_EffectorsPP[i];
			SPPInfo l_PPInf = pp_zero;
			if (eff->Valid() && eff->Process(l_PPInf))
			{
				++_count;
				if (!b)
				{
					pp_affected.add(l_PPInf);
					pp_affected.sub(pp_identity);
					pp_affected.validate("in cycle");
				}
				if (!eff->bOverlap)
				{
					b = true;
					pp_affected = l_PPInf;
				}
			}
			else
				RemovePPEffector(eff->Type());
		}
		if (0 == _count)
			pp_affected = pp_identity;
		else
			pp_affected.normalize();
	}
	else
	{
		pp_affected = pp_identity;
	}

	if (!positive(pp_affected.noise.grain))
		pp_affected.noise.grain = pp_identity.noise.grain;

	pp_affected.validate("after applying pp");
}

extern float psHUD_FOV;
extern float psCAM_ATTACHED_FOV;

void CCameraManager::ApplyDevice(float _viewport_near)
{
	// Device params
	Device.mView.build_camera_dir(m_cam_info.p, m_cam_info.d, m_cam_info.n);
	Device.mInvView.invert(Device.mView);

	Device.vCameraPosition.set(m_cam_info.p);
	Device.vCameraDirection.set(m_cam_info.d);
	Device.vCameraTop.set(m_cam_info.n);
	Device.vCameraRight.set(m_cam_info.r);

	// projection
	Device.fFOV = m_cam_info.fFov;
	Device.fASPECT = m_cam_info.fAspect;
	//--#SM+# Begin-- +SecondVP+
	// Recalculate scene FOV for SecondVP frame
	if (!Device.true_pip_on && Device.m_SecondViewport.IsSVPFrame())
	{
		// For the second viewport, set FOV from HUD shader constants
		Device.fFOV = g_pGamePersistent->m_pGShaderConstants->hud_params.y;

		// Mark the second viewport camera as ready
		Device.m_SecondViewport.isCamReady = true;
	}
	else
		Device.m_SecondViewport.isCamReady = false;

	Device.mProject.build_projection(deg2rad(Device.fFOV), m_cam_info.fAspect, _viewport_near, m_cam_info.fFar);
	Device.mProjectHud.build_projection(
		deg2rad(BodycamReference::DeviceHudFov(Device, psHUD_FOV)), Device.fASPECT, R_VIEWPORT_NEAR, m_cam_info.fFar);
	BodycamReference::ApplyHudClipScale(Device.mProjectHud, Device);
	Device.mProjectCamAttached.build_projection(deg2rad(psCAM_ATTACHED_FOV * 83.f), Device.fASPECT, R_VIEWPORT_NEAR, m_cam_info.fFar);
	Device.mProject3DIcons.build_projection_ortho(UI_3D_ICON_ORTHO_HEIGHT / Device.fASPECT,
		UI_3D_ICON_ORTHO_HEIGHT, UI_3D_ICON_NEAR_PLANE, UI_3D_ICON_FAR_PLANE);

	Device.mInvProject.invert(Device.mProject);
	Device.mInvProjectHud.invert(Device.mProjectHud);
	// Refresh frame_camera immediately on main-camera ApplyDevice so UI/scripts running later in
	// FrameMove() (e.g. world2ui interaction dots in HUD().OnFrame()) project with frame N instead of N-1.
	if (!Device.m_SecondViewport.isCamReady)
	{
		Device.frame_camera.position = Device.vCameraPosition;
		Device.frame_camera.direction = Device.vCameraDirection;
		Device.frame_camera.top = Device.vCameraTop;
		Device.frame_camera.right = Device.vCameraRight;
		Device.frame_camera.view = Device.mView;
		Device.frame_camera.inv_view = Device.mInvView;
		Device.frame_camera.inv_project = Device.mInvProject;
		Device.frame_camera.project_hud = Device.mProjectHud;
		Device.frame_camera.project_cam = Device.mProjectCamAttached;
		Device.frame_camera.full_transform.mul(Device.mProject, Device.mView);
		Device.frame_camera.fov = Device.fFOV;
		Device.frame_camera.aspect = Device.fASPECT;
	}
	//--#SM+# End--

	if (g_pGamePersistent && g_pGamePersistent->m_pMainMenu->IsActive())
		ResetPP();
	else
		ApplyPP();
}

// pip the pp half of ApplyDevice, callable on its own
void CCameraManager::ApplyPP()
{
	pp_affected.validate("apply device");
	// postprocess
	IRender_Target* T = ::Render->getTarget();
	T->set_duality_h(pp_affected.duality.h);
	T->set_duality_v(pp_affected.duality.v);
	T->set_blur(pp_affected.blur);
	T->set_gray(pp_affected.gray);
	T->set_noise(pp_affected.noise.intensity);

	clamp(pp_affected.noise.grain, EPS_L, 1000.0f);

	T->set_noise_scale(pp_affected.noise.grain);

	T->set_noise_fps(pp_affected.noise.fps);
	T->set_color_base(pp_affected.color_base);
	T->set_color_gray(pp_affected.color_gray);
	T->set_color_add(pp_affected.color_add);

	T->set_cm_imfluence(pp_affected.cm_influence);
	T->set_cm_interpolate(pp_affected.cm_interpolate);
	T->set_cm_textures(pp_affected.cm_tex1, pp_affected.cm_tex2);
}

void CCameraManager::ResetPP()
{
	IRender_Target* T = ::Render->getTarget();
	T->set_duality_h(pp_identity.duality.h);
	T->set_duality_v(pp_identity.duality.v);
	T->set_blur(pp_identity.blur);
	T->set_gray(pp_identity.gray);
	T->set_noise(pp_identity.noise.intensity);
	T->set_noise_scale(pp_identity.noise.grain);
	T->set_noise_fps(pp_identity.noise.fps);
	T->set_color_base(pp_identity.color_base);
	T->set_color_gray(pp_identity.color_gray);
	T->set_color_add(pp_identity.color_add);
	T->set_cm_imfluence(0.0f);
	T->set_cm_interpolate(1.0f);
	T->set_cm_textures("", "");
}

void CCameraManager::Dump()
{
	Fmatrix mInvCamera;
	Fvector _R, _U, _T, _P;

	mInvCamera.invert(Device.mView);
	_R.set(mInvCamera._11, mInvCamera._12, mInvCamera._13);
	_U.set(mInvCamera._21, mInvCamera._22, mInvCamera._23);
	_T.set(mInvCamera._31, mInvCamera._32, mInvCamera._33);
	_P.set(mInvCamera._41, mInvCamera._42, mInvCamera._43);
	Log("CCameraManager::Dump::vPosition = ", _P);
	Log("CCameraManager::Dump::vDirection = ", _T);
	Log("CCameraManager::Dump::vNormal = ", _U);
	Log("CCameraManager::Dump::vRight = ", _R);
}
