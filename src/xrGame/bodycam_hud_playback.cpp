// Classic bodycam HUD playback: the sprint-entry clip of a HUD item, driving a
// one-shot clip by progress, pacing the movement loop, the script-only
// movement notification, the lowering influence of script animations, and the
// player_hud forwarders to the arm controller.
#include "stdafx.h"
#include "bodycam_hud_arms.h"
#include "bodycam_sprint_start.h"
#include "player_hud.h"
#include "bodycam_math.h"
#include "bodycam_reference/animation_blend.h"
#include "HudItem.h"
#include "../Include/xrRender/KinematicsAnimated.h"
#include "../xrEngine/motion.h"
#include "../../xrServerEntities/script_engine.h"

#include <algorithm>

namespace
{
// Playback rate of a held one-shot. Not zero: the engine reads a stopped blend
// as a finished clip.
constexpr float kHeldBlendSpeed = 0.0001f;
// Share of a one-shot a hold may reach; the rest plays on release.
constexpr float kMaximumHeldPhase = 0.97f;
// Smaller changes of the loop pace are not applied.
constexpr float kPaceTolerance = 0.002f;
}

void CHudItem::BodycamPlaySprintEntryClip()
{
	if (GetState() != eIdle || m_bStopAtEndAnimIsRunning || !IsAttachedToHUD() || !MovingAnimAllowedNow())
		return;
	m_bodycam_entry_clip = false;
	m_bodycam_entry_probe = true;
	PlayAnimIdleSprint();
	m_bodycam_entry_probe = false;
}

void CHudItem::BodycamDriveSprintEntry(float progress, Bodycam::SprintEntryDrive drive)
{
	if (!m_bodycam_entry_clip)
		return;
	// Another clip took over (action, weapon state): it keeps its own timing.
	if (!m_bStopAtEndAnimIsRunning || !g_player_hud || m_current_motion != m_bodycam_entry_motion)
	{
		m_bodycam_entry_clip = false;
		m_bodycam_entry_hold = false;
		return;
	}
	if (drive == Bodycam::SprintEntryDrive::Hold)
	{
		g_player_hud->BodycamScrubOneShot(progress);
		// Match upstream motion-time tracking to the held animation phase.
		m_bodycam_entry_hold = true;
		m_fCurrentMotionTime = clampr(progress, 0.f, kMaximumHeldPhase) * m_fCurrentMotionLength;
		m_fPreviousMotionTime = m_fCurrentMotionTime;
		return;
	}
	const float remaining = g_player_hud->BodycamReleaseOneShot();
	m_bodycam_entry_hold = false;
	m_fCurrentMotionTime = drive == Bodycam::SprintEntryDrive::Finish
		? _max(m_fCurrentMotionLength - remaining * m_fCurrentMotionSpeed, 0.f)
		: m_fCurrentMotionLength;
	m_fPreviousMotionTime = m_fCurrentMotionTime;
	m_bodycam_entry_clip = false;
}

void player_hud::BodycamNotifyScriptMovement(ACTOR_DEFS::EMoveCommand cmd)
{
	::luabind::functor<void> func;
	if (ai().script_engine().functor("_g.player_hud__OnMovementChanged", func))
	{
		func(cmd);
	}
}

namespace
{
// Visits live blends of the arm models and of the primary weapon. With a
// left-hand item (detector) the second arm model plays that item's clips and
// is skipped; other attached items (3D scopes) play their own clips.
template <typename Visit>
void VisitHudBlends(player_hud& hud, Visit&& visit)
{
	const auto model = [&](IKinematicsAnimated* ka, bool arms)
	{
		if (!ka)
			return;
		xrCriticalSectionGuard lock(&ka->dcast_PKinematics()->UCalc_Mutex);
		for (u16 part = 0, parts = ka->partitions().count(); part < parts; ++part)
			for (u32 i = 0, count = ka->LL_PartBlendsCount(part); i < count; ++i)
				if (CBlend* blend = ka->LL_PartBlend(part, i))
					visit(*blend, arms);
	};
	model(hud.m_model, true);
	if (!hud.attached_item(1))
		model(hud.m_model_2, true);
	if (attachable_hud_item* item = hud.attached_item(0))
		model(item->m_model ? item->m_model->dcast_PKinematicsAnimated() : nullptr, false);
}

bool IsOneShot(const CBlend& blend)
{
	return blend.stop_at_end && blend.timeTotal > EPS_S;
}
}

