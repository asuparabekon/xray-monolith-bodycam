#pragma once

// Which Steam Audio source a world voice uses. Lifetime only: no SDK, tested natively (tools/audio/tests).
// An object's sounds of one class (a shot, its distant layers, speech, an explosion, the rest) share one source,
// kept between them: the next shot starts on the paths and direct sound the last one left, instead of on a new source
// with none. A source follows its newest voice; a live source refuses a voice in another acoustic place (`claim`); one
// with no voice left stays a few seconds for the object's next sound, then goes. With no owner, past the cap with nothing
// idle to make room, or refused by the owner's live source, a voice gets a source of its own, gone with it.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace SteamAudioSources
{
struct Key
{
	const void* object;
	int kind; // the voice's class: what the simulation needs to know of it is the same for every voice on a source
	bool operator==(const Key& k) const { return object == k.object && kind == k.kind; }
};
struct KeyHash
{
	size_t operator()(const Key& k) const { return std::hash<const void*>()(k.object) ^ (size_t(k.kind) * 0x9e3779b9u); }
};

// A source's voices. Changed under the registry's lock; voices is read without it.
struct Use
{
	std::atomic<int> voices{ 0 };
	bool owned = false; // in the registry: outlives its voices
	uint32_t idle_since = 0; // ms, when its last voice ended
};

enum class Start
{
	Fresh, // a new source
	Joined, // the owner's source, playing: its results are current
	Woken, // the owner's source, silent since idle_since: its results are as its last voice left them
};

// Source has a Use `use` and is default-constructible. `claim(source, live)` takes the source for the voice (moving it
// to the voice) or, for a live one, refuses it as in another acoustic place. `drop(source)` runs for each source the registry lets go;
// one with no voice is then gone, one with voices goes with its last (Detach).
template <class Source>
class Registry
{
public:
	explicit Registry(size_t cap) : cap_(cap) {}

	template <class Claim, class Make, class Drop>
	std::shared_ptr<Source> Attach(const Key& key, Claim claim, Make make, Drop drop, Start& how)
	{
		std::lock_guard<std::mutex> guard(mutex_);
		how = Start::Fresh;
		if (key.object)
		{
			const auto it = owned_.find(key);
			if (it != owned_.end())
			{
				Source& s = *it->second;
				const bool live = s.use.voices.load() > 0;
				if (claim(s, live))
				{
					how = live ? Start::Joined : Start::Woken;
					++s.use.voices;
					return it->second;
				}
				return Own(make);
			}
			if (owned_.size() >= cap_ && !EvictIdle(drop))
				return Own(make);
			std::shared_ptr<Source> s = make();
			s->use.owned = true;
			s->use.voices = 1;
			owned_.emplace(key, s);
			return s;
		}
		return Own(make);
	}

	// A voice on it ended. True when the source is gone with it: no voice left and not kept.
	bool Detach(Source& s, uint32_t now)
	{
		std::lock_guard<std::mutex> guard(mutex_);
		if (--s.use.voices > 0)
			return false;
		s.use.idle_since = now;
		return !s.use.owned;
	}

	// Lets go of the sources silent for longer than idle ms.
	template <class Drop>
	void Expire(uint32_t now, uint32_t idle, Drop drop)
	{
		std::lock_guard<std::mutex> guard(mutex_);
		for (auto it = owned_.begin(); it != owned_.end();)
		{
			Source& s = *it->second;
			if (s.use.voices.load() == 0 && int32_t(now - s.use.idle_since) > int32_t(idle))
			{
				s.use.owned = false;
				drop(s);
				it = owned_.erase(it);
			}
			else
				++it;
		}
	}

	// Lets go of every source (Steam Audio stopping).
	template <class Drop>
	void Clear(Drop drop)
	{
		std::lock_guard<std::mutex> guard(mutex_);
		for (auto& kv : owned_)
		{
			kv.second->use.owned = false;
			drop(*kv.second);
		}
		owned_.clear();
	}

private:
	template <class Make>
	static std::shared_ptr<Source> Own(Make make)
	{
		std::shared_ptr<Source> s = make();
		s->use.voices = 1;
		return s;
	}

	// The source silent the longest makes room.
	template <class Drop>
	bool EvictIdle(Drop drop)
	{
		auto victim = owned_.end();
		for (auto it = owned_.begin(); it != owned_.end(); ++it)
			if (it->second->use.voices.load() == 0 &&
				(victim == owned_.end() || int32_t(it->second->use.idle_since - victim->second->use.idle_since) < 0))
				victim = it;
		if (victim == owned_.end())
			return false;
		victim->second->use.owned = false;
		drop(*victim->second);
		owned_.erase(victim);
		return true;
	}

	std::mutex mutex_;
	std::unordered_map<Key, std::shared_ptr<Source>, KeyHash> owned_;
	size_t cap_;
};

// A voice's source keeps its results, and a playing source takes the voice, unless the voice's seed occlusion crossed
// between clear (at least five of TraceSeed's seven rays) and blocked (at most two). Partial cover in between stays
// on the same source, but if the previous voice was in the partial band we also check against the simulated direct
// occlusion so stepping out of cover (blocked -> partial -> clear) does not inherit stale 0.0 occlusion while a
// stationary source behind a closed dynamic door (last_seed >= clear, seed >= clear, direct == 0) keeps its result.
constexpr float kClearSeed = 5.f / 7.f - 1e-3f;
constexpr float kBlockedSeed = 2.f / 7.f + 1e-3f;
inline bool SameAcousticPlace(bool traced, bool direct_valid, float last_seed, float direct_occlusion, float seed_occlusion)
{
	if (!traced || !direct_valid || last_seed < 0.f)
		return false;
	const auto crossed = [](float a, float b)
	{
		return (a >= kClearSeed && b <= kBlockedSeed) || (a <= kBlockedSeed && b >= kClearSeed);
	};
	if (crossed(last_seed, seed_occlusion))
		return false;
	const bool last_partial = last_seed > kBlockedSeed && last_seed < kClearSeed;
	return !(last_partial && crossed(direct_occlusion, seed_occlusion));
}
} // namespace SteamAudioSources
