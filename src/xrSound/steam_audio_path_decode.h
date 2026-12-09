#pragma once

// Headphone decoding for directional SDK path audio. Reflections use their own decoder.
// Fit the active HRTF at initialization, never on the audio thread. Magnitude least squares
// with average phase continuation: Hold, Meyer-Kahlen & Pulkki, DAGA 2023, equations 7/8.
// https://pub.dega-akustik.de/DAGA_2023/data/articles/000535.pdf
// The fit changes spatial approximation, not propagation EQ, source power or distance loss.
#include "steam_audio_fft.h"
#include <array>
#include <complex>
#include <stdexcept>

namespace SteamAudioPathDecode
{
constexpr int Frame = 1024;
constexpr int Rate = 44100;
constexpr int MaxChannels = 9;
using Complex = std::complex<double>;
struct Sample
{
	std::array<float, MaxChannels> sh{};
	std::array<std::array<float, Frame>, 2> hrir{};
};
struct Filters
{
	int channels = 0;
	// [ear][channel][bin], padded to 2*Frame for linear convolution.
	std::vector<float> re, im;
	size_t At(int ear, int channel) const { return size_t(ear * channels + channel) * (Frame + 1); }
};

inline Filters Fit(const std::vector<Sample>& samples, int order)
{
	if (order < 1 || order > 2 || samples.size() < 64)
		throw std::invalid_argument("path decoder: invalid fit dimensions");
	const int channels = (order + 1) * (order + 1);
	const int bins = Frame / 2 + 1;
	// Small normal matrix; input is a near-uniform spherical grid. Reject rank loss.
	double matrix[MaxChannels][2 * MaxChannels]{};
	for (const auto& s : samples)
		for (int i = 0; i < channels; ++i)
			for (int j = 0; j < channels; ++j)
				matrix[i][j] += double(s.sh[i]) * s.sh[j];
	for (int i = 0; i < channels; ++i)
		matrix[i][channels + i] = 1;
	for (int i = 0; i < channels; ++i)
	{
		int pivot = i;
		for (int j = i + 1; j < channels; ++j)
			if (std::abs(matrix[j][i]) > std::abs(matrix[pivot][i]))
				pivot = j;
		if (!std::isfinite(matrix[pivot][i]) || std::abs(matrix[pivot][i]) < 1e-8)
			throw std::invalid_argument("path decoder: rank deficient SH grid");
		for (int j = 0; j < 2 * channels; ++j)
			std::swap(matrix[pivot][j], matrix[i][j]);
		double divisor = matrix[i][i];
		for (int j = 0; j < 2 * channels; ++j)
			matrix[i][j] /= divisor;
		for (int row = 0; row < channels; ++row)
			if (row != i)
			{
				double factor = matrix[row][i];
				for (int j = 0; j < 2 * channels; ++j)
					matrix[row][j] -= factor * matrix[i][j];
			}
	}
	std::vector<double> inverse(size_t(channels) * samples.size());
	for (int c = 0; c < channels; ++c)
		for (size_t q = 0; q < samples.size(); ++q)
			for (int j = 0; j < channels; ++j)
				inverse[size_t(c) * samples.size() + q] += matrix[c][channels + j] * samples[q].sh[j];
	SteamAudioDsp::Fft fft;
	fft.Init(Frame);
	std::vector<float> real(Frame + 1), imag(Frame + 1), time(2 * Frame);
	std::vector<Complex> h(samples.size() * 2 * bins), coefficients(size_t(channels) * 2 * bins);
	auto coefficient = [&](int c, int ear, int bin) -> Complex&
	{
		return coefficients[(c * 2 + ear) * bins + bin];
	};
	for (size_t q = 0; q < samples.size(); ++q)
		for (int ear = 0; ear < 2; ++ear)
		{
			fft.Forward(samples[q].hrir[ear].data(), real.data(), imag.data());
			for (int k = 0; k < bins; ++k)
			{
				const Complex value(real[k], imag[k]);
				if (!std::isfinite(real[k]) || !std::isfinite(imag[k]))
					throw std::invalid_argument("path decoder: nonfinite HRIR");
				h[(q * 2 + ear) * bins + k] = value;
				for (int c = 0; c < channels; ++c)
					coefficient(c, ear, k) += inverse[size_t(c) * samples.size() + q] * value;
			}
		}
	// Spatial bandwidth of a head-sized sphere, approximately order*600 Hz.
	const int firstMagnitude = int(std::ceil(double(600 * order) * Frame / Rate));
	for (int ear = 0; ear < 2; ++ear)
	{
		double step = 0;
		for (int k = 2; k < firstMagnitude; ++k)
			step += std::arg(coefficient(0, ear, k) * std::conj(coefficient(0, ear, k - 1)));
		step /= firstMagnitude - 2;
		for (int k = firstMagnitude; k < bins; ++k)
		{
			for (int c = 0; c < channels; ++c)
				coefficient(c, ear, k) = 0;
			for (size_t q = 0; q < samples.size(); ++q)
			{
				Complex previous{};
				for (int c = 0; c < channels; ++c)
					previous += double(samples[q].sh[c]) * coefficient(c, ear, k - 1);
				const auto target = std::polar(std::abs(h[(q * 2 + ear) * bins + k]), std::arg(previous) + step);
				for (int c = 0; c < channels; ++c)
					coefficient(c, ear, k) += inverse[size_t(c) * samples.size() + q] * target;
			}
		}
	}
	Filters result;
	result.channels = channels;
	result.re.resize(size_t(2 * channels) * (Frame + 1));
	result.im.resize(result.re.size());
	SteamAudioDsp::Fft padded;
	padded.Init(2 * Frame);
	for (int ear = 0; ear < 2; ++ear)
		for (int c = 0; c < channels; ++c)
		{
			for (int k = 0; k < bins; ++k)
			{
				real[k] = float(coefficient(c, ear, k).real());
				imag[k] = float(coefficient(c, ear, k).imag());
			}
			fft.Inverse(real.data(), imag.data(), time.data());
			padded.Forward(time.data(), result.re.data() + result.At(ear, c), result.im.data() + result.At(ear, c));
		}
	return result;
}

// Input is head-relative SH (SDK rotation precedes this). The filter bank is immutable
// and shared; each independent stream owns its overlap. Apply does not allocate or delay
// by a block: the current block's convolution is emitted immediately, with its tail saved.
class Decoder
{
public:
	void Init(const Filters& filters)
	{
		filters_ = &filters;
		fft_.Init(2 * Frame);
		time_.resize(2 * Frame);
		re_.resize(Frame + 1);
		im_.resize(Frame + 1);
		sumRe_.resize(2 * (Frame + 1));
		sumIm_.resize(2 * (Frame + 1));
		overlap_.resize(2 * Frame);
		Reset();
	}
	void Reset() { std::fill(overlap_.begin(), overlap_.end(), 0.f); }
	void Apply(const float* const* input, float* left, float* right)
	{
		std::fill(sumRe_.begin(), sumRe_.end(), 0.f);
		std::fill(sumIm_.begin(), sumIm_.end(), 0.f);
		for (int c = 0; c < filters_->channels; ++c)
		{
			std::copy(input[c], input[c] + Frame, time_.begin());
			std::fill(time_.begin() + Frame, time_.end(), 0.f);
			fft_.Forward(time_.data(), re_.data(), im_.data());
			for (int ear = 0; ear < 2; ++ear)
			{
				const size_t offset = filters_->At(ear, c);
				const size_t acc = size_t(ear) * (Frame + 1);
				for (int k = 0; k <= Frame; ++k)
				{
					sumRe_[acc + k] += re_[k] * filters_->re[offset + k] - im_[k] * filters_->im[offset + k];
					sumIm_[acc + k] += re_[k] * filters_->im[offset + k] + im_[k] * filters_->re[offset + k];
				}
			}
		}
		float* output[] = { left, right };
		for (int ear = 0; ear < 2; ++ear)
		{
			const size_t acc = size_t(ear) * (Frame + 1);
			fft_.Inverse(sumRe_.data() + acc, sumIm_.data() + acc, time_.data());
			for (int i = 0; i < Frame; ++i)
			{
				output[ear][i] = time_[i] + overlap_[ear * Frame + i];
				overlap_[ear * Frame + i] = time_[Frame + i];
			}
		}
	}

private:
	const Filters* filters_ = nullptr;
	SteamAudioDsp::Fft fft_;
	std::vector<float> time_, re_, im_, sumRe_, sumIm_, overlap_;
};
}
