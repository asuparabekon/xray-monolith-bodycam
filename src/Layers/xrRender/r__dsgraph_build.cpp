#include "stdafx.h"

#include "fhierrarhyvisual.h"
#include "SkeletonCustom.h"
#include "SkeletonX.h"
#include "../../xrEngine/fmesh.h"
#include "../../xrEngine/irenderable.h"

#include "flod.h"
#include "particlegroup.h"
#include "FTreeVisual.h"

using namespace R_dsgraph;

////////////////////////////////////////////////////////////////////////////////////////////////////
// Scene graph actual insertion and sorting ////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
float r_ssaDISCARD;
float r_ssaDONTSORT;
float r_ssaLOD_A, r_ssaLOD_B;
float r_ssaGLOD_start, r_ssaGLOD_end;
float r_ssaHZBvsTEX;

ICF float CalcSSA(float& distSQ, Fvector& C, float R, const Fvector& eye = Device.vCameraPosition)
{
	distSQ = eye.distance_to_sqr(C) + EPS;
    return (R * R / distSQ);
}

ICF float CalcSSA(float& distSQ, Fvector& C, dxRender_Visual* V)
{
    return CalcSSA(distSQ, C, V->vis.sphere.R);
}

// F8: HUD items (not camera-attached ones) are in the HUD frame; measure them from the main eye in that frame
// (HUD inserts only happen in the main viewport)
ICF bool HudFrameInsert(IDSGraphManager& graph)
{
	return graph.get_HUD() && !graph.get_CamAttached();
}

ICF Fvector InsertEye(bool hud_frame)
{
	return hud_frame ? Device.vCameraPositionHud : Device.vCameraPosition;
}

ICF bool R4FullDetailRejectStatic(dxRender_Visual* pVisual, bool normalPhase)
{
#if RENDER == R_R4
	if (ps_r4_full_detail_distance_scale >= 1.f || !normalPhase ||
		pVisual->flags.test(IRenderVisualFlags::eIgnoreOptimization) || !g_pGamePersistent ||
		!g_pGamePersistent->Environment().CurrentEnv)
		return false;
	// pip the scope renders from this main-view graph and magnifies past the full-detail range
	if (Device.m_SecondViewport.IsSVPActive())
		return false;

	// Keep the engine's normal LOD selection alive beyond the full-detail range.
	if (pVisual->Type == MT_LOD)
		return false;

	const float farPlane = g_pGamePersistent->Environment().CurrentEnv->far_plane;
	const float fullDetailDistance = std::max(100.f, farPlane * ps_r4_full_detail_distance_scale);
	float distanceSquared;
	const float ssa = CalcSSA(distanceSquared, pVisual->vis.sphere.P, pVisual);
	const float nearestDistance = _sqrt(distanceSquared) - pVisual->vis.sphere.R;
	if (nearestDistance <= fullDetailDistance)
		return false;

	const float transitionRange = std::max(1.f, farPlane - fullDetailDistance);
	const float transition = clampr((nearestDistance - fullDetailDistance) / transitionRange, 0.f, 1.f);
	return ssa <= r_ssaDISCARD * (1.f + transition * 11.f);
#else
	return false;
#endif
}

// The static walk stalls on each visual's first touch (flags, Type, vis, shader): fetch the next sibling's lines while
// the current one is walked. A prefetch changes no result.
ICF void prefetch_next_visual(const xr_vector<IRenderVisual*>& children, size_t i)
{
	if (i + 1 >= children.size() || !children[i + 1])
		return;
	const dxRender_Visual* V = (const dxRender_Visual*)children[i + 1];
	_mm_prefetch((const char*)&V->flags, _MM_HINT_T0);
	_mm_prefetch((const char*)&V->Type, _MM_HINT_T0);
	_mm_prefetch((const char*)&V->shader, _MM_HINT_T0);
}

// HOM query for static nodes, tallied per stats graph; the answer is unchanged
static BOOL static_hom_visible(int slot, vis_data& vis)
{
	const bool memo = Device.dwFrame < vis.hom_frame;
	const BOOL visible = RImplementation.HOM.visible(vis);
	if (ps_r__svp_stats && slot >= 0)
	{
		++svp_counters.st_hom_query[slot];
		svp_counters.st_hom_skip[slot] += memo;
		svp_counters.st_hom_reject[slot] += !visible;
	}
	return visible;
}

