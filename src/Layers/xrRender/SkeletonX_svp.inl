// The frozen HUD bones the scope view draws with, and the glass surface of a skinned scope mesh.
// Included once, by SkeletonX.cpp.

#if RENDER == R_R4
struct SSvpHudBoneSnapshot
{
	CKinematics* parent = nullptr;
	xr_vector<CBoneInstance> bones;
	u64 visible = 0;
};

static xr_vector<SSvpHudBoneSnapshot> s_svp_hud_bones;
static u32 s_svp_hud_bone_frame = u32(-1);
ESvpHudPose g_svp_hud_pose = ESvpHudPose::live;

static SSvpHudBoneSnapshot* svp_hud_bones_of(CKinematics* parent)
{
	for (auto& snapshot : s_svp_hud_bones)
		if (snapshot.parent == parent)
			return &snapshot;
	return nullptr;
}

// This frame's snapshot of the parent's bones, else the bones given.
static CBoneInstance* svp_hud_bones_or(CKinematics* parent, CBoneInstance* bones)
{
	if (s_svp_hud_bone_frame != Device.dwFrame)
		return bones;
	SSvpHudBoneSnapshot* snapshot = svp_hud_bones_of(parent);
	return snapshot && snapshot->bones.size() == parent->LL_BoneCount() ? snapshot->bones.data() : bones;
}
#endif

void svp_hud_bone_snapshot_begin()
{
#if RENDER == R_R4
	s_svp_hud_bones.clear();
	s_svp_hud_bone_frame = Device.dwFrame;
#endif
}

bool CSkeletonX::SVP_CaptureBoneSnapshot()
{
#if RENDER == R_R4
	if (!Parent)
		return false;
	xrCriticalSectionGuard guard(&Parent->UCalc_Mutex);
	if (s_svp_hud_bone_frame != Device.dwFrame)
		svp_hud_bone_snapshot_begin();
	SSvpHudBoneSnapshot* snapshot = svp_hud_bones_of(Parent);
	if (!snapshot)
	{
		s_svp_hud_bones.emplace_back();
		snapshot = &s_svp_hud_bones.back();
		snapshot->parent = Parent;
		snapshot->bones.assign(Parent->bone_instances,
			Parent->bone_instances + Parent->LL_BoneCount());
		snapshot->visible = Parent->LL_GetBonesVisible();
	}
	return snapshot->bones.size() == Parent->LL_BoneCount();
#else
	return false;
#endif
}

bool CSkeletonX::SVP_BoneSnapshotReady() const
{
#if RENDER == R_R4
	SSvpHudBoneSnapshot* snapshot = svp_hud_bones_of(Parent);
	return Parent && s_svp_hud_bone_frame == Device.dwFrame && snapshot
		&& snapshot->bones.size() == Parent->LL_BoneCount();
#else
	return false;
#endif
}

bool CSkeletonX::SVP_BoneSnapshotXform(Fmatrix& out)
{
#if RENDER == R_R4
	u16 bone;
	if (RenderMode == RM_SINGLE)
		bone = (u16)RMS_boneid;
	else if (BonesUsed.size())
		bone = BonesUsed[0];
	else
		return false;
	return SVP_BoneSnapshotXform(bone, out);
#else
	return false;
#endif
}

bool CSkeletonX::SVP_BoneSnapshotXform(u16 bone, Fmatrix& out)
{
#if RENDER == R_R4
	SSvpHudBoneSnapshot* snapshot = svp_hud_bones_of(Parent);
	if (!Parent || s_svp_hud_bone_frame != Device.dwFrame || !snapshot
		|| bone >= snapshot->bones.size())
		return false;
	out = snapshot->bones[bone].mRenderTransform;
	return true;
#else
	return false;
#endif
}

bool CSkeletonX::SVP_BoneSnapshotXform(const IKinematics* owner, u16 bone, Fmatrix& out)
{
#if RENDER == R_R4
	if (static_cast<const IKinematics*>(Parent) != owner)
		return false;
	return SVP_BoneSnapshotXform(bone, out);
#else
	return false;
#endif
}

