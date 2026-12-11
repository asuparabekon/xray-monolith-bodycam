#include "stdafx.h"

#include "../../xrEngine/render.h"
#include "../../xrEngine/igame_persistent.h"
#include "../../xrEngine/environment.h"
#include "../../xrEngine/CustomHUD.h"

#include "FBasicVisual.h"
#include "CHudInitializer.h"

#include "fhierrarhyvisual.h"
#include "SkeletonCustom.h"
#include "SkeletonX.h"
#include "../../xrEngine/fmesh.h"
#include "flod.h"

#include "../../xrEngine/xr_object.h"

using namespace R_dsgraph;

// pip object-space render (skinning) matrix of the lens bone, the SVP eyepiece uses it so a skinned
// scope lens follows its bone through ADS and sway instead of the kinematics root
bool CSkeletonX::SVP_LensBoneXform(Fmatrix& out)
{
	if (!Parent)
		return false;
	xrCriticalSectionGuard guard(&Parent->UCalc_Mutex);
	u16 bone;
	if (RenderMode == RM_SINGLE)
		bone = (u16)RMS_boneid;
	else if (BonesUsed.size())
		bone = BonesUsed[0];
	else
		return false;
	out = Parent->LL_GetBoneInstance(bone).mRenderTransform;
	return true;
}

u16 CSkeletonX::SVP_MeasureBoneCount() const
{
	return Parent ? (u16)Parent->LL_BoneCount() : 0;
}

// pip world corners of one bone's obb, posed from the same palette the drain renders with so the
// measurement and the draw cannot disagree
bool CSkeletonX::SVP_BoneCornersWorld(u16 bone, const Fmatrix& pose, Fvector* corners8)
{
	if (!Parent || bone >= Parent->LL_BoneCount())
		return false;
	Fmatrix bone_x;
	const bool snapped = SVP_BoneSnapshotXform(bone, bone_x);
	{
		xrCriticalSectionGuard guard(&Parent->UCalc_Mutex);
		if (!Parent->LL_GetBoneVisible(bone))
			return false;
		if (!snapped)
			bone_x = Parent->LL_GetBoneInstance(bone).mRenderTransform;
	}
	const Fobb& obb = Parent->LL_GetData(bone).obb;
	const Fvector& S = obb.m_halfsize;
	if (!_valid(S) || S.x <= EPS || S.y <= EPS || S.z <= EPS)
		return false;
	Fmatrix box_x;
	obb.xform_get(box_x);
	Fmatrix X = pose;
	X.mulB_43(bone_x);
	X.mulB_43(box_x);
	for (u32 c = 0; c < 8; ++c)
	{
		Fvector local;
		local.set((c & 1) ? S.x : -S.x, (c & 2) ? S.y : -S.y, (c & 4) ? S.z : -S.z);
		X.transform_tiny(corners8[c], local);
		if (!_valid(corners8[c]))
			return false;
	}
	return true;
}

// pip the near measure's vertex chunks: each bone's verts in Morton order within the bone's bounds, so a chunk is a
// compact patch whose box rejects it whole when it is behind, outside the cone, or no nearer than the best found
void CSkeletonX::SVP_BuildMeshChunks()
{
	constexpr u32 chunk_verts = 128;
	xr_vector<Fvector> bind;
	xr_vector<u16> bone;
	SVP_GatherVerts(bind, bone);
	if (bind.empty())
		return;
	const u32 bone_slots = u32(*std::max_element(bone.begin(), bone.end())) + 1;
	xr_vector<u32> start;
	start.assign(bone_slots + 1, 0);
	for (const u16 b : bone)
		++start[b + 1];
	for (u32 b = 0; b < bone_slots; ++b)
		start[b + 1] += start[b];
	svp_bone_verts.resize(bind.size());
	{
		xr_vector<u32> cursor;
		cursor.assign(start.begin(), start.end() - 1);
		for (u32 i = 0; i < bind.size(); ++i)
			svp_bone_verts[cursor[bone[i]]++] = bind[i];
	}
	// 10 bits per axis interleaved: nearby verts get nearby codes
	auto spread = [](u32 v)
	{
		v = (v | (v << 16)) & 0x030000FF;
		v = (v | (v << 8)) & 0x0300F00F;
		v = (v | (v << 4)) & 0x030C30C3;
		v = (v | (v << 2)) & 0x09249249;
		return v;
	};
	xr_vector<std::pair<u32, Fvector>> keyed;
	svp_bone_chunk.assign(bone_slots + 1, 0);
	svp_chunk_vert.clear();
	svp_chunk_box.clear();
	for (u32 b = 0; b < bone_slots; ++b)
	{
		svp_bone_chunk[b] = (u32)svp_chunk_box.size();
		if (start[b] == start[b + 1])
			continue;
		Fbox bounds;
		bounds.invalidate();
		for (u32 i = start[b]; i < start[b + 1]; ++i)
			bounds.modify(svp_bone_verts[i]);
		Fvector size;
		bounds.getsize(size);
		keyed.clear();
		for (u32 i = start[b]; i < start[b + 1]; ++i)
		{
			const Fvector& v = svp_bone_verts[i];
			auto q = [](float x, float lo, float span) { return span > EPS_S ? u32(clampr((x - lo) / span, 0.f, 1.f) * 1023.f) : 0u; };
			const u32 code = spread(q(v.x, bounds.min.x, size.x)) | (spread(q(v.y, bounds.min.y, size.y)) << 1)
				| (spread(q(v.z, bounds.min.z, size.z)) << 2);
			keyed.emplace_back(code, v);
		}
		std::sort(keyed.begin(), keyed.end(), [](const auto& l, const auto& r) { return l.first < r.first; });
		for (u32 i = 0; i < keyed.size(); ++i)
		{
			if (i % chunk_verts == 0)
			{
				svp_chunk_vert.push_back(start[b] + i);
				svp_chunk_box.emplace_back().invalidate();
			}
			svp_bone_verts[start[b] + i] = keyed[i].second;
			svp_chunk_box.back().modify(keyed[i].second);
		}
	}
	svp_bone_chunk[bone_slots] = (u32)svp_chunk_box.size();
	svp_chunk_vert.push_back((u32)svp_bone_verts.size());
}