void CDSGraphManager::r_dsgraph_insert_dynamic(dxRender_Visual *pVisual, Fmatrix* xform)
{
	Shader* const draw_shader = pVisual->DrawShader();
	Fvector Center;
	xform->transform_tiny(Center, pVisual->vis.sphere.P);
    // Attachments can submit the same visual at several instance transforms in one pass.
    if (!get_UI3D() && val_pObject && !val_pObject->dcast_CObject())
    {
        owned_transforms.push_back(*xform);
        xform = &owned_transforms.back();
    }
    if (get_UI3D())
    {
        VERIFY(draw_shader);
        const float distance_squared = Device.vCameraPosition.distance_to_sqr(Center);
#if RENDER == R_R4
        // Match main's DX11 icon classification and SSA test, outside world HOM culling.
        const float icon_ssa = pVisual->vis.sphere.R / (distance_squared + EPS);
        if (icon_ssa <= r_ssaDISCARD) return;
        ShaderElement* shader = RImplementation.rimp_select_sh_dynamic(pVisual, distance_squared + EPS);
        if (!shader) return;
#endif
        owned_transforms.push_back(*xform);
        Fmatrix* icon_transform = &owned_transforms.back();
#if RENDER == R_R4
        if (shader->flags.bStrictB2F)
            RGraph.mapUI3DSorted.emplace_back(distance_squared + EPS, icon_ssa, nullptr, pVisual, icon_transform, shader, false);
        else
        {
            RGraph.mapUI3D.emplace_back(distance_squared + EPS, icon_ssa, nullptr, pVisual, icon_transform, shader, false);
            if (shader->flags.bEmissive)
                RGraph.mapUI3DEmissive.emplace_back(distance_squared + EPS, icon_ssa, nullptr, pVisual,
                    icon_transform, draw_shader->E[4]._get(), false);
        }
#else
        // DX8/9/10 use the dedicated icon shader for every mesh, far to near.
        RGraph.mapUI3DSorted.emplace_back(distance_squared, 1.f, nullptr, pVisual, icon_transform, nullptr, false);
#endif
        return;
    }


	const bool hud_frame = HudFrameInsert(*this);
	float distSQ;
	float SSA = CalcSSA(distSQ, Center, pVisual->vis.sphere.R, InsertEye(hud_frame));
	bool scope_only = false;
#ifdef USE_DX11
    texture_stream::hint(draw_shader, SSA, get_HUD());
#endif
    Flags16& flags = pVisual->flags;
    ShaderElement* sh_d = draw_shader->E[4]._get();
    if (!(flags.test(IRenderVisualFlags::eIgnoreOptimization) || (sh_d && sh_d->flags.bEmissive)))
    {
		// pip the ssa is main-view, the magnified scope replays this shared graph and resolves
		// mag-times smaller parts (distant NPC heads), scale the discard by the scope coverage
		float ssa_discard = r_ssaDISCARD;
		bool relaxed = false;
		{
			extern float g_pip_scope_ratio;
			extern float g_pip_scope_magnification;
			if (ps_r__svp_npc_detail && Device.true_pip_on && Device.m_SecondViewport.IsSVPActive()
				&& g_pip_scope_magnification > 1.f)
			{
				const float m = g_pip_scope_ratio * g_pip_scope_magnification;
				// Only ever relax it: a wide authored field (m < 1) must not discard more than the main view.
				if (m > 1.f)
				{
					ssa_discard /= m * m;
					relaxed = true;
				}
			}
		}
        if (SSA < ssa_discard)
        {
            //Msg("SSA %.2f discarded", SSA);
            return;
        }
        // the main camera's graph is the one the scope replays; shadow graphs keep their items as before
        scope_only = relaxed && SSA < r_ssaDISCARD && i_mask[CDSGraphManager::fl_normal];
    }
    

	// HOM occlusion culling for dynamic objects; HUD meshes draw over the world, so nothing in it hides them
	// (a weapon's laser dot is a quad tens of metres ahead, inside the wall it lights)
    if (ps_r__common_flags.test(RFLAG_HOM_DYNAMIC) && !get_HUD())
    {
#if RENDER!=R_R1
        if (main_occlusion())
#endif
        {
            Fbox world_bb;
            world_bb.xform(pVisual->vis.box, *xform);
            if (!RImplementation.HOM.visible(world_bb) && !(bus_layer_bits && ((val_busTag & bus_layer_bits) || ShaderBus::layer_root(val_pObject))
                && !pVisual->dcast_ParticleCustom()))
                return;
        }
    }

	// an object the game does not draw goes to the object mask alone
	if (bus_mask_only)
	{
		if (ShaderElement* sh = RImplementation.rimp_select_sh_dynamic(pVisual, distSQ))
			bus_hidden.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh, false, val_fCustomFOV, 0, val_busTag);
		return;
	}

	// Distortive geometry should be marked and R2 special-cases it
	// a) Allow to optimize RT order
	// b) Should be rendered to special distort buffer in another pass
	VERIFY(draw_shader);

	if (sh_d && sh_d->flags.bDistort && i_mask[sh_d->flags.iPriority/2])
	{
		// pip the weapon's own hud-mode heat haze paints its warp across the composited lens while
		// scoped, drop just that, psi and controller filter overlays keep rendering
		bool drop = false;
		if (ps_r__svp_skip_hud_distort && Device.true_pip_on && Device.m_SecondViewport.IsSVPActive())
		{
			IParticleCustom* pc = pVisual->dcast_ParticleCustom();
			drop = pc && pc->GetHudMode() && pc->GetWeaponFX();
		}
		if (!drop)
		{
			if (val_fCustomFOV != 0.f)
				RGraph.mapCustomFOVSorted.Distort.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh_d, false, val_fCustomFOV);
			else if (i_mask[CDSGraphManager::fl_hud])
				RGraph.mapHUDSorted.Distort.emplace_back(
					distSQ, SSA, val_pObject, pVisual, xform, sh_d, i_mask[CDSGraphManager::fl_hud], val_fCustomFOV, val_hud_role);
			else
				RGraph.mapDynamicSorted.Distort.emplace_back(
					distSQ, SSA, val_pObject, pVisual, xform, sh_d, i_mask[CDSGraphManager::fl_hud]).scope_only = scope_only;
		}
	}

	// Select shader
	ShaderElement* sh = RImplementation.rimp_select_sh_dynamic(pVisual, distSQ);

	if (0==sh)
		return;
	u32 shader_priority = sh->flags.iPriority/2;
	if (!i_mask[shader_priority])
		return;

	// Create common node
	// NOTE: Invisible elements exist only in R1

