#pragma once
// Movement Physics (Classic): the rules the character controller follows when the feature is on
// (docs/CLASSIC.md). This header is engine-free; the controller side is
// bodycam_movement_physics_host.cpp, a friend of CPHSimpleCharacter called from thin hooks.
#include <algorithm>
#include <cmath>

class CPHSimpleCharacter;
struct dContact;

namespace BodycamMovementPhysics
{
struct Settings
{
	bool enable = true;
	float step_height = 0.35f; // m: ground this far below the feet keeps the ground state; edges this low are stepped onto
};

constexpr float kGroundNormalY = 0.70710678f; // contacts flatter than 45 degrees are ground
constexpr float kTreadProbe = 0.01f; // m past a contact, into the obstacle, where its top is looked for
constexpr float kMinStep = 0.02f; // m: rounding between a contact and the top it belongs to
constexpr float kStepFacing = 0.5f; // a step needs its edge within 60 degrees of the keys
constexpr float kSameFace = 0.985f; // normals within 10 degrees: one surface (terrain facets bend less), not an edge

// One character's state. `scope` says whether the rules apply to it: the actor's character sets it
// (CPHActorCharacter). GameInput is the actor's, so another character in scope needs its own.
// The one rule (FollowSpeed) has one state: the top the feet are rising to and where it begins.
struct State
{
	bool scope = false;
	bool step_down = false; // this step the rule keeps the ground state: rising to a top, or ground within the step height below
	float ground_limit = -1.f; // m/s, the game's last ground speed request (WalkLimit); < 0: none yet
	bool rising = false; // the feet are rising to `top_y`
	float top_y = 0.f; // m, world height of the top the feet rise to
	float edge_x = 0.f, edge_z = 0.f; // where that top begins
	float edge_dx = 0.f, edge_dz = 0.f; // and the horizontal direction onto it
};

// The rules stopped running (keys released, stock mode, the character disabled): what they followed is gone.
inline void Stop(State& state)
{
	state.rising = false;
}

// The actor's movement input this frame, as the game made it (xrGame, g_cl_CheckControls).
struct Input
{
	bool keys = false; // movement keys held (raw input, before Movement Inertia eases it)
	bool ground = true; // the acceleration is a ground speed request (the actor scales it only on the ground)
};

// xrGame binds its settings, the mode test (Classic only) and the actor's input once at start-up.
void Bind(const Settings* settings, bool (*mode_active)(), Input (*input)());
Input GameInput();
bool Enabled();
// The rules apply while the player holds movement keys. Released (also during Movement Inertia's
// eased stop) the controller is stock in every part: limiter, ledge snap, control loss, contacts.
inline bool Active(const State& state)
{
	return state.scope && Enabled() && GameInput().keys;
}

struct Host
{
	static void Tune(CPHSimpleCharacter& character); // PhTune: the rule (FollowSpeed), ground state
	static bool StepContact(CPHSimpleCharacter& character, dContact* contact, bool& do_collide, bool bo); // FootProcess: obstacle contacts
	static bool LimitVelocity(CPHSimpleCharacter& character); // SafeAndLimitVelocity: false leaves it to stock
};

// The policy, plain functions over plain values.
struct Vec
{
	float x = 0.f, y = 0.f, z = 0.f;
};
inline Vec operator+(Vec a, Vec b)
{
	return { a.x + b.x, a.y + b.y, a.z + b.z };
}
inline Vec operator-(Vec a, Vec b)
{
	return { a.x - b.x, a.y - b.y, a.z - b.z };
}
inline Vec operator*(Vec a, float s)
{
	return { a.x * s, a.y * s, a.z * s };
}
inline float Dot(Vec a, Vec b)
{
	return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline float Length(Vec a)
{
	return std::sqrt(Dot(a, a));
}

// The walk cap limits horizontal speed and rising speed (climbing a step) separately, so climbing
// never costs horizontal speed; falling is free. Returns true when it cut.
inline bool CapVelocity(Vec& v, float cap)
{
	bool cut = false;
	const float horizontal = std::sqrt(v.x * v.x + v.z * v.z);
	if (horizontal > cap)
	{
		const float scale = horizontal > 0.f ? cap / horizontal : 0.f;
		v.x *= scale;
		v.z *= scale;
		cut = true;
	}
	if (v.y > cap)
	{
		v.y = cap;
		cut = true;
	}
	return cut;
}

// The walk cap is the game's ground speed request. The actor scales its acceleration into one only
// on the ground; in the air it passes the bare key direction, and the limit the controller derives
// from it (acceleration / 10, about 0.1 m/s) is no speed limit. The stock landing step is cut to that
// stale value until the game's next frame. A request made in the air leaves the last ground request
// in force; the next ground request replaces it. `limit` is the controller's current one.
inline float WalkLimit(State& state, float limit, bool ground_request)
{
	if (ground_request || state.ground_limit < 0.f)
		state.ground_limit = limit;
	return state.ground_limit;
}

// After the cut, the body is where the step's speed before the cut took it. As the stock limiter
// does, it is put where the cut speed takes it from the step's start (`safe`), horizontally only: a
// climb keeps its height, and the player never covers more ground than the limit allows.
inline void CapPosition(float* position, const float* safe, Vec capped, float dt)
{
	position[0] = safe[0] + capped.x * dt;
	position[2] = safe[2] + capped.z * dt;
}

// Down: ground found within the step height below the feet keeps the ground state only where one could
// stand on it, by the controller's ground test (kGroundNormalY). A face too steep to stand on is a slope
// the character slides or falls down: the stock control-loss rule decides, as in stock. An object (a prop,
// a body, a crate) has no face normal to test and counts, as ground snapping always counted it.
inline bool StepDownGround(bool found, bool object, float normal_y)
{
	return found && (object || normal_y >= kGroundNormalY);
}

// The one rule, while the keys are held and the character is controlled: the feet follow the walkable
// ground under the leading footprint within the step height.
//
// Up. The leading footprint is where the foot sphere or the shell meets what is ahead: a contact
// `height` above the feet, walked into, under the step height, that is not on a walkable face (a face
// contact on the ground or a slope stays as it comes; OnWalkableFace). Its probe (a ray kTreadProbe
// past the contact into the obstacle, from the step height down; a face too steep to stand on is
// followed up to the step height) finds the ground there, `top` above the feet (0: none, or not
// walkable). The contact is an obstacle when that top is under the step height and not below the
// contact: a riser, a steep face or a corner, of level geometry or an object. An obstacle contact
// never reaches the solver: it takes no speed and throws nothing up, and the feet rise to its top
// instead (FollowSpeed). Anything else (a wall, a riser over the step height, a top with no room for
// the character) stays as it comes.
inline bool Obstacle(float height, float top, float step_height)
{
	return height < step_height && top > 0.f && top < step_height && top >= height - kMinStep;
}

// Step onto low dynamic objects contacted on the lower foot hemisphere instead of wedging them into the ground.
inline bool StepsOnObject(float normal_y, float height, float top)
{
	return normal_y >= kGroundNormalY && top <= height + kMinStep;
}

// Vertical speed this physics step: spread rise over travel distance when climbing an obstacle,
// clamp upward vy when airborne within step height of ground, or leave body vy unchanged.
inline float FollowSpeed(float vy, bool rising, float rise, float distance, float speed, float dt, float fall, bool ground_within_step)
{
	if (rising)
		return rise * speed / std::max(distance, speed * dt) + fall;
	return ground_within_step ? std::min(vy, 0.f) : vy;
}

// While the feet rise to a top `top_y`, a contact at or under it (`contact_y`; the ground left behind,
// the corner, the riser, the top's own surface ahead of the centre) is the obstacle being risen
// over: the rule carries the feet, so it does not reach the solver either.
inline bool UnderTop(float contact_y, float top_y)
{
	return contact_y <= top_y + kMinStep;
}

// Where heights count from: the feet, or while they rise, the top they rise to.
inline float FootLevel(float feet, const State& state)
{
	return state.rising ? std::max(feet, state.top_y) : feet;
}

// A top is followed while the centre is short of its edge and moving onto it.
inline bool StillRising(float distance, float speed)
{
	return distance > 0.f && speed > 0.f;
}

} // namespace BodycamMovementPhysics