float CSkeletonX::SVP_MeshNearAxial(
	const Fmatrix& pose, const xr_vector<u8>& through, const Fvector& apex, const Fvector& axis, float tan_half, u32& tested)
{
	tested = 0;
	if (!Parent || through.empty())
		return flt_max;
	if (svp_bone_chunk.empty())
		SVP_BuildMeshChunks();
	if (svp_bone_chunk.empty())
		return flt_max;
	// render thread scratch, measured every frame, so the buffers keep their capacity
	static xr_vector<Fmatrix> palette;
	static xr_vector<u8> ok;
	palette.resize(through.size());
	ok.assign(through.size(), 0);
	{
		xrCriticalSectionGuard guard(&Parent->UCalc_Mutex);
		const u16 bone_count = Parent->LL_BoneCount();
		for (u16 b = 0; b < (u16)through.size(); ++b)
		{
			if (!through[b] || b >= bone_count || !Parent->LL_GetBoneVisible(b))
				continue;
			Fmatrix bone_x;
			if (!SVP_BoneSnapshotXform(b, bone_x))
				bone_x = Parent->LL_GetBoneInstance(b).mRenderTransform;
			palette[b].mul_43(pose, bone_x);
			ok[b] = 1;
		}
	}
	// a chunk is skipped only when its posed box proves no vert in it can pass the per-vert test below: all corners
	// behind the apex plane, all past one tangent plane of the (convex) cone, or none nearer than the best so far;
	// the margin keeps rounding between corner and vert transforms on the testing side
	constexpr float margin = 1e-4f;
	const float cos_half = 1.f / _sqrt(1.f + tan_half * tan_half);
	const float sin_half = tan_half * cos_half;
	float best = flt_max;
	const u32 bones = _min((u32)through.size(), (u32)svp_bone_chunk.size() - 1);
	for (u32 b = 0; b < bones; ++b)
	{
		if (!ok[b])
			continue;
		const Fmatrix& X = palette[b];
		for (u32 c = svp_bone_chunk[b]; c < svp_bone_chunk[b + 1]; ++c)
		{
			Fvector corner[8], center;
			for (u32 k = 0; k < 8; ++k)
			{
				Fvector local;
				svp_chunk_box[c].getpoint(k, local);
				X.transform_tiny(corner[k], local);
				corner[k].sub(apex);
			}
			float lo = flt_max, hi = -flt_max;
			for (const Fvector& o : corner)
			{
				const float a = o.dotproduct(axis);
				lo = _min(lo, a);
				hi = _max(hi, a);
			}
			if (!(hi + margin > EPS) || lo - margin >= best)
				continue;
			// the tangent plane through the apex nearest the box centre: the cone lies on its inner side
			center.set(0.f, 0.f, 0.f);
			for (const Fvector& o : corner)
				center.add(o);
			center.mul(0.125f);
			Fvector radial;
			radial.mad(center, axis, -center.dotproduct(axis));
			const float radial_len = radial.magnitude();
			if (radial_len > EPS_L)
			{
				radial.div(radial_len);
				Fvector n;
				n.mul(radial, cos_half).mad(axis, -sin_half);
				bool outside = true;
				for (const Fvector& o : corner)
					outside = outside && o.dotproduct(n) > margin;
				if (outside)
					continue;
			}
			for (u32 i = svp_chunk_vert[c]; i < svp_chunk_vert[c + 1]; ++i)
			{
				Fvector w;
				X.transform_tiny(w, svp_bone_verts[i]);
				if (!_valid(w))
					continue;
				++tested;
				Fvector o;
				o.sub(w, apex);
				const float a = o.dotproduct(axis);
				if (!(a > EPS))
					continue;
				Fvector r;
				r.mad(o, axis, -a);
				const float tan_t = r.magnitude() / a;
				if (_valid(tan_t) && _valid(a) && tan_t < tan_half)
					best = _min(best, a);
			}
		}
	}
	return best;
}

