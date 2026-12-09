#pragma once

// Shared real FFT for the SDK path decoder. No propagation or response-building policy.
#include <algorithm>
#include <cmath>
#include <vector>

namespace SteamAudioDsp
{
// A compact radix-2 real FFT (split real/imaginary arrays), forward unscaled, inverse scaled by 1/n.
class Fft
{
public:
	void Init(int n); // a power of two, >= 4
	int Size() const { return n_; }
	// n reals -> n/2 + 1 bins.
	void Forward(const float* in, float* re, float* im);
	// n/2 + 1 bins -> n reals (the imaginary parts of bins 0 and n/2 ignored).
	void Inverse(const float* re, const float* im, float* out);

private:
	void Complex(float* re, float* im, bool inverse) const;
	int n_ = 0;
	int h_ = 0;
	std::vector<int> reverse_;
	std::vector<float> cos_, sin_; // the half-size complex FFT's twiddles, exp(-2 pi i j / h), j < h / 2
	std::vector<float> post_cos_, post_sin_; // exp(-2 pi i k / n), k <= h: splitting the half-size transform
	std::vector<float> zr_, zi_;
};

inline void Fft::Init(int n)
{
	n_ = n, h_ = n / 2;
	int bits = 0;
	while ((1 << bits) < h_)
		++bits;
	reverse_.resize(size_t(h_));
	for (int i = 0; i < h_; ++i)
	{
		int r = 0;
		for (int b = 0; b < bits; ++b)
			r |= ((i >> b) & 1) << (bits - 1 - b);
		reverse_[size_t(i)] = r;
	}
	cos_.resize(size_t((std::max)(h_ / 2, 1)));
	sin_.resize(cos_.size());
	for (int j = 0; j < int(cos_.size()); ++j)
	{
		const double a = -2.0 * 3.14159265358979323846 * j / h_;
		cos_[size_t(j)] = float(std::cos(a)), sin_[size_t(j)] = float(std::sin(a));
	}
	post_cos_.resize(size_t(h_ + 1));
	post_sin_.resize(size_t(h_ + 1));
	for (int k = 0; k <= h_; ++k)
	{
		const double a = -2.0 * 3.14159265358979323846 * k / n_;
		post_cos_[size_t(k)] = float(std::cos(a)), post_sin_[size_t(k)] = float(std::sin(a));
	}
	zr_.resize(size_t(h_));
	zi_.resize(size_t(h_));
}

// In place, iterative radix-2 decimation in time over the bit-reversed input; inverse unscaled.
inline void Fft::Complex(float* re, float* im, bool inverse) const
{
	const int h = h_;
	for (int i = 0; i < h; ++i)
	{
		const int r = reverse_[size_t(i)];
		if (r > i)
			std::swap(re[i], re[r]), std::swap(im[i], im[r]);
	}
	const float sign = inverse ? -1.f : 1.f;
	for (int len = 2; len <= h; len <<= 1)
	{
		const int half = len / 2;
		const int step = h / len;
		for (int j = 0; j < half; ++j)
		{
			const float wr = cos_[size_t(j * step)];
			const float wi = sign * sin_[size_t(j * step)];
			for (int i = j; i < h; i += len)
			{
				const int b = i + half;
				const float tr = wr * re[b] - wi * im[b];
				const float ti = wr * im[b] + wi * re[b];
				re[b] = re[i] - tr, im[b] = im[i] - ti;
				re[i] += tr, im[i] += ti;
			}
		}
	}
}

// Real input as h complex samples z[k] = x[2k] + i x[2k+1]; with E, O the even and odd samples' transforms,
// X[k] = E[k] + exp(-2 pi i k / n) O[k], E[k] = (Z[k] + conj Z[h-k]) / 2, O[k] = (Z[k] - conj Z[h-k]) / 2i.
inline void Fft::Forward(const float* in, float* re, float* im)
{
	const int h = h_;
	for (int k = 0; k < h; ++k)
		zr_[size_t(k)] = in[2 * k], zi_[size_t(k)] = in[2 * k + 1];
	Complex(zr_.data(), zi_.data(), false);
	for (int k = 0; k <= h; ++k)
	{
		const int a = k == h ? 0 : k;
		const int b = k == 0 ? 0 : h - k;
		const float ar = zr_[size_t(a)];
		const float ai = zi_[size_t(a)];
		const float br = zr_[size_t(b)];
		const float bi = -zi_[size_t(b)];
		const float er = 0.5f * (ar + br);
		const float ei = 0.5f * (ai + bi);
		const float orr = 0.5f * (ai - bi);
		const float oi = -0.5f * (ar - br);
		const float wr = post_cos_[size_t(k)];
		const float wi = post_sin_[size_t(k)];
		re[k] = er + wr * orr - wi * oi;
		im[k] = ei + wr * oi + wi * orr;
	}
}

// The reverse: E[k] = (X[k] + conj X[h-k]) / 2, O[k] = exp(+2 pi i k / n) (X[k] - conj X[h-k]) / 2, Z = E + i O.
inline void Fft::Inverse(const float* re, const float* im, float* out)
{
	const int h = h_;
	for (int k = 0; k < h; ++k)
	{
		const float ar = re[k];
		const float ai = k == 0 ? 0.f : im[k];
		const float br = re[h - k];
		const float bi = -(k == 0 ? 0.f : im[h - k]);
		const float er = 0.5f * (ar + br);
		const float ei = 0.5f * (ai + bi);
		const float dr = 0.5f * (ar - br);
		const float di = 0.5f * (ai - bi);
		const float wr = post_cos_[size_t(k)];
		const float wi = -post_sin_[size_t(k)];
		const float orr = wr * dr - wi * di;
		const float oi = wr * di + wi * dr;
		zr_[size_t(k)] = er - oi, zi_[size_t(k)] = ei + orr;
	}
	Complex(zr_.data(), zi_.data(), true);
	const float scale = 1.f / float(h);
	for (int k = 0; k < h; ++k)
		out[2 * k] = zr_[size_t(k)] * scale, out[2 * k + 1] = zi_[size_t(k)] * scale;
}
} // namespace SteamAudioDsp
