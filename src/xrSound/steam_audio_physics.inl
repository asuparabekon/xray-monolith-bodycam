#pragma once

// Implementations for steam_audio_physics.h. Inline, standard C++17, no allocation, no exceptions. std::min/max are
// parenthesised against windows.h macros.

#include <complex>

namespace SteamAudioPhysics
{
namespace detail
{
constexpr float kPi = 3.14159265f;
// Steam Audio's band edges (Hz): each band's results are averaged over its whole span, not taken at the centre.
constexpr float kBandEdge[kBands + 1] = { 100.f, 800.f, 8000.f, 20000.f };

inline float DbToGain(float db)
{
	return std::pow(10.f, db / 20.f);
}
inline Vec3 Horizontal(const Vec3& v)
{
	return { v.x, 0.f, v.z };
}

inline MaterialPhysics MaterialAt(const MaterialPhysics* materials, int count, int index)
{
	return materials && index >= 0 && index < count ? materials[index] : MaterialPhysics{};
}

// Normalised surface impedance of a rigid porous ground (Delany & Bazley 1970), exp(-iwt) convention. sigma in
// Pa s/m^2; the fit uses f / sigma with sigma in kPa s/m^2. Clamped at the low end of its validity so very soft
// ground or very low frequencies stay finite.
inline std::complex<double> DelanyBazley(double f, double sigma)
{
	const double x = (std::max)(f / (std::max)(sigma * 1e-3, 1e-3), 1e-4);
	return { 1.0 + 9.08 * std::pow(x, -0.75), 11.9 * std::pow(x, -0.73) };
}

// Faddeeva function w(z) = exp(-z^2) erfc(-iz): Humlicek's W4 rational approximation (1982, ~1e-4) for Im z >= 0,
// the reflection w(z) = 2 exp(-z^2) - w(-z) below.
inline std::complex<double> Faddeeva(std::complex<double> z)
{
	using C = std::complex<double>;
	if (z.imag() < 0.0)
		return 2.0 * std::exp(-z * z) - Faddeeva(-z);
	const double x = z.real();
	const double y = z.imag();
	const double s = std::fabs(x) + y;
	const C t(y, -x);
	if (s >= 15.0)
		return t * 0.5641896 / (0.5 + t * t);
	if (s >= 5.5)
	{
		const C u = t * t;
		return t * (1.410474 + u * 0.5641896) / (0.75 + u * (3.0 + u));
	}
	if (y >= 0.195 * std::fabs(x) - 0.176)
		return (16.4955 + t * (20.20933 + t * (11.96482 + t * (3.778987 + t * 0.5642236)))) /
			(16.4955 + t * (38.82363 + t * (39.27121 + t * (21.69274 + t * (6.699398 + t)))));
	const C u = t * t;
	return std::exp(u) -
		t * (36183.31 - u * (3321.9905 - u * (1540.787 - u * (219.0313 - u * (35.76683 - u * (1.320522 - u * 0.56419)))))) /
		(32066.6 - u * (24322.84 - u * (9022.228 - u * (2186.181 - u * (364.2191 - u * (61.57037 - u * (1.841439 - u)))))));
}

// Spherical-wave reflection coefficient over a locally reacting plane (Chien & Soroka 1975; Attenborough 1980):
// Q = Rp + (1 - Rp) F(w), Rp the plane-wave coefficient, w the numerical distance, F the ground-wave term.
inline std::complex<double> SphericalReflection(double f, double sigma, double r2, double sin_grazing)
{
	const std::complex<double> beta = 1.0 / DelanyBazley(f, sigma);
	const double k = 2.0 * 3.14159265358979 * f / kSpeedOfSound;
	const std::complex<double> rp = (sin_grazing - beta) / (sin_grazing + beta);
	const std::complex<double> w = std::complex<double>(0.5, 0.5) * std::sqrt(k * r2) * (sin_grazing + beta);
	const std::complex<double> F = 1.0 + std::complex<double>(0.0, 1.7724538509) * w * Faddeeva(w);
	return rp + (1.0 - rp) * F;
}

// Energy of direct + ground reflection relative to the direct alone, integrated over [f0, f1]: sub-bands, each
// with Q at its centre and the phase sweep across it integrated exactly (the sinc), so a band holding many
// interference fringes averages to the incoherent sum instead of aliasing.
inline float GroundEnergy(float f0, float f1, float distance, float hs, float hl, float sigma)
{
	constexpr int kSub = 6;
	const double d = (std::max)(distance, 0.1f);
	const double h_s = (std::max)(hs, 0.01f);
	const double h_l = (std::max)(hl, 0.01f);
	const double r1 = std::sqrt(d * d + (h_s - h_l) * (h_s - h_l));
	const double r2 = std::sqrt(d * d + (h_s + h_l) * (h_s + h_l));
	const double sin_grazing = (h_s + h_l) / r2;
	const double dr = r2 - r1;
	const double ratio = std::log(double(f1) / f0) / kSub;
	double energy = 0.0;
	for (int i = 0; i < kSub; ++i)
	{
		const double fa = f0 * std::exp(ratio * i);
		const double fb = fa * std::exp(ratio);
		const double fc = std::sqrt(fa * fb);
		const std::complex<double> a = SphericalReflection(fc, sigma, r2, sin_grazing) * (r1 / r2);
		const double phase = 2.0 * 3.14159265358979 * fc / kSpeedOfSound * dr;
		const double half = 3.14159265358979 * (fb - fa) / kSpeedOfSound * dr; // half the phase sweep
		const double sinc = half > 1e-6 ? std::sin(half) / half : 1.0;
		energy += 1.0 + std::norm(a) + 2.0 * (a * std::exp(std::complex<double>(0.0, phase))).real() * sinc;
	}
	return float((std::max)(energy / kSub, 1e-6));
}

// Atmospheric absorption, dB/m (ISO 9613-1), at 20 C, 70% relative humidity, 101.325 kPa.
inline float AirAbsorption(float f)
{
	const double T = 293.15;
	const double T0 = 293.15;
	const double T01 = 273.16;
	const double hr = 70.0;
	const double psat = std::pow(10.0, -6.8346 * std::pow(T01 / T, 1.261) + 4.6151);
	const double h = hr * psat;
	const double frO = 24.0 + 4.04e4 * h * (0.02 + h) / (0.391 + h);
	const double frN = std::pow(T / T0, -0.5) * (9.0 + 280.0 * h * std::exp(-4.170 * (std::pow(T / T0, -1.0 / 3.0) - 1.0)));
	const double f2 = double(f) * f;
	return float(8.686 * f2 *
		(1.84e-11 * std::sqrt(T / T0) +
			std::pow(T / T0, -2.5) *
				(0.01275 * std::exp(-2239.1 / T) / (frO + f2 / frO) + 0.1068 * std::exp(-3352.0 / T) / (frN + f2 / frN))));
}

} // namespace detail

// Two-ray model (Embleton, Piercy & Daigle 1983; ISO 9613-2's ground term is its empirical fit): direct plus image
// ray, the image weighted by the spherical-wave coefficient Q over a Delany-Bazley ground. Relative to free field:
// up to +6 dB at low frequency over hard ground, the dip a few hundred Hz over grass, ~+3 dB (energy sum) where a
// band spans many fringes.
inline void GroundEffect(float distance, float source_height, float listener_height, float flow_resistivity, float gain[kBands])
{
	for (int b = 0; b < kBands; ++b)
		gain[b] = std::sqrt(detail::GroundEnergy(
			detail::kBandEdge[b], detail::kBandEdge[b + 1], distance, source_height, listener_height, flow_resistivity));
}

// Five rays: down and up at each end, down at the middle (from the higher end's height, so a hump between is found).
inline void GroundEffect(
	const Rays& rays, const MaterialPhysics* materials, int material_count, const Vec3& listener, const Vec3& source, float gain[kBands])
{
	for (int b = 0; b < kBands; ++b)
		gain[b] = 1.f;
	const Vec3 down(0.f, -1.f, 0.f), up(0.f, 1.f, 0.f);
	float hl, hs, unused;
	int ml, ms, mu;
	if (!rays.First(listener, down, 20.f, hl, ml) || !rays.First(source, down, 20.f, hs, ms))
		return;
	if (rays.First(listener, up, 30.f, unused, mu) || rays.First(source, up, 30.f, unused, mu))
		return;
	const Vec3 mid((listener.x + source.x) * 0.5f, (std::max)(listener.y, source.y), (listener.z + source.z) * 0.5f);
	float hm;
	int mm;
	const int ground = rays.First(mid, down, 60.f, hm, mm) ? mm : ml;
	GroundEffect(detail::Horizontal(source - listener).Length(), hs, hl,
		detail::MaterialAt(materials, material_count, ground).flow_resistivity, gain);
}

// A heuristic, not a refraction solver (the engine has no wind or temperature profile): wind shear bends sound up
// going upwind, so beyond the shadow distance (~50 m for heads near the ground; Embleton 1996) an extra loss
// growing with distance x along-wind speed, capped mild (2 / 3 / 4 dB: higher bands fall into the shadow first);
// downwind the downward bend adds at most +1 dB. Crosswind has no along-path component, so no change.
inline void WindEffect(const Vec3& listener, const Vec3& source, const Vec3& wind, float gain[kBands])
{
	constexpr float kUpwindCap[kBands] = { 2.f, 3.f, 4.f };
	// m * m/s for 63% of the cap
	constexpr float kDownwindCap = 1.f;
	constexpr float kShadowStart = 50.f;
	constexpr float kScale = 1500.f;
	for (int b = 0; b < kBands; ++b)
		gain[b] = 1.f;
	const Vec3 path = detail::Horizontal(listener - source);
	const float range = path.Length();
	if (range <= kShadowStart)
		return;
	const float along = detail::Horizontal(wind).Dot(path * (1.f / range)); // > 0: blowing towards the listener
	const float amount = 1.f - std::exp(-std::fabs(along) * (range - kShadowStart) / kScale);
	for (int b = 0; b < kBands; ++b)
		gain[b] = detail::DbToGain(along < 0.f ? -kUpwindCap[b] * amount : kDownwindCap * amount);
}

// Level meshes mix closed solids, single sheets, duplicate faces and loose surfaces, so a hit pairs with the next
// one only as a plausible wall: same material, 1 cm..1.5 m apart (closer is a duplicate face). A pair is one solid of
// their separation; every other hit a sheet of one reference thickness, so walls across a room never pair. Energy
// through a solid decays exponentially with thickness: t_ref ^ (thickness / reference).
inline void Transmission(
	const Rays& rays, const MaterialPhysics* materials, int material_count, const Vec3& listener, const Vec3& source, float gain[kBands])
{
	constexpr int kMaxHits = 32;
	constexpr float kMaxWall = 1.5f;
	constexpr float kDuplicate = 0.01f;
	float distances[kMaxHits];
	int ids[kMaxHits];
	const int hits = (std::min)(rays.All(listener, source, distances, ids, kMaxHits), kMaxHits);
	float log_energy[kBands] = {};
	for (int i = 0; i < hits;)
	{
		const MaterialPhysics m = detail::MaterialAt(materials, material_count, ids[i]);
		const float reference = (std::max)(m.reference_thickness, 1e-3f);
		float layers = 1.f;
		const float gap = i + 1 < hits ? distances[i + 1] - distances[i] : 0.f;
		if (i + 1 < hits && ids[i + 1] == ids[i] && gap <= kMaxWall)
		{
			if (gap >= kDuplicate)
				layers = gap / reference;
			i += 2;
		}
		else
			++i;
		for (int b = 0; b < kBands; ++b)
			log_energy[b] += layers * std::log((std::max)(m.transmission[b], 1e-9f));
	}
	for (int b = 0; b < kBands; ++b)
		gain[b] = std::exp(0.5f * (std::max)(log_energy[b], -60.f)); // floor ~ -260 dB, avoids denormals
}

// Near-field ILD beyond the far-field HRTF (Brungart & Rabinowitz 1999): at 0.25 m fully lateral the near ear gains
// ~+6 dB and the far ear loses ~8 dB; it scales with the lateral component and with 1/distance, smoothstepped from
// 0 at 1 m to full at 0.25 m, held to the head radius and faded to 0 at its centre so a source passing through the
// head never flips sides abruptly. Broadband: their low-frequency ILD growth is the audible part.
inline void NearField(const Vec3& dir, float distance, float& left, float& right)
{
	constexpr float kNearDb = 6.f;
	constexpr float kFarDb = 8.f;
	constexpr float kFull = 0.25f;
	constexpr float kHeadRadius = 0.0875f;
	left = right = 1.f;
	if (!(distance < 1.f))
		return;
	const float d = (std::max)(distance, 1e-5f);
	const float t = (std::min)((1.f / d - 1.f) / (1.f / kFull - 1.f), 1.f);
	const float w = t * t * (3.f - 2.f * t) * (std::min)(d / kHeadRadius, 1.f);
	const float lateral = (std::max)(-1.f, (std::min)(dir.x, 1.f));
	const float near_gain = detail::DbToGain(kNearDb * w * std::fabs(lateral));
	const float far_gain = detail::DbToGain(-kFarDb * w * std::fabs(lateral));
	right = lateral >= 0.f ? near_gain : far_gain;
	left = lateral >= 0.f ? far_gain : near_gain;
}

// Rays at two shallow elevations (1.5 and 5 deg: over the ground, under the open sky) round the listener. A hit in
// range counts as a large surface when rays displaced min_area_m at that range (left, right, up) hit within 2 x
// min_area_m of it; those three hits give its plane. An echo off a large surface is specular (image source): the
// source mirrored in that plane, the point where the image's line to the listener meets it, confirmed by a ray, and
// seen by the source. So a facade gives one echo however many rays hit it. Gains: r_direct / r_echo (spherical
// spreading; the direct carries its own), ISO 9613-1 air absorption over the extra length, the surface's
// sqrt(1 - absorption). Echoes within 25 m / 20 ms merge into the strongest. Rays: azimuths x 2 primary + up to 5
// per hit (288 worst at 24 azimuths).
inline int FindEchoes(const Rays& rays, const MaterialPhysics* materials, int material_count, const Vec3& listener, const Vec3& source,
	const EchoSettings& settings, Echo* out, int max_echoes)
{
	constexpr int kKeep = 16;
	constexpr float kElevation[2] = { 0.02618f, 0.08727f };
	if (!out || max_echoes <= 0 || settings.azimuths <= 0)
		return 0;
	const float direct = (std::max)((source - listener).Length(), 1.f);
	float air[kBands];
	for (int b = 0; b < kBands; ++b)
		air[b] = detail::AirAbsorption(kBandCentre[b]);
	const auto direction = [](float azimuth, float elevation)
	{
		return Vec3(std::cos(elevation) * std::sin(azimuth), std::sin(elevation), std::cos(elevation) * std::cos(azimuth));
	};

	Echo kept[kKeep];
	int n = 0;
	for (int a = 0; a < settings.azimuths; ++a)
		for (float elevation : kElevation)
		{
			const float azimuth = 2.f * detail::kPi * float(a) / float(settings.azimuths);
			const Vec3 dir = direction(azimuth, elevation);
			float r;
			int material;
			if (!rays.First(listener, dir, settings.max_distance, r, material) || r < settings.min_distance)
				continue;
			const float spread = settings.min_area_m / r;
			const float tolerance = 2.f * settings.min_area_m;
			const Vec3 neighbours[3] = { direction(azimuth - spread, elevation), direction(azimuth + spread, elevation),
				direction(azimuth, elevation + spread) };
			Vec3 near_points[3];
			bool large = true;
			for (int i = 0; i < 3 && large; ++i)
			{
				float rn;
				int mn;
				large = rays.First(listener, neighbours[i], r + tolerance, rn, mn) && std::fabs(rn - r) <= tolerance;
				if (large)
					near_points[i] = listener + neighbours[i] * rn;
			}
			if (!large)
				continue;
			const Vec3 hit = listener + dir * r;
			Vec3 normal = (near_points[1] - near_points[0]).Cross(near_points[2] - hit).Normalized();
			if (normal.Dot(listener - hit) < 0.f)
				normal = normal * -1.f;
			const float source_side = normal.Dot(source - hit);
			const float listener_side = normal.Dot(listener - hit);
			if (source_side <= 0.f || listener_side <= 0.f)
				continue; // the source is behind the surface (or the plane estimate is degenerate)
			const Vec3 image = source - normal * (2.f * source_side);
			const Vec3 to_image = image - listener;
			const float path = to_image.Length();
			const float reach = path * listener_side / (listener_side + source_side); // where the line meets the plane
			const Vec3 spec_dir = to_image * (1.f / path);
			float rs;
			int ms;
			if (reach < settings.min_distance || !rays.First(listener, spec_dir, reach + tolerance, rs, ms) ||
				std::fabs(rs - reach) > tolerance)
				continue;
			const Vec3 point = listener + spec_dir * rs;
			if (!rays.Clear(source, listener + spec_dir * (rs - 0.5f)))
				continue;
			material = ms;
			Echo e;
			e.point = point;
			e.delay = (std::max)(path - direct, 0.f) / kSpeedOfSound;
			const MaterialPhysics m = detail::MaterialAt(materials, material_count, material);
			for (int b = 0; b < kBands; ++b)
				e.gain[b] = direct / path * detail::DbToGain(-air[b] * (path - direct)) * std::sqrt((std::max)(1.f - m.absorption[b], 0.f));

			int slot = -1;
			for (int i = 0; i < n && slot < 0; ++i)
				if (std::fabs(kept[i].delay - e.delay) < 0.02f && (kept[i].point - e.point).Length() < 25.f)
					slot = kept[i].gain[1] < e.gain[1] ? i : kKeep; // kKeep: keep the existing one
			if (slot < 0)
			{
				if (n < kKeep)
					slot = n++;
				else
				{
					slot = 0;
					for (int i = 1; i < n; ++i)
						if (kept[i].gain[1] < kept[slot].gain[1])
							slot = i;
					if (kept[slot].gain[1] >= e.gain[1])
						slot = kKeep;
				}
			}
			if (slot < kKeep)
				kept[slot] = e;
		}
	for (int i = 1; i < n; ++i)
		for (int j = i; j > 0 && kept[j].gain[1] > kept[j - 1].gain[1]; --j)
			std::swap(kept[j], kept[j - 1]);
	n = (std::min)(n, max_echoes);
	std::copy(kept, kept + n, out);
	return n;
}
} // namespace SteamAudioPhysics