#if RENDER == R_R4
    if (Device.true_pip_on && i_mask[CDSGraphManager::fl_hud] && sh->flags.bScopePhysicalGlass)
    {
        auto& glass = RGraph.mapPhysicalScopeGlass;
        bool present = false;
        for (const auto& item : glass)
            if (item.pVisual == pVisual && item.pMatrix == xform) present = true;
        if (!present) glass.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
            true, val_fCustomFOV, val_hud_role);
    }
#endif
#if defined(USE_DX11) //  Redotix99: for 3D Shader Based Scopes
	// pip true-PiP scope capture, keep the eye-nearest eyepiece lens (==3) for the SVP composite, and
	// once the SVP is active drop the back-glass (==1) / zwrite (==2) since the SVP draws the whole lens
	if (Device.true_pip_on && sh->flags.iScopeLense > 0 && svp_capture_lens(pVisual, xform, sh, distSQ, SSA))
		return;
	switch (sh->flags.iScopeLense) {
		case 0:
			break;

		case 1: {
			(get_CamAttached() ? RGraph.mapCamAttached : RGraph.mapHUD)
				.emplace_back(EPS, SSA, val_pObject, pVisual, xform, sh, get_HUD(), val_fCustomFOV, val_hud_role,
					val_busTag | (get_HUD() ? ShaderBus::hud_lens : 0));

			// SSS: Deprecated
			/*if (!sh->passes[0]->ps->hud_disabled)
			{
				HUDMask_Node* N2 = HUDMask.insertInAnyWay(EPS);
				N2->val.ssa = SSA;
				N2->val.pObject = RI.val_pObject;
				N2->val.pVisual = pVisual;
				N2->val.Matrix = *RI.val_pTransform;
				N2->val.se = sh;
			}*/
			return;
		}

		case 2: {
			(get_CamAttached() ? RGraph.mapScopeCamAttached : RGraph.mapScopeHUD).emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
				get_HUD(), val_fCustomFOV, val_hud_role, val_busTag | (get_HUD() ? ShaderBus::hud_lens : 0));
			return;
		}

		case 3:
		case 11: { // pip ==11 is a 3DSS non-lens late-pass mesh, stock 3DSS sorts it with the lens
			if (get_CamAttached())
				RGraph.mapScopeCamAttachedSorted.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
					get_HUD(), val_fCustomFOV, val_hud_role);
			else
				RGraph.mapScopeHUDSorted.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
					get_HUD(), val_fCustomFOV, val_hud_role);

            // SSS 24's main-view lists: the PiP scope pass keeps out of them
            if (RImplementation.o.ssfx_core && !Device.m_SecondViewport.m_render_pass_is_svp)
                RGraph.mapScopeHUDFix.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh, i_mask[CDSGraphManager::fl_hud]);
			return;
		}

		case 10: { // 3DSS reflex reticle on the HUD: drawn in the reticle pass, with the reticle glow
			if (!scope_3D_fake_enabled || !i_mask[CDSGraphManager::fl_hud])
				break;
			RGraph.mapScopeReflexHUD.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
				i_mask[CDSGraphManager::fl_hud], val_fCustomFOV, val_hud_role);
			return;
		}
	}

    if (sh->flags.afterUpscaling > 0 && !Device.m_SecondViewport.m_render_pass_is_svp)
    {
        RGraph.afterUpscaling.emplace_back(EPS, SSA, val_pObject, pVisual, xform, sh, i_mask[CDSGraphManager::fl_hud]);
        return;
    }

#endif
    if (get_HUD() && val_fCustomFOV != 0.f)
    {
        if (sh->flags.bStrictB2F)
            RGraph.mapCustomFOVSorted.Sorted.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh, false, val_fCustomFOV);
        else
            RGraph.mapCustomFOV.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh, false, val_fCustomFOV, 0, val_busTag);
#if RENDER != R_R1
        if (sh->flags.bEmissive)
            RGraph.mapCustomFOVSorted.Emissive.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh_d, false, val_fCustomFOV);
#endif
        return;
    }

	// HUD rendering
	if (i_mask[CDSGraphManager::fl_hud])
	{
		if (sh->flags.bStrictB2F)
		{
#if RENDER!=R_R1
			if (sh->flags.bEmissive)
			{
				if (i_mask[CDSGraphManager::fl_cam])
					RGraph.mapCamAttachedSorted.Emissive.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh_d, i_mask[CDSGraphManager::fl_cam]);
				else
					RGraph.mapHUDSorted.Emissive.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh_d,
						i_mask[CDSGraphManager::fl_hud], val_fCustomFOV, val_hud_role);
			}
#endif // RENDER!=R_R1
			if (i_mask[CDSGraphManager::fl_cam])
				RGraph.mapCamAttachedSorted.Sorted.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh, i_mask[CDSGraphManager::fl_cam]);
			else
				RGraph.mapHUDSorted.Sorted.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
					i_mask[CDSGraphManager::fl_hud], val_fCustomFOV, val_hud_role);
			return;
		}
		else
		{
			if (i_mask[CDSGraphManager::fl_cam])
				RGraph.mapCamAttached.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh, i_mask[CDSGraphManager::fl_cam], 0.f, 0, val_busTag);
			else
			{
				RGraph.mapHUD.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
					i_mask[CDSGraphManager::fl_hud], val_fCustomFOV, val_hud_role, val_busTag);