// pip lens bone visibility, hidden markswitch lens meshes must not win the eyepiece pick
bool CSkeletonX::SVP_LensBoneVisible()
{
	if (!Parent)
		return true;
	BOOL visible;
	if (SVP_BoneSnapshotVisible(visible))
		return !!visible;
	xrCriticalSectionGuard guard(&Parent->UCalc_Mutex);
	u16 bone;
	if (RenderMode == RM_SINGLE)
		bone = (u16)RMS_boneid;
	else if (BonesUsed.size())
		bone = BonesUsed[0];
	else
		return true;
	return !!Parent->LL_GetBoneVisible(bone);
}

// pip forward the owning kinematics measured lens fit, lets the render side query detection
// from a lens leaf visual, false when unparented
bool CSkeletonX::SVP_GetLensDetection(SLensDetection& out)
{
	if (!Parent)
		return false;
	return Parent->GetLensDetection(out);
}

// pip capture one HUD root sample for both viewports and every late lens draw
void CDSGraphManager::svp_latch_hud_poses()
{
	m_svp_pose.clear();
	m_svp_pose_frame = Device.dwFrame;
	auto each_hud_node = [this](auto&& visit)
	{
		for (auto& n : RGraph.mapHUD)
			visit(n);
		for (auto& n : RGraph.mapHUDSorted.Sorted)
			visit(n);
		for (auto& n : RGraph.mapHUDSorted.Wmark)
			visit(n);
		for (auto& n : RGraph.mapHUDSorted.Emissive)
			visit(n);
		for (auto& n : RGraph.mapHUDSorted.Distort)
			visit(n);
#if defined(USE_DX11)
		for (auto& n : RGraph.mapScopeHUDSorted)
			visit(n);
		for (auto& n : RGraph.mapScopeHUDObjective)
			visit(n);
		for (auto& n : RGraph.mapPhysicalScopeGlass)
			visit(n);
		for (auto& n : RGraph.mapReflexHUDSorted)
			visit(n);
		for (auto& n : RGraph.mapScopeHUDOverlay)
			visit(n);
#endif
	};
	each_hud_node(
		[this](auto& n)
		{
			Fmatrix* p = n.pMatrix;
			if (!p)
				return;
			for (const auto& pose : m_svp_pose)
				if (pose.source == p)
					return;
			m_svp_pose.emplace_back();
			m_svp_pose.back().source = p;
			m_svp_pose.back().value = *p;
		});
#if defined(USE_DX11)
	extern int scope_svp_enabled;
	const bool exact_pose = scope_svp_enabled >= 2 && Device.true_pip_on;
	if (exact_pose)
	{
		svp_hud_bone_snapshot_begin();
		each_hud_node(
			[](auto& n)
			{
				if (CSkeletonX* skeleton = fast_dynamic_cast<CSkeletonX*>(n.pVisual))
					skeleton->SVP_CaptureBoneSnapshot();
			});
	}

	m_svp_bone.clear();
	m_svp_bone_frame = Device.dwFrame;
	auto grab_bone = [this](dxRender_Visual* v)
	{
		if (!v)
			return;
		for (const auto& bone : m_svp_bone)
			if (bone.visual == v)
				return;
		CSkeletonX* sk = fast_dynamic_cast<CSkeletonX*>(v);
		Fmatrix b;
		if (sk && sk->SVP_LensBoneXform(b))
		{
			m_svp_bone.emplace_back();
			m_svp_bone.back().visual = v;
			m_svp_bone.back().value = b;
		}
	};
	for (auto& n : RGraph.mapScopeHUDSorted)
		grab_bone(n.pVisual);
	for (auto& n : RGraph.mapScopeHUDObjective)
		grab_bone(n.pVisual);
	for (auto& n : RGraph.mapReflexHUDSorted)
		grab_bone(n.pVisual);
#endif
}

// the latched pose while this frame's latch is live, else the caller's pointer unchanged
Fmatrix* CDSGraphManager::svp_pose_of(Fmatrix* p)
{
	if (!p || p == &Fidentity) // world statics all push identity, none of them can be a latch source
		return p;
	if (m_svp_pose_frame == Device.dwFrame)
		for (auto& pose : m_svp_pose)
			if (pose.source == p)
				return &pose.value;
	return p;
}

// the latched lens bone while this frame's latch is live, false falls back to the live read
bool CDSGraphManager::svp_lens_bone_of(dxRender_Visual* v, Fmatrix& out)
{
	CSkeletonX* skeleton = fast_dynamic_cast<CSkeletonX*>(v);
	if (skeleton && skeleton->SVP_BoneSnapshotXform(out))
		return true;
	if (m_svp_bone_frame == Device.dwFrame)
		for (const auto& bone : m_svp_bone)
			if (bone.visual == v)
			{
				out = bone.value;
				return true;
			}
	return false;
}

static LPCSTR svp_hud_role_name(u8 role)
{
	switch (role)
	{
	case IDSGraphManager::hud_hands:
		return "hands";
	case IDSGraphManager::hud_primary_item:
		return "primary";
	case IDSGraphManager::hud_offhand_item:
		return "offhand";
	case IDSGraphManager::hud_optic:
		return "optic";
	case IDSGraphManager::hud_prop:
		return "prop";
	default:
		return "unknown";
	}
}