bool CSkeletonX::SVP_BoneSnapshotVisible(BOOL& visible)
{
#if RENDER == R_R4
	SSvpHudBoneSnapshot* snapshot = svp_hud_bones_of(Parent);
	if (!Parent || s_svp_hud_bone_frame != Device.dwFrame || !snapshot)
		return false;
	u16 bone;
	if (RenderMode == RM_SINGLE)
		bone = (u16)RMS_boneid;
	else if (BonesUsed.size())
		bone = BonesUsed[0];
	else
		return false;
	visible = (snapshot->visible & (u64(1) << bone)) != 0;
	return true;
#else
	return false;
#endif
}

bool CSkeletonX::ScopeSurfaceGeometry(std::vector<scope_surface_vertex>& vertices, std::vector<unsigned>& indices)
{
	vertices.clear();
	indices.clear();
	auto add = [&](const Fvector& p, const Fvector& n, const Fvector& t, unsigned bone, unsigned bone1, float weight)
	{
		vertices.push_back({ { p.x, p.y, p.z }, { n.x, n.y, n.z }, { t.x, t.y, t.z }, bone, bone1, weight });
	};
	if (*Vertices1W)
		for (u32 i = 0; i < Vertices1W.size(); ++i)
		{
			const auto& v = Vertices1W[i];
			add(v.P, v.N, v.T, v.matrix, v.matrix, 0.f);
		}
	else if (*Vertices2W)
		for (u32 i = 0; i < Vertices2W.size(); ++i)
		{
			const auto& v = Vertices2W[i];
			if (v.matrix0 == v.matrix1)
				add(v.P, v.N, v.T, v.matrix0, v.matrix0, 0.f);
			else
				add(v.P, v.N, v.T, v.matrix0, v.matrix1, v.w);
		}
	else if (*Vertices3W)
		for (u32 i = 0; i < Vertices3W.size(); ++i)
		{
			const auto& v = Vertices3W[i];
			if (v.m[0] != v.m[1] || v.m[0] != v.m[2])
				return false;
			add(v.P, v.N, v.T, v.m[0], v.m[0], 0.f);
		}
	else if (*Vertices4W)
		for (u32 i = 0; i < Vertices4W.size(); ++i)
		{
			const auto& v = Vertices4W[i];
			if (v.m[0] != v.m[1] || v.m[0] != v.m[2] || v.m[0] != v.m[3])
				return false;
			add(v.P, v.N, v.T, v.m[0], v.m[0], 0.f);
		}
	if (*m_Indices)
		for (u32 i = 0; i < m_Indices.size(); ++i)
			indices.push_back(m_Indices[i]);
	return true;
}