#if RENDER==R_R4
				if (!Device.m_SecondViewport.m_render_pass_is_svp)
					RGraph.HUDMask.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
					i_mask[CDSGraphManager::fl_hud], val_fCustomFOV, val_hud_role, val_busTag);
#endif
			}

			/*
#if RENDER==R_R4
			if (RImplementation.o.ssfx_core && !sh->passes[0]->ps->hud_disabled)
			{
				HUDMask_Node* N2 = val_bCamAttached ? HUDMaskCamAttached.insertInAnyWay(distSQ) : HUDMask.insertInAnyWay(distSQ);
				N2->val.ssa = SSA;
				N2->val.pObject = RI.val_pObject;
				N2->val.pVisual = pVisual;
				N2->val.Matrix = *RI.val_pTransform;
				N2->val.se = sh;
			}
#endif*/

#if RENDER!=R_R1
			if (sh->flags.bEmissive)
			{
				if (i_mask[CDSGraphManager::fl_cam])
					RGraph.mapCamAttachedSorted.Emissive.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh_d, i_mask[CDSGraphManager::fl_cam]);
				else
					RGraph.mapHUDSorted.Emissive.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh_d,
						i_mask[CDSGraphManager::fl_hud], val_fCustomFOV, val_hud_role);
			}
				
#endif	//	RENDER!=R_R1

			return;
		}
	}

	// Shadows registering
#if RENDER==R_R1
	DSGraphItem<u32, false> item = { 0, SSA, val_pObject, pVisual, xform, nullptr, get_HUD(), val_fCustomFOV };
	R_dsgraph::mapDSGraphItemsMap<u32, false>::TNode N = { 0, item };
	RImplementation.L_Shadows->add_element(N);
#endif
	if (i_mask[CDSGraphManager::fl_invisible])
		return;

	// strict-sorting selection
	if (sh->flags.bStrictB2F && !pVisual->dcast_ParticleCustom())
	{
		auto& graph = val_fCustomFOV != 0.f ? RGraph.mapCustomFOVSorted.Sorted : RGraph.mapDynamicSorted.Sorted;
		graph.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh, get_HUD(), val_fCustomFOV, 0, val_busTag).scope_only = scope_only;
		return;
	}

#if RENDER!=R_R1
	// Emissive geometry should be marked and R2 special-cases it
	// a) Allow to skeep already lit pixels
	// b) Allow to make them 100% lit and really bright
	// c) Should not cast shadows
	// d) Should be rendered to accumulation buffer in the second pass
	if (sh->flags.bEmissive)
	{
		auto& graph = val_fCustomFOV != 0.f ? RGraph.mapCustomFOVSorted.Emissive : RGraph.mapDynamicSorted.Emissive;
		graph.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh_d, get_HUD(), val_fCustomFOV).scope_only = scope_only;
	}

	if (sh->flags.bWmark && i_mask[CDSGraphManager::fl_wmarks])
	{
		if (i_mask[CDSGraphManager::fl_hud])
			RGraph.mapHUDSorted.Wmark.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh,
				i_mask[CDSGraphManager::fl_hud], val_fCustomFOV, val_hud_role);
		else
			RGraph.mapDynamicSorted.Wmark.emplace_back(distSQ, SSA, val_pObject, pVisual, xform, sh, get_HUD(), val_fCustomFOV).scope_only = scope_only;
		return;
	}
#endif

	for (u32 iPass = 0; iPass < sh->passes.size(); ++iPass)
	{
		// the most common node
		
		if (sh->passes[iPass] == nullptr)
		{
			continue;
		}

		SPass& pass = *sh->passes[iPass];

#if RENDER==R_R1
		AddToRenderQueue(RGraph.mapDynamicPasses[shader_priority][iPass], item, pass);
#else
		R_dsgraph::DSGraphItem<u32, false> item{ 0, SSA, val_pObject, pVisual, xform, sh, get_HUD(), val_fCustomFOV, 0, val_busTag };
		item.scope_only = scope_only;
		AddToRenderQueue(RGraph.mapDynamicPasses[shader_priority][iPass], item, pass);
#endif
	}
}

