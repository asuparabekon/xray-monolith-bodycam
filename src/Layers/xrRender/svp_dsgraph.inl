// The scope view's part of the render graph: its culls and LOD, the HUD lists its camera draws, the Reference particle
// replay and the physical glass replay. Included once, by r__dsgraph_render.cpp: these run per draw.

// True while the forward lists are replayed into the Reference capture. Only
// shaders that declare scope_reference_particle_transfer are drawn then.
bool g_svp_reference_particle_replay = false;
static bool s_physical_glass_replay = false;
static ScopeGlassPass s_physical_glass_pass = ScopeGlassPass::forward;
// Interned once: these run per queued packet, and a name lookup takes the string-container lock.
static shared_str& reference_particle_constant()
{
    static shared_str name("scope_reference_particle_transfer");
    return name;
}
static bool reference_particle_shader(R_constant_table* constants)
{
    return constants && constants->get(reference_particle_constant());
}
static void reference_particle_bind()
{
    // the SVP particle replay is a main-thread pass; a recorder draws other passes meanwhile
    const bool replay = g_svp_reference_particle_replay && g_render_ctx->index == render_context::IMMEDIATE;
    if (replay)
        RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
    if (RCache.get_c(reference_particle_constant()))
        RCache.set_c(reference_particle_constant(), replay ? 1.f : 0.f, 0.f, 0.f, 0.f);
}


// pip SVP LOD, scales the captured main-frustum ssa to the SVP's true pixel coverage,
// armed only for the SVP gbuffer pass
static float s_svp_ssa_scale = 1.f;
static bool s_svp_lod_on = false;
// the SVP-pass culls below are armed for the SVP gbuffer only; a recorder draws the main view's passes
ICF bool svp_culls_apply() { return g_render_ctx->index == render_context::IMMEDIATE; }
ICF float svp_ssa(float ssa) { return svp_culls_apply() && s_svp_lod_on ? ssa * s_svp_ssa_scale : ssa; }

// pip SVP small-object cull, skips items below an ssa threshold pre-scaled for the SVP
// coverage, 0 = off, armed only for the SVP gbuffer pass
static float s_svp_ssa_cull = 0.f;

// armed only around current frame objective HUD lists
static bool s_svp_objective_suppress_wpnfx = false;
static LPCSTR s_svp_objective_hud_bucket = nullptr;

static bool svp_exact_hud_pose_window()
{
#if RENDER == R_R4
	extern bool svp_objective_hud_current();
	return svp_objective_hud_current() && Device.true_pip_on;
#else
	return false;
#endif
}

static bool svp_mode2_hud_window()
{
#if RENDER == R_R4
	extern int scope_svp_enabled;
	auto& vp = Device.m_SecondViewport;
	return scope_svp_enabled >= 2 && Device.true_pip_on && vp.IsSVPFrame();
#else
	return false;
#endif
}

static bool svp_objective_hud_window()
{
#if RENDER == R_R4
	auto& vp = Device.m_SecondViewport;
	extern bool svp_optic_eye_coupled();
	// Match the opaque HUD policy for sorted glass, emissive, decals and distortion.
	return svp_mode2_hud_window() && svp_optic_eye_coupled()
		&& vp.svp_camera_frame == Device.dwFrame
		&& vp.svp_camera_session == vp.GetSVPSession()
		&& vp.svp_front_use_m > EPS;
#else
	return false;
#endif
}

static bool svp_reject_hud_window()
{
	return svp_mode2_hud_window() && !svp_objective_hud_window();
}

// the frozen HUD pose when active, else the current pose unchanged
static ESvpHudPose svp_hud_pose_if(bool active, bool write_history)
{
	if (!active)
		return g_svp_hud_pose;
	return write_history ? ESvpHudPose::frozen_history : ESvpHudPose::frozen;
}

// Clears (when this pass owns the clear) and skips a HUD list the SVP pass must not draw.
template <class List>
static bool svp_hud_list_rejected(List& list, bool clear)
{
	if (!svp_reject_hud_window())
		return false;
	if (clear)
		list.clear();
	return true;
}

// Camera, pose, depth range and objective tags for one HUD sorted list draw.
struct SSvpHudListScope
{
	const bool objective = svp_objective_hud_window();
	const bool frozen = svp_exact_hud_pose_window();
	CHudInitializer initializer{ objective ? CHudInitializer::SvpWeapon : 1 };
	SvpHudPoseScope pose{ svp_hud_pose_if(frozen, true) };
	SSvpHudListScope(LPCSTR bucket_name)
	{
		if (objective)
			RImplementation.rmNormal();
		else
			RImplementation.rmNear();
		s_svp_objective_suppress_wpnfx = objective;
		bucket(bucket_name);
	}
	void bucket(LPCSTR name) { s_svp_objective_hud_bucket = objective ? name : nullptr; }
	~SSvpHudListScope()
	{
		s_svp_objective_suppress_wpnfx = false;
		s_svp_objective_hud_bucket = nullptr;
		RImplementation.rmNormal();
	}
};

