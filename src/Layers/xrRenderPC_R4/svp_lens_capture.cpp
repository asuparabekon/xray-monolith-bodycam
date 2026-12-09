#include "stdafx.h"
#include "../xrRender/FBasicVisual.h"
#include "../xrRender/SkeletonX.h"

// Keeps a scope lens, reflex or late-pass mesh of the HUD for the true-PiP draws.
// False when the mesh is left to the stock path.
bool CDSGraphManager::svp_capture_lens(dxRender_Visual* pVisual, Fmatrix* xform, ShaderElement* sh, float distSQ, float SSA)
{
	if (sh->flags.iScopeLense == 3)
	{
		auto lens_center = [](dxRender_Visual* visual, Fmatrix* root, Fvector& center)
		{
			Fmatrix world = *root;
			if (CSkeletonX* skeleton = fast_dynamic_cast<CSkeletonX*>(visual))
			{
				if (!skeleton->SVP_LensBoneVisible())
					return false;
				Fmatrix bone;
				if (skeleton->SVP_LensBoneXform(bone))
					world.mulB_43(bone);
			}
			world.transform_tiny(center, visual->getVisData().sphere.P);
			return true;
		};
		// HUD lens animation may cross the eye plane
		Fvector lp;
		if (!lens_center(pVisual, xform, lp))
			return true;
		// lens roles order along the weapon forward axis, the camera plays no part
		Fvector wfwd;
		wfwd.set(xform->k);
		wfwd.normalize_safe();
		const float lens_axial = lp.dotproduct(wfwd);
		if (!_valid(lens_axial))
			return true;

		// The ocular is the rear lens along the weapon axis
		auto& M = RGraph.mapScopeHUDSorted;
		bool keep_oc = M.empty();
		if (!keep_oc)
		{
			auto& f = M.front();
			Fvector ep;
			if (!lens_center(f.pVisual, f.pMatrix, ep))
			{
				M.clear();
				keep_oc = true;
			}
			else
			{
				const float previous_axial = ep.dotproduct(wfwd);
				keep_oc = !_valid(previous_axial) || lens_axial < previous_axial;
			}
		}
		if (keep_oc)
		{
			M.clear();
			M.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
				i_mask[CDSGraphManager::fl_hud], val_fCustomFOV, val_hud_role);
		}

		// The objective is the front lens along the weapon axis
		auto& O = RGraph.mapScopeHUDObjective;
		bool keep_obj = O.empty();
		if (!keep_obj)
		{
			auto& f = O.front();
			Fvector op;
			if (!lens_center(f.pVisual, f.pMatrix, op))
			{
				O.clear();
				keep_obj = true;
			}
			else
			{
				const float previous_axial = op.dotproduct(wfwd);
				keep_obj = !_valid(previous_axial) || lens_axial > previous_axial;
			}
		}
		if (keep_obj)
		{
			O.clear();
			O.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
				i_mask[CDSGraphManager::fl_hud], val_fCustomFOV, val_hud_role);
		}
		return true;
	}
	if (sh->flags.iScopeLense == 10)
	{
		// dedup per visual, the HUD capture inserts the same reflex mesh many times per frame and
		// draw_reflex would otherwise draw it hundreds of times
		for (const auto& n : RGraph.mapReflexHUDSorted)
			if (n.pVisual == pVisual)
				return true;
		RGraph.mapReflexHUDSorted.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
			i_mask[CDSGraphManager::fl_hud], val_fCustomFOV, val_hud_role);
		return true;
	}
	if (sh->flags.iScopeLense == 11)
	{
		// non-lens late-pass mesh (3DSS transparent housing / cutout / thermal overlay), kept out
		// of the eyepiece capture and drawn after the lens composite, once per visual
		for (const auto& n : RGraph.mapScopeHUDOverlay)
			if (n.pVisual == pVisual && n.pMatrix == xform)
				return true;
		RGraph.mapScopeHUDOverlay.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
			i_mask[CDSGraphManager::fl_hud], val_fCustomFOV, val_hud_role);
		return true;
	}
	if (Device.m_SecondViewport.IsSVPActive())
		return true; // the SVP composite draws the whole lens, skip the back-glass / zwrite
	return false; // a fake / not-yet-active optic, left to the legacy ==1/==2 handling
}
