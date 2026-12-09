#include "../../../src/xrSound/SoundRender_Pcm.h"
#include <array>
#include <cmath>
#include <vector>
#include <cassert>
#include <iostream>

int main()
{
	for (uint32_t frameBytes : { 2u, 4u })
	{
		const std::array<char, 12> pcm{ { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 } };
		std::array<char, 10> buffer;
		buffer.fill(99);
		size_t position = 0;
		int seeks = 0;
		int reads = 0;
		auto seek = [&](uint64_t frame)
		{
			++seeks;
			position = size_t(frame) * frameBytes;
			return true;
		};
		auto read = [&](char* out, size_t bytes)
		{
			++reads;
			const size_t count = (std::min)({ bytes, size_t(2), pcm.size() - position });
			std::memcpy(out, pcm.data() + position, count);
			position += count;
			return long(count);
		};
		SoundRenderPcm::DecodeLine(buffer.data() + 1, 1, 8, pcm.size(), frameBytes, seek, read);
		assert(seeks == 1 && reads == 2 && position == pcm.size());
		assert(buffer[0] == 99 && buffer[9] == 99);
		for (int i = 0; i < 8; ++i)
			assert(buffer[i + 1] == (i < 4 ? pcm[i + 8] : 0));
		for (long failure : { 0L, -1L })
		{
			buffer.fill(99);
			int chunks = 0;
			auto damaged = [&](char* out, size_t bytes)
			{
				return chunks++ == 0 ? read(out, bytes) : failure;
			};
			SoundRenderPcm::DecodeLine(buffer.data() + 1, 0, 8, pcm.size(), frameBytes, seek, damaged);
			assert(buffer[1] == 1 && buffer[2] == 2);
			for (int i = 3; i < 9; ++i)
				assert(buffer[i] == 0);
			assert(buffer[0] == 99 && buffer[9] == 99);
		}
		buffer.fill(99);
		SoundRenderPcm::DecodeLine(buffer.data() + 1, 0, 8, pcm.size(), frameBytes, [](uint64_t) { return false; }, read);
		for (int i = 1; i < 9; ++i)
			assert(buffer[i] == 0);
		seeks = reads = 0;
		SoundRenderPcm::DecodeLine(buffer.data() + 1, UINT32_MAX, 8, pcm.size(), frameBytes, seek, read);
		assert(seeks == 0 && reads == 0); // byte offset must not wrap into a real cache line
	}
	// Resampled lines (SoundRender_Source_loader.cpp): a 1 kHz tone at 48 and 22.05 kHz decodes to the same tone at
	// 44.1 kHz, line by line with no seam, the last line short, and a rate step with no ripple at DC.
	for (uint32_t rate : { 48000u, 22050u, 32000u })
		for (uint32_t channels : { 1u, 2u })
		{
			const uint64_t in_frames = rate / 2 + 37;
			std::vector<int16_t> pcm(size_t(in_frames) * channels);
			for (uint64_t i = 0; i < in_frames; ++i)
				for (uint32_t c = 0; c < channels; ++c)
					pcm[size_t(i) * channels + c] = int16_t(std::lround(16000.0 * std::sin(2 * 3.14159265358979 * 1000.0 * i / rate + c)));
			const SoundRenderPcm::Resampler resampler(rate, 44100);
			const uint32_t frameBytes = 2 * channels;
			const uint64_t out_frames = resampler.OutFrames(in_frames);
			assert(out_frames == in_frames * 44100 / rate);
			const uint32_t total = uint32_t(out_frames * frameBytes);
			const uint32_t lineBytes = 4096;
			std::vector<int16_t> out((total + lineBytes) / 2 + 1, 12345);
			size_t position = 0;
			auto seek = [&](uint64_t frame)
			{
				position = size_t(frame) * frameBytes;
				return frame <= in_frames;
			};
			auto read = [&](char* to, size_t bytes)
			{
				const size_t n = (std::min)({ bytes, size_t(333), pcm.size() * 2 - position });
				std::memcpy(to, reinterpret_cast<const char*>(pcm.data()) + position, n);
				position += n;
				return long(n);
			};
			for (uint32_t line = 0; uint64_t(line) * lineBytes < total; ++line)
				resampler.DecodeLine(reinterpret_cast<char*>(out.data()) + size_t(line) * lineBytes, line, lineBytes, total, channels, seek,
					read);
			double error = 0.0;
			int n = 0;
			for (uint64_t o = 64; o + 64 < out_frames; ++o)
				for (uint32_t c = 0; c < channels; ++c)
				{
					const double ideal = 16000.0 * std::sin(2 * 3.14159265358979 * 1000.0 * o / 44100.0 + c);
					error += std::pow(out[size_t(o) * channels + c] - ideal, 2);
					++n;
				}
			error = std::sqrt(error / n);
			assert(error < 8.0); // under -66 dB of the tone
			for (size_t i = size_t(out_frames) * channels; i < size_t(total + lineBytes - 1) / lineBytes * lineBytes / 2; ++i)
				assert(out[i] == 0); // past the end of the last line
			const SoundRenderPcm::Resampler step(rate, 44100);
			std::vector<int16_t> dc(4000, 10000), dc_out(4000);
			size_t dc_at = 0;
			step.DecodeLine(reinterpret_cast<char*>(dc_out.data()), 1, 2000, 8000, 1,
				[&](uint64_t frame)
				{
					dc_at = size_t(frame) * 2;
					return true;
				},
				[&](char* to, size_t bytes)
				{
					const size_t k = (std::min)(bytes, dc.size() * 2 - dc_at);
					std::memcpy(to, reinterpret_cast<const char*>(dc.data()) + dc_at, k);
					dc_at += k;
					return long(k);
				});
			for (int i = 0; i < 1000; ++i)
				assert(std::abs(dc_out[i] - 10000) <= 1);
		}
	std::cout << "PCM_CACHE_PASS mono/stereo tail, short reads, EOF/error, failed seek, offset overflow, resampled lines\n";
}
