#include "../../../src/xrSound/audio_cache_decompress.h"
#ifndef DECODE_ONLY
#include "../../../src/xrSound/audio_cache_encode.h"
#endif
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>
#include <cstdint>
using Bytes = std::vector<uint8_t>;
struct Case
{
	Bytes raw, packed;
	bool valid;
};
#ifndef DECODE_ONLY
static void Generate(const char* path)
{
	using namespace AudioCacheEncode;
	std::vector<Case> cases;
	Bytes raw(257);
	for (size_t i = 0; i < raw.size(); ++i)
		raw[i] = uint8_t(i * 37);
	auto good = Encode(raw, { { 3, 17 }, { 101, 30 } }, 3);
	cases.push_back({ raw, good, true });
	cases.push_back({ raw, Encode(raw, {}, 3), true });
	Bytes zeros(8192);
	cases.push_back({ zeros, Encode(zeros, { { 0, 2048 } }, 3), true });
	for (size_t n = 0; n < good.size(); ++n)
		cases.push_back({ raw, Bytes(good.begin(), good.begin() + n), false });
	auto bad = good;
	bad.back() ^= 1;
	cases.push_back({ raw, bad, false });
	for (auto field : std::vector<std::pair<size_t, uint32_t>>{
			 { 0, 0 }, { 4, 99 }, { 8, 258 }, { 12, UINT32_MAX }, { 16, UINT32_MAX }, { 20, UINT32_MAX }, { 24, 3 }, { 28, 0 } })
	{
		bad = good;
		Write32(bad.data() + field.first, field.second);
		cases.push_back({ raw, bad, false });
	}
	bad = good;
	bad.push_back(0);
	cases.push_back({ raw, bad, false });
	bad = good;
	bad.insert(bad.end(), good.begin() + 32, good.end());
	cases.push_back({ raw, bad, false });
	std::ofstream out(path, std::ios::binary);
	assert(out);
	uint32_t count = uint32_t(cases.size());
	out.write(reinterpret_cast<char*>(&count), 4);
	for (const auto& c : cases)
	{
		uint32_t h[] = { uint32_t(c.raw.size()), uint32_t(c.packed.size()), uint32_t(c.valid) };
		out.write(reinterpret_cast<char*>(h), sizeof(h));
		out.write(reinterpret_cast<const char*>(c.raw.data()), c.raw.size());
		out.write(reinterpret_cast<const char*>(c.packed.data()), c.packed.size());
	}
	out.close();
	assert(out);
	bool rejected = false;
	try
	{
		Encode(raw, { { 0, 10 }, { 4, 5 } });
	}
	catch (...)
	{
		rejected = true;
	}
	assert(rejected);
}
#endif
int main(int argc, char** argv)
{
#ifndef DECODE_ONLY
	if (argc == 3 && std::strcmp(argv[1], "--generate") == 0)
	{
		Generate(argv[2]);
		argv[1] = argv[2];
		argc = 2;
	}
#endif
	assert(argc == 2);
	std::ifstream input(argv[1], std::ios::binary);
	assert(input);
	uint32_t count;
	assert(input.read(reinterpret_cast<char*>(&count), 4));
	for (uint32_t i = 0; i < count; ++i)
	{
		uint32_t h[3];
		assert(input.read(reinterpret_cast<char*>(h), sizeof(h)));
		Bytes raw(h[0]), packed(h[1]), destination(size_t(h[0]) + 32, 0xa5);
		assert(input.read(reinterpret_cast<char*>(raw.data()), raw.size()));
		assert(input.read(reinterpret_cast<char*>(packed.data()), packed.size()));
		uint32_t result = AudioCacheDecompress::Decode(destination.data() + 16, h[0], packed.data(), h[1]);
		if (h[2])
			assert(result == h[0] && memcmp(destination.data() + 16, raw.data(), raw.size()) == 0);
		else
			assert(result == 0);
		for (unsigned j = 0; j < 16; ++j)
			assert(destination[j] == 0xa5 && destination[destination.size() - 1 - j] == 0xa5);
		assert(AudioCacheDecompress::Decode(nullptr, h[0], packed.data(), h[1]) == 0);
		assert(AudioCacheDecompress::Decode(destination.data(), 0, packed.data(), h[1]) == 0);
		assert(AudioCacheDecompress::Decode(destination.data(), AudioCacheDecompress::kMaxRawBytes + 1, packed.data(), h[1]) == 0);
		if (h[2])
			assert(AudioCacheDecompress::Decode(destination.data(), h[0] - 1, packed.data(), h[1]) == 0);
	}
	assert(input.peek() == EOF);
	std::printf("DECOMPRESS_PASS cases=%u; exact output, corruption/truncation/ranges/limits/canaries\n", count);
}
