#pragma once
#include "recoil_random.h"

namespace BodycamReference
{
struct RecoilPoseProfile
{
	std::array<double, 2> pitch{};
	std::array<double, 4> yaw{};
	std::array<double, 4> roll{};
	std::array<double, 2> kick{};
	std::array<double, 2> right{};
	std::array<double, 2> up{};
};
struct RecoilSourceProfile
{
	RecoilPoseProfile hip, aim;
	double maxKick = 0;
	double maxUp = 0;
	bool smoothRoll = false;
};
struct RecoilAttributes
{
	float vertical = .9000001f;
	float horizontal = 1.f;
	float kick = .9250001f;
	float up = .9250001f;
	float magnifiedKick = .6f;
	float magnifiedUp = 1.f;
	float magnifiedMaxKick = .1f;
	float magnifiedMaxUp = 1.f;
};
RecoilRandomProfile BuildRecoilProfile(const RecoilSourceProfile&, bool aiming, bool capture, const RecoilAttributes&);
}
