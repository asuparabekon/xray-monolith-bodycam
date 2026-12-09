#pragma once
#include "steam_audio_path_decode.h"
#include <steamaudio/phonon.h>

namespace SteamAudioPathDecode
{
// Uses the active HRTF and SDK SH convention, including custom SOFA data. No SDK internals
// or shipped HRTF copies. SDK effects are temporary and initialized before render threads.
template <class Api>
bool SampleFilters(Api& api, IPLContext context, IPLHRTF hrtf, int order, Filters& result)
{
	struct Effects
	{
		Api& api;
		IPLBinauralEffect direct = nullptr;
		IPLAmbisonicsEncodeEffect encode = nullptr;
		~Effects()
		{
			if (direct)
				api.iplBinauralEffectRelease(&direct);
			if (encode)
				api.iplAmbisonicsEncodeEffectRelease(&encode);
		}
	} effects{ api };
	IPLAudioSettings audio{ Rate, Frame };
	IPLBinauralEffectSettings binaural{ hrtf };
	IPLAmbisonicsEncodeEffectSettings encoding{ order };
	if (api.iplBinauralEffectCreate(context, &audio, &binaural, &effects.direct) != IPL_STATUS_SUCCESS ||
		api.iplAmbisonicsEncodeEffectCreate(context, &audio, &encoding, &effects.encode) != IPL_STATUS_SUCCESS)
		return false;
	constexpr int count = 768;
	std::vector<Sample> samples(count);
	std::vector<float> input(Frame), ambisonic(MaxChannels * Frame), tail(2 * Frame);
	float* mono = input.data();
	float* channels[MaxChannels];
	for (int c = 0; c < MaxChannels; ++c)
		channels[c] = ambisonic.data() + c * Frame;
	float* ears[] = { tail.data(), tail.data() + Frame };
	IPLAudioBuffer in{ 1, Frame, &mono };
	IPLAudioBuffer encoded{ (order + 1) * (order + 1), Frame, channels };
	IPLAudioBuffer trailing{ 2, Frame, ears };
	for (int q = 0; q < count; ++q)
	{
		const double y = 1.0 - 2.0 * (q + .5) / count;
		const double angle = q * 2.399963229728653;
		const double radius = std::sqrt(1 - y * y);
		IPLVector3 direction{ float(radius * std::cos(angle)), float(y), float(radius * std::sin(angle)) };
		IPLAmbisonicsEncodeEffectParams ep{};
		ep.order = order;
		ep.direction = direction;
		std::fill(input.begin(), input.end(), 1.f);
		api.iplAmbisonicsEncodeEffectApply(effects.encode, &ep, &in, &encoded);
		api.iplAmbisonicsEncodeEffectApply(effects.encode, &ep, &in, &encoded); // settle direction interpolation
		for (int c = 0; c < encoded.numChannels; ++c)
			samples[q].sh[c] = channels[c][Frame - 1];
		std::fill(input.begin(), input.end(), 0.f);
		input[0] = 1;
		IPLBinauralEffectParams bp{};
		bp.direction = direction;
		bp.hrtf = hrtf;
		bp.spatialBlend = 1;
		bp.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
		float* response[] = { samples[q].hrir[0].data(), samples[q].hrir[1].data() };
		IPLAudioBuffer out{ 2, Frame, response };
		api.iplBinauralEffectReset(effects.direct);
		api.iplBinauralEffectApply(effects.direct, &bp, &in, &out);
		// Unsupported long SOFA responses must not be silently truncated.
		input[0] = 0;
		api.iplBinauralEffectApply(effects.direct, &bp, &in, &trailing);
		double mainEnergy = 0;
		double tailEnergy = 0;
		for (int ear = 0; ear < 2; ++ear)
			for (int i = 0; i < Frame; ++i)
			{
				mainEnergy += double(response[ear][i]) * response[ear][i];
				tailEnergy += double(ears[ear][i]) * ears[ear][i];
			}
		if (!std::isfinite(mainEnergy + tailEnergy) || mainEnergy <= 0 || tailEnergy > mainEnergy * 1e-8)
			return false;
	}
	result = Fit(samples, order);
	return true;
}

class Stream
{
public:
	template <class Api>
	bool Init(Api& api, IPLContext context, const Filters& filters)
	{
		Release(api);
		if (filters.channels != 4 && filters.channels != 9)
			return false;
		IPLAudioSettings audio{ Rate, Frame };
		order_ = filters.channels == 4 ? 1 : 2;
		IPLAmbisonicsRotationEffectSettings settings{ order_ };
		if (api.iplAmbisonicsRotationEffectCreate(context, &audio, &settings, &rotation_) != IPL_STATUS_SUCCESS)
			return false;
		decoder_.Init(filters);
		rotated_.resize(size_t(filters.channels) * Frame);
		return true;
	}
	template <class Api>
	void Reset(Api& api)
	{
		if (rotation_)
			api.iplAmbisonicsRotationEffectReset(rotation_);
		decoder_.Reset();
	}
	template <class Api>
	void Release(Api& api)
	{
		if (rotation_)
			api.iplAmbisonicsRotationEffectRelease(&rotation_);
	}
	template <class Api>
	void Apply(Api& api, const IPLCoordinateSpace3& listener, IPLAudioBuffer& in, IPLAudioBuffer& out)
	{
		const int expectedChannels = (order_ + 1) * (order_ + 1);
		if (!rotation_ || in.numChannels != expectedChannels || in.numChannels > MaxChannels || in.numSamples != Frame ||
			size_t(in.numChannels) * Frame > rotated_.size() || out.numChannels < 2 || out.numSamples != Frame || !out.data ||
			!out.data[0] || !out.data[1])
		{
			if (out.numChannels >= 2 && out.numSamples > 0 && out.data && out.data[0] && out.data[1])
			{
				const int n = std::min(out.numSamples, Frame);
				std::fill(out.data[0], out.data[0] + n, 0.f);
				std::fill(out.data[1], out.data[1] + n, 0.f);
			}
			return;
		}
		float* channels[MaxChannels];
		const float* input[MaxChannels];
		for (int c = 0; c < in.numChannels; ++c)
			channels[c] = rotated_.data() + c * Frame, input[c] = channels[c];
		IPLAudioBuffer rotated{ in.numChannels, Frame, channels };
		IPLAmbisonicsRotationEffectParams rp{};
		rp.order = order_;
		rp.orientation = listener;
		api.iplAmbisonicsRotationEffectApply(rotation_, &rp, &in, &rotated);
		decoder_.Apply(input, out.data[0], out.data[1]);
	}

private:
	int order_ = 0;
	IPLAmbisonicsRotationEffect rotation_ = nullptr;
	Decoder decoder_;
	std::vector<float> rotated_;
};
}
