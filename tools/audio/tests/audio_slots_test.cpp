#include "../../../src/xrSound/steam_audio_slots.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>
using namespace SteamAudioSlots;
int main()
{
	ReflectionLifetime life;
	life.Reset(100);
	life.Attach(100);
	life.Attach(101);
	life.Advance(true);
	life.Retire();
	life.Detach(102);
	assert(life.Voices() == 1 && !life.Releasable(false, 100000, 15000));
	life.Detach(103);
	assert(life.Ringing(false, 1024, 66150 + 1024));
	assert(!life.Releasable(true, 104, 15000));
	for (int i = 0; i < 67; ++i)
		life.Advance(false);
	assert(!life.Ringing(false, 1024, 66150 + 1024) && life.Releasable(false, 104, 15000));
	life.Reset(100);
	assert(!life.Retired());
	assert(!life.Releasable(false, 15100, 15000) && life.Releasable(false, 15101, 15000));
	life.Reset(UINT32_MAX - 20);
	assert(life.Releasable(false, 30, 50));
	for (int i = 0; i < 3000000; ++i)
		life.Advance(false);
	assert(!life.Ringing(false, 1024, 66150 + 1024));
	std::puts("PASS reflection sharing/retirement/linger/wrap/idle saturation");

	// Voice stealing as the audio thread runs it (StealTravelling, then the frame, then the recycle loop). 40 voices: the
	// even ones still have their target (never candidates), the odd ones only travel, voice i at gain i.
	{
		const size_t kHeadroom = 16, kFrame = 64;
		std::vector<StealCandidate> voices;
		for (size_t i = 0; i < 40; ++i)
			voices.push_back({ i % 2 == 1, Steal::None, float(i) });
		std::vector<size_t> chosen;
		size_t free = 3;
		// Nothing to do with the headroom there.
		assert(SelectSteals(voices.data(), voices.size(), kHeadroom, kHeadroom, chosen) == 0 && chosen.empty());
		// 13 short: the 13 quietest travelling voices, quietest first, no playing one.
		assert(SelectSteals(voices.data(), voices.size(), free, kHeadroom, chosen) == 13);
		for (size_t k = 0; k < chosen.size(); ++k)
			assert(voices[chosen[k]].target_stopped && chosen[k] == 2 * k + 1);
		for (size_t i : chosen)
			voices[i].steal = Steal::Fading;
		// Voices already fading count as free to be: no more are taken before they are released.
		assert(SelectSteals(voices.data(), voices.size(), free, kHeadroom, chosen) == 0);
		// The frame: each chosen voice fades from full level to silence over it, and only then may it be released.
		for (StealCandidate& v : voices)
		{
			assert(v.steal != Steal::Faded); // nothing is released before its fade frame
			if (v.steal != Steal::Fading)
				continue;
			float frame[kFrame];
			for (float& x : frame)
				x = 1.f;
			FadeOut(frame, int(kFrame));
			for (size_t i = 1; i < kFrame; ++i)
				assert(frame[i] < frame[i - 1] && frame[i - 1] - frame[i] < 1.5f / kFrame); // a ramp, no step
			assert(frame[0] > 0.98f && std::fabs(frame[kFrame - 1]) < 1e-6f);
			v.steal = Steal::Faded;
		}
		// The recycle loop releases the faded ones: the headroom is back.
		size_t released = 0;
		for (size_t i = voices.size(); i-- > 0;)
			if (voices[i].steal == Steal::Faded)
				voices.erase(voices.begin() + i), ++released, ++free;
		assert(released == 13 && free == kHeadroom);
		// Too few travelling voices: all of them, never a playing one.
		free = 0;
		assert(SelectSteals(voices.data(), voices.size(), free, kHeadroom, chosen) == 7);
		for (size_t i : chosen)
			assert(voices[i].target_stopped);
		std::puts("PASS voice stealing: quietest travelling first, playing never, headroom kept, fade before release");
	}
}
