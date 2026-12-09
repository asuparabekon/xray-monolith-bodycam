#include "stdafx.h"
#include "Weapon.h"
#include "actor.h"
#include "actoreffector.h"
#include "../xrEngine/CameraBase.h"
#include "../xrEngine/CameraManager.h"
#include "level.h"
#include "../xrEngine/gamemtllib.h"
#include "player_hud.h"
#include "../xrEngine/svp_gameplay_cvars.h"
#include "svp_projectile_math.h"
#include "../xrEngine/svp_reference_optics.h"
#include "svp_mags.h"
#include "svp_ads_position.h"
#include "../Layers/xrRender/svp_constants.h"

extern float scope_radius;
extern int g_nearwall;
void GetZoomData(const float scope_factor, const float zoom_step_count, const float min_zoom_setting, float& delta, float& min_zoom_factor,
	float reference_fov);
void NewGetZoomData(const float scope_factor, const float zoom_step_count, float& delta, float& min_zoom_factor, float zoom, float min_zoom,
	float reference_fov, bool authored_min);
extern BOOL useNewZoomDeltaAlgorithm;

// pip weapon raise settled threshold, GetZRotatingFactor at or above this reads as fully aimed
static const float SVP_SETTLED_ROT = 0.999f;

bool CWeapon::SvpOpticConfigMatches(const CSecondVPParams::OpticConfig& config) const
{
	const auto& viewport = Device.m_SecondViewport;
	if (!config.valid || !config.typed_route || config.session != viewport.GetSVPSession() || xr_strcmp(config.weapon, cNameSect().c_str()) ||
		config.weapon_id != ID() || config.zoom_type != GetZoomType())
		return false;

	shared_str active_scope;
	if (IsScopeAttached())
		active_scope = GetScopeName();
	const LPCSTR scope = active_scope.c_str() ? active_scope.c_str() : "";
	return xr_strcmp(config.scope, scope) == 0;
}

static float svp_configured_zero(const CWeapon& weapon, const CSecondVPParams& viewport, CSecondVPParams::WeaponPoseSnapshot& pose)
{
	CSecondVPParams::OpticConfig config;
	viewport.ReadOpticConfig(config);
	// without the typed API nothing is published, the neutral record keeps its default zero range
	if (!Device.m_SecondViewport.IsOpticApiConnected())
	{
		pose.optic.typed = false;
		return config.convergence_limit_m;
	}

	pose.optic = { true, config.valid, config.generation };
	return weapon.SvpOpticConfigMatches(config) ? config.convergence_limit_m : 0.f;
}

static bool svp_current_sight(
	const CSecondVPParams& viewport, const CSecondVPParams::WeaponPoseSnapshot& pose, CSecondVPParams::SightSnapshot& sight)
{
	if (!viewport.ReadSight(sight) || !viewport.SnapshotRecent(sight.frame, sight.session, Device.dwFrame) ||
		!pose.optic.Matches(sight.optic) || sight.weapon_id != pose.weapon_id)
		return false;

	attachable_hud_item* root = nullptr;
	if (g_player_hud)
	{
		switch (sight.root_role)
		{
		case IDSGraphManager::hud_optic:
			root = g_player_hud->attached_item(SCOPE_ATTACH_IDX);
			break;
		case IDSGraphManager::hud_primary_item:
			root = g_player_hud->attached_item(0);
			break;
		default:
			break;
		}
	}
	if (!sight.root_local_valid || !root || sight.root_token != reinterpret_cast<u64>(&root->m_item_transform))
		return false;

	root->m_item_transform.transform_tiny(sight.position, sight.root_local_position);
	sight.position = Device.hud_frame_to_world(sight.position);
	root->m_item_transform.transform_dir(sight.direction, sight.root_local_direction);
	sight.direction.normalize_safe();
	return _valid(sight.position) && _valid(sight.direction) && sight.direction.square_magnitude() > EPS;
}

// A detent ladder over the first count values.
static svp_mags_data svp_detent_ladder(const float (&values)[16], u32 count)
{
	svp_mags_data ladder;
	ladder.mode = svp_mag_detent;
	ladder.count = static_cast<u8>(count);
	CopyMemory(ladder.values, values, sizeof(ladder.values));
	return ladder;
}

// The first surface under the sight line that a bullet stops at. Foliage materials (shoot factor 0)
// let bullets through untouched (Level_bullet_manager_firetrace.cpp), so they must not pull the
// convergence in: a near bush would otherwise tilt the shot steeply up past it.
static BOOL svp_convergence_hit(collide::rq_result& result, LPVOID range)
{
	if (!result.O)
	{
		const CDB::TRI& tri = Level().ObjectSpace.GetStaticTris()[result.element];
		if (fsimilar(GMLib.GetMaterialByIdx(tri.material)->fShootFactor, 0.f))
			return TRUE;
	}
	*static_cast<float*>(range) = result.range;
	return FALSE;
}

static float svp_effective_zero(CWeapon& weapon, const CSecondVPParams::SightSnapshot& sight, bool sight_valid, float configured_zero)
{
	if (!sight_valid || configured_zero <= 0.f)
		return configured_zero;

	float range = -1.f;
	collide::rq_results hits;
	const collide::ray_defs ray(sight.position, sight.direction, configured_zero, CDB::OPT_FULL_TEST, collide::rqtBoth);
	Level().ObjectSpace.RayQuery(hits, ray, svp_convergence_hit, &range, nullptr, weapon.H_Parent());
	return SvpProjectile::ResolveConvergenceDistance(configured_zero, range >= 0.f, range);
}