extern float ps_r__ssaDISCARD_exp;
extern float ps_r__ssaDISCARD_fade_k;
void CDSGraphManager::r_dsgraph_insert_static(dxRender_Visual *pVisual)
{
	Shader* const draw_shader = pVisual->DrawShader();
	if (m_static_seen.find(pVisual) != m_static_seen.end())
	{
		if (PortalTraverseDbg_Enabled())
		{
			PortalTraverseDebugStats& dbg = PortalTraverseDbg_Get();
			const bool opt_bucket = PortalTraverseDbg_IsOptions(i_options);
			++dbg.static_dedup_skipped;
			if (opt_bucket)
				++dbg.static_dedup_skipped_opt;
			else
				++dbg.static_dedup_skipped_noopt;
		}
		return;
	}
	m_static_seen.insert(pVisual);
	if (PortalTraverseDbg_Enabled())
	{
		PortalTraverseDebugStats& dbg = PortalTraverseDbg_Get();
		const bool opt_bucket = PortalTraverseDbg_IsOptions(i_options);
		++dbg.static_dedup_seen;
		if (opt_bucket)
			++dbg.static_dedup_seen_opt;
		else
			++dbg.static_dedup_seen_noopt;
	}

	float distSQ;
	float SSA = CalcSSA(distSQ, pVisual->vis.sphere.P, pVisual);
#ifdef USE_DX11
    texture_stream::hint(draw_shader, SSA, false);
#endif
    Flags16& flags = pVisual->flags;
    ShaderElement* sh_d = draw_shader->E[4]._get();
    if (!(flags.test(IRenderVisualFlags::eIgnoreOptimization) || (sh_d && sh_d->flags.bEmissive)))
    {
        if (SSA < r_ssaDISCARD)
            return;

        // demonized: Replace hard cutoff with gradient cutoff
        // Smaller objects that fail the SSA test will still render depending on how much smaller they are than the discard limit.
        // Reduces the "rendering radius" effect and makes pop-in less noticeable
        // Allows to increase the discard limit for better performance without making pop-in much worse
        // Define where the "thinning" begins. 
        // E.g., objects 4x the size of the discard limit start fading.
        float fade_start = r_ssaDISCARD * ps_r__ssaDISCARD_fade_k;

        // The Gradient Zone
        if (SSA < fade_start)
        {
            // Calculate a linear survival probability between 0.0 and 1.0
            float survival_chance = (SSA - r_ssaDISCARD) / (fade_start - r_ssaDISCARD);

            // Convert the 32-bit hash to a float between 0.0 and 1.0
            // Multiplying by 1.0 / 2^32 is faster than float division
            u32 hash = GetFvectorHash(pVisual->vis.sphere.P);
            constexpr float hash_to_float = 1.0f / 4294967296.0f;
            float val = hash * hash_to_float;

            // If the object's hash value is higher than its survival chance, cull it
            if (val > _powf(survival_chance, ps_r__ssaDISCARD_exp))
                return;
        }
    }

	// Distortive geometry should be marked and R2 special-cases it
	// a) Allow to optimize RT order
	// b) Should be rendered to special distort buffer in another pass
	VERIFY(draw_shader);
	if (sh_d && sh_d->flags.bDistort && i_mask[sh_d->flags.iPriority/2])
		RGraph.mapStaticSorted.Distort.emplace_back(distSQ, SSA, nullptr, pVisual, &Fidentity, sh_d, false);

	// Select shader
	ShaderElement* sh = RImplementation.rimp_select_sh_static(pVisual, distSQ);

	if (0 == sh)
		return;
	u32 shader_priority = sh->flags.iPriority / 2;
	if (!i_mask[shader_priority])
		return;

	// Water rendering
#if RENDER==R_R4
    if (sh->flags.isWater && (RImplementation.o.ssfx_water || RImplementation.o.ssfx_ice))
	{
		RGraph.mapWater.emplace_back(distSQ, SSA, nullptr, pVisual, &Fidentity, sh, false);
		return;
	}
#endif

	// strict-sorting selection
	if (sh->flags.bStrictB2F)
	{
		RGraph.mapStaticSorted.Sorted.emplace_back(distSQ, SSA, nullptr, pVisual, &Fidentity, sh, false);
		return;
	}

#if RENDER!=R_R1
	// Emissive geometry should be marked and R2 special-cases it
	// a) Allow to skeep already lit pixels
	// b) Allow to make them 100% lit and really bright
	// c) Should not cast shadows
	// d) Should be rendered to accumulation buffer in the second pass
	if (sh->flags.bEmissive)
		RGraph.mapStaticSorted.Emissive.emplace_back(distSQ, SSA, nullptr, pVisual, &Fidentity, sh_d, false );

	if (sh->flags.bWmark && i_mask[CDSGraphManager::fl_wmarks])
	{
		RGraph.mapStaticSorted.Wmark.emplace_back(distSQ, SSA, nullptr, pVisual, &Fidentity, sh, false);
		return;
	}
#endif

	if (ps_r__svp_stats && stat_slot >= 0)
	{
		if (pVisual->Type == MT_TREE_ST || pVisual->Type == MT_TREE_PM)
			++svp_counters.st_leaf_mu[stat_slot];
		else
			++svp_counters.st_leaf_plain[stat_slot];
	}

	for (u32 iPass = 0; iPass < sh->passes.size(); ++iPass)
	{
		// the most common node
		if (sh->passes[iPass] == nullptr)
			continue;

		SPass& pass	= *sh->passes[iPass];

		AddToRenderQueue(RGraph.mapStaticPasses[shader_priority][iPass], { 0, SSA, nullptr, pVisual, nullptr, nullptr, false }, pass);
	}
}