void player_hud::BodycamScrubOneShot(float phase)
{
	// Script hand animations play one-shots on the same arms: only the item's own clip is held.
	const MotionID entry = attached_item(0) ? attached_item(0)->m_active_hand_motion : MotionID();
	VisitHudBlends(*this,
		[&](CBlend& blend, bool arms)
		{
			if (blend.blend_state() != CBlend::eAccrue || !IsOneShot(blend) || (arms && blend.motionID != entry))
				return;
			auto held = m_bodycam_held_blends.find(&blend);
			if (held == m_bodycam_held_blends.end())
				m_bodycam_held_blends.emplace(&blend, blend.speed);
			else if (blend.speed != kHeldBlendSpeed)
				held->second = blend.speed; // The engine reused this blend for a new clip.
			blend.speed = kHeldBlendSpeed;
			blend.timeCurrent = std::clamp(phase, 0.f, kMaximumHeldPhase) * blend.timeTotal;
		});
}

float player_hud::BodycamReleaseOneShot()
{
	float remaining = 0.f;
	VisitHudBlends(*this,
		[&](CBlend& blend, bool)
		{
			const auto held = m_bodycam_held_blends.find(&blend);
			if (!IsOneShot(blend) || held == m_bodycam_held_blends.end() || blend.speed != kHeldBlendSpeed)
				return;
			blend.speed = held->second;
			if (blend.blend_state() == CBlend::eAccrue && blend.speed > 0.f)
				remaining = std::max(remaining, (blend.timeTotal - blend.timeCurrent) / blend.speed);
		});
	m_bodycam_held_blends.clear();
	return remaining;
}

void player_hud::BodycamPaceMovementLoop(float factor)
{
	if (_abs(factor - m_bodycam_loop_pace) < kPaceTolerance)
		return;
	// Only the current loop is paced; fading and one-shot clips keep their
	// authored timing.
	const float ratio = factor / m_bodycam_loop_pace;
	VisitHudBlends(*this,
		[ratio](CBlend& blend, bool)
		{
			if (blend.blend_state() == CBlend::eAccrue && !blend.stop_at_end)
				blend.speed *= ratio;
		});
	m_bodycam_loop_pace = factor;
}

void player_hud::DumpAuthoredMotionProfile() const
{
	m_bodycam_hud_arms->DumpAuthoredMotionProfile();
}

float player_hud::BodycamLoweringInfluence() const
{
	float influence = 1.f + (script_anim_bodycam_lowering_influence - 1.f) * script_anim_offset_factor;

	for (const script_layer* layer : m_script_layers)
	{
		if (!layer || !layer->anm || layer->blend_amount <= 0.f)
			continue;

		const float layer_influence = 1.f + (layer->m_bodycam_lowering_influence - 1.f) * layer->blend_amount;
		influence = std::min(influence, layer_influence);
	}
	return influence;
}

bool player_hud::ClassicRegripCamera(Fmatrix& local_delta) const
{
	return m_bodycam_hud_arms->ClassicRegripCamera(local_delta);
}

bool player_hud::ClassicRecoilFire(bool firing, bool aiming, const CWeapon* weapon)
{
	return m_bodycam_hud_arms->ClassicRecoilFire(firing, aiming, weapon);
}

// A HUD layer transform scaled to the share the Reference motion influence leaves to the engine.
Fmatrix player_hud::NativeHudLayerInfluence(const Fmatrix& transform, float weight)
{
	if (weight >= 1.f)
		return transform;
	Fmatrix result;
	result.identity();
	if (weight <= 0.f)
		return result;
	return Bodycam::ToEngine(BodycamReference::Compose(BodycamReference::BlendAnimationLocal(
		BodycamReference::LocalPose{}, BodycamReference::Decompose(Bodycam::ToPortable(transform)), weight)));
}

// Hip lean animations include a translation and yaw around the hands. During ADS
// retain their roll around the sight line instead, so the optic stays under the eye.
Fmatrix player_hud::ClassicAdsLean(const Fmatrix& base, const Fmatrix& layer, const Fmatrix& camera, float ads)
{
	Fmatrix native, inverseBase, inverseCamera, delta, temporary;
	native.mul_43(base, layer);
	inverseBase.invert(base);
	inverseCamera.invert(camera);
	delta.mul_43(native, inverseBase);
	temporary.mul_43(inverseCamera, delta);
	delta.mul_43(temporary, camera);

	Fmatrix roll, target;
	roll.rotateZ(atan2f(delta.i.y, delta.j.y));
	temporary.mul_43(camera, roll);
	target.mul_43(temporary, inverseCamera);
	target.mulB_43(base);
	return Bodycam::ToEngine(BodycamReference::Compose(BodycamReference::BlendAnimationLocal(
		BodycamReference::Decompose(Bodycam::ToPortable(native)), BodycamReference::Decompose(Bodycam::ToPortable(target)), ads)));
}