static bool svp_axial_bounds(const Fbox& box, const Fmatrix& world, const Fvector& origin, const Fvector& axis, float& lower, float& upper,
	Fbox& box_w, Fvector* corners_w)
{
	lower = 1e9f;
	upper = -1e9f;
	box_w.invalidate();
	for (u32 corner = 0; corner < 8; ++corner)
	{
		Fvector local;
		local.set((corner & 1) ? box.max.x : box.min.x, (corner & 2) ? box.max.y : box.min.y, (corner & 4) ? box.max.z : box.min.z);
		Fvector point;
		world.transform_tiny(point, local);
		Fvector offset;
		offset.sub(point, origin);
		const float axial = offset.dotproduct(axis);
		if (!_valid(axial))
			return false;
		lower = _min(lower, axial);
		upper = _max(upper, axial);
		box_w.modify(point);
		corners_w[corner] = point;
	}
	return lower <= upper;
}

// axial depth where a posed box first clears every side plane forward of the apex, a lower bound
// on the nearest visible point, negative when no forward part of the box satisfies some plane
static float svp_cone_entry(const CFrustum& F, const Fvector* corner, const Fvector& origin, const Fvector& axis, float apex)
{
	// box corner bits are x y z, an edge joins the two corners differing in one bit
	static const u8 edge[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 },
		{ 2, 6 }, { 3, 7 } };
	float axial[8];
	for (u32 c = 0; c < 8; ++c)
	{
		Fvector o;
		o.sub(corner[c], origin);
		axial[c] = o.dotproduct(axis);
	}
	float entry = -1.f;
	for (int pi = 0; pi < F.p_count; ++pi)
	{
		const CFrustum::fplane& P = F.planes[pi];
		float cls[8];
		float best = flt_max;
		for (u32 c = 0; c < 8; ++c)
		{
			cls[c] = P.classify(corner[c]);
			// the aabb test treats a positive classify as outside, behind the apex every plane
			// alone admits mirror points that are not visibility so those are clamped out
			if (cls[c] <= 0.f && axial[c] >= apex)
				best = _min(best, axial[c]);
		}
		for (u32 e = 0; e < 12; ++e)
		{
			const u32 c0 = edge[e][0];
			const u32 c1 = edge[e][1];
			// an inside region crossing the apex plane is visible exactly at the apex
			if ((axial[c0] < apex) != (axial[c1] < apex))
			{
				const float span = axial[c1] - axial[c0];
				if (_abs(span) > EPS_S)
				{
					const float s = (apex - axial[c0]) / span;
					if (cls[c0] + s * (cls[c1] - cls[c0]) <= 0.f)
						best = _min(best, apex);
				}
			}
			const float a = cls[c0];
			const float b = cls[c1];
			if ((a <= 0.f) == (b <= 0.f))
				continue;
			const float den = a - b;
			if (_abs(den) < EPS_S)
				continue;
			Fvector d;
			d.sub(corner[c1], corner[c0]);
			Fvector x;
			x.mad(corner[c0], d, a / den);
			Fvector o;
			o.sub(x, origin);
			const float t = o.dotproduct(axis);
			if (t >= apex)
				best = _min(best, t);
		}
		if (best >= flt_max)
			return -1.f; // no forward part satisfies this plane, the box is not visible
		entry = _max(entry, best); // the deepest per-plane entry bounds the real one from below
	}
	return _valid(entry) ? entry : -1.f;
}

static bool svp_objective_hud_filter_ready()
{
	extern int scope_svp_enabled;
	auto& vp = Device.m_SecondViewport;
	return scope_svp_enabled >= 2 && Device.true_pip_on && vp.IsSVPActive() && vp.svp_camera_domain == CSecondVPParams::camera_objective &&
		vp.SnapshotExact(vp.svp_camera_frame, vp.svp_camera_session, Device.dwFrame) && vp.eyepiece.radius > EPS &&
		vp.objective.radius > EPS;
}

