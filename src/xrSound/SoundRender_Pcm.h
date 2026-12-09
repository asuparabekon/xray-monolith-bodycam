#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace SoundRenderPcm
{
// The cache is byte-addressed; Vorbis seeks in PCM frames (all channels together).
// Seek returns success; read returns decoded bytes, zero at EOF, negative on error.
template <class Seek, class Read>
void DecodeLine(
	char* destination, uint32_t line, uint32_t lineBytes, uint32_t totalBytes, uint32_t frameBytes, const Seek& seek, const Read& read)
{
	std::memset(destination, 0, lineBytes);
	const uint64_t offset = uint64_t(line) * lineBytes;
	if (!frameBytes || offset >= totalBytes || offset % frameBytes || !seek(offset / frameBytes))
		return;
	const size_t wanted = size_t((std::min)(uint64_t(lineBytes), uint64_t(totalBytes) - offset));
	size_t written = 0;
	while (written < wanted)
	{
		const auto count = read(destination + written, wanted - written);
		if (count <= 0)
			break;
		written += size_t(count);
	}
}

// A source recorded at another rate than the mixer's plays resampled as it is decoded, line by line: a windowed sinc
// (Lanczos, kLobes zero crossings each side of the output band), its cutoff at the lower Nyquist, its fractional
// phase from a table of kPhases rows interpolated linearly. Each row sums to one (no DC ripple). Built once per
// rate pair; read-only afterwards, so any thread may decode with it.
class Resampler
{
public:
	static constexpr int kLobes = 8;
	static constexpr int kPhases = 256;

	Resampler(uint32_t in, uint32_t out) : in_(in), out_(out)
	{
		const double cutoff = (std::min)(1.0, double(out) / double(in));
		half_ = int(std::ceil(kLobes / cutoff));
		const int taps = 2 * half_;
		table_.resize(size_t(kPhases + 1) * taps);
		const double pi = 3.14159265358979323846;
		const auto sinc = [pi](double x) { return x == 0.0 ? 1.0 : std::sin(pi * x) / (pi * x); };
		for (int p = 0; p <= kPhases; ++p)
		{
			float* row = &table_[size_t(p) * taps];
			double sum = 0.0;
			for (int j = 0; j < taps; ++j)
			{
				// Tap j is input frame base - half + 1 + j; the output sits frac = p / kPhases past base.
				const double x = (j - half_ + 1) - double(p) / kPhases;
				const double y = cutoff * x;
				const double h = std::fabs(y) < kLobes ? cutoff * sinc(y) * sinc(y / kLobes) : 0.0;
				row[j] = float(h);
				sum += h;
			}
			for (int j = 0; j < taps; ++j)
				row[j] = float(row[j] / sum);
		}
	}

	uint64_t OutFrames(uint64_t in_frames) const { return in_frames * out_ / in_; }

	// As SoundRenderPcm::DecodeLine, for 16-bit PCM of `channels`: totalBytes and the line are in output frames, seek
	// and read in the source's.
	template <class Seek, class Read>
	void DecodeLine(char* destination, uint32_t line, uint32_t lineBytes, uint32_t totalBytes, uint32_t channels, const Seek& seek,
		const Read& read) const
	{
		std::memset(destination, 0, lineBytes);
		const uint32_t frameBytes = 2 * channels;
		const uint64_t offset = uint64_t(line) * lineBytes;
		if (!channels || offset >= totalBytes || offset % frameBytes)
			return;
		const uint64_t first_out = offset / frameBytes;
		const uint64_t count = (std::min)(uint64_t(lineBytes), uint64_t(totalBytes) - offset) / frameBytes;
		if (!count)
			return;
		// The input frames the line's taps reach, before 0 and past the end silent.
		const int64_t first = int64_t(first_out * in_ / out_) - half_ + 1;
		const int64_t last = int64_t((first_out + count - 1) * in_ / out_) + half_;
		thread_local std::vector<int16_t> input;
		input.assign(size_t(last - first + 1) * channels, 0);
		const int64_t start = (std::max)(first, int64_t(0));
		if (seek(uint64_t(start)))
		{
			char* to = reinterpret_cast<char*>(input.data()) + size_t(start - first) * frameBytes;
			const size_t wanted = size_t(last - start + 1) * frameBytes;
			size_t written = 0;
			while (written < wanted)
			{
				const auto got = read(to + written, wanted - written);
				if (got <= 0)
					break;
				written += size_t(got);
			}
		}
		const int taps = 2 * half_;
		int16_t* out = reinterpret_cast<int16_t*>(destination);
		for (uint64_t o = 0; o < count; ++o)
		{
			const uint64_t position = (first_out + o) * in_;
			const int64_t base = int64_t(position / out_);
			const double phase = double(position % out_) / out_ * kPhases;
			const int p = (std::min)(int(phase), kPhases - 1);
			const float t = float(phase - p);
			const float* a = &table_[size_t(p) * taps];
			const float* b = a + taps;
			const int16_t* x = &input[size_t(base - half_ + 1 - first) * channels];
			for (uint32_t c = 0; c < channels; ++c)
			{
				float sum = 0.f;
				for (int j = 0; j < taps; ++j)
					sum += (a[j] + (b[j] - a[j]) * t) * x[size_t(j) * channels + c];
				out[o * channels + c] = int16_t((std::max)(-32768.f, (std::min)(32767.f, std::round(sum))));
			}
		}
	}

private:
	uint32_t in_;
	uint32_t out_;
	int half_; // taps each side, in input frames
	std::vector<float> table_; // kPhases + 1 rows of 2 * half_ taps
};
} // namespace SoundRenderPcm