void CWeapon::UpdateSecondVP()
{
	SyncSvpZoomSeedMode();
	if (m_zoomtype == 0)
		RefreshSvpTypedMagnifications();
	if (!(ParentIsActor() && (m_pInventory != NULL) && (m_pInventory->ActiveItem() == this)))
		return;

	CActor* pActor = smart_cast<CActor*>(H_Parent());
	if (scope_svp_enabled < 2)
	{
		// legacy fake-SVP, stock activation condition unchanged
		Device.m_SecondViewport.SetSVPActive(m_zoomtype == 0 && pActor->cam_Active() == pActor->cam_FirstEye() && IsSecondVPZoomPresent() &&
			m_zoom_params.m_fZoomRotationFactor > 0.05f);
		return;
	}

	const bool zoomed = IsZoomed();
	const bool svp_present = IsSecondVPZoomPresent();
	if (m_zoomtype == 0 && svp_present)
	{
		m_svpMainViewIdentity = SvpZoomIdentity();
		m_svpMainViewValid = true;
	}
	const bool svp_act = (scope_debug && svp_present && zoomed) ||
		(m_zoomtype == 0 && pActor->cam_Active() == pActor->cam_FirstEye() && svp_present && zoomed);
	// pip activation and optic route changes log every term
	if (ps_r__svp_diag)
	{
		auto& vp = Device.m_SecondViewport;
		CSecondVPParams::SightSnapshot sight;
		const bool sight_ok = vp.ReadSight(sight) && vp.SnapshotRecent(sight.frame, sight.session, Device.dwFrame);
		CSecondVPParams::OpticConfig config;
		const bool typed = scope_svp_enabled >= 2 && Device.m_SecondViewport.IsOpticApiConnected();
		const bool config_ok = !typed || (vp.ReadOpticConfig(config) && SvpOpticConfigMatches(config));
		const u32 session = vp.GetSVPSession();
		const u32 config_generation = typed ? config.generation : 0;
		static const CWeapon* s_prev_weapon = nullptr;
		static bool s_prev_act = false;
		static u32 s_prev_session = u32(-1);
		static u32 s_prev_config_generation = u32(-1);
		if (svp_act != s_prev_act || this != s_prev_weapon || session != s_prev_session || config_generation != s_prev_config_generation)
		{
			s_prev_weapon = this;
			s_prev_act = svp_act;
			s_prev_session = session;
			s_prev_config_generation = config_generation;
			PipMsg("[SVP-ACT] %d session=%u zt=%d cam=%d zoomed=%d rot=%.3f fresh=%d ready=%d typed=%d config=%d "
				   "lens_r=%.3f stale=%u zf=%.1f sec=%s",
				(int)svp_act, session, m_zoomtype, (int)(pActor->cam_Active() == pActor->cam_FirstEye()), (int)zoomed, GetZRotatingFactor(),
				(int)sight_ok, (int)svp_present, (int)typed, (int)config_ok, sight.lens_radius,
				sight.frame != u32(-1) ? Device.dwFrame - sight.frame : u32(-1), GetZoomFactor(), cNameSect().c_str());
		}
	}
	// aim transitions keep eye tracking, a reload or other pending action breaks the cheek weld
	// so the virtual eye must not follow the animated scope
	const u32 weapon_state = GetState();
	const bool aim_transition = weapon_state == eAimStart || weapon_state == eAimEnd;
	Device.m_SecondViewport.svp_eye_tracking_suspended.store(IsPending() && !aim_transition, std::memory_order_release);
	Device.m_SecondViewport.SetSVPActive(svp_act);
	if (!svp_act)
		svp_reference_optics_clear();
	// the lever throw's shadow drains steadily
	Device.m_SecondViewport.svp_shadow_gain += (0.f - Device.m_SecondViewport.svp_shadow_gain) * (1.f - expf(-Device.fTimeDelta / 0.7f));
	// the lever throw holds the envelope up for the real throw time, the drain takes the tail
	{
		const float SVP_LEVER_THROW_S = 0.2f; // measured SpecterDR lever throw
		auto& vp = Device.m_SecondViewport;
		if (vp.svp_lever_ms)
		{
			const float t = (Device.dwTimeGlobal - vp.svp_lever_ms) / 1000.f;
			if (t >= 0.f && t < SVP_LEVER_THROW_S)
				vp.svp_shadow_gain = _max(vp.svp_shadow_gain, 1.f - t / SVP_LEVER_THROW_S);
			else
				vp.svp_lever_ms = 0;
		}
	}
	// The zoom the SVP camera renders. A selector, not an integrator: the raise publishes the steady
	// dialed magnification, the settled aim the weapon's own glided factor, so one integrator drives
	// image and reticle.
	{
		auto& vp = Device.m_SecondViewport;
		float pub;
		if (!vp.IsSVPActive() || !IsZoomed())
			pub = GetZoomFactor(); // fallback publishes current, the >1 guard falls back to hud_params.y when unset
		else if (GetZRotatingFactor() > SVP_SETTLED_ROT)
			pub = GetZoomFactor(); // settled, the weapon glide is the single integrator
		else
			pub = m_zoom_params.m_bUseDynamicZoom ? (scope_radius > 0.0 ? m_fRTZoomFactor / scope_scrollpower : m_fRTZoomFactor)
												  : CurrentZoomFactor(); // raise, hold the steady dialed magnification, no easing needed
		vp.svp_zoom_pub = pub;
		vp.svp_aim_fov = OpticalZoomReferenceFov();
		// authored mins and detent base mins are 75 base, the legacy optical model min rides g_fov
		vp.svp_min_75base = m_zoom_params.m_bSvpAuthoredMin || SvpDetentBase();
	}
}

void CWeapon::UpdateSvpWeaponPose()
{
	if (!Device.m_SecondViewport.IsSVPActive())
		return;

	UpdatePick();
	PublishSvpWeaponPose();
}

