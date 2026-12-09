#pragma once
#include <cmath>

// Source-side PA coloration: a broad horn resonance and soft driver compression.
// Existing assets already have a speech bandpass. Both filters are causal, with no
// lookahead or block delay; every acoustic path receives the same colored source.
namespace SteamAudioLoudspeaker
{
struct Biquad
{
	float b0 = 1.f;
	float b1 = 0.f;
	float b2 = 0.f;
	float a1 = 0.f;
	float a2 = 0.f;
	float z1 = 0.f;
	float z2 = 0.f;

	void Set(float n0, float n1, float n2, float d0, float d1, float d2)
	{
		b0 = n0 / d0;
		b1 = n1 / d0;
		b2 = n2 / d0;
		a1 = d1 / d0;
		a2 = d2 / d0;
		z1 = z2 = 0.f;
	}

	float Apply(float x)
	{
		const float y = b0 * x + z1;
		z1 = b1 * x - a1 * y + z2;
		z2 = b2 * x - a2 * y;
		return y;
	}
};

struct Effect
{
	Biquad presence, rolloff;

	void Reset(float rate)
	{
		constexpr float pi = 3.14159265358979323846f;
		const float w = 2 * pi * 1600 / rate;
		const float c = std::cos(w);
		const float alpha = std::sin(w) / (2 * 1.1f);
		const float a = std::pow(10.f, 5.f / 40.f); // broad +5 dB horn resonance
		presence.Set(1 + alpha * a, -2 * c, 1 - alpha * a, 1 + alpha / a, -2 * c, 1 - alpha / a);
		const float w2 = 2 * pi * 5000 / rate;
		const float c2 = std::cos(w2);
		const float alpha2 = std::sin(w2) / (2 * .70710678f);
		rolloff.Set((1 - c2) * .5f, 1 - c2, (1 - c2) * .5f, 1 + alpha2, -2 * c2, 1 - alpha2);
	}

	float Apply(float x)
	{
		x = presence.Apply(x);
		x = x / std::sqrt(1 + 4 * x * x); // unity small-signal slope, soft limiting at large excursions
		return .85f * rolloff.Apply(x);
	}

	void Apply(float* samples, int count)
	{
		for (int i = 0; i < count; ++i)
			samples[i] = Apply(samples[i]);
	}
};
} // namespace SteamAudioLoudspeaker
