#pragma once
#include "constants.h"
#include <array>
#include <cmath>
#include <cstdint>
namespace BodycamReference
{
// Control degrees per unit of look input.
constexpr double kControlDegreesPerLook = 2.5;
struct Rotation
{
	double pitch = 0;
	double yaw = 0;
	double roll = 0;
};
// The rotation matrix rows of r, with the source's single-precision degree factor.
inline std::array<std::array<double, 3>, 3> RotatorRows(const Rotation& r)
{
	constexpr double degree = double(kRadiansPerDegreeF);
	const double sp = std::sin(r.pitch * degree), cp = std::cos(r.pitch * degree), sy = std::sin(r.yaw * degree),
				 cy = std::cos(r.yaw * degree), sr = std::sin(r.roll * degree), cr = std::cos(r.roll * degree);
	return { { { cy * cp, cp * sy, sp }, { ((sr * sp) * cy) - (cr * sy), ((sr * sp) * sy) + (cr * cy), -(cp * sr) },
		{ -(((cr * sp) * cy) + (sr * sy)), (cy * sr) - ((cr * sp) * sy), cr * cp } } };
}
struct MouseFrame
{
	std::array<double, 2> raw{};
	std::array<std::uint8_t, 2> samples{};
};
class MouseAccumulator
{
public:
	void Add(double x, double y);
	MouseFrame Consume();

private:
	MouseFrame frame_;
};
std::array<double, 2> ModifyRawLook(double x, double y, bool aiming);
Rotation ControllerDeltas(double lookX, double lookY);
Rotation ApplyControlDeltas(Rotation current, const Rotation& delta);
Rotation ApplyRawLook(Rotation current, double x, double y, bool aiming);
float AdvanceAds(float progress, bool aiming, double dt);
float AdsCurve(float progress);
}
