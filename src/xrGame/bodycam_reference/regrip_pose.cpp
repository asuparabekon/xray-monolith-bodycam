#include "regrip_pose.h"
#include <utility>

namespace BodycamReference
{
RegripPoseLayer::RegripPoseLayer(std::vector<int> parents, unsigned head)
	: parents_(std::move(parents)),
	  count_(static_cast<unsigned>(parents_.size())),
	  head_(head)
{
	// Parent of each virtual bone, in RegripVirtualBone order.
	parents_.resize(count_ + kRegripVirtualCount);
	parents_[count_ + kRegripGun] = static_cast<int>(head_);
	parents_[count_ + kRegripHandR] = parents_[count_ + kRegripHandL] = static_cast<int>(count_ + kRegripGun);
	parents_[count_ + kRegripPoleR] = static_cast<int>(count_ + kRegripHandR);
	parents_[count_ + kRegripPoleL] = static_cast<int>(count_ + kRegripHandL);
}
void RegripPoseLayer::Apply(
	std::vector<LocalPose>& physical, RegripTargets& targets, const std::vector<RegripSample>& samples, double alpha) const
{
	if (samples.empty() || alpha <= 0)
		return;
	auto& base = base_;
	auto& slot = slot_;
	auto& components = components_;
	base.assign(physical.begin(), physical.end());
	ComponentMatrices(base, parents_, components);
	base.resize(count_ + kRegripVirtualCount);
	base[count_ + kRegripGun] = Decompose(Multiply(InverseAffine(components[head_]), targets.gun));
	base[count_ + kRegripHandR] = Decompose(targets.handR);
	base[count_ + kRegripHandL] = Decompose(targets.handL);
	base[count_ + kRegripPoleR] = Decompose(Multiply(InverseAffine(targets.handR), targets.poleR));
	base[count_ + kRegripPoleL] = Decompose(targets.poleL);
	slot.assign(base.begin(), base.end());
	for (const auto& sample : samples)
	{
		AccumulateMeshSpacePose(slot, parents_, sample.deltas, sample.weight, scratch_, next_);
		slot.swap(next_);
	}
	for (unsigned i = 0; i < slot.size(); ++i)
		slot[i] = BlendAnimationLocal(base[i], slot[i], alpha);
	ComponentMatrices(slot, parents_, components);
	targets.gun = components[count_ + kRegripGun];
	targets.handR = Compose(slot[count_ + kRegripHandR]);
	targets.handL = Compose(slot[count_ + kRegripHandL]);
	targets.poleR = Multiply(targets.handR, Compose(slot[count_ + kRegripPoleR]));
	targets.poleL = Compose(slot[count_ + kRegripPoleL]);
	physical.assign(slot.begin(), slot.begin() + count_);
}
}
