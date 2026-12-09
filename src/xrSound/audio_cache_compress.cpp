#include "audio_cache_compress.h"
#include "audio_cache_encode.h"
#include "../3rd party/steam_audio_serialization/probe_batch.fbs.h"

namespace AudioCacheCompress
{
bool Encode(const void* data, size_t bytes, std::vector<uint8_t>& encoded)
{
	encoded.clear();
	if (!data || !bytes || bytes > AudioCacheDecompress::kMaxRawBytes)
		return false;
	try
	{
		const auto* input = static_cast<const uint8_t*>(data);
		flatbuffers::Verifier verifier(input, bytes, 64, 100000000);
		if (!ipl::Serialized::VerifyProbeBatchBuffer(verifier))
			return false;
		const auto* batch = ipl::Serialized::GetProbeBatch(input);
		if (!batch->probes() || !batch->data_layers())
			return false;
		std::vector<AudioCacheEncode::Range> ranges;
		for (auto layer : *batch->data_layers())
			if (auto paths = layer->pathing_data())
				if (auto indices = paths->path_indices())
					if (indices->size())
						ranges.push_back({ uint32_t(reinterpret_cast<const uint8_t*>(indices->Data()) - input), indices->size() });
		encoded = AudioCacheEncode::Encode(std::vector<uint8_t>(input, input + bytes), std::move(ranges));
		return true;
	}
	catch (const std::exception&)
	{
		encoded.clear();
		return false;
	}
}
} // namespace AudioCacheCompress
