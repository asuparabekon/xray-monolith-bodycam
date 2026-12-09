#include "stdafx.h"
#if RENDER == R_R4
#include "../../xrServerEntities/smart_cast.h"
#include "SkeletonCustom.h"
#include "SkeletonX.h"
#include "ResourceManager.h"
#include "ModelPool.h"
#include "svp_console.h"
#include "scope_glass_eyepiece.h"

namespace
{
template <class Visit>
void each_mesh(CKinematics& model, Visit&& visit)
{
	for (const auto* list : { &model.children, &model.children_invisible })
		for (auto* child : *list)
			if (auto* mesh = smart_cast<CSkeletonX*>(child))
				visit(*mesh, *smart_cast<dxRender_Visual*>(child));
}

int scope_lense(dxRender_Visual& visual)
{
	const auto* element = visual.shader._get() ? visual.shader->E[0]._get() : nullptr;
	return element ? int(element->flags.iScopeLense) : 0;
}

// A mesh that may become scope glass: drawn with a glass source shader, not a 3DSS lens, not glass already.
bool glass_candidate(dxRender_Visual& visual)
{
	return !scope_lense(visual) && !visual.scope_glass_lens && scope_glass_source_shader(*visual.dbg_shader);
}

// Marks the model's meshes that are one of these lenses and that accept takes by their vertices.
template <class Accept>
void mark_copies(CKinematics& model, const std::vector<scope_glass_eyepiece::Shape>& lenses, Accept&& accept)
{
	if (lenses.empty())
		return;
	std::vector<scope_surface_vertex> vertices;
	std::vector<unsigned> indices;
	each_mesh(model, [&](CSkeletonX& mesh, dxRender_Visual& visual)
	{
		// Only first-person models: the same lens mesh dresses the world models too, which the glass pass never draws.
		if (!visual.hud || !glass_candidate(visual) || !mesh.ScopeSurfaceGeometry(vertices, indices) || !accept(vertices))
			return;
		const auto shape = scope_glass_eyepiece::ShapeOf(vertices, indices);
		if (std::none_of(lenses.begin(), lenses.end(),
			[&](const auto& lens) { return scope_glass_eyepiece::SameShape(shape, lens); }))
			return;
		visual.MarkScopeGlass();
		if (ps_r__scope_glass_debug)
			Msg("[scope-glass] %s/%s is a flipped magnifier's lens: scope glass", *visual.dbg_shader, *visual.dbg_texture);
	});
}

// The mesh hangs on 3DSS's mag_off bone: the magnifier flipped aside in a model that switches it by bones.
bool on_flipped_magnifier(CKinematics& model, const std::vector<scope_surface_vertex>& vertices)
{
	const u16 flipped = model.LL_BoneID("mag_off");
	if (flipped == BI_NONE || vertices.empty())
		return false;
	auto hangs = [&](u16 bone)
	{
		while (bone != BI_NONE && bone != flipped)
			bone = model.LL_GetData(bone).GetParentID();
		return bone == flipped;
	};
	return std::all_of(vertices.begin(), vertices.end(),
		[&](const scope_surface_vertex& v) { return hangs(u16(v.bone)) && hangs(u16(v.bone1)); });
}
}

// Marks the meshes of a just loaded model that lie on one of its 3DSS eyepieces as scope glass
// (scope_glass_eyepiece.h), and the same lens on its flipped-aside magnifier. Called once per model from
// CKinematics::Load; copies keep the mark.
void scope_glass_mark_eyepiece_glass(CKinematics& model)
{
	std::vector<scope_glass_eyepiece::Eyepiece> eyepieces;
	std::vector<scope_surface_vertex> vertices;
	std::vector<unsigned> indices;
	each_mesh(model, [&](CSkeletonX& mesh, dxRender_Visual& visual)
	{
		if (scope_lense(visual) == 3 && mesh.ScopeSurfaceGeometry(vertices, indices))
			if (const auto e = scope_glass_eyepiece::MakeEyepiece(vertices, indices); e.valid)
				eyepieces.push_back(e);
	});
	std::vector<scope_glass_eyepiece::Shape> found;
	if (!eyepieces.empty())
		each_mesh(model, [&](CSkeletonX& mesh, dxRender_Visual& visual)
		{
			if (!glass_candidate(visual) || !mesh.ScopeSurfaceGeometry(vertices, indices) ||
				!scope_glass_eyepiece::IsEyepieceGlass(eyepieces, vertices, indices))
				return;
			visual.MarkScopeGlass();
			found.push_back(scope_glass_eyepiece::ShapeOf(vertices, indices));
			if (ps_r__scope_glass_debug)
				Msg("[scope-glass] %s/%s lies on its model's eyepiece: scope glass", *visual.dbg_shader, *visual.dbg_texture);
		});

	mark_copies(model, found, [&](const auto& v) { return on_flipped_magnifier(model, v); });
}

// A magnifier that flips by swapping its weapon's section has a model of its own for each state, the flipped one
// without an eyepiece. Marks that instance's copies of the lens on the eyepiece of the model with the magnifier up.
// It touches only the instance being attached and the other model's base, which the caller has loaded.
void scope_glass_mark_flipped(IRenderVisual* instance, LPCSTR up_visual, CModelPool& pool)
{
	auto* model = smart_cast<CKinematics*>(instance);
	if (!model)
		return;
	bool marked = false;
	each_mesh(*model, [&](CSkeletonX&, dxRender_Visual& visual) { marked = marked || visual.scope_glass_lens; });
	if (marked)
		return;
	string_path name;
	xr_strcpy(name, up_visual);
	strlwr(name);
	if (strext(name))
		*strext(name) = 0;
	auto* up = smart_cast<CKinematics*>(pool.Instance_Find(name));
	if (!up)
		return;
	std::vector<scope_glass_eyepiece::Shape> lenses;
	std::vector<scope_surface_vertex> vertices;
	std::vector<unsigned> indices;
	each_mesh(*up, [&](CSkeletonX& mesh, dxRender_Visual& visual)
	{
		if (visual.scope_glass_lens && mesh.ScopeSurfaceGeometry(vertices, indices))
			lenses.push_back(scope_glass_eyepiece::ShapeOf(vertices, indices));
	});
	mark_copies(*model, lenses, [](const auto&) { return true; });
}
#endif