// pip lod for the SVP weapon drain, the inline lod helpers stay reachable from the drain's own TU
float CDSGraphManager::svp_drain_lod(float ssa, float R) { return calcLOD(svp_ssa(ssa), R); }

void CDSGraphManager::svp_set_lod_scale(float s)
{
	s_svp_ssa_scale = s;
	s_svp_lod_on = (s < 0.999f); // active only when it actually lowers detail
	if (s_svp_lod_on && ps_r__svp_stats) ++svp_counters.lod_scale; // overlay proof the lod scale armed this frame
	if (s_svp_lod_on) svp_ledger_lod_scale = 1; // ledger ever-armed latch
}

// strength scales the LOD-out ssa, cov divides it back to a main-frustum ssa so the loop can test item.ssa
// directly. higher strength culls bigger items, lower cov (low mag) culls more (objects are tiny in the scope)
void CDSGraphManager::svp_set_ssa_cull(float strength, float cov)
{
	s_svp_ssa_cull = (strength > 0.f && cov > 1e-4f) ? (r_ssaGLOD_end * strength / cov) : 0.f;
}

// While an objective HUD list draws: a part the scope camera must not see, or the weapon's own effects.
template <class T>
bool CDSGraphManager::svp_objective_hides(const T& item)
{
	if (!s_svp_objective_suppress_wpnfx)
		return false;
	dxRender_Visual* V = item.pVisual;
	SSvpHudAdmission admission;
	svp_classify_objective_hud(V, item.pMatrix, item.hud_role, admission);
	extern int ps_r__svp_cop_diag;
	static u32 s_admission_diag_ms = 0;
	if (admission.candidate && ps_r__svp_cop_diag && Device.dwTimeGlobal - s_admission_diag_ms > 3000)
	{
		s_admission_diag_ms = Device.dwTimeGlobal;
		auto texture = V->GetTexture();
		PipMsg(
			"[SVP-ADMIT] %s queue=%s role=%u t=%.2f rad=%.1fcm R=%.1fcm reason=%s visual=%p root=%p lensVisual=%p lensRoot=%p %s",
			admission.reject ? "SUPPRESS" : "retain", s_svp_objective_hud_bucket ? s_svp_objective_hud_bucket : "sorted",
			item.hud_role, admission.objective > EPS ? admission.axial / admission.objective : 0.f, admission.radial * 100.f,
			admission.radius * 100.f, admission.reason, (void*)V, (void*)item.pMatrix, Device.m_SecondViewport.svp_lens_visual,
			Device.m_SecondViewport.svp_lens_root, texture ? texture->cName.c_str() : "?");
	}
	if (admission.reject)
		return true;
	IParticleCustom* particle = V->dcast_ParticleCustom();
	if (particle && particle->GetHudMode() && particle->GetWeaponFX())
		return true;
	return false;
}

void CDSGraphManager::r_dsgraph_render_physical_glass(ScopeGlassPass pass)
{
#if RENDER == R_R4
    auto& glass = RGraph.mapPhysicalScopeGlass;
    if (glass.empty() || !RImplementation.Target->prepare_scope_physical_glass()) return;
    CHudInitializer initializer(true);
    // The G-buffer draw owns native motion history; the shading draws repeat its pose and depth.
    SvpHudPoseScope pose(svp_hud_pose_if(true, pass == ScopeGlassPass::gbuffer));
    RImplementation.rmNear();
    s_physical_glass_replay = true;
    s_physical_glass_pass = pass;
    const auto before = RCache.stat.calls;
    const auto entries = glass.size();
    // The list is cleared at the main pass tail: the shading draws replay it after the G-buffer draw.
    r_dsgraph_render_graph_sorted(glass, false);
    s_physical_glass_replay = false;
    s_physical_glass_pass = ScopeGlassPass::forward;
    RImplementation.rmNormal();
    extern int ps_r__svp_cop_diag;
    static u32 last = 0;
    if (ps_r__svp_cop_diag && Device.dwTimeGlobal - last > 500) {
        last = Device.dwTimeGlobal;
        Msg("[Physical glass] frame=%u entries=%u draws=%u pass=%d", Device.dwFrame, u32(entries),
            u32(RCache.stat.calls - before), int(pass));
    }
#endif
}
