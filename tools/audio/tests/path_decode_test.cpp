#include "../../../src/xrSound/steam_audio_path_decode.h"
#include <cassert>
#include <cstdio>
#include <limits>

using namespace SteamAudioPathDecode;
int main()
{
	// An exactly representable directional, delayed HRTF. No SDK or game assets required.
	std::vector<Sample> samples(192);
	for (size_t q = 0; q < samples.size(); ++q)
	{
		const double z = 1 - 2 * (q + .5) / samples.size();
		const double phi = q * 2.399963229728653;
		const float x = float(std::sqrt(1 - z * z) * std::cos(phi));
		const float y = float(std::sqrt(1 - z * z) * std::sin(phi));
		samples[q].sh = { 1, x, y, float(z), x * y, x * float(z), y * float(z), x * x - y * y, float(3 * z * z - 1) };
		samples[q].hrir[0][32] = 1 + .2f * x + .1f * y;
		samples[q].hrir[1][35] = 1 - .2f * x + .1f * y;
	}
	for (int order : { 1, 2 })
	{
		const auto filters = Fit(samples, order);
		Decoder decoder;
		decoder.Init(filters);
		std::array<std::array<float, Frame>, MaxChannels> in{};
		const float* pointers[MaxChannels];
		for (int c = 0; c < MaxChannels; ++c)
			pointers[c] = in[c].data();
		std::array<float, Frame> left{};
		std::array<float, Frame> right{};
		// Simultaneous signed arrivals and an impulse crossing the block boundary.
		in[0][0] = 1;
		in[1][0] = -.4f;
		in[2][0] = .2f;
		in[0][Frame - 1] = .5f;
		in[1][Frame - 1] = .3f;
		decoder.Apply(pointers, left.data(), right.data());
		double maximum = 0;
		for (int i = 0; i < Frame; ++i)
		{
			maximum = std::max(maximum, std::abs(double(left[i]) - (i == 32 ? .94 : 0)));
			maximum = std::max(maximum, std::abs(double(right[i]) - (i == 35 ? 1.1 : 0)));
		}
		for (auto& c : in)
			c.fill(0);
		decoder.Apply(pointers, left.data(), right.data());
		for (int i = 0; i < Frame; ++i)
		{
			maximum = std::max(maximum, std::abs(double(left[i]) - (i == 31 ? .56 : 0)));
			maximum = std::max(maximum, std::abs(double(right[i]) - (i == 34 ? .44 : 0)));
		}
		assert(maximum < 2e-6);
		decoder.Reset();
		decoder.Apply(pointers, left.data(), right.data());
		for (int i = 0; i < Frame; ++i)
			assert(left[i] == 0 && right[i] == 0);
		printf("order=%d signed-arrivals/overlap/delay/reset error=%.9g\n", order, maximum);
	}
	bool rejected = false;
	try
	{
		Fit(samples, 3);
	}
	catch (const std::invalid_argument&)
	{
		rejected = true;
	}
	assert(rejected);
	auto invalid = samples;
	for (auto& s : invalid)
		s.sh.fill(0);
	rejected = false;
	try
	{
		Fit(invalid, 1);
	}
	catch (const std::invalid_argument&)
	{
		rejected = true;
	}
	assert(rejected);
	invalid = samples;
	invalid[0].hrir[0][0] = std::numeric_limits<float>::quiet_NaN();
	rejected = false;
	try
	{
		Fit(invalid, 1);
	}
	catch (const std::invalid_argument&)
	{
		rejected = true;
	}
	assert(rejected);
	puts("PATH_DECODE_PASS");
}
