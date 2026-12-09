#pragma once

// Engine-free acoustics for the Steam Audio renderer (steam_audio.cpp): what Steam Audio does not model and the
// renderer adds per source on its simulation thread. Header only, standard C++ only, so tools/audio builds it natively
// against a level's real geometry (include/level_rays.h).
//
// Coordinates are the engine's (y up), metres. Frequency-dependent results are three bands, Steam Audio's: centres
// 400 Hz, 2.5 kHz, 15 kHz. Gains are amplitude factors, 1 = unchanged.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace SteamAudioPhysics
{
constexpr int kBands = 3;
constexpr float kBandCentre[kBands] = { 400.f, 2500.f, 15000.f };
constexpr float kSpeedOfSound = 343.3f;

struct Vec3
{
	float x = 0.f;
	float y = 0.f;
	float z = 0.f;
	Vec3() = default;
	Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
	Vec3 operator+(const Vec3& o) const { return { x + o.x, y + o.y, z + o.z }; }
	Vec3 operator-(const Vec3& o) const { return { x - o.x, y - o.y, z - o.z }; }
	Vec3 operator*(float s) const { return { x * s, y * s, z * s }; }
	float Dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
	Vec3 Cross(const Vec3& o) const { return { y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x }; }
	float Length() const { return std::sqrt(Dot(*this)); }
	Vec3 Normalized() const
	{
		const float l = Length();
		return l > 1e-6f ? *this * (1.f / l) : Vec3{};
	}
};

// The level as rays see it: the engine implements it over the level's collision model (acoustic materials only), the
// tests over analytic shapes or a level's level.cform. Must be safe to call from one thread at a time per instance.
struct Rays
{
	virtual ~Rays() = default;
	// The first surface from `from` along unit `dir` within `range`: its distance and acoustic material index.
	virtual bool First(const Vec3& from, const Vec3& dir, float range, float& distance, int& material) const = 0;
	// Every surface crossed between a and b, nearest first: distances from a and materials. Returns how many (at
	// most `max`).
	virtual int All(const Vec3& a, const Vec3& b, float* distances, int* materials, int max) const = 0;

	bool Clear(const Vec3& a, const Vec3& b) const
	{
		const Vec3 d = b - a;
		const float l = d.Length();
		float hit;
		int m;
		return l < 1e-4f || !First(a, d * (1.f / l), l, hit, m);
	}
};

// Per acoustic material (the [steam_audio_materials] table, by index): what the extra models need from it.
struct MaterialPhysics
{
	float transmission[kBands] = { 0.1f, 0.05f, 0.03f }; // energy fraction through a wall of reference_thickness
	float reference_thickness = 0.2f; // metres
	float flow_resistivity = 2e7f; // Pa s / m^2, as ground: ~2e5 grass, ~1e6 earth, ~2e7 asphalt/concrete
	float absorption[kBands] = { 0.1f, 0.2f, 0.3f }; // energy fraction absorbed on reflection (echoes)
};

// ---- 2. Ground effect.
// Outdoors the ground's reflection interferes with the direct sound (a dip, deeper and lower over soft ground). Band
// gains for a source and listener at these heights above ground of this flow resistivity, `distance` apart.
void GroundEffect(float distance, float source_height, float listener_height, float flow_resistivity, float gain[kBands]);
// The same from the scene: heights by rays down at both ends, the ground's material midway. Unchanged (1) indoors
// (a ceiling over either end) or when either end is more than 20 m above ground.
void GroundEffect(
	const Rays& rays, const MaterialPhysics* materials, int material_count, const Vec3& listener, const Vec3& source, float gain[kBands]);

// ---- 3. Wind.
// Upwind, refraction bends sound up and a far listener falls into a shadow; downwind it carries further. Band gains
// for a wind of `wind` m/s (engine coordinates, horizontal), beyond ~50 m only, mild.
void WindEffect(const Vec3& listener, const Vec3& source, const Vec3& wind, float gain[kBands]);

// ---- 4. Transmission with thickness.
// Through each solid between listener and source (entry and exit surfaces paired along the line), the material's
// transmission scaled by its thickness. Band gains (energy fraction to amplitude), for the blocked part of the direct
// sound.
void Transmission(
	const Rays& rays, const MaterialPhysics* materials, int material_count, const Vec3& listener, const Vec3& source, float gain[kBands]);

// ---- 5. Near field.
// Within about a metre the head shadows the far ear more than an HRTF measured far away does. Extra broadband gains per
// ear for a source at `distance` in direction `dir` (listener space: x right, y up, z ahead, unit). 1, 1 beyond ~1 m.
void NearField(const Vec3& dir, float distance, float& left, float& right);

// ---- 6. Distant echoes outdoors.
// Large surfaces 40-600 m round the listener (buildings, cliffs, tree lines) throw a loud sound back long after the
// simulated reflections end. Each echo is a point where it turns back, its delay after the direct sound and its band
// gains (spreading over the longer path, air, surface absorption), strongest first.
struct EchoSettings
{
	int azimuths = 24; // rays round the listener
	float min_distance = 40.f;
	float max_distance = 600.f;
	float min_area_m = 6.f; // a hit counts as a large surface when its neighbours within this hit it too
};
struct Echo
{
	Vec3 point;
	float delay = 0.f; // seconds after the direct sound
	float gain[kBands] = {};
};
int FindEchoes(const Rays& rays, const MaterialPhysics* materials, int material_count, const Vec3& listener, const Vec3& source,
	const EchoSettings& settings, Echo* out, int max_echoes);

// ---- 7. Propagation.
// A source's emission history: written a block at a time, read back any number of samples late with linear
// interpolation, the delay gliding across a block (a changing delay is the Doppler shift). The storage is the caller's
// (a power of two long); reads further back than it holds are the caller's to prevent.
struct DelayLine
{
	float* data = nullptr;
	uint32_t size = 0; // a power of two
	uint32_t written = 0; // samples written so far (wraps)

	void Push(const float* in, int count)
	{
		const uint32_t mask = size - 1;
		for (int i = 0; i < count; ++i)
			data[(written + uint32_t(i)) & mask] = in[i];
		written += uint32_t(count);
	}

	// The block just pushed, `from` samples late at its start gliding to `to` at its end.
	void Read(float from, float to, float* out, int count) const
	{
		const uint32_t mask = size - 1;
		const uint32_t start = written - uint32_t(count);
		for (int i = 0; i < count; ++i)
		{
			const float position = float(i) - (from + (to - from) * float(i + 1) / float(count));
			const float whole = std::floor(position);
			const uint32_t index = start + uint32_t(int(whole));
			const float t = position - whole;
			const float a = data[index & mask];
			const float b = data[(index + 1) & mask];
			out[i] = a + (b - a) * t;
		}
	}
};
} // namespace SteamAudioPhysics

#include "steam_audio_physics.inl"
