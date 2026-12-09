// Operation order and float width reproduce the source bit for bit; the replay tests cover them.
#include "upper_pose.h"
#include "constants.h"
#include <algorithm>
#include <stdexcept>
namespace BodycamReference
{
namespace
{
// A full-weight blend; (target - value) + value is not always target in float.
void BlendCurveValue(NamedCurveEntry& entry, float target)
{
	entry.value = (target - entry.value) + entry.value;
}
}
NamedCurves BlendNamedCurve(NamedCurves curves, const std::string& name, float target)
{
	BlendCurveValue(FindOrAddCurve(curves, name), target);
	return curves;
}
NamedCurves ScaleNamedCurve(NamedCurves curves, const std::string& name, float scale)
{
	auto& entry = FindOrAddCurve(curves, name);
	BlendCurveValue(entry, entry.value * scale);
	return curves;
}
PoseCurveBundle EvaluateNormalIdle(PoseCurveBundle idle)
{
	for (const auto* name : { "FootLock_L", "FootLock_R", "Enable_Transition" })
		idle.curves = BlendNamedCurve(std::move(idle.curves), name, 1);
	idle.curves = ScaleNamedCurve(std::move(idle.curves), "RotationAmount", 0);
	return idle;
}
Quaternion StopMeshRoot(Quaternion q)
{
	const double x = q[0];
	const double y = q[1];
	const double z = q[2];
	const double w = q[3];
	const double a = y * 0;
	const double b = x * 0;
	const double c = w * 0;
	const double d = z * 0;
	const double zz = (a + z) - x * 0;
	const double ww = (b * -1 + w) - y * 0;
	const double xx = x + c;
	const double yy = y + d * -1;
	return { a * -1 + (z * 0 + xx), b + (w * 0 + yy), zz + c, ww + d * -1 };
}
Quaternion StopMeshCompose(Quaternion q, Quaternion p)
{
	const double x = q[0];
	const double y = q[1];
	const double z = q[2];
	const double w = q[3];
	const double px = p[0];
	const double py = p[1];
	const double pz = p[2];
	const double pw = p[3];
	return { ((w * px + x * pw) + z * py) + (y * pz) * -1, ((z * px) * -1 + y * pw) + w * py + x * pz,
		((y * px + z * pw) - x * py) + w * pz, (((x * px) * -1 + w * pw) - y * py) + (z * pz) * -1 };
}
Quaternion StopMeshToLocal(Quaternion q, Quaternion p)
{
	const double x = q[0];
	const double y = q[1];
	const double z = q[2];
	const double w = q[3];
	const double px = p[0];
	const double py = p[1];
	const double nz = p[2] * -1;
	const double pw = p[3];
	const auto t = NormalizePackedTransform({ ((x * pw - w * px) - z * py) + (y * nz) * -1, ((y * pw - (z * px) * -1) - w * py) + x * nz,
		((z * pw - y * px) + x * py) + w * nz, ((w * pw - (x * px) * -1) + y * py) + (z * nz) * -1 });
	return { t[0], t[1], t[2], t[3] };
}
PackedPose BlendStopMeshBinary(
	const PackedPose& base, const PackedPose& child, const std::vector<int>& parents, const std::vector<float>& weights)
{
	const auto count = base.size();
	if (!count || child.size() != count || parents.size() != count || weights.size() != count || parents[0] != -1)
		throw std::invalid_argument("Matching stop compact poses, parents and binary weights required");
	for (unsigned i = 0; i < count; ++i)
		if ((weights[i] != 0 && weights[i] != 1) || (i && (parents[i] < 0 || parents[i] >= int(i))))
			throw std::invalid_argument("Binary mask and root-first parents required");
	const auto baseMesh = MeshPose(base, parents);
	const auto childMesh = MeshPose(child, parents);
	PackedPose mesh(count);
	for (unsigned i = 0; i < count; ++i)
		mesh[i] = weights[i] ? childMesh[i] : baseMesh[i];
	auto out = MeshToLocalPose(mesh, parents);
	out[0] = weights[0] ? child[0] : base[0]; // The root keeps its local rotation here.
	return out;
}
PackedPose MeshPose(PackedPose pose, const std::vector<int>& parents)
{
	for (unsigned i = 0; i < pose.size(); ++i)
	{
		const int p = parents[i];
		const auto q = p < 0 ? StopMeshRoot(PackedRotation(pose[i])) : StopMeshCompose(PackedRotation(pose[i]), PackedRotation(pose[p]));
		std::copy(q.begin(), q.end(), pose[i].begin());
	}
	return pose;
}
PackedPose MeshToLocalPose(const PackedPose& mesh, const std::vector<int>& parents)
{
	auto pose = mesh;
	for (unsigned i = 0; i < pose.size(); ++i)
		if (parents[i] >= 0)
		{
			const auto q = StopMeshToLocal(PackedRotation(mesh[i]), PackedRotation(mesh[parents[i]]));
			std::copy(q.begin(), q.end(), pose[i].begin());
		}
	return pose;
}
PoseCurveBundle EvaluateStopPlant(
	unsigned state, const StopPlantSnapshot& snapshot, const StopWalkEvaluator& walk, const std::function<PoseCurveBundle()>& reference)
{
	const auto& config = StopPlantEvaluators(state);
	std::array<std::optional<PoseCurveBundle>, 4> memo;
	const auto evaluate = [&](unsigned i)
	{
		const auto& e = config[i];
		return walk(e.asset, float(e.time), e.node);
	};
	const auto child = [&](unsigned i) -> const PoseCurveBundle&
	{
		if (!memo[i])
		{
			if (i < 2)
				memo[i] = evaluate(i);
			else
			{
				std::array<std::optional<PoseCurveBundle>, 2> leaves;
				const auto leaf = [&](unsigned j) -> const PoseCurveBundle&
				{
					if (!leaves[j])
						leaves[j] = evaluate(2 + (i - 2) * 2 + j);
					return *leaves[j];
				};
				const auto weights = i == 2 ? snapshot.left : snapshot.right;
				auto pose = GaitPackedPose(weights, [&](unsigned j) { return leaf(j).pose; }, [&] { return reference().pose; });
				std::vector<WeightedNamedCurves> curves;
				for (unsigned j = 0; j < 2; ++j)
					if (weights[j] > kBlendEpsilon)
						curves.push_back({ weights[j], leaf(j).curves });
				auto blended = curves.size() == 1 && curves[0].weight >= kBlendFull ? curves[0].curves : MultiWayCurves(curves);
				memo[i] = PoseCurveBundle{ std::move(pose), std::move(blended) };
			}
		}
		return *memo[i];
	};
	auto pose = MultiWayPackedPose(snapshot.weights, [&](unsigned i) { return child(i).pose; }, [&] { return reference().pose; });
	std::vector<WeightedNamedCurves> curves;
	for (unsigned i = 0; i < 4; ++i)
		curves.push_back({ snapshot.weights[i], memo[i] ? memo[i]->curves : NamedCurves{} });
	return { std::move(pose), MultiWayCurves(curves) };
}
PoseCurveBundle EvaluateStopState(unsigned state, bool relevant, const std::vector<int>& parents, const std::vector<float>& weights,
	const std::function<PoseCurveBundle()>& detail, const std::function<PoseCurveBundle()>& plant)
{
	auto out = detail();
	if ((state == 5 || state == 6) && relevant)
	{
		const auto child = plant();
		out.pose = BlendStopMeshBinary(out.pose, child.pose, parents, weights);
		for (const auto& e : child.curves)
			FindOrAddCurve(out.curves, e.name) = e;
	}
	if (state != 0)
		out.curves = BlendNamedCurve(std::move(out.curves), state == 3 || state == 5 ? "FootLock_L" : "FootLock_R", 1);
	return out;
}
PoseCurveBundle EvaluateNormalPose(const LocomotionMachine& normal, const LocomotionMachine& stop, const StopPlantDispatch& plant,
	const PoseReadCache& cache, const std::function<PoseCurveBundle()>& idle, const std::function<PoseCurveBundle(unsigned)>& rotate,
	const std::function<PoseCurveBundle()>& detail, const StopWalkEvaluator& walk, const std::function<PoseCurveBundle()>& reference,
	const std::vector<int>& parents, const std::array<std::vector<float>, 2>& stopWeights)
{
	const auto cachedDetail = [&]
	{
		return cache(kDetailCacheNode, detail);
	};
	const auto profile = [](const auto&, unsigned, std::size_t count)
	{
		return TransitionPoseProfile{ std::vector<int>(count, -1), {} };
	};
	const auto stopRoot = [&](unsigned state)
	{
		const auto snapshot = state >= 5 ? plant.EvaluationSnapshot(state) : StopPlantSnapshot{};
		return EvaluateStopState(state, snapshot.layerRelevant, parents, state >= 5 ? stopWeights[state - 5] : std::vector<float>{},
			cachedDetail, [&] { return EvaluateStopPlant(state, snapshot, walk, reference); });
	};
	return EvaluateStatePoseStack(
		normal.CurrentState(), normal.Records(),
		[&](unsigned state)
		{
			if (state == 0)
				return idle();
			if (state == 1)
				return cachedDetail();
			if (state == 3 || state == 4)
				return rotate(state);
			return EvaluateStatePoseStack(stop.CurrentState(), stop.Records(), stopRoot, profile);
		},
		profile);
}
}
