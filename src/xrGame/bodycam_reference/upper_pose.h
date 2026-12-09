#pragma once
#include "stop_plant.h"
#include "directional_pose_evaluate.h"
namespace BodycamReference
{
NamedCurves BlendNamedCurve(NamedCurves, const std::string&, float target);
NamedCurves ScaleNamedCurve(NamedCurves, const std::string&, float scale);
// The Normal idle pose: foot locks and transition at full weight. The source's turn slot passes the pose
// through and its rotation scale is always zero, so RotationAmount is scaled by zero.
PoseCurveBundle EvaluateNormalIdle(PoseCurveBundle idle);
PackedPose BlendStopMeshBinary(
	const PackedPose& base, const PackedPose& child, const std::vector<int>& parents, const std::vector<float>& weights);
Quaternion StopMeshRoot(Quaternion);
Quaternion StopMeshCompose(Quaternion local, Quaternion parent);
Quaternion StopMeshToLocal(Quaternion component, Quaternion parent);
// Composes every rotation into mesh space root first, with StopMeshRoot at the root; the other lanes are kept.
PackedPose MeshPose(PackedPose, const std::vector<int>& parents);
// Inverse of MeshPose below the root; the root keeps its mesh rotation.
PackedPose MeshToLocalPose(const PackedPose& mesh, const std::vector<int>& parents);
using StopWalkEvaluator = std::function<PoseCurveBundle(StopAsset, float, unsigned)>;
PoseCurveBundle EvaluateStopPlant(
	unsigned state, const StopPlantSnapshot&, const StopWalkEvaluator&, const std::function<PoseCurveBundle()>& reference);
PoseCurveBundle EvaluateStopState(unsigned state, bool plantRelevant, const std::vector<int>& parents, const std::vector<float>& weights,
	const std::function<PoseCurveBundle()>& detail, const std::function<PoseCurveBundle()>& plant);
PoseCurveBundle EvaluateNormalPose(const LocomotionMachine& normal, const LocomotionMachine& stop, const StopPlantDispatch&,
	const PoseReadCache&, const std::function<PoseCurveBundle()>& idle, const std::function<PoseCurveBundle(unsigned)>& rotate,
	const std::function<PoseCurveBundle()>& detail, const StopWalkEvaluator&, const std::function<PoseCurveBundle()>& reference,
	const std::vector<int>& parents, const std::array<std::vector<float>, 2>& stopWeights);
}
