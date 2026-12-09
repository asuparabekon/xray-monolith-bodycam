#pragma once
#include "grounded_movement.h"
#include "animation_blend.h"
#include <vector>

namespace BodycamReference
{
struct LocomotionCurveKey
{
	float time, value, arrive, leave;
	bool linear = false;
};
class LocomotionPropertyCurve
{
public:
	LocomotionPropertyCurve(std::vector<LocomotionCurveKey> keys, bool oscillate = false);
	double Sample(double time) const;

private:
	std::vector<LocomotionCurveKey> keys_;
	bool oscillate_;
};
struct LocomotionEssential
{
	Vector velocity{};
	Vector movementInput{};
	Vector actorAcceleration{};
	Rotation aimingRotation, currentControlRotation, actorRotation;
	double speed = 0;
	double movementInputAmount = 0;
	double maxAcceleration = 0;
	double maxBrakingDeceleration = 0;
	double componentScaleZ = 1;
	int gait = 0;
	int rotationMode = 1;
	std::optional<int> engineRifleGait;
	bool isMoving = false;
	bool hasMovementInput = false;
};
LocomotionEssential MakeLocomotionEssential(const GroundedState& movement, Rotation control, double componentScaleZ = 1);
using VelocityBlend = std::array<double, 4>; // F, B, L, R.
Vector UnrotateLocomotionVector(const Vector& value, Rotation rotation);
VelocityBlend CalculateVelocityBlend(const Vector& velocity, Rotation actorRotation);
Vector CalculateRelativeAcceleration(const LocomotionEssential& essential);
struct LocomotionPropertyGate
{
	bool animationUpdateSkipped, movementValuesUpdate, shouldMove;
	double walkRunBlend;
};
struct LocomotionPropertyState
{
	bool shouldMove = false;
	VelocityBlend velocityBlend{};
	double diagonalScaleAmount = 0;
	Vector relativeAcceleration{};
	std::array<double, 2> leanAmount{}; // LR, FB.
	double walkRunBlend = 0;
	double strideBlend = 0;
	double standingPlayRate = 1;
	double crouchingPlayRate = 1;
};
class GroundedLocomotionProperties
{
public:
	GroundedLocomotionProperties(LocomotionPropertyCurve walk, LocomotionPropertyCurve run, LocomotionPropertyCurve diagonal);
	LocomotionPropertyGate Update(
		double dt, bool characterValid, const LocomotionEssential& essential, const AnimationCurves& previousPrimaryCurves);
	const LocomotionPropertyState& State() const { return state_; }

private:
	LocomotionPropertyCurve walk_, run_, diagonal_;
	LocomotionPropertyState state_;
};
}