void CWeapon::PublishSvpWeaponPose()
{
	auto& vp = Device.m_SecondViewport;
	if (!vp.IsSVPActive() || !ParentIsActor() || !m_pInventory || m_pInventory->ActiveItem() != this)
		return;

	CActor* actor = smart_cast<CActor*>(H_Parent());
	if (!actor)
		return;

	const SPickParam& pp = GetPick();
	CSecondVPParams::WeaponPoseSnapshot pose;
	pose.weapon_id = ID();
	const float configured_zero = svp_configured_zero(*this, vp, pose);
	CSecondVPParams::SightSnapshot sight;
	const bool sight_ok = svp_current_sight(vp, pose, sight);

	// player_hud has finalized the weapon, optic, and procedural transforms.
	// Publish that same transform for optics and 3D ballistics.
	pose.muzzle_pos.set(get_LastFP());
	pose.eye_ray_pos.set(actor->cam_FirstEye()->vPosition);
	pose.eye_ray_dir.set(actor->cam_FirstEye()->vDirection);
	pose.camera_pos.set(Device.vCameraPosition);
	pose.camera_right.set(Device.vCameraRight);
	pose.camera_up.set(Device.vCameraTop);
	pose.camera_forward.set(Device.vCameraDirection);
	const float effective_zero = svp_effective_zero(*this, sight, sight_ok, configured_zero);
	pose.fire_ray_target_valid = SvpProjectile::ResolveRay(pp.defs.start, pp.defs.dir, pp.barrel_blocked, sight.position, sight.direction,
		sight_ok, effective_zero, pose.muzzle_pos, pose.fire_ray_pos, pose.fire_ray_dir, &pose.fire_ray_target);
	pose.fire_ray_zero = effective_zero;
	pose.frame = Device.dwFrame;
	pose.session = vp.GetSVPSession();
	vp.PublishWeaponPose(pose);
}

// pip main view fov ownership, latched per optic identity so a lens snapshot gap cannot zoom the main view
bool CWeapon::OwnsSvpMainView() const
{
	return scope_svp_enabled >= 2 && m_zoomtype == 0 && m_svpMainViewValid && m_svpMainViewIdentity == SvpZoomIdentity();
}

// pip SVP ADS placement depth at the ADS pose's transition rate, including attachment speed
// modifiers. A frame guard prevents repeated HUD preparation from advancing it twice.
void CWeapon::StepSvpAdsDepth(float factor)
{
	if (m_svpAdsDepthFrame != Device.dwFrame)
	{
		if (m_svpAdsDepthFrame != Device.dwFrame - 1)
		{
			m_svpAdsDepthFraction = 0.f;
			m_svpAdsAnchorRoot = 0;
		}
		m_svpAdsDepthFraction = SvpAdsPosition::Step(m_svpAdsDepthFraction, UsesSvpAdsPlacement(), g_svp_ads_position_multiplier, factor);
		m_svpAdsDepthFrame = Device.dwFrame;
	}
}

// Placement follows the active sight, not merely the presence of a scope on
// the weapon. A non-PiP canted sight must never inherit the primary scope's latch.
bool CWeapon::UsesSvpAdsPlacement()
{
	if (scope_svp_enabled < 2 || !IsZoomed())
		return false;
	if (m_zoomtype == 0)
		return OwnsSvpMainView() || GetSVPCameraMatrix();
	return Device.m_SecondViewport.IsSVPActive() && GetSVPCameraMatrix();
}

// The viewport clears its sight when ADS ends. Retain only the local geometric
// anchor on this weapon so the position can blend out instead of snapping back.
// Never retain a world-space position or dereference an old attachment pointer.
bool CWeapon::SvpAdsPlacementAnchor(Fvector& position)
{
	auto& viewport = Device.m_SecondViewport;
	CSecondVPParams::SightSnapshot sight;
	if (UsesSvpAdsPlacement() && viewport.ReadSight(sight) && sight.root_local_valid && sight.weapon_id == ID() &&
		sight.session == viewport.GetSVPSession())
	{
		m_svpAdsAnchorRoot = sight.root_token;
		m_svpAdsAnchorLocal = sight.root_local_position;
	}
	for (u16 index : { u16(0), u16(SCOPE_ATTACH_IDX) })
	{
		auto* item = g_player_hud->attached_item(index);
		if (item && m_svpAdsAnchorRoot == reinterpret_cast<u64>(&item->m_item_transform))
		{
			item->m_item_transform.transform_tiny(position, m_svpAdsAnchorLocal);
			return _valid(position);
		}
	}
	return false;
}

// pip SVP readiness, true when a fresh captured lens exists, reads the stable sight publish
bool CWeapon::GetSVPCameraMatrix()
{
	auto& vp = Device.m_SecondViewport;
	CSecondVPParams::SightSnapshot sight;
	if (!vp.ReadSight(sight) || sight.lens_radius <= EPS || !vp.SnapshotRecent(sight.frame, sight.session, Device.dwFrame))
		return false;
	if (scope_svp_enabled < 2 || !Device.m_SecondViewport.IsOpticApiConnected())
		return true;

	CSecondVPParams::OpticConfig config;
	return vp.ReadOpticConfig(config) && SvpOpticConfigMatches(config) && sight.optic.typed &&
		sight.optic.Matches(CSecondVPParams::StampOf(config));
}

// pip zeroing, the shot converges onto the sight line at the ranged zero, then the tracer
// ring records the final departure ray, called from CActor::g_fireParams
void svp_apply_zero_and_trace(const SPickParam& pp, u16 firing_weapon_id, Fvector& fire_pos, Fvector& fire_dir)
{
	auto& vp = Device.m_SecondViewport;
	CSecondVPParams::WeaponPoseSnapshot pose;
	const bool pose_ok =
		vp.ReadWeaponPose(pose) && vp.SnapshotExact(pose.frame, pose.session, Device.dwFrame) && pose.weapon_id == firing_weapon_id;
	if (Device.true_pip_on && vp.IsSVPActive() && pose_ok)
	{
		fire_pos.set(pose.fire_ray_pos);
		fire_dir.set(pose.fire_ray_dir);
	}
	else
	{
		fire_pos.set(pp.defs.start);
		fire_dir.set(pp.defs.dir);
	}

	CSecondVPParams::FireTrace tr;
	tr.pos.set(fire_pos);
	tr.dir.set(fire_dir);
	tr.time_ms = Device.dwTimeGlobal;
	vp.AppendFireTrace(tr);
}

shared_str CWeapon::SvpZoomIdentity() const
{
	if (m_eScopeStatus == ALife::eAddonAttachable && IsScopeAttached() && HasValidScopeIndex())
	{
		const shared_str scope = GetScopeName();
		if (scope.size())
			return scope;
	}
	return cNameSect();
}