// the objective-body verdict from this frame's lens alone, the camera build classifies before it publishes
static void svp_classify_objective_core(
	CDSGraphManager& graph, dxRender_Visual* visual, Fmatrix* matrix, u8 role, CDSGraphManager::SSvpHudAdmission& admission)
{
	admission = CDSGraphManager::SSvpHudAdmission();
	if (!visual || !matrix)
		return;

	auto& vp = Device.m_SecondViewport;
	const Fvector origin = vp.eyepiece.m_W.c;
	Fvector axis;
	axis.sub(vp.objective.m_W.c, origin);
	const float tube = axis.magnitude();
	if (!_valid(tube) || tube <= EPS)
	{
		admission.reason = "tube";
		return;
	}
	axis.div(tube);
	admission.objective = tube;

	Fmatrix world = *graph.svp_pose_of(matrix);
	if (CSkeletonX* skeleton = fast_dynamic_cast<CSkeletonX*>(visual))
	{
		Fmatrix bone;
		if (graph.svp_lens_bone_of(visual, bone) || skeleton->SVP_LensBoneXform(bone))
			world.mulB_43(bone);
	}

	Fvector center;
	world.transform_tiny(center, visual->vis.sphere.P);
	Fvector offset;
	offset.sub(center, origin);
	admission.axial = offset.dotproduct(axis);
	Fvector on_axis;
	on_axis.mad(origin, axis, admission.axial);
	admission.radial = on_axis.distance_to(center);
	admission.radius = visual->vis.sphere.R;
	// screen frame lateral offsets name each candidate clock direction in the dump
	{
		Fvector sr;
		sr.crossproduct(Device.vCameraTop, axis);
		if (sr.square_magnitude() > EPS_S)
		{
			sr.normalize();
			Fvector su;
			su.crossproduct(axis, sr);
			su.normalize_safe();
			Fvector lat;
			lat.sub(center, on_axis);
			admission.dir_right = lat.dotproduct(sr);
			admission.dir_up = lat.dotproduct(su);
		}
	}

	const bool role_ok = role == IDSGraphManager::hud_primary_item || role == IDSGraphManager::hud_optic;
	const bool size_ok = _valid(admission.radius) && admission.radius > EPS && admission.radius < tube * 1.75f;
	const float body_radius = std::max(vp.eyepiece.radius, vp.objective.radius) * 1.75f + 0.01f;
	const bool wrap = admission.radial < admission.radius * 0.6f && admission.radius < tube * 0.3f;
	const bool axis_overlap = _valid(admission.radial) && (admission.radial < body_radius || wrap);
	const bool bounds_ok = svp_axial_bounds(
		visual->vis.box, world, origin, axis, admission.axial_lo, admission.axial_hi, admission.box_w, admission.corners_w);
	admission.box_valid = bounds_ok;
	const float plane_epsilon = 0.001f;
	const bool contains_objective = bounds_ok && admission.axial_lo <= tube + plane_epsilon && admission.axial_hi >= tube - plane_epsilon;
	const bool local = admission.axial > -0.6f * tube && admission.axial < 1.4f * tube;

	admission.candidate = role_ok && size_ok && axis_overlap && bounds_ok;
	admission.reject = admission.candidate && local && contains_objective;
	admission.forward = admission.candidate && admission.axial_lo > tube + plane_epsilon;
	if (admission.reject)
		admission.reason = "objective-body";
	else if (admission.forward)
		admission.reason = "forward";
	else if (!role_ok)
		admission.reason = "role";
	else if (!size_ok)
		admission.reason = "size";
	else if (!axis_overlap)
		admission.reason = "axis";
	else if (!bounds_ok)
		admission.reason = "bounds";
	else if (!local)
		admission.reason = "range";
	else
		admission.reason = "plane-miss";
}

void CDSGraphManager::svp_classify_objective_hud(dxRender_Visual* visual, Fmatrix* matrix, u8 role, SSvpHudAdmission& admission)
{
	admission = SSvpHudAdmission();
	if (svp_objective_hud_filter_ready())
		svp_classify_objective_core(*this, visual, matrix, role, admission);
}

// [SVP-ADMIT] one drained item's objective-filter verdict ([SVP-HUD] keep without the filter)
static void svp_hud_admit_log(
	dxRender_Visual* V, const Fmatrix* root, u8 role, bool objective_filter, const CDSGraphManager::SSvpHudAdmission& a, float tube)
{
	const float t = objective_filter && tube > EPS ? a.axial / tube : 0.f;
	const float rad = objective_filter ? a.radial : -1.f;
	auto tx = V->GetTexture();
	if (objective_filter)
		PipMsg("[SVP-ADMIT] %s role=%s t=%.2f rad=%.1fcm dir=(%.1f,%.1f)cm R=%.1fcm axial=[%.1f,%.1f]cm "
			   "objective=%.1fcm reason=%s visual=%p root=%p lensVisual=%p lensRoot=%p %s",
			a.reject ? "SUPPRESS" : "retain", svp_hud_role_name(role), t, rad * 100.f, a.dir_right * 100.f, a.dir_up * 100.f,
			V->vis.sphere.R * 100.f, a.axial_lo * 100.f, a.axial_hi * 100.f, tube * 100.f, a.reason, (void*)V, (void*)root,
			Device.m_SecondViewport.svp_lens_visual, Device.m_SecondViewport.svp_lens_root, tx ? tx->cName.c_str() : "?");
	else
		PipMsg("[SVP-HUD] keep t=%.2f rad=%.1fcm R=%.1fcm %s", t, rad * 100.f, V->vis.sphere.R * 100.f, tx ? tx->cName.c_str() : "?");
}

