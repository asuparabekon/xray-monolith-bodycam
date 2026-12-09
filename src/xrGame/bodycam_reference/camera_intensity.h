#pragma once
#include "animation_blend.h"
#include "control.h"

namespace BodycamReference
{
struct CameraIntensityInput
{
	bool blockingHit = false;
	bool scopeActive = false;
	double distanceCm = 0;
	double actionWeight = 0;
	double followRotation = 0;
	double aimpointSource = 0;
	double baseRegrip = 1;
	double minShake = .5;
	double minMagnifiedShake = 2;
};
struct CameraIntensityTargets
{
	double animationScale, regrip, locomotion;
};
CameraIntensityTargets IntensityTargets(const CameraIntensityInput&);
class CameraIntensity
{
public:
	CameraIntensity(double animationScale, double regrip);
	void Update(const CameraIntensityInput&, double dt);
	double AnimationScale() const { return animationScale_; }
	double Regrip() const { return regrip_; }
	double Locomotion() const { return targets_.locomotion; }
	const CameraIntensityTargets& Targets() const { return targets_; }

private:
	float animationScale_, regrip_;
	CameraIntensityTargets targets_;
};
AnimationCurves CameraSlotCurves(const AnimationCurves& fire, double weight, const AnimationCurves& base);
Rotation CameraAnimationRotation(const AnimationCurves&, double scale, const Rotation& shake = {});
}