bool CWeapon::SyncSvpTypedMagnifications()
{
	auto clear = [this]()
	{
		m_zoom_params.m_iSvpMagnificationMode = svp_mag_none;
		m_zoom_params.m_uSvpMagnificationCount = 0;
		m_zoom_params.m_uSvpMagnificationFingerprint = 0;
		m_zoom_params.m_uSvpMagnificationGeneration = 0;
		m_svpTypedMagnificationIdentity = nullptr;
	};

	CSecondVPParams::OpticConfig config;
	auto& viewport = Device.m_SecondViewport;
	if (scope_svp_enabled < 2 || m_zoomtype != 0 || !g_svp_authored_mags || !SvpMagsEligible() ||
		!viewport.IsOpticApiConnected() || !viewport.ReadOpticConfig(config) ||
		!SvpOpticConfigMatches(config) || !config.magnifications.count)
	{
		clear();
		return false;
	}

	const bool number_ring = (int)svp_3dss().image.y == 5;
	// The published configuration is immutable within its generation. Reuse the
	// derived ladder unless publication or the live number-ring mode changed.
	if (m_zoom_params.m_iSvpMagnificationMode != svp_mag_none && m_zoom_params.m_uSvpMagnificationGeneration == config.generation &&
		m_zoom_params.m_bSvpMagnificationRing == number_ring)
		return true;

	svp_mags_data ladder;
	switch (config.magnifications.mode)
	{
	case CSecondVPParams::optic_magnification_fixed:
		ladder.mode = svp_mag_fixed;
		break;
	case CSecondVPParams::optic_magnification_continuous:
		ladder.mode = svp_mag_continuous;
		break;
	case CSecondVPParams::optic_magnification_detent:
		ladder.mode = svp_mag_detent;
		break;
	default:
		ladder.mode = svp_mag_none;
		break;
	}
	ladder.count = config.magnifications.count;
	CopyMemory(ladder.values, config.magnifications.values, sizeof(ladder.values));
	// a rotating number ring reads true only on its engraved stops, a continuous
	// range becomes integer detents so every stop parks the mark on a glyph
	if (ladder.mode == svp_mag_continuous && number_ring)
	{
		const float lo = ladder.values[0];
		const float hi = ladder.values[1];
		const float first = ceilf(lo - EPS);
		const float last = floorf(hi + EPS);
		const u32 need = (last >= first ? u32(last - first) + 1 : 0) + (lo + EPS < first ? 1 : 0) + (hi - EPS > last ? 1 : 0);
		if (need >= 2 && need <= _countof(ladder.values))
		{
			float stops[_countof(ladder.values)] = {};
			u32 n = 0;
			if (lo + EPS < first)
				stops[n++] = lo;
			for (float m = first; m <= last + EPS; m += 1.f)
				stops[n++] = m;
			if (hi - EPS > last)
				stops[n++] = hi;
			ladder.mode = svp_mag_detent;
			ladder.count = n;
			CopyMemory(ladder.values, stops, sizeof(stops));
		}
	}
	if (!svp_magnification_ladder_valid(ladder))
	{
		clear();
		return false;
	}
	ladder.fingerprint = svp_magnification_fingerprint(ladder);

	string2048 identity = {};
	xr_sprintf(identity, "%s|%s|%u|%s|%s|%s|%u|%s|%s|%s|%s|%s|%016llx", config.context, config.weapon, config.weapon_id, config.scope,
		config.diagnostic_scope, config.identity_source, config.zoom_type, config.profile_id, config.spec_section, config.model,
		config.binding, config.binding_section, ladder.fingerprint);
	m_svpTypedMagnificationIdentity = identity;
	m_zoom_params.m_iSvpMagnificationMode = ladder.mode;
	m_zoom_params.m_uSvpMagnificationCount = ladder.count;
	CopyMemory(m_zoom_params.m_fSvpMagnifications, ladder.values, sizeof(m_zoom_params.m_fSvpMagnifications));
	m_zoom_params.m_uSvpMagnificationFingerprint = ladder.fingerprint;
	m_zoom_params.m_uSvpMagnificationGeneration = config.generation;
	m_zoom_params.m_bSvpMagnificationRing = number_ring;
	return true;
}

// pip SVP zoom configuration on top of the legacy zoom params. Returns the scroll power that divides
// a typed magnification (the legacy zoom_multiple when the optic has none).
float CWeapon::ApplySvpZoomConfig(float zoom_multiple)
{
	float typed_zoom_multiple = zoom_multiple;
	m_zoom_params.m_bSvpAuthoredMin = false;
	m_zoom_params.m_iSvpMagnificationMode = svp_mag_none;
	m_zoom_params.m_uSvpMagnificationCount = 0;
	if (SyncSvpTypedMagnifications())
	{
		const u32 last = m_zoom_params.m_uSvpMagnificationCount - 1;
		const float power = SDS_Radius(false) > 0.f ? svp_magnification_scroll_multiplier(scope_scrollpower) : 1.f;
		typed_zoom_multiple = power;
		m_zoom_params.m_fScopeZoomFactor = svp_magnification_to_weapon_factor(m_zoom_params.m_fSvpMagnifications[last], power);
		m_zoom_params.m_fMinBaseZoomFactor = svp_magnification_to_runtime_factor(m_zoom_params.m_fSvpMagnifications[0]);
		m_zoom_params.m_bSvpAuthoredMin = true;
		m_zoom_params.m_bUseDynamicZoom = m_zoom_params.m_iSvpMagnificationMode != svp_mag_fixed;

		float target = m_zoom_params.m_fSvpMagnifications[0];
		const auto saved = m_svpTypedMagnifications.find(m_svpTypedMagnificationIdentity);
		if (saved != m_svpTypedMagnifications.end())
		{
			const float candidate = saved->second;
			if (m_zoom_params.m_iSvpMagnificationMode == svp_mag_continuous && candidate >= m_zoom_params.m_fSvpMagnifications[0] &&
				candidate <= m_zoom_params.m_fSvpMagnifications[last])
				target = candidate;
			else if (m_zoom_params.m_iSvpMagnificationMode == svp_mag_detent)
			{
				const auto ladder = svp_detent_ladder(m_zoom_params.m_fSvpMagnifications, m_zoom_params.m_uSvpMagnificationCount);
				const int index = svp_magnification_exact_index(ladder, candidate);
				if (index >= 0)
					target = ladder.values[index];
			}
		}
		if (m_zoom_params.m_iSvpMagnificationMode == svp_mag_fixed)
			target = m_zoom_params.m_fSvpMagnifications[0];
		m_svpTypedMagnifications[m_svpTypedMagnificationIdentity] = target;
		m_fRTZoomFactor = svp_magnification_to_runtime_factor(target);
	}
	return typed_zoom_multiple;
}

