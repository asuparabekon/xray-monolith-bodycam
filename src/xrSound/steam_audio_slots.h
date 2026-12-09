#pragma once

// Resource lifetime only. Acoustic gains, ranking and SDK effects stay in the renderer.
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace SteamAudioSlots
{
// Access under the renderer's existing voices lock. During the synchronized render phase,
// only the slot's assigned worker calls Advance.
// The shared emitter remains alive after Detach until both voices and tail have drained.
class ReflectionLifetime
{
public:
	int Voices() const { return voices_; }
	bool Retired() const { return retired_; }
	uint32_t LastUsed() const { return last_used_; }
	void Reset(uint32_t now = 0)
	{
		voices_ = 0;
		retired_ = false;
		last_used_ = now;
		tail_frames_ = 1 << 20;
	}
	void Touch(uint32_t now) { last_used_ = now; }
	void Attach(uint32_t now)
	{
		++voices_;
		Touch(now);
	}
	void Detach(uint32_t now)
	{
		assert(voices_ > 0);
		--voices_;
		Touch(now);
	}
	void Retire() { retired_ = true; }
	bool Ringing(bool fed, int frame_size, int tail_samples) const
	{
		return fed || uint64_t(tail_frames_) * frame_size <= uint64_t(tail_samples);
	}
	void Advance(bool fed)
	{
		if (fed)
			tail_frames_ = 0;
		else if (tail_frames_ < (1 << 20))
			++tail_frames_; // a long-idle emitter must not overflow back into an active tail
	}
	bool Releasable(bool ringing, uint32_t now, uint32_t linger) const
	{
		return !voices_ && !ringing && (retired_ || now - last_used_ > linger);
	}

private:
	int voices_ = 0;
	uint32_t last_used_ = 0;
	bool retired_ = false;
	int tail_frames_ = 1 << 20;
};

// Voice stealing (StealTravelling): which voices to let go so `headroom` stay free. Only a voice whose target has
// stopped (its sound only still travelling to the listener) is a candidate, the quietest first; one already fading counts
// as free to be. A chosen voice fades out over its next rendered frame (FadeOut) and is released only after it.
enum class Steal : uint8_t
{
	None,
	Fading, // chosen: its next frame fades out
	Faded, // that frame is rendered: release it
};
struct StealCandidate
{
	bool target_stopped;
	Steal steal;
	float gain; // its current audibility
};
inline size_t SelectSteals(const StealCandidate* voices, size_t count, size_t free, size_t headroom, std::vector<size_t>& chosen)
{
	chosen.clear();
	size_t pending = 0;
	for (size_t i = 0; i < count; ++i)
		pending += voices[i].steal != Steal::None;
	if (free + pending >= headroom)
		return 0;
	for (size_t i = 0; i < count; ++i)
		if (voices[i].target_stopped && voices[i].steal == Steal::None)
			chosen.push_back(i);
	const size_t take = (std::min)(headroom - free - pending, chosen.size());
	std::partial_sort(chosen.begin(), chosen.begin() + take, chosen.end(),
		[voices](size_t a, size_t b) { return voices[a].gain < voices[b].gain; });
	chosen.resize(take);
	return take;
}
// The stolen voice's last frame, as it reaches the listener: from full level at its start to silence at its end.
inline void FadeOut(float* x, int n)
{
	for (int i = 0; i < n; ++i)
		x[i] *= 1.f - float(i + 1) / float(n);
}
} // namespace SteamAudioSlots
