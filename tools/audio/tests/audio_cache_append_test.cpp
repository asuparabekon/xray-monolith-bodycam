// The SAB1 batch writer (AppendBatch) against the exact layout UnpackBatch and the engine read.
#include "../../../src/xrSound/audio_cache_compress.h"
#include "../../../src/xrSound/audio_cache_decompress.h"
#include "probe_batch.fbs.h"
#include <zstd.h>
#include <cassert>
#include <cstdio>
#include <vector>
using Bytes = std::vector<uint8_t>;
namespace S = ipl::Serialized;
struct Sphere
{
	float x, y, z, r;
};
static void Put32(Bytes& out, uint32_t value)
{
	for (unsigned i = 0; i < 4; ++i)
		out.push_back(uint8_t(value >> (8 * i)));
}
int main()
{
	flatbuffers::FlatBufferBuilder fbb;
	const std::vector<S::Sphere> probes = { S::Sphere(S::Vector3(1, 2, 3), 4) };
	const std::vector<int32_t> indices = { 5, 7, 7, 12, 100 };
	auto paths = S::CreateBakedPathingDataDirect(fbb, 0, nullptr, &indices);
	const std::vector<flatbuffers::Offset<S::BakedDataLayer>> layers = { S::CreateBakedDataLayer(fbb, 0, 0, paths) };
	fbb.Finish(S::CreateProbeBatchDirect(fbb, &probes, &layers));
	const Bytes raw(fbb.GetBufferPointer(), fbb.GetBufferPointer() + fbb.GetSize());
	const auto* stored = S::GetProbeBatch(raw.data())->data_layers()->Get(0)->pathing_data()->path_indices();
	const uint32_t offset = uint32_t(reinterpret_cast<const uint8_t*>(stored->Data()) - raw.data());
	const std::vector<Sphere> spheres = { { 1, 2, 3, 4 } };

	Bytes out = { 0xAA };
	assert(AudioCacheCompress::AppendBatch(out, raw.data(), raw.size(), spheres));
	// Everything up to the Zstd frame is fixed: prior bytes, raw/packed/count, spheres, SDZ1 header, one delta range.
	const uint32_t packed = uint32_t(out.size() - 1 - 12 - sizeof(Sphere));
	Bytes expected = { 0xAA };
	Put32(expected, uint32_t(raw.size()));
	Put32(expected, packed);
	Put32(expected, 1);
	for (uint8_t b : { 0, 0, 0x80, 0x3F, 0, 0, 0, 0x40, 0, 0, 0x40, 0x40, 0, 0, 0x80, 0x40 })
		expected.push_back(b);
	for (uint8_t b : { 'S', 'D', 'Z', '1' })
		expected.push_back(b);
	Put32(expected, 1);
	Put32(expected, uint32_t(raw.size()));
	Put32(expected, 1);
	Put32(expected, offset);
	Put32(expected, uint32_t(indices.size()));
	assert(out.size() > expected.size() && Bytes(out.begin(), out.begin() + expected.size()) == expected);

	// The frame holds the batch with path indices stored as deltas.
	const size_t frame = expected.size();
	Bytes transformed(raw.size());
	assert(ZSTD_decompress(transformed.data(), transformed.size(), out.data() + frame, out.size() - frame) == raw.size());
	Bytes delta = raw;
	const int32_t deltas[] = { 5, 2, 0, 5, 88 };
	std::memcpy(delta.data() + offset, deltas, sizeof(deltas));
	assert(transformed == delta);

	// The engine's reader path gets the original batch and spheres back.
	SteamAudioCache::Cursor cursor{ out.data() + 1, out.data() + out.size() };
	std::vector<Sphere> loaded;
	Bytes decoded;
	assert(SteamAudioCache::UnpackBatch(cursor, loaded, decoded, AudioCacheDecompress::Decode) && !cursor.Remaining());
	assert(decoded == raw && loaded.size() == 1 && loaded[0].x == 1 && loaded[0].r == 4);

	// Rejected input leaves the output untouched.
	const Bytes before = out;
	assert(!AudioCacheCompress::AppendBatch(out, raw.data(), 0, spheres));
	const Bytes garbage(64, 0xFF);
	assert(!AudioCacheCompress::AppendBatch(out, garbage.data(), garbage.size(), spheres));
	assert(out == before);
	std::puts("PASS AppendBatch layout, delta payload, reader round trip and rejection");
}