bool CWeapon::RefreshSvpTypedMagnifications()
{
	const u64 previous_fingerprint = m_zoom_params.m_uSvpMagnificationFingerprint;
	const u32 previous_generation = m_zoom_params.m_uSvpMagnificationGeneration;
	const shared_str previous_identity = m_svpTypedMagnificationIdentity;
	const bool typed = SyncSvpTypedMagnifications();
	if (m_zoom_params.m_uSvpMagnificationFingerprint != previous_fingerprint ||
		m_zoom_params.m_uSvpMagnificationGeneration != previous_generation || m_svpTypedMagnificationIdentity != previous_identity)
		UpdateZoomParams();
	return typed;
}

float CWeapon::SvpTypedMagnification() const
{
	if (m_zoom_params.m_iSvpMagnificationMode == svp_mag_none)
		return 0.f;
	const float power = ScopeZoomScrollPower();
	const float factor = g_zoom_smooth > 0.f ? m_zoom_params.m_fZoomTargetFactor : GetZoomFactor();
	return svp_weapon_factor_to_magnification(factor, power);
}

void CWeapon::InvalidateSvpZoomSeed()
{
	m_svpZoomSeedValid = false;
	m_svpZoomSeedIdentity = nullptr;
}

void CWeapon::CaptureSvpZoomSeed()
{
	if (m_zoom_params.m_iSvpMagnificationMode != svp_mag_none && m_svpTypedMagnificationIdentity.size())
	{
		float magnification = SvpTypedMagnification();
		if (m_zoom_params.m_iSvpMagnificationMode == svp_mag_fixed)
			magnification = m_zoom_params.m_fSvpMagnifications[0];
		else if (m_zoom_params.m_iSvpMagnificationMode == svp_mag_detent)
		{
			const auto ladder = svp_detent_ladder(m_zoom_params.m_fSvpMagnifications, m_zoom_params.m_uSvpMagnificationCount);
			const int index = svp_magnification_nearest_index(ladder, magnification);
			if (index >= 0)
				magnification = ladder.values[index];
		}
		if (_valid(magnification) && magnification > EPS)
			m_svpTypedMagnifications[m_svpTypedMagnificationIdentity] = magnification;
		return;
	}
	if (scope_svp_enabled < 2 || m_zoomtype != 0 || !m_svpZoomSeedValid)
		return;
	if (SvpZoomIdentity() != m_svpZoomSeedIdentity)
		return;
	const float power = SDS_Radius(false) > 0.f ? scope_scrollpower : 1.f;
	m_svpZoomFactors[m_svpZoomSeedIdentity] = m_fRTZoomFactor / power;
}

// pip re-seed the main-sight zoom saved for this optic when the zoom type returns to it
void CWeapon::RestoreSvpZoomSeed()
{
	if (scope_svp_enabled < 2 || m_zoomtype != 0)
		return;
	const shared_str identity = SvpZoomIdentity();
	const float power = SDS_Radius(false) > 0.f ? scope_scrollpower : 1.f;
	const auto saved = m_svpZoomFactors.find(identity);
	if (saved != m_svpZoomFactors.end())
	{
		m_fRTZoomFactor = saved->second * power;
		m_svpZoomSeedIdentity = identity;
		m_svpZoomSeedValid = true;
	}
}

// pip ease the dynamic zoom toward its scroll target, g_zoom_smooth 0 = instant
void CWeapon::UpdateSvpZoomSmoothing()
{
	if (g_zoom_smooth > 0.f && m_zoom_params.m_bUseDynamicZoom && IsZoomed())
	{
		float& cur = m_zoom_params.m_fCurrentZoomFactor;
		const float tgt = m_zoom_params.m_fZoomTargetFactor;
		if (fsimilar(cur, tgt, 0.001f))
			cur = tgt;
		else
		{
			float a = g_zoom_smooth * Device.fTimeDelta;
			if (a > 1.f)
				a = 1.f;
			// geometric step, zoom feel is multiplicative so every doubling takes equal time
			if (cur > EPS && tgt > EPS)
				cur *= powf(tgt / cur, a);
			else
				cur += (tgt - cur) * a;
		}
	}
}