// pip drain only the weapon list into the scope image, the caller owns the view/projection
void CDSGraphManager::r_dsgraph_render_hud_svp()
{
	PROF_EVENT("r_dsgraph_render_hud_svp");
	CHudInitializer camera(CHudInitializer::SvpWeapon);
	// The captured weapon uses its own eye-dependent view and real depth.
	// Its pose stays shared with the main view; perspective changes only here.
	RImplementation.rmNormal();
	auto& graph = RGraph.mapHUD;
	const bool objective_filter = svp_objective_hud_filter_ready();
	if (!graph.empty())
	{
		std::sort(graph.begin(), graph.end());
		const auto& vp = Device.m_SecondViewport;
		Fvector ax;
		ax.sub(vp.objective.m_W.c, vp.eyepiece.m_W.c);
		const float len2 = ax.square_magnitude();
		const float tube = _sqrt(len2);
		u32 admit_candidates = 0;
		u32 admit_suppressed = 0;
		u32 admit_clipon_unresolved = 0;
		extern int ps_r__svp_cop_diag;
		static u32 s_hud_diag_ms = 0;
		const bool diag = ps_r__svp_cop_diag && (Device.dwTimeGlobal - s_hud_diag_ms > 3000);
		if (diag)
		{
			s_hud_diag_ms = Device.dwTimeGlobal;
			PipMsg("[SVP-HUD] tube=%.1fcm items=%u objectiveFilter=%d", tube * 100.f, (u32)graph.size(), objective_filter ? 1 : 0);
		}
		extern int ps_r__svp_stats;
		for (auto& item : graph)
		{
			Fmatrix* pose = svp_pose_of(item.pMatrix);
			if (svp_cull_reject(item.pVisual, pose))
			{
				if (ps_r__svp_stats)
					++svp_counters.hud_cull_reject;
				continue;
			}
			dxRender_Visual* V = item.pVisual;
			VERIFY(V && V->shader._get());
			SSvpHudAdmission objective_admission;
			if (objective_filter)
			{
				svp_classify_objective_hud(V, item.pMatrix, item.hud_role, objective_admission);
				if (objective_admission.candidate)
					++admit_candidates;
				if (objective_admission.reject)
					++admit_suppressed;
				if (objective_admission.forward)
					++admit_clipon_unresolved;
			}
			if (diag)
				svp_hud_admit_log(V, item.pMatrix, item.hud_role, objective_filter, objective_admission, tube);
			if (objective_admission.reject)
				continue;
			RCache.set_Element(item.pSE);
			RCache.set_xform_world(*pose);
			RImplementation.apply_object(item.pObject);
			RImplementation.apply_lmaterial();
			V->Render(svp_drain_lod(item.ssa, V->vis.sphere.R));
#if RENDER == R_R4
			extern void svp_objective_hud_note_draw(u8);
			svp_objective_hud_note_draw(item.hud_role);
#endif
		}
		if (diag && objective_filter)
			PipMsg("[SVP-ADMIT] summary candidates=%u suppressed=%u clipon=%u cliponExtent=%.1fcm front=%.1fcm frame=%u session=%u",
				admit_candidates, admit_suppressed, admit_clipon_unresolved, vp.svp_clipon_axial * 100.f, vp.svp_front_use_m * 100.f,
				vp.svp_camera_frame, vp.svp_camera_session);
		graph.clear();
	}
	RCache.set_xform_world(Fidentity);
	RImplementation.rmNormal();
}

#if defined(USE_DX11)
// pip the objective measures below run inside svpCamera, before matrices[1] exists, on the same posed lists
// (pose latch, bone snapshot) the scope drains later this frame, so the camera and its near plane use the
// frame they draw. They need a true PiP scope with both lenses derived this frame.
static bool svp_hud_measure_ready(float& tube, Fvector& axis)
{
	extern int scope_svp_enabled;
	const auto& vp = Device.m_SecondViewport;
	if (scope_svp_enabled < 2 || !Device.true_pip_on || !vp.IsSVPActive() || vp.eyepiece.radius <= EPS || vp.objective.radius <= EPS)
		return false;
	axis.sub(vp.objective.m_W.c, vp.eyepiece.m_W.c);
	tube = axis.magnitude();
	if (!_valid(tube) || tube <= EPS)
		return false;
	axis.div(tube);
	return true;
}

// far extent of a body ahead of the objective in this frame's weapon list (m from the eyepiece), -1 = none
float svp_hud_clipon_extent(CDSGraphManager& graph)
{
	float tube;
	Fvector axis;
	if (!svp_hud_measure_ready(tube, axis))
		return -1.f;
	float extent = -1.f;
	for (auto& item : graph.RGraph.mapHUD)
	{
		CDSGraphManager::SSvpHudAdmission admission;
		svp_classify_objective_core(graph, item.pVisual, item.pMatrix, item.hud_role, admission);
		if (admission.forward && admission.axial_hi > extent)
			extent = admission.axial_hi;
	}
	return extent;
}

