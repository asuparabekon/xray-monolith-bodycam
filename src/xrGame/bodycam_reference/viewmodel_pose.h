#pragma once
#include "ads_pose.h"
#include "compressed_curves.h"
#include "flat_ground.h"
#include "recoil_pose.h"
#include "spine_pose.h"
#include "sway_ik.h"
#include <functional>

namespace BodycamReference
{
struct ViewmodelBinding
{
	ArmChain right, left;
	SpineChain spine;
	unsigned pelvis;
};
struct ViewmodelPoseInput
{
	Matrix gun, incomingVirtualHandR;
	Matrix evaluatorGunL, evaluatorHandL, evaluatorPoleL;
	Matrix referenceAppliedGun, referenceCameraPoint, currentCameraPoint, aimPointLocal;
	Vector actionPositionCm{};
	Vector pivotCm{ 0, 1, 0 };
	Vector elbowCm{};
	RecoilPose recoil;
	std::array<SwayNode, 10> springs{};
	NamedCurves consumedMovementAdditives;
	std::vector<RegripSample> regripSamples;
	double actionWeight = 0;
	double attachWeight = 1;
	double adsAlpha = 0;
	double regripAlpha = 0;
	double cachedAimPitch = 0;
	double cachedAimYaw = 0;
	double leanAlpha = 0;
	double lowerSwayCm = 0;
	double disableIkOffset = 0;
	double enableSpineRotation = 1;
	double pelvisOffsetCm = 0;
	double pelvisAlpha = 0;
	double engineActionPlacementWeight = 0;
	bool coherent = true;
	bool fullVirtual = true;
	bool magnified = false;
	bool applyMovementAdditives = false;
	bool applyFlatGround = false;
};
Matrix ReferencePoseOffset();
// Reads the IK_* curves; the last entry of a name wins.
Matrix ApplyMovementAdditives(const Matrix&, const NamedCurves&);
// Evaluate starts from the authored pose every time. The engine binding adapter maps the asset bones once.
class ViewmodelPoseGraph
{
public:
	ViewmodelPoseGraph(std::vector<int> parents, std::vector<LocalPose> initial, ViewmodelBinding binding);
	SwayIkResult Evaluate(
		const std::vector<LocalPose>& authored, const ViewmodelPoseInput&, const std::function<void()>& publishMovement = {});
	const SkeletonPose& Skeleton() const { return skeleton_; }

private:
	SkeletonPose skeleton_;
	RegripPoseLayer regrip_;
	ViewmodelBinding binding_;
};
}