// pip main-sight zoom on ADS-in: a typed optic resumes its saved magnification, a detent-base
// optic its saved (or seeded) factor
void CWeapon::SeedSvpZoomOnAim()
{
	if (m_zoomtype == 0 && !m_zoom_params.m_bScriptedZoom && m_zoom_params.m_iSvpMagnificationMode != svp_mag_none)
	{
		float target = m_zoom_params.m_fSvpMagnifications[0];
		const auto saved = m_svpTypedMagnifications.find(m_svpTypedMagnificationIdentity);
		if (saved != m_svpTypedMagnifications.end())
			target = saved->second;
		m_fRTZoomFactor = svp_magnification_to_runtime_factor(target);
		m_zoom_params.m_fZoomTargetFactor = svp_magnification_to_weapon_factor(target, ScopeZoomScrollPower());
	}
	else if (m_zoomtype == 0 && !m_zoom_params.m_bScriptedZoom && SvpDetentBase())
	{
		float delta, min_zoom_factor;
		float power = ScopeZoomScrollPower();
		if (zoomFlags.test(NEW_ZOOM))
		{
			NewGetZoomData(m_zoom_params.m_fScopeZoomFactor * power, m_zoom_params.m_fZoomStepCount, delta, min_zoom_factor,
				GetZoomFactor() * power, m_zoom_params.m_fMinBaseZoomFactor, SVP_ZOOM_BASE_FOV, m_zoom_params.m_bSvpAuthoredMin);
		}
		else
		{
			GetZoomData(m_zoom_params.m_fScopeZoomFactor * power, m_zoom_params.m_fZoomStepCount, m_zoom_params.m_fMinBaseZoomFactor, delta,
				min_zoom_factor, OpticalZoomReferenceFov());
		}
		const float full = m_zoom_params.m_fScopeZoomFactor * power;
		const shared_str identity = SvpZoomIdentity();
		const auto saved = m_svpZoomFactors.find(identity);
		const bool seed = saved == m_svpZoomFactors.end();
		const float before = seed ? min_zoom_factor : saved->second * power;
		m_fRTZoomFactor = before;
		if (!seed && g_zoom_clicks && m_zoom_params.m_fZoomStepCount == 1.f)
			m_fRTZoomFactor = (m_fRTZoomFactor - full < min_zoom_factor - m_fRTZoomFactor) ? full : min_zoom_factor;
		else if (!seed)
			clamp(m_fRTZoomFactor, full, min_zoom_factor);
		m_svpZoomSeedIdentity = identity;
		m_svpZoomSeedValid = true;
		m_svpZoomFactors[identity] = m_fRTZoomFactor / power;
		if (ps_r__svp_diag)
			PipMsg("[SVP-ZOOM] identity=%s source=%s before=%.2f factor=%.2f range=[%.2f..%.2f]", identity.c_str(),
				seed ? "seed" : "restore", before, m_fRTZoomFactor, full, min_zoom_factor);
	}
}

// pip [SVP-DIAL]: the three inputs the scope zoom mapping divides, once a second while zoomed, in any mode
void CWeapon::LogSvpDial()
{
	if (!ps_r__svp_diag || !IsZoomed())
		return;
	static u32 s_dial_ms = 0;
	if (Device.dwTimeGlobal - s_dial_ms > 1000)
	{
		s_dial_ms = Device.dwTimeGlobal;
		const float F = GetZoomFactor();
		const float Fmin = GetEffectiveMinScopeZoomFactor();
		const float Ftop = CurrentZoomFactor();
		const float part = (_abs(Ftop - Fmin) > EPS) ? (F - Fmin) / (Ftop - Fmin) : 0.f;
		PipMsg("[SVP-DIAL] %s scope=%s F=%.3f Fmin=%.3f Ftop=%.3f part=%.4f svp=%d", cNameSect().c_str(), GetScopeName().c_str(), F, Fmin,
			Ftop, part, scope_svp_enabled);
	}
}

void CWeapon::SyncSvpZoomSeedMode()
{
	if (m_svpZoomSeedMode == scope_svp_enabled)
		return;
	m_svpZoomSeedMode = scope_svp_enabled;
	InvalidateSvpZoomSeed();
}

float CWeapon::ScopeZoomScrollPower() const
{
	return scope_radius > 0.f
		? (m_zoom_params.m_iSvpMagnificationMode != svp_mag_none ? svp_magnification_scroll_multiplier(scope_scrollpower)
																 : scope_scrollpower)
		: 1.f;
}

ScopeZoomControls CWeapon::GetScopeZoomControls()
{
	if (m_zoomtype == 0)
		RefreshSvpTypedMagnifications();
	ScopeZoomControls controls;
	controls.active = IsZoomed();
	const float power = ScopeZoomScrollPower();
	const float top = m_zoom_params.m_fScopeZoomFactor;
	if (!_valid(power) || power <= EPS || !_valid(top) || top <= EPS)
		return controls;

	const bool typed = m_zoom_params.m_iSvpMagnificationMode != svp_mag_none;
	if (typed && m_zoom_params.m_uSvpMagnificationCount)
	{
		controls.minimum = m_zoom_params.m_fSvpMagnifications[0];
		controls.maximum = m_zoom_params.m_fSvpMagnifications[m_zoom_params.m_uSvpMagnificationCount - 1];
		controls.current = SvpTypedMagnification();
		if (m_zoom_params.m_iSvpMagnificationMode == svp_mag_detent)
		{
			controls.count = m_zoom_params.m_uSvpMagnificationCount;
			CopyMemory(controls.stops, m_zoom_params.m_fSvpMagnifications, sizeof(controls.stops));
		}
	}
	else
	{
		// Legacy configuration stores zoom in the native 75-degree factor convention.
		controls.maximum = svp_runtime_factor_to_magnification(top);
		controls.minimum = m_zoom_params.m_bUseDynamicZoom ? svp_runtime_factor_to_magnification(GetEffectiveMinScopeZoomFactor() / power)
														   : controls.maximum;
		const float factor = GetZoomFactorScript();
		controls.current = factor > EPS ? OpticalZoomReferenceFov() / (factor * .75f) : controls.minimum;
		if (m_zoom_params.m_bUseDynamicZoom && g_zoom_clicks && m_zoom_params.m_fZoomStepCount == 1.f)
		{
			controls.count = 2;
			controls.stops[0] = controls.minimum;
			controls.stops[1] = controls.maximum;
		}
	}
	controls.available =
		_valid(controls.minimum) && _valid(controls.maximum) && controls.minimum > EPS && controls.maximum >= controls.minimum;
	controls.adjustable = controls.available && m_zoom_params.m_bUseDynamicZoom && controls.maximum - controls.minimum > EPS;
	if (!controls.adjustable && controls.available)
		controls.current = controls.minimum;
	return controls;
}