// nearest weapon extent past the camera plane (measure_front along the optic axis) that the scope cone of
// view/project can see this frame; -1 = nothing ahead, 0 = geometry reaches the plane. The near plane only
// needs the side planes, so project may carry any near distance.
float svp_hud_near_clearance(
	CDSGraphManager& graph, const Fmatrix& view, const Fmatrix& project, float measure_front, u32& measured_bones, u32& axis_bones)
{
	measured_bones = 0;
	axis_bones = 0;
	float tube;
	Fvector cone_axis;
	if (!svp_hud_measure_ready(tube, cone_axis))
		return -1.f;
	const auto& vp = Device.m_SecondViewport;
	Fmatrix full;
	full.mul(project, view);
	CFrustum cone;
	cone.CreateFromMatrix(full, FRUSTUM_P_LRTB);
	// any part ahead of the plane measures, and the depth used is where the cone actually
	// reaches the geometry, so a barrel under the optical axis measures further out as zoom rises
	const Fvector cone_origin = vp.eyepiece.m_W.c;
	float min_axial = -1.f;
	extern int ps_r__svp_cop_diag;
	static u32 s_neardump_ms = 0;
	const bool near_dump = ps_r__svp_cop_diag >= 2 && Device.dwTimeGlobal - s_neardump_ms > 1000;
	if (near_dump)
		s_neardump_ms = Device.dwTimeGlobal;
	auto fold_near = [&](const Fvector* corners, float lo, float hi)
	{
		if (hi <= measure_front)
			return -1.f;
		const float ahead = _max(lo - measure_front, 0.f);
		// a negative entry means no forward part of the box is visible, it constrains nothing
		const float entry = svp_cone_entry(cone, corners, cone_origin, cone_axis, measure_front);
		if (entry < 0.f)
			return -1.f;
		const float v = _max(ahead, entry - measure_front);
		if (!_valid(v))
			return -1.f;
		min_axial = (min_axial < 0.f) ? v : _min(min_axial, v);
		return v;
	};
	// pip a bone box the sight axis passes through ahead of the plane is housing around the
	// camera not image content, it must not floor the near measure
	auto axis_through_box = [&](const Fvector* c8)
	{
		Fmatrix box;
		box.identity();
		box.i.sub(c8[1], c8[0]);
		box.i.mul(0.5f);
		box.j.sub(c8[2], c8[0]);
		box.j.mul(0.5f);
		box.k.sub(c8[4], c8[0]);
		box.k.mul(0.5f);
		box.c.add(c8[0], c8[7]);
		box.c.mul(0.5f);
		Fmatrix inv;
		if (!inv.invert_b(box))
			return true;
		Fvector o, d;
		inv.transform_tiny(o, cone_origin);
		inv.transform_dir(d, cone_axis);
		float t0 = measure_front;
		float t1 = flt_max;
		for (u32 i = 0; i < 3; ++i)
		{
			const float oc = (&o.x)[i];
			const float dc = (&d.x)[i];
			if (_abs(dc) < 1e-6f)
			{
				if (_abs(oc) > 1.f)
					return false;
				continue;
			}
			float ta = (-1.f - oc) / dc;
			float tb = (1.f - oc) / dc;
			if (ta > tb)
				std::swap(ta, tb);
			t0 = _max(t0, ta);
			t1 = _min(t1, tb);
			if (t0 > t1)
				return false;
		}
		return true;
	};
	// the cone half angle tangent at the corner, verts inside it are what the current fov can see
	const bool cone_tan_ok = project._11 > EPS && project._22 > EPS;
	const float tx = cone_tan_ok ? 1.f / project._11 : 0.f;
	const float ty = cone_tan_ok ? 1.f / project._22 : 0.f;
	const float tan_half = _sqrt(tx * tx + ty * ty);
	// verts stand in for the boxes the axis disqualifies, posed from this frame's palette
	auto mesh_near = [&](CSkeletonX* sk, const Fmatrix& pose, const xr_vector<u8>& through, u32& vert_count) -> float
	{
		vert_count = 0;
		if (!cone_tan_ok)
			return -1.f;
		Fvector apex;
		apex.mad(cone_origin, cone_axis, measure_front);
		const float best = sk->SVP_MeshNearAxial(pose, through, apex, cone_axis, tan_half, vert_count);
		return (_valid(best) && best < flt_max) ? _max(best, 0.f) : -1.f;
	};
	enum : u8
	{
		verdict_unseen,
		verdict_hidden, // no visible bone, it constrains nothing
		verdict_behind, // wholly behind the plane by its box: its verts arbitrate
		verdict_axis, // the sight axis passes through it: housing, its verts arbitrate
		verdict_missed, // ahead but no visible part by its box: its verts arbitrate
		verdict_used, // its box floored the near measure
	};
	struct bone_verdicts
	{
		const void* owner;
		const Fmatrix* pose;
		xr_vector<u8> bone;
	};
	static xr_vector<bone_verdicts> verdict_sets; // render thread scratch, keeps its capacity across frames
	u32 verdict_count = 0;
	auto bone_verdict = [&](CSkeletonX* sk, u16 b, const Fmatrix& pose, Fvector* bc, LPCSTR rn, dxRender_Visual* V) -> u8
	{
		if (!sk->SVP_BoneCornersWorld(b, pose, bc))
			return verdict_hidden;
		float lo = flt_max;
		float hi = -flt_max;
		for (u32 c = 0; c < 8; ++c)
		{
			Fvector o;
			o.sub(bc[c], cone_origin);
			const float d = o.dotproduct(cone_axis);
			lo = _min(lo, d);
			hi = _max(hi, d);
		}
		// a behind verdict from a lying obb hides forward children, the verts arbitrate
		if (hi <= measure_front)
			return verdict_behind;
		if (axis_through_box(bc))
		{
			if (near_dump)
				PipMsg("[SVP-NEARDUMP] %s vis=%p bone=%u lo=%.3f hi=%.3f axis mesh", rn, (void*)V, b, lo - tube, hi - tube);
			return verdict_axis;
		}
		// a bone obb can undercover the rigid children riding it, the verts arbitrate
		const float fv = fold_near(bc, lo, hi);
		if (near_dump)
			PipMsg("[SVP-NEARDUMP] %s vis=%p bone=%u lo=%.3f hi=%.3f v=%.3f", rn, (void*)V, b, lo - tube, hi - tube, fv);
		return fv >= 0.f ? verdict_used : verdict_missed;
	};
	auto measure_near = [&](dxRender_Visual* V, Fmatrix* M, const CDSGraphManager::SSvpHudAdmission& a, u8 role)
	{
		if (!a.box_valid || a.axial_hi <= measure_front)
			return;
		LPCSTR rn = near_dump ? svp_hud_role_name(role) : "";
		float bb[6] = { a.box_w.min.x, a.box_w.min.y, a.box_w.min.z, a.box_w.max.x, a.box_w.max.y, a.box_w.max.z };
		u32 mask = 0xff;
		if (cone.testAABB(bb, mask) == fcvNone)
			return;
		// a one piece weapon aabb contains the optical axis so it always measures zero, its
		// bones do not, the on-axis body sits behind the lens plane and drains away
		CSkeletonX* sk = (V && M) ? fast_dynamic_cast<CSkeletonX*>(V) : nullptr;
		u32 used = 0;
		if (sk)
		{
			const Fmatrix& pose = *graph.svp_pose_of(M);
			const u16 count = sk->SVP_MeasureBoneCount();
			// the mesh pieces of one skeleton share its bones: each bone's box verdict depends only on the skeleton
			// and the pose, so it is measured once per frame and replayed for the other pieces
			bone_verdicts* verdicts = nullptr;
			for (u32 i = 0; i < verdict_count && !verdicts; ++i)
				if (verdict_sets[i].owner == sk->SVP_SkeletonOwner() && verdict_sets[i].pose == &pose)
					verdicts = &verdict_sets[i];
			if (!verdicts)
			{
				if (verdict_count == verdict_sets.size())
					verdict_sets.emplace_back();
				verdicts = &verdict_sets[verdict_count++];
				verdicts->owner = sk->SVP_SkeletonOwner();
				verdicts->pose = &pose;
				verdicts->bone.assign(count, verdict_unseen);
			}
			Fvector bc[8];
			xr_vector<u8> through;
			for (u16 b = 0; b < count; ++b)
			{
				u8& verdict = verdicts->bone[b];
				if (verdict == verdict_unseen)
					verdict = bone_verdict(sk, b, pose, bc, rn, V);
				if (verdict == verdict_hidden)
					continue;
				if (verdict == verdict_axis)
					++axis_bones;
				else if (verdict == verdict_used)
					++used;
				if (verdict != verdict_used)
				{
					if (through.empty())
						through.resize(count, 0);
					through[b] = 1;
				}
			}
			if (!through.empty())
			{
				u32 vert_count;
				const float mv = mesh_near(sk, pose, through, vert_count);
				if (mv >= 0.f)
				{
					min_axial = (min_axial < 0.f) ? mv : _min(min_axial, mv);
					++used;
				}
				if (near_dump)
					PipMsg("[SVP-NEARDUMP] %s vis=%p mesh verts=%u v=%.3f", rn, (void*)V, vert_count, mv);
			}
		}
		// a posed skeleton speaks through its bones, the whole box serves boneless visuals only
		// and never when the sight axis passes through it
		if (!sk && !axis_through_box(a.corners_w))
		{
			const float fv = fold_near(a.corners_w, a.axial_lo, a.axial_hi);
			if (near_dump)
				PipMsg("[SVP-NEARDUMP] %s vis=%p wholebox lo=%.3f hi=%.3f v=%.3f", rn, (void*)V, a.axial_lo - tube, a.axial_hi - tube, fv);
		}
		measured_bones += used;
	};
	// only geometry the scope can actually see may raise the near plane, and only the part ahead of the
	// camera plane; the objective body the drain suppresses never floors it
	for (auto& item : graph.RGraph.mapHUD)
	{
		CDSGraphManager::SSvpHudAdmission admission;
		svp_classify_objective_core(graph, item.pVisual, item.pMatrix, item.hud_role, admission);
		if (!admission.reject)
			measure_near(item.pVisual, item.pMatrix, admission, item.hud_role);
	}
	// reflex lenses project through the scope camera too, they draw later in the frame from a map the
	// main combine clears at its tail
	for (auto& n : graph.RGraph.mapReflexHUDSorted)
	{
		if (!n.pVisual || !n.pMatrix)
			continue;
		CDSGraphManager::SSvpHudAdmission admission;
		svp_classify_objective_core(graph, n.pVisual, n.pMatrix, n.hud_role, admission);
		if (!admission.reject)
			measure_near(n.pVisual, n.pMatrix, admission, n.hud_role);
	}
	if (near_dump)
		PipMsg("[SVP-NEARDUMP] frame min=%.3f bones=%u skip=%u", min_axial, measured_bones, axis_bones);
	return min_axial;
}
#endif