void CDSGraphManager::AddToRenderQueue(R_dsgraph::RenderQueue& queue, const R_dsgraph::DSGraphItem<u32, false>& item, const SPass& pass)
{
	if (PortalTraverseDbg_Enabled())
	{
		PortalTraverseDebugStats& dbg = PortalTraverseDbg_Get();
		const bool opt_bucket = PortalTraverseDbg_IsOptions(i_options);
		// Static items use nullptr matrix/object in current pipeline.
		if (item.pMatrix == nullptr && item.pObject == nullptr)
		{
			++dbg.queue_static_packets;
			if (opt_bucket)
				++dbg.queue_static_packets_opt;
			else
				++dbg.queue_static_packets_noopt;
		}
		else
		{
			++dbg.queue_dynamic_packets;
			if (opt_bucket)
				++dbg.queue_dynamic_packets_opt;
			else
				++dbg.queue_dynamic_packets_noopt;
		}
	}

	queue.sorted = false; // the sole insertion path, an append drops the sort memo
	queue.emplace_back(item, pass);
#ifdef USE_DX11
	if (ps_r__tree_inst && !item.pMatrix && item.pVisual->Type == MT_TREE_ST)
	{
		const FTreeVisual_ST* T = static_cast<FTreeVisual_ST*>(item.pVisual);
		queue.back().meshKey = (u64(uintptr_t(T->rm_geom._get())) * 0x9E3779B97F4A7C15ull) ^ (u64(T->iBase) << 32 | T->vBase) ^ T->dwPrimitives;
	}
#endif
}

////////////////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
void CDSGraphManager::add_Dynamic(IRenderVisual* piVisual, Fmatrix* xform)
{
	
	dxRender_Visual* pVisual = (dxRender_Visual*)piVisual;
	if (!pVisual) return;

	Flags16& flags = piVisual->flags;

	if (!i_mask[CDSGraphManager::fl_normal] && !!flags.test(IRenderVisualFlags::eNoShadow))
		return;

	// Visual is 100% visible - simply add it
	switch (pVisual->Type)
	{
	case MT_PARTICLE_GROUP:
	{
		// Add all children, doesn't perform any tests
		PS::CParticleGroup* pG = (PS::CParticleGroup*)pVisual->dcast_ParticleCustom();
		xrCriticalSectionGuard guard(&pG->onframe_lock);
		for (PS::CParticleGroup::SItem& I_ : pG->items)
		{
			add_Dynamic(I_._effect, xform);
			add_leafs_Dynamic(I_._children_related, xform);
			add_leafs_Dynamic(I_._children_free, xform);
		}
	}return;

	case MT_HIERRARHY:
	{
		// Add all children, doesn't perform any tests
		FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
		add_leafs_Dynamic(pV->children, xform);
	}return;

	case MT_SKELETON_ANIM:
	case MT_SKELETON_RIGID:
	{
		// Add all children, doesn't perform any tests
		CKinematics* pV = (CKinematics*)pVisual;
		BOOL _use_lod = FALSE;
		if (pV->m_lod && !get_UI3D())
		{
			Fvector Tpos;
			float D;
			xform->transform_tiny(Tpos, pV->vis.sphere.P);
			float ssa = CalcSSA(D, Tpos, pV->vis.sphere.R * 0.5f, InsertEye(HudFrameInsert(*this)));	// assume dynamics never consume full sphere
			if (ssa < r_ssaLOD_A)
				_use_lod = TRUE;
		}
		if (_use_lod)
			add_Dynamic(pV->m_lod, xform);
		else
		{
			// R1 redraws the same pose for local lights after the base pass.
			if (
#if RENDER==R_R1
				RImplementation.phase == CRender::PHASE_NORMAL ||
#endif
				get_UI3D() || ((val_busTag & ~ShaderBus::hud_mask_bits) && bus_mask_runs()))
				pV->CalculateBones(TRUE);
			if (!get_UI3D() && main_occlusion() && !bus_mask_only)
				pV->CalculateWallmarks();
			add_leafs_Dynamic(pV->children, xform);
		}
	}return;

	default:
	{
		// General type of visual
		// Calculate distance to it's center
		r_dsgraph_insert_dynamic(pVisual, xform);
	}return;
	}
}

void CDSGraphManager::add_Dynamic(dxRender_Visual* pVisual, Fmatrix* xform)
{
	if (!pVisual) return;

	Flags16& flags = pVisual->dcast_RenderVisual()->flags;

	if (!i_mask[CDSGraphManager::fl_normal] && !!flags.test(IRenderVisualFlags::eNoShadow))
		return;

	// Visual is 100% visible - simply add it
	switch (pVisual->Type)
	{
	case MT_PARTICLE_GROUP:
	{
		// Add all children, doesn't perform any tests
		PS::CParticleGroup* pG = (PS::CParticleGroup*)pVisual->dcast_ParticleCustom();
		xrCriticalSectionGuard guard(&pG->onframe_lock);
		for (PS::CParticleGroup::SItem& I_ : pG->items)
		{
			add_Dynamic(I_._effect, xform);
			add_leafs_Dynamic(I_._children_related, xform);
			add_leafs_Dynamic(I_._children_free, xform);
		}
	}break;

	case MT_HIERRARHY:
	{
		// Add all children, doesn't perform any tests
		FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
		add_leafs_Dynamic(pV->children, xform);
	}break;

	case MT_SKELETON_ANIM:
	case MT_SKELETON_RIGID:
	{
		// Add all children, doesn't perform any tests
		CKinematics* pV = (CKinematics*)pVisual;
		BOOL _use_lod = FALSE;
		if (pV->m_lod && !get_UI3D())
		{
			Fvector Tpos;
			float D;
			xform->transform_tiny(Tpos, pV->vis.sphere.P);
			float ssa = CalcSSA(D, Tpos, pV->vis.sphere.R * 0.5f, InsertEye(HudFrameInsert(*this)));	// assume dynamics never consume full sphere
			if (ssa < r_ssaLOD_A)
				_use_lod = TRUE;
		}
		if (_use_lod)
			add_Dynamic(pV->m_lod, xform);
		else
		{
			// R1 redraws the same pose for local lights after the base pass.
			if (
#if RENDER==R_R1
				RImplementation.phase == CRender::PHASE_NORMAL ||
#endif
				get_UI3D() || ((val_busTag & ~ShaderBus::hud_mask_bits) && bus_mask_runs()))
				pV->CalculateBones(TRUE);
			if (!get_UI3D() && main_occlusion() && !bus_mask_only)
				pV->CalculateWallmarks();
			add_leafs_Dynamic(pV->children, xform);
		}
	}break;

	default:
	{
		// General type of visual
		// Calculate distance to it's center
		r_dsgraph_insert_dynamic(pVisual, xform);
	}break;
	}
}