// One wheel notch: direction 1 zooms in, -1 zooms out.
void CWeapon::ZoomStep(int direction)
{
	if (!m_bHandleZoomParameters)
		return;
	if (m_zoomtype == 0)
		RefreshSvpTypedMagnifications();
	const bool inc = direction > 0;
	// pip no IsScopeAttached gate, integrated scopes report none, dynamic zoom is the real gate
	if (!m_zoom_params.m_bUseDynamicZoom)
	{
		if (scope_svp_enabled >= 2 && ps_r__svp_diag)
			PipMsg("[SVP-ZOOM-AUTH] weapon=%s type=%u wheel=%s accepted=0", cNameSect_str(), m_zoomtype, inc ? "inc" : "dec");
		return;
	}
	// pip typed detents own wheel topology
	const bool typed_detent = m_zoom_params.m_iSvpMagnificationMode == svp_mag_detent;
	const bool click = m_zoom_params.m_iSvpMagnificationMode == svp_mag_none && g_zoom_clicks && m_zoom_params.m_fZoomStepCount == 1.f;
	const bool smooth = g_zoom_smooth > 0.f && !click;
	float delta = 0.f;
	float min_zoom_factor = 0.f;
	const float power = ScopeZoomScrollPower();
	// pip when smoothing, advance from the TARGET (the current factor is mid-glide) so rapid scrolls accumulate
	float base = smooth ? m_zoom_params.m_fZoomTargetFactor : GetZoomFactor();

	if (typed_detent)
	{
		min_zoom_factor = svp_magnification_to_runtime_factor(m_zoom_params.m_fSvpMagnifications[0]);
	}
	else if (zoomFlags.test(NEW_ZOOM))
	{
		NewGetZoomData(m_zoom_params.m_fScopeZoomFactor * power, m_zoom_params.m_fZoomStepCount, delta, min_zoom_factor, base * power,
			m_zoom_params.m_fMinBaseZoomFactor, (SvpDetentBase() ? SVP_ZOOM_BASE_FOV : OpticalZoomReferenceFov()),
			m_zoom_params.m_bSvpAuthoredMin);
	}
	else
	{
		GetZoomData(m_zoom_params.m_fScopeZoomFactor * power, m_zoom_params.m_fZoomStepCount, m_zoom_params.m_fMinBaseZoomFactor, delta,
			min_zoom_factor, OpticalZoomReferenceFov());
	}

	float f;
	if (typed_detent)
	{
		const auto ladder = svp_detent_ladder(m_zoom_params.m_fSvpMagnifications, m_zoom_params.m_uSvpMagnificationCount);
		const float current = svp_runtime_factor_to_magnification(base * power);
		f = svp_magnification_to_runtime_factor(svp_magnification_adjacent(ladder, current, direction));
	}
	else if (click)
		// pip a lever optic wheel event lands the top or bottom detent absolutely, no relative step
		f = inc ? m_zoom_params.m_fScopeZoomFactor * power : min_zoom_factor;
	else if (g_zoom_analog > 0.f)
	{
		// pip continuous/analog, each notch multiplies by a fixed ratio so the
		// magnification steps uniformly across the range
		const float top = m_zoom_params.m_fScopeZoomFactor * power;
		if (top > EPS && min_zoom_factor > top)
		{
			const float ratio = powf(min_zoom_factor / top, 1.f / g_zoom_analog);
			f = inc ? base * power / ratio : base * power * ratio;
		}
		else
		{
			const float step = (min_zoom_factor - top) / g_zoom_analog;
			f = inc ? base * power - step : base * power + step;
		}
	}
	else if (useNewZoomDeltaAlgorithm)
		f = inc ? base * power * delta : base * power / std::max(delta, 0.001f);
	else
		f = inc ? base * power - delta : base * power + delta;

	clamp(f, m_zoom_params.m_fScopeZoomFactor * power, min_zoom_factor);
	if (ps_r__svp_diag && scope_svp_enabled >= 2)
		PipMsg("[SVP-WHEEL] %s dir=%s base=%.2f f=%.2f range=[%.2f..%.2f] path=%s", cNameSect().c_str(), inc ? "inc" : "dec", base * power,
			f, m_zoom_params.m_fScopeZoomFactor * power, min_zoom_factor,
			typed_detent ? "typed_detent" : (click ? "click" : (g_zoom_analog > 0.f ? "analog" : "delta")));

	CommitScopeZoom(f / power, power, smooth, click, float(direction));

	// pip click flip proof, one line per wheel event on a lever optic
	if (ps_r__svp_diag && click && !fsimilar(base, f / power))
		PipMsg("[SVP-CLICK] %s steps=1 path=click f=%.1f->%.1f (mag %.1f)", cNameSect().c_str(), base, f / power, min_zoom_factor / f);
}

void CWeapon::CommitScopeZoom(float factor, float power, bool smooth, bool click, float direction)
{
	const float before = smooth ? m_zoom_params.m_fZoomTargetFactor : GetZoomFactor();
	if (smooth)
		m_zoom_params.m_fZoomTargetFactor = factor;
	else
		SetZoomFactor(factor);
	m_fRTZoomFactor = (smooth ? m_zoom_params.m_fZoomTargetFactor : GetZoomFactor()) * power;
	CaptureSvpZoomSeed();
	if (click && scope_svp_enabled >= 2 && Device.m_SecondViewport.IsSVPActive() && !fsimilar(before, factor))
	{
		auto& vp = Device.m_SecondViewport;
		vp.svp_lever_ms = Device.dwTimeGlobal;
		vp.svp_swing_x = direction;
		vp.svp_swing_y = 0.f;
	}
}

bool CWeapon::SetScopeMagnification(float magnification)
{
	if (!_valid(magnification) || magnification <= 0.f)
		return false;
	const ScopeZoomControls controls = GetScopeZoomControls();
	if (!controls.active || !controls.adjustable)
		return false;
	clamp(magnification, controls.minimum, controls.maximum);
	if (controls.count)
	{
		const auto ladder = svp_detent_ladder(controls.stops, controls.count);
		const int nearest = svp_magnification_nearest_index(ladder, magnification);
		if (nearest >= 0)
			magnification = ladder.values[nearest];
	}
	const bool typed = m_zoom_params.m_iSvpMagnificationMode != svp_mag_none;
	const bool click = !typed && g_zoom_clicks && m_zoom_params.m_fZoomStepCount == 1.f;
	const float power = ScopeZoomScrollPower();
	const float factor =
		typed ? svp_magnification_to_weapon_factor(magnification, power) : svp_magnification_to_runtime_factor(magnification);
	// This is a native zoom command. Convert an externally calibrated current
	// factor before handing control back, preserving its optical size during smoothing.
	if (IsScriptedZoom())
	{
		const float reference_scale = 75.f / OpticalZoomReferenceFov();
		m_zoom_params.m_fCurrentZoomFactor *= reference_scale;
		m_zoom_params.m_fZoomTargetFactor *= reference_scale;
		m_zoom_params.m_bScriptedZoom = false;
	}
	const float direction = factor < GetZoomFactorScript() ? 1.f : -1.f;
	CommitScopeZoom(factor, power, g_zoom_smooth > 0.f && !click, click, direction);
	return true;
}

