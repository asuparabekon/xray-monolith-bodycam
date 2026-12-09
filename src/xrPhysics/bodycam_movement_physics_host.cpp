// Movement Physics, controller side: reads CPHSimpleCharacter (as its friend), runs the rules in
// bodycam_movement_physics.h and applies them. Called only while BodycamMovementPhysics::Active.
#include "stdafx.h"
#include "bodycam_movement_physics.h"
#include "bodycam_movement_probe.h"
#include "PHSimpleCharacter.h"
#include "PHWorld.h"
#include "ph_valid_ode.h"
#include "../3rd party/ode/include/ode/collision.h"
#include "../xrcdb/xr_area.h"
#include "../xrEngine/gamemtllib.h"
#include "../xrengine/xr_object.h"
#include "iphysicsshellholder.h"

namespace BodycamMovementPhysics
{
namespace
{
const Settings* g_settings = nullptr;
bool (*g_mode_active)() = nullptr;
Input (*g_input)() = nullptr;

Vec V(const dReal* v)
{
	return { v[0], v[1], v[2] };
}

// The nearest solid thing within `range` from `pos` along `dir`, by the rule the controller's footstep
// material pick uses (PickMaterial in PHSimpleCharacter.cpp): static triangles that are not passable,
// and objects with a visual (props, items, bodies, characters; zones and restrictors have none).
// Its distance, or -1 when there is none; `found` gets the static triangle (nullptr for an object).
float SolidAlong(Fvector pos, const Fvector& dir, float range, CObject* ignore, const CDB::TRI** found = nullptr)
{
	CObjectSpace& space = inl_ph_world().ObjectSpace();
	float travelled = 0.f;
	collide::rq_result hit;
	while (range - travelled > EPS_L && space.RayPick(pos, dir, range - travelled, collide::rqtBoth, hit, ignore))
	{
		const CDB::TRI* tri = hit.O ? nullptr : space.GetStaticTris() + hit.element;
		if (tri ? !GMLibrary().GetMaterialByIdx(u16(tri->material))->Flags.test(SGameMtl::flPassable) : !!hit.O->Visual())
		{
			if (found)
				*found = tri;
			return travelled + hit.range;
		}
		const float advance = hit.range + EPS_L;
		pos.mad(dir, advance);
		travelled += advance;
	}
	return -1.f;
}

float SolidBelow(Fvector pos, float range, CObject* ignore, const CDB::TRI** found = nullptr)
{
	return SolidAlong(pos, Fvector().set(0.f, -1.f, 0.f), range, ignore, found);
}

// The normal of a static triangle, pointing up
Fvector UpNormal(const CDB::TRI& tri)
{
	const Fvector* verts = inl_ph_world().ObjectSpace().GetStaticVerts();
	Fvector normal;
	normal.mknormal(verts[tri.verts[0]], verts[tri.verts[1]], verts[tri.verts[2]]);
	if (normal.y < 0.f)
		normal.invert();
	return normal;
}

// Ground one could stand on within `range` below the feet (StepDownGround).
bool GroundBelow(dBodyID body, float radius, float range, CObject* self)
{
	if (range <= 0.f)
		return false;
	// the body is the foot sphere's centre, `radius` above the feet
	const CDB::TRI* tri = nullptr;
	const bool found = SolidBelow(cast_fv(dBodyGetPosition(body)), radius + range, self, &tri) >= 0.f;
	return StepDownGround(found, !tri, tri ? UpNormal(*tri).y : 0.f);
}

// The face a contact touches: a ray from just outside the contact point `pos` back along its normal
// `n` (out of the obstacle). True when it is a walkable static face with that normal (within
// kSameFace): the contact is the ground or a slope, not a corner or a riser. An object has no face
// normal to compare, so its contacts are never ground by this test.
bool OnWalkableFace(const dReal* pos, Vec n, CObject* self)
{
	if (n.y < kGroundNormalY)
		return false;
	const CDB::TRI* tri = nullptr;
	const Fvector from = Fvector().set(pos[0] + n.x * kTreadProbe, pos[1] + n.y * kTreadProbe, pos[2] + n.z * kTreadProbe);
	if (SolidAlong(from, Fvector().set(-n.x, -n.y, -n.z), 2.f * kTreadProbe, self, &tri) < 0.f || !tri)
		return false;
	const Fvector* verts = inl_ph_world().ObjectSpace().GetStaticVerts();
	Fvector normal;
	normal.mknormal(verts[tri->verts[0]], verts[tri->verts[1]], verts[tri->verts[2]]);
	return _abs(normal.x * n.x + normal.y * n.y + normal.z * n.z) >= kSameFace;
}

// The top of what a contact touches: a ray kTreadProbe past the contact point `pos` into the
// obstacle (`ex`, `ez`), from the step height above `feet` down to it. Its height above `feet`; 0
// when there is nothing or no walkable top. A face too steep to stand on is followed up to the step
// height (the next ray where it would reach it): a walkable top lower than that lies before its end.
// A top that begins more than `radius` past the contact is a steep slope, not a step. `reach`: how
// far past the contact the top was found.
float ProbeTop(const dReal* pos, float ex, float ez, float feet, float step, float radius, CObject* self, float& reach)
{
	for (reach = kTreadProbe; reach <= radius;)
	{
		const Fvector from = Fvector().set(pos[0] + ex * reach, feet + step, pos[2] + ez * reach);
		const CDB::TRI* tri = nullptr;
		const float distance = SolidBelow(from, step, self, &tri);
		if (distance < 0.f)
			return 0.f;
		const float top = step - distance;
		if (!tri)
			return top;
		const Fvector normal = UpNormal(*tri);
		if (normal.y >= kGroundNormalY)
			return top;
		const float horizontal = _sqrt(normal.x * normal.x + normal.z * normal.z);
		reach += (step - top) * normal.y / horizontal + kTreadProbe;
	}
	return 0.f;
}

// Room for a character `height` tall (feet to the top of the hat) whose centre is at `p`, at a top
// `top_y` that begins at the edge (`ex`, `ez` onto it): nothing over its head on the way up (from the
// hat at the centre, by the rise) and nothing over the top where it begins, for its height
// (overhangs over a step). shortcut: two rays, not a sweep of the shell; a sweep if live runs show
// the hat or shell catching an overhang beside these lines.
bool Fits(const dReal* p, float height, float feet, float top_y, float edge_x, float edge_z, float ex, float ez, CObject* self)
{
	const Fvector up = Fvector().set(0.f, 1.f, 0.f);
	if (SolidAlong(Fvector().set(p[0], feet + height, p[2]), up, top_y - feet + kTreadProbe, self) >= 0.f)
		return false;
	const Fvector over = Fvector().set(edge_x + ex * kTreadProbe, top_y + kTreadProbe, edge_z + ez * kTreadProbe);
	return SolidAlong(over, up, height, self) < 0.f;
}
} // namespace

void Bind(const Settings* settings, bool (*mode_active)(), Input (*input)())
{
	g_settings = settings;
	g_mode_active = mode_active;
	g_input = input;
}

Input GameInput()
{
	return g_input ? g_input() : Input{};
}

bool Enabled()
{
	return g_settings && g_settings->enable && (!g_mode_active || g_mode_active());
}

void Host::Tune(CPHSimpleCharacter& c)
{
	const Settings& settings = *g_settings;
	State& s = c.m_bodycam_physics;
	const dBodyID body = c.m_body;
	const dReal* v = dBodyGetLinearVel(body); // the body's own array: follows every set below
	const dReal* p = dBodyGetPosition(body);
	const bool climbing = c.m_elevator_state.ClimbingState();
	CObject* const self = smart_cast<CObject*>(c.PhysicsRefObject());
	s.step_down = false;

	// Up: rising to a top an obstacle contact found (FootProcess runs before PhTune), spread over the
	// travel to its edge. The rule carries the character, so it keeps the ground state.
	if (s.rising)
	{
		const float distance = (s.edge_x - p[0]) * s.edge_dx + (s.edge_z - p[2]) * s.edge_dz;
		const float speed = v[0] * s.edge_dx + v[2] * s.edge_dz;
		s.rising = StillRising(distance, speed) && c.is_control && !c.b_lose_control && !climbing && !c.b_jump && !c.b_jumping &&
			!c.b_external_impulse;
		if (s.rising)
		{
			s.step_down = true;
			const float feet = p[1] - c.m_radius;
			dBodySetLinearVel(body, v[0], FollowSpeed(v[1], true, s.top_y - feet, distance, speed, fixed_step, ph_world->Gravity() * fixed_step, false), v[2]);
			return;
		}
	}

	// Down: leaving the ground under control, walkable ground within the step height below the feet keeps the
	// ground state (no fall, no landing, the jump still allowed) while gravity takes the character down,
	// with no rising speed. The test is made every step from where the feet are, with no time or
	// departure limit: a run down a mound or a stair stays one step-down. Ground deeper than that, or too
	// steep to stand on, is left to the stock rule (PhTune), as in stock. No extra pull either way.
	if (c.b_on_ground || climbing || c.b_lose_control)
		return;
	s.step_down = GroundBelow(body, c.m_radius, settings.step_height, self);
	if (!c.b_jump && !c.b_external_impulse)
		dBodySetLinearVel(body, v[0], FollowSpeed(v[1], false, 0.f, 0.f, 0.f, fixed_step, 0.f, s.step_down), v[2]);
}

bool Host::StepContact(CPHSimpleCharacter& c, dContact* contact, bool& do_collide, bool bo)
{
	State& s = c.m_bodycam_physics;
	if (!Active(s) || !do_collide || !c.is_control || c.b_lose_control || c.b_jump || c.b_jumping ||
		c.m_elevator_state.ClimbingState())
		return false;
	const dGeomID g = bo ? contact->geom.g1 : contact->geom.g2;
	if (g != c.m_wheel && g != c.m_shell_transform)
		return false;
	const float sign = bo ? 1.f : -1.f;
	const dReal* normal = contact->geom.normal;
	const Vec n{ sign * normal[0], sign * normal[1], sign * normal[2] }; // out of the obstacle, toward the character
	const float nh = _sqrt(n.x * n.x + n.z * n.z);
	const Fvector& keys = c.m_acceleration;
	const bool facing = nh > 0.f && -(n.x * keys.x + n.z * keys.z) >= kStepFacing * nh * _sqrt(keys.x * keys.x + keys.z * keys.z);
	const dReal* pos = contact->geom.pos;
	// A dropped contact keeps its ground role: the rule carries the feet up (FollowSpeed), and the
	// character keeps its footing for the control force, on level virtual ground, as InitContact
	// would give it for a contact that reached the solver. Without it a rise had no control force
	// (friction factor 0): started slowly (from a stop, after a stall), it crept at that speed.
	const auto support = [&] {
		const float friction = dGeomGetBody(bo ? contact->geom.g2 : contact->geom.g1) ? 1.f : float(contact->surface.mu);
		c.m_friction_factor = std::max(float(c.m_friction_factor), friction);
		c.m_ground_contact_normal[0] = c.m_ground_contact_normal[2] = 0.f;
		c.m_ground_contact_normal[1] = 1.f;
		dVectorSet(c.m_ground_contact_position, contact->geom.pos);
		c.b_valide_ground_contact = true;
		do_collide = false;
	};
	if (s.rising)
	{
		if (UnderTop(pos[1], s.top_y) && (facing || n.y >= kSameFace))
		{
			support(); // the feet are rising to that top: the rule carries them, not this contact
			return true;
		}
		if (n.y >= kGroundNormalY)
			s.rising = false; // walkable ground above the top (a slope going on past a corner): it carries the feet from here
	}
	if (n.y >= kSameFace || !facing)
		return false; // the ground under the feet, or not walked into
	const float step = g_settings->step_height;
	// Heights count from where the feet stand, or, while they rise, from the top they rise to (the next
	// step of a mound or a stair is met before the feet are up).
	const float feet = FootLevel(dBodyGetPosition(c.m_body)[1] - c.m_radius, s), height = pos[1] - feet;
	if (height >= step)
		return false;
	const bool dynamic = dGeomGetBody(bo ? contact->geom.g2 : contact->geom.g1) != nullptr;
	if (dynamic && n.y < kGroundNormalY)
		return false; // a dynamic object it can push: stock
	const float ex = -n.x / nh, ez = -n.z / nh;
	CObject* const self = smart_cast<CObject*>(c.PhysicsRefObject());
	if (OnWalkableFace(pos, n, self))
		return false; // the ground or a slope
	float reach = 0.f;
	const float top = ProbeTop(pos, ex, ez, feet, step, c.m_radius, self, reach);
	if (!Obstacle(height, top, step) || (dynamic && !StepsOnObject(n.y, height, top)))
		return false;
	const float top_y = feet + top, edge_x = pos[0] + ex * reach, edge_z = pos[2] + ez * reach;
	if (!s.rising || top_y > s.top_y)
	{
		// A new or higher top: the feet rise to it if they are moving onto it and the character has
		// room there. Not moving onto it (pressed against it, a stock climb), the contact stays.
		const dReal* p = dBodyGetPosition(c.m_body);
		const dReal* v = dBodyGetLinearVel(c.m_body);
		if (!StillRising((edge_x - p[0]) * ex + (edge_z - p[2]) * ez, v[0] * ex + v[2] * ez))
			return false;
		// feet to the top of the hat: the hat sphere sits in the body frame, whose origin is the foot sphere's centre
		const float body = c.m_radius + float(dGeomGetPosition(c.m_hat)[1]) + float(dGeomSphereGetRadius(c.m_hat));
		if (!Fits(dBodyGetPosition(c.m_body), body, dBodyGetPosition(c.m_body)[1] - c.m_radius, top_y, edge_x, edge_z, ex, ez, self))
			return false;
		s.rising = true;
		s.top_y = top_y;
		s.edge_x = edge_x;
		s.edge_z = edge_z;
		s.edge_dx = ex;
		s.edge_dz = ez;
	}
	support();
	return true;
}

bool Host::LimitVelocity(CPHSimpleCharacter& c)
{
	State& s = c.m_bodycam_physics;
	if (c.b_lose_control || c.b_external_impulse)
		return false; // no walk cap in the air or under a hit impulse
	const Input input = GameInput();
	const float cap = WalkLimit(s, c.m_max_velocity / phTimefactor, input.ground && c.is_control);
	const dReal* v = dBodyGetLinearVel(c.m_body);
	if (!c.is_control || !dV_valid(v))
		return false;
	Vec velocity = V(v);
	const float speed = Length(velocity);
	c.m_mean_y = c.m_mean_y * 0.9999f + velocity.y * 0.0001f;
	if (!CapVelocity(velocity, cap))
		return true;
	if (BodycamMovementProbe::g_enabled)
		BodycamMovementProbe::Clamp(c, speed, cap, false); // not the stock reset: the height is kept
	dBodySetLinearVel(c.m_body, velocity.x, velocity.y, velocity.z);
	const dReal* p = dBodyGetPosition(c.m_body);
	float position[3] = { p[0], p[1], p[2] };
	CapPosition(position, c.m_safe_position, velocity, fixed_step);
	dBodySetPosition(c.m_body, position[0], position[1], position[2]);
	return true;
}
} // namespace BodycamMovementPhysics
