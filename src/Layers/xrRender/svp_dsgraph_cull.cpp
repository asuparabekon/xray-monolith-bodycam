#include "stdafx.h"

#include "../../xrEngine/render.h"
#include "../../xrEngine/irenderable.h"
#include "../../xrEngine/xr_object.h"
#include "FBasicVisual.h"
#include "svp_console.h"

// pip SVP geometry cull, rejects items outside the SVP frustum before the draw, armed only
// between svp_cull_begin/end around the SVP gbuffer pass
static CFrustum s_svp_cull_frustum;
static bool s_svp_cull_on = false; // frustum armed for this SVP gbuffer pass
static bool s_svp_cull_world = false; // also reject world geometry, grass culling can arm the frustum alone

void CDSGraphManager::svp_cull_begin(Fmatrix& full_xform, bool cull_world)
{
	s_svp_cull_frustum.CreateFromMatrix(full_xform, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);
	s_svp_cull_on = true;
	s_svp_cull_world = cull_world;
}

// the shared lists the scope pass replays after its G-buffer (water, forward) hold the main frustum's set: arm the cone
// so their world statics outside the scope view are not drawn; off the scope pass or with r__svp_cull 0 nothing arms
bool CDSGraphManager::svp_cull_scope_pass()
{
	if (!Device.true_pip_on || !Device.m_SecondViewport.m_render_pass_is_svp || !ps_r__svp_cull)
		return false;
	Fmatrix full;
	full.mul(Device.matrices[1].mProject, Device.matrices[1].mView);
	svp_cull_begin(full, true);
	return true;
}

void CDSGraphManager::svp_cull_end()
{
	s_svp_cull_on = false;
	s_svp_cull_world = false;
}

bool CDSGraphManager::svp_cull_active()
{
	return s_svp_cull_on;
}

bool CDSGraphManager::svp_cull_reject(dxRender_Visual* V, Fmatrix* M, IRenderable* O)
{
	// armed for the SVP gbuffer only; a recorder draws the main view's passes meanwhile
	if (!s_svp_cull_on || !s_svp_cull_world || !V || g_render_ctx->index != render_context::IMMEDIATE)
		return false;
	// dynamic vis spheres are rest-pose baked and drop animated parts: a dynamic item culls by its object's spatial
	// sphere, the bound the main view culls the object by, when the object is a registered root (an attached item
	// follows its parent and always draws); the sorted lists tag world statics with &Fidentity, accepted alongside null
	if (M && M != &Fidentity)
	{
		CObject* object = O ? fast_dynamic_cast<CObject*>(O) : nullptr;
		ISpatial* S = O ? O->SpatialComponent.get() : nullptr;
		if (!object || object->H_Parent() || !S || !S->spatial.node_ptr)
			return false;
		return !s_svp_cull_frustum.testSphere_dirty(S->spatial.sphere.P, S->spatial.sphere.R);
	}
	// world static: the geometry (and so vis.sphere) is already in world space
	const bool reject = !s_svp_cull_frustum.testSphere_dirty(V->vis.sphere.P, V->vis.sphere.R);
	// count the identity-matrix rejects (sorted-list world statics) separately
	if (reject && M == &Fidentity && ps_r__svp_stats)
		++svp_counters.cull_reject_ident;
	if (reject)
	{
		if (!svp_ledger_cull_reject)
			svp_ledger_cull_reject = 1; // any world-static cone reject
		if (M == &Fidentity && !svp_ledger_cull_reject_ident)
			svp_ledger_cull_reject_ident = 1;
	}
	return reject;
}