// pip [SVP-ASSEMBLY]: the optic transform relative to the primary weapon, logged while the cop diag is at 2
void player_hud::LogSvpAssembly(CWeapon* wep)
{
	if (scope_svp_enabled >= 2 && ps_r__svp_cop_diag >= 2 && Device.true_pip_on && Device.m_SecondViewport.IsSVPActive() &&
		m_attached_items[0] && m_attached_items[SCOPE_ATTACH_IDX])
	{
		auto* primary = m_attached_items[0];
		auto* optic = m_attached_items[SCOPE_ATTACH_IDX];
		Fmatrix primary_inverse;
		primary_inverse.invert(primary->m_item_transform);
		Fmatrix relative;
		relative.mul_43(primary_inverse, optic->m_item_transform);
		Fvector relative_i = relative.i;
		Fvector relative_j = relative.j;
		Fvector relative_k = relative.k;
		const Fvector primary_c = Device.hud_frame_to_world(primary->m_item_transform.c);
		const Fvector optic_c = Device.hud_frame_to_world(optic->m_item_transform.c);
		relative_i.normalize_safe();
		relative_j.normalize_safe();
		relative_k.normalize_safe();

		static const attachable_hud_item* s_primary = nullptr;
		static const attachable_hud_item* s_optic = nullptr;
		static u32 s_session = 0;
		static u32 s_log_ms = 0;
		static Fvector s_relative_c = {};
		static Fvector s_relative_i = {};
		static Fvector s_relative_j = {};
		static Fvector s_relative_k = {};
		static Fvector s_primary_c = {};
		static Fvector s_optic_c = {};
		static bool s_valid = false;

		const u32 session = Device.m_SecondViewport.GetSVPSession();
		const bool same = s_valid && s_primary == primary && s_optic == optic && s_session == session;
		const bool linked = same && Device.dwTimeGlobal - s_log_ms <= 500;
		if (!linked || Device.dwTimeGlobal - s_log_ms > 250)
		{
			Fvector relative_delta = {};
			Fvector primary_delta = {};
			Fvector optic_delta = {};
			float angle_delta = 0.f;
			if (linked)
			{
				relative_delta.sub(relative.c, s_relative_c);
				primary_delta.sub(primary_c, s_primary_c);
				optic_delta.sub(optic_c, s_optic_c);
				const float trace =
					relative_i.dotproduct(s_relative_i) + relative_j.dotproduct(s_relative_j) + relative_k.dotproduct(s_relative_k);
				angle_delta = rad2deg(acosf(std::clamp((trace - 1.f) * 0.5f, -1.f, 1.f)));
			}
			const LPCSTR weapon_section = wep ? wep->cNameSect().c_str() : "?";
			const float nearwall_factor = wep ? wep->m_nearwall_factor : 0.f;
			PipMsg("[SVP-ASSEMBLY] seed=%d dt_ms=%u relC=(%.5f,%.5f,%.5f) dRelC=(%.5f,%.5f,%.5f) "
				   "relK=(%.5f,%.5f,%.5f) dAngleDeg=%.5f primaryC=(%.5f,%.5f,%.5f) dPrimary=(%.5f,%.5f,%.5f) "
				   "opticC=(%.5f,%.5f,%.5f) dOptic=(%.5f,%.5f,%.5f) nearwall=%d factor=%.4f weapon=%s primaryHud=%s "
				   "opticHud=%s primary=%p optic=%p session=%u frame=%u",
				linked ? 0 : 1, linked ? Device.dwTimeGlobal - s_log_ms : 0, relative.c.x, relative.c.y, relative.c.z, relative_delta.x,
				relative_delta.y, relative_delta.z, relative_k.x, relative_k.y, relative_k.z, angle_delta, primary_c.x,
				primary_c.y, primary_c.z, primary_delta.x, primary_delta.y, primary_delta.z,
				optic_c.x, optic_c.y, optic_c.z, optic_delta.x, optic_delta.y,
				optic_delta.z, g_nearwall, nearwall_factor, weapon_section, primary->m_sect_name.c_str(), optic->m_sect_name.c_str(),
				(void*)primary, (void*)optic, session, Device.dwFrame);
			s_primary = primary;
			s_optic = optic;
			s_session = session;
			s_log_ms = Device.dwTimeGlobal;
			s_relative_c = relative.c;
			s_relative_i = relative_i;
			s_relative_j = relative_j;
			s_relative_k = relative_k;
			s_primary_c = primary_c;
			s_optic_c = optic_c;
			s_valid = true;
		}
	}
}

// pip SVP ADS placement for the whole HUD rig
void player_hud::ApplySvpAdsPlacement(CWeapon* wep, const Fmatrix& camera)
{
	if (wep && m_attached_items[0] && wep->SvpAdsDepthFraction() != 0.f)
	{
		// Translate the complete rig along the lens-to-eye ray. Rotations, alignment,
		// attachment offsets and reticle projection remain authored values.
		// The anchor survives viewport deactivation while this weapon blends out.
		Fvector anchor = camera.c;
		wep->SvpAdsPlacementAnchor(anchor);
		Fvector relative, shift;
		relative.sub(anchor, camera.c);
		const auto offset = SvpAdsPosition::Translation(
			relative.x, relative.y, relative.z, relative.dotproduct(camera.k) > 0.f ? wep->SvpAdsDepthFraction() : 0.f);
		shift.set(offset.x, offset.y, offset.z);
		m_transform.c.add(shift);
		m_transform_2.c.add(shift);
		for (auto* item : m_attached_items)
			if (item)
				item->m_item_transform.c.add(shift);
		if (script_anim_item_attached && script_anim_item_model)
			m_item_pos.c.add(shift);
	}
}