void CDSGraphManager::add_leafs_Dynamic(xr_vector<dxRender_Visual*>& children, Fmatrix* xform)
{
	for (dxRender_Visual* pVisual : children)
	{
		add_Dynamic(pVisual, xform);
	}
}

void CDSGraphManager::add_leafs_Dynamic(xr_vector<IRenderVisual*>& children, Fmatrix* xform)
{
	for (IRenderVisual* pVisual : children)
	{
		add_Dynamic(pVisual, xform);
	}
}

////////////////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
void CDSGraphManager::add_Static(IRenderVisual* piVisual, CFrustum& frustum, u32 planes)
{
	dxRender_Visual* pVisual = (dxRender_Visual*)piVisual;
	if (!pVisual) return;

	Flags16& flags = piVisual->flags;
	if (!i_mask[CDSGraphManager::fl_normal] && !!flags.test(IRenderVisualFlags::eNoShadow))
		return;

	// Check frustum visibility and calculate distance to visual's center
	vis_data& vis = pVisual->vis;
#ifdef USE_DX11
    // Nearby leaf candidates get demand before frustum/HOM rejection, so a camera
    // turn need not be the first request. Do not traverse additional scene sectors.
    const float streamDistance=Device.vCameraPosition.distance_to_sqr(vis.sphere.P)+EPS;
    if(streamDistance<1600.f && i_mask[CDSGraphManager::fl_normal])
        texture_stream::hint(pVisual->shader._get(),vis.sphere.R*vis.sphere.R/streamDistance,false);
#endif
	EFC_Visible VIS = frustum.testSAABB(vis.sphere.P, vis.sphere.R, vis.box.data(), planes);

	if (fcvNone == VIS)
		return;

	if (R4FullDetailRejectStatic(pVisual, i_mask[CDSGraphManager::fl_normal]))
		return;

#if RENDER!=R_R1
	if (main_occlusion())//phase normal
#endif
		if (!static_hom_visible(stat_slot, vis))
			return;

	// If we get here visual is visible or partially visible
	switch (pVisual->Type)
	{
	case MT_HIERRARHY:
	{
		// Add all children
		FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
		if (fcvPartial == VIS)
		{
			for (size_t i = 0; i < pV->children.size(); ++i)
			{
				prefetch_next_visual(pV->children, i);
				add_Static(pV->children[i], frustum, planes);
			}
		}
		else
			add_leafs_Static(pV->children);
	}break;

	case MT_LOD:
	{
		FLOD* pV = (FLOD*)pVisual;
		float D;
		float ssa = CalcSSA(D, pV->vis.sphere.P, pV) * pV->lod_factor;

		if (ssa < r_ssaLOD_A)
		{
			if (ssa < r_ssaDISCARD)
				return;

			// shadow graphs never draw lods so the entry would only grow the vector
			if (!(ps_r__sun_lod_skip && i_mask[CDSGraphManager::fl_shmap]))
				RGraph.mapLOD.emplace_back(D, ssa, nullptr, pVisual, nullptr, nullptr, false);
		}

#if RENDER!=R_R1
		if (ssa > r_ssaLOD_B || i_mask[CDSGraphManager::fl_shmap])//phase shmap
#else
		if (ssa > r_ssaLOD_B)
#endif
		{
			// Add all children, perform tests
			add_leafs_Static(pV->children);
		}
	}break;

	case MT_TREE_ST:
	case MT_TREE_PM:
	default:
	{
		// General type of visual
		r_dsgraph_insert_static(pVisual);
	}return;
	}
}