void CSkeletonX::BindScopeSurfaceFrames(CBoneInstance* render_bones)
{
#if RENDER == R_R4
	// Every skinned draw gets here; interned once instead of a locked name lookup per draw.
	static shared_str control("scope_glass_surface_control");
	if (!RCache.get_c(control))
		return;
	// Always reset on the actual draw. No ADS packet or previous gun can supply
	// a stale hip-fire frame, and unsupported assets retain native normals.
	RCache.set_c(control, 0.f, 0.f, 0.f, 0.f);
	if (!Parent || !render_bones || !IsPhysicalScopeGlass())
		return;
	if (!scope_surface_cached)
	{
		scope_surface_cached = true;
		std::vector<scope_surface_vertex> vertices;
		std::vector<unsigned> indices;
		if (!ScopeSurfaceGeometry(vertices, indices))
			return;
		scope_surface_frames = scope_surface_fit(vertices, indices);
		// How deep the eyepiece glass sits in its housing (svp_tube_march_recess); a surface whose radius
		// disagrees with the detected eyepiece is another element.
		SLensDetection detection{};
		if (SVP_GetLensDetection(detection) && detection.ok && detection.eye_radius > EPS)
			for (auto& frame : scope_surface_frames)
			{
				const float ratio = frame.radius / detection.eye_radius;
				if (ratio >= .7f && ratio <= 1.4f)
					frame.recess = detection.eye_recess / detection.eye_radius;
			}
		extern int ps_r__svp_cop_diag;
		if (ps_r__svp_cop_diag)
		{
			Msg("[Physical glass surface] frames=%u vertices=%u triangles=%u singleBone=%u eyeRadius=%.4f eyeRecess=%.4f",
				unsigned(scope_surface_frames.size()), unsigned(vertices.size()), unsigned(indices.size() / 3),
				scope_surface_frames.empty() ? unsigned(-1) : scope_surface_frames[0].bone, detection.eye_radius, detection.eye_recess);
			for (const auto& frame : scope_surface_frames)
				Msg("[Physical glass surface] radius=%.4f halfDepth=%.4f recess=%.3f radii", frame.radius, frame.halfDepth, frame.recess);
		}
	}
	static LPCSTR centers[4] = { "scope_glass_surface_center0", "scope_glass_surface_center1", "scope_glass_surface_center2",
		"scope_glass_surface_center3" };
	static LPCSTR axes[4] = { "scope_glass_surface_axis0", "scope_glass_surface_axis1", "scope_glass_surface_axis2",
		"scope_glass_surface_axis3" };
	static LPCSTR rights[4] = { "scope_glass_surface_right0", "scope_glass_surface_right1", "scope_glass_surface_right2",
		"scope_glass_surface_right3" };
	static LPCSTR ups[4] = { "scope_glass_surface_up0", "scope_glass_surface_up1", "scope_glass_surface_up2", "scope_glass_surface_up3" };
	unsigned count = 0;
	for (const auto& frame : scope_surface_frames)
	{
		if (frame.bone >= Parent->LL_BoneCount() || frame.bone1 >= Parent->LL_BoneCount())
			return;
		// Linear in the matrices, as the engine blends a two-bone vertex's skinned positions.
		Fmatrix bone = render_bones[frame.bone].mRenderTransform;
		if (frame.bone1 != frame.bone)
			for (int k = 0; k < 16; ++k)
				(&bone._11)[k] += ((&render_bones[frame.bone1].mRenderTransform._11)[k] - (&bone._11)[k]) * frame.weight;
		Fmatrix world;
		world.mul_43(RCache.xforms.m_w, bone);
		auto direction = [&](const svp_v3& value)
		{
			Fvector p, r;
			p.set(value.x, value.y, value.z);
			world.transform_dir(r, p);
			return r;
		};
		Fvector c, local;
		local.set(frame.center.x, frame.center.y, frame.center.z);
		world.transform_tiny(c, local);
		Fvector n = direction(frame.axis);
		Fvector t = direction(frame.right);
		Fvector b = direction(frame.up);
		const float ns = n.magnitude();
		const float ts = t.magnitude();
		const float bs = b.magnitude();
		// Existing HUD skinning assumes rigid/uniform transforms. Do not
		// invent inverse-transpose/radius behavior for deformed model scales.
		if (ns < EPS || ts < EPS || bs < EPS || _abs(ts / bs - 1.f) > .01f || _abs(ns / ts - 1.f) > .01f)
			return;
		n.div(ns);
		t.div(ts);
		b.div(bs);
		RCache.set_c(centers[count], c.x, c.y, c.z, frame.radius * ts);
		RCache.set_c(axes[count], n.x, n.y, n.z, frame.halfDepth * ns);
		RCache.set_c(rights[count], t.x, t.y, t.z, frame.recess);
		RCache.set_c(ups[count], b.x, b.y, b.z, 0.f);
		++count;
	}
	RCache.set_c(control, float(count), 0.f, 0.f, 0.f);
#endif
}

u64 CSkeletonX::ScopeGlassBoneMask()
{
	if (RM_SINGLE == RenderMode)
		return u64(1) << RMS_boneid;
	u64 mask = 0;
	for (u32 i = 0; i < BonesUsed.size(); ++i)
		mask |= u64(1) << BonesUsed[i];
	return mask;
}

bool CSkeletonX::IsPhysicalScopeGlass()
{
#if RENDER == R_R4
	// Runs per draw of a weapon with a kept glass bone; interned to skip the string-container lock.
	static shared_str name("scope_reference_physical_glass");
	// The shader it draws with (DrawShader): its native shader stays in `shader` while the glass variant draws.
	auto* visual = smart_cast<dxRender_Visual*>(this);
	if (Shader* drawn = visual ? visual->DrawShader() : nullptr)
		for (const auto& element : drawn->E)
			if (element._get())
				for (const auto& pass : element->passes)
					if (pass->constants._get() && pass->constants->get(name))
						return true;
#endif
	return false;
}
