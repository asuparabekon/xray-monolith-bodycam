#include "stdafx.h"
#include "bodycam_movement_probe.h"
#include "PHSimpleCharacter.h"
#include "PHWorld.h"
#include "../xrengine/device.h"

namespace BodycamMovementProbe
{
int g_enabled = 0;

namespace
{
// Below these the actor counts as idle and nothing is logged (m/s).
constexpr float kIdleSpeed = 0.02f;

// What SafeAndLimitVelocity did this step for the actor; Reader::Step logs and clears it.
struct StepRecord
{
	bool clamped = false; // the speed was over the limit and was cut
	bool reset = false; // the stock reset
	float speed_before = 0.f; // m/s, 3D
	float limit = 0.f; // m/s, the limit it applied
	bool logging = false; // the previous step was logged
};
StepRecord g_record;
} // namespace

void Clamp(CPHSimpleCharacter& c, float speed, float limit, bool position_reset)
{
	if (!c.CastActorCharacter())
		return;
	g_record.clamped = true;
	g_record.speed_before = speed;
	g_record.limit = limit;
	g_record.reset = position_reset;
}

void Reader::Step(CPHSimpleCharacter& c)
{
	StepRecord& record = g_record;
	const dReal* p = dBodyGetPosition(c.m_body);
	const dReal* v = dBodyGetLinearVel(c.m_body);
	const float horizontal = _sqrt(v[0] * v[0] + v[2] * v[2]);
	const float speed = _sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	// Stock: the condition PhTune uses for its extra -50 m/s2 while controlled and contact-free.
	// Movement Physics: the rule keeps the ground state (rising to a top, or ground within the step height below; no extra pull).
	const bool physics = BodycamMovementPhysics::Active(c.m_bodycam_physics);
	const bool snap = physics ? c.m_bodycam_physics.step_down : c.is_control && !c.b_lose_control && !(c.is_contact || c.b_any_contacts);
	const bool active = c.is_control || !c.is_contact || c.b_lose_control || horizontal > kIdleSpeed || _abs(v[1]) > kIdleSpeed ||
		record.clamped;
	// One more line after the actor comes to rest, so the stop time is exact.
	if (active || record.logging)
	{
		// The limit SafeAndLimitVelocity applies: the walk cap while controlled on the ground.
		const float limit = record.clamped ? record.limit
			: c.is_control && !c.b_lose_control ? c.m_max_velocity / phTimefactor : default_l_limit;
		dMass mass;
		dBodyGetMass(c.m_body, &mass);
		const dReal* f = c.m_control_force;
		const float control = _sqrt(float(f[0] * f[0] + f[1] * f[1] + f[2] * f[2])) / mass.mass;
		string32 ground = "-";
		if (c.b_valide_ground_contact)
			xr_sprintf(ground, "%.3f", c.m_ground_contact_normal[1]);
		string64 wall = "-";
		if (c.b_valide_wall_contact)
			xr_sprintf(wall, "%.3f,%.3f,%.3f", c.m_wall_contact_normal[0], c.m_wall_contact_normal[1], c.m_wall_contact_normal[2]);
		Msg("[F7-PHYS] t=%u s=%u dt=%.4f p=%.4f,%.4f,%.4f v=%.4f,%.4f,%.4f hs=%.4f c=%d lc=%d g=%d sc=%d cj=%d j=%d ctl=%d obj=%d "
			"gy=%s wn=%s ff=%.3f snap=%d clamp=%d vb=%.4f va=%.4f lim=%.4f reset=%d acc=%.3f cf=%.3f mp=%d",
			inl_ph_world().Device().dwTimeGlobal, u32(ph_world->m_steps_num), fixed_step, p[0], p[1], p[2], v[0], v[1], v[2], horizontal,
			int(c.is_contact), int(c.b_lose_control), int(c.b_valide_ground_contact), int(c.b_side_contact), int(c.b_clamb_jump),
			int(c.b_jumping), int(c.is_control), int(c.b_on_object), ground, wall, c.m_friction_factor, int(snap), int(record.clamped),
			record.clamped ? record.speed_before : speed, speed, limit, int(record.reset), c.m_acceleration.magnitude(), control,
			int(physics));
	}
	record = StepRecord();
	record.logging = active;
}
} // namespace BodycamMovementProbe