void CDSGraphManager::add_Static_MultiFrustum(IRenderVisual* piVisual, const xr_vector<CFrustum>& frustums, const xr_vector<u32>& masks)
{
	constexpr u32 FULLY_VISIBLE_MASK = u32(-1);

	dxRender_Visual* pVisual = (dxRender_Visual*)piVisual;
	if (!pVisual) return;

	Flags16& flags = piVisual->flags;
	if (!i_mask[CDSGraphManager::fl_normal] && !!flags.test(IRenderVisualFlags::eNoShadow))
		return;

	// Check visibility against all active frustums and propagate per-frustum masks.
	vis_data& vis = pVisual->vis;
#ifdef USE_DX11
    // Nearby leaf candidates get demand before frustum/HOM rejection, so a camera
    // turn need not be the first request. Do not traverse additional scene sectors.
    const float streamDistance=Device.vCameraPosition.distance_to_sqr(vis.sphere.P)+EPS;
    if(streamDistance<1600.f && i_mask[CDSGraphManager::fl_normal])
        texture_stream::hint(pVisual->shader._get(),vis.sphere.R*vis.sphere.R/streamDistance,false);
#endif
	bool anyVisible = false;
	bool hasFullyVisibleFrustum = false;
	xr_vector<u32> childMasks;
	childMasks.resize(masks.size(), 0);

	for (u32 i = 0; i < masks.size(); ++i)
	{
		u32 planeMask = masks[i];
		if (!planeMask)
			continue;

		// Propagated from parent: this visual is fully visible in this frustum.
		if (planeMask == FULLY_VISIBLE_MASK)
		{
			anyVisible = true;
			hasFullyVisibleFrustum = true;
			childMasks[i] = FULLY_VISIBLE_MASK;
			continue;
		}

		EFC_Visible VIS = frustums[i].testSAABB(vis.sphere.P, vis.sphere.R, vis.box.data(), planeMask);
		if (VIS == fcvNone)
		{
			continue;
		}

		anyVisible = true;
		if (VIS == fcvFully)
		{
			// In original per-frustum traversal this path immediately adds leafs.
			// Preserve union semantics by marking this frustum as fully visible.
			hasFullyVisibleFrustum = true;
			childMasks[i] = FULLY_VISIBLE_MASK;
		}
		else
		{
			childMasks[i] = planeMask;
		}
	}

	if (!anyVisible)
		return;

	if (R4FullDetailRejectStatic(pVisual, i_mask[CDSGraphManager::fl_normal]))
		return;

#if RENDER!=R_R1
	if (main_occlusion())//phase normal
#endif
		if (!static_hom_visible(stat_slot, vis))
			return;

	// If we get here visual is visible in at least one frustum
	switch (pVisual->Type)
	{
	case MT_HIERRARHY:
	{
		FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
		if (hasFullyVisibleFrustum)
			add_leafs_Static(pV->children);
		else
		{
			for (size_t i = 0; i < pV->children.size(); ++i)
			{
				prefetch_next_visual(pV->children, i);
				add_Static_MultiFrustum(pV->children[i], frustums, childMasks);
			}
		}
	}break;

	case MT_LOD:
	{
		FLOD* pV = (FLOD*)pVisual;
		float D;
		float ssa = CalcSSA(D, pV->vis.sphere.P, pV) * pV->lod_factor;

		if (ssa < r_ssaLOD_A)
		{
			if (ssa < r_ssaDISCARD)
				return;

			// shadow graphs never draw lods so the entry would only grow the vector
			if (!(ps_r__sun_lod_skip && i_mask[CDSGraphManager::fl_shmap]))
				RGraph.mapLOD.emplace_back(D, ssa, nullptr, pVisual, nullptr, nullptr, false);
		}

#if RENDER!=R_R1
		if (ssa > r_ssaLOD_B || i_mask[CDSGraphManager::fl_shmap])//phase shmap
#else
		if (ssa > r_ssaLOD_B)
#endif
		{
			add_leafs_Static(pV->children);
		}
	}break;

	case MT_TREE_ST:
	case MT_TREE_PM:
	default:
	{
		r_dsgraph_insert_static(pVisual);
	}return;
	}
}

void CDSGraphManager::add_leaf_Static(dxRender_Visual* pVisual)
{
	if (R4FullDetailRejectStatic(pVisual, i_mask[CDSGraphManager::fl_normal]))
		return;

#if RENDER!=R_R1
	if (main_occlusion())//phase normal
#endif
		if (!static_hom_visible(stat_slot, pVisual->vis))
			return;

	// Visual is 100% visible - simply add it
	switch (pVisual->Type)
	{
	case MT_HIERRARHY:
	{
		FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
		add_leafs_Static(pV->children);
	}break;

	case MT_LOD:
	{
		FLOD* pV = (FLOD*)pVisual;
		float D;
		float ssa = CalcSSA(D, pV->vis.sphere.P, pV) * pV->lod_factor;

		if (ssa < r_ssaLOD_A)
		{
			if (ssa < r_ssaDISCARD)
				break;

			// shadow graphs never draw lods so the entry would only grow the vector
			if (!(ps_r__sun_lod_skip && i_mask[CDSGraphManager::fl_shmap]))
				RGraph.mapLOD.emplace_back(D, ssa, nullptr, pVisual, nullptr, nullptr, false);
		}

#if RENDER!=R_R1
		if (ssa > r_ssaLOD_B || i_mask[CDSGraphManager::fl_shmap])//phase shmap
#else
		if (ssa > r_ssaLOD_B)
#endif
		{
			// Add all children, doesn't perform any tests
			add_leafs_Static(pV->children);
		}
	}break;

	case MT_TREE_PM:
	case MT_TREE_ST:
	default:
	{
		// General type of visual
		r_dsgraph_insert_static(pVisual);
	}break;
	}
}

void CDSGraphManager::add_leafs_Static(xr_vector<dxRender_Visual*>& children)
{
	for (dxRender_Visual* pVisual : children)
	{
		add_leaf_Static(pVisual);
	}
}

void CDSGraphManager::add_leafs_Static(xr_vector<IRenderVisual*>& children)
{
	for (size_t i = 0; i < children.size(); ++i)
	{
		prefetch_next_visual(children, i);
		dxRender_Visual* pV = (dxRender_Visual*)children[i];
		if (!pV) continue;
		add_leaf_Static(pV);
	}
}
