#include "../../../src/xrSound/steam_audio_sources.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>
using namespace SteamAudioSources;

// A voice source as the renderer keeps it (SimShared): its use, its place, and whether it is gone.
struct Source
{
	Use use;
	float x = 0.f;
	float occlusion = 1.f; // its latest voice's seed (SimShared::last_seed)
	float direct_occlusion = 1.f; // its simulated direct occlusion (SimShared::direct.occlusion)
	bool released = false;
};
using Ptr = std::shared_ptr<Source>;

struct Game
{
	Registry<Source> sources;
	int made = 0;
	explicit Game(size_t cap) : sources(cap) {}
	// TargetStart's attach: the source follows its newest voice; a playing source refuses a voice whose seed occlusion
	// crossed between clear (>= 5/7) and blocked (<= 2/7) since its latest voice (SameAcousticPlace).
	Ptr Start(const void* object, int kind, float x, Start& how, float occlusion = 1.f)
	{
		const auto claim = [x, occlusion](Source& s, bool live)
		{
			const bool kept = SameAcousticPlace(true, true, s.occlusion, s.direct_occlusion, occlusion);
			if (live && !kept)
				return false;
			s.x = x;
			s.occlusion = occlusion;
			return true;
		};
		const auto make = [&]
		{
			++made;
			auto s = std::make_shared<Source>();
			s->x = x;
			s->occlusion = occlusion;
			s->direct_occlusion = occlusion;
			return s;
		};
		return sources.Attach(Key{ object, kind }, claim, make, [](Source& s) { s.released = true; }, how);
	}
	// RecycleVoice.
	void Stop(const Ptr& s, uint32_t now)
	{
		if (sources.Detach(*s, now))
			s->released = true;
	}
	void Expire(uint32_t now) { sources.Expire(now, 3000, [](Source& s) { s.released = true; }); }
};

int main()
{
	int npc = 0, other = 0;
	{
		// A burst: every shot on the shooter's one source, kept through the gaps between shots.
		Game g(128);
		Start how;
		const Ptr first = g.Start(&npc, 5, 10.f, how);
		assert(how == Start::Fresh && first->use.owned && first->use.voices == 1);
		// A moving shooter (0.6 m a shot sprinting at 600 rpm) stays on it: the source follows the newest shot.
		const Ptr second = g.Start(&npc, 5, 10.6f, how);
		assert(how == Start::Joined && second == first && first->use.voices == 2 && first->x == 10.6f);
		g.Stop(first, 100);
		g.Stop(second, 150);
		assert(!first->released && first->use.voices == 0 && first->use.idle_since == 150);
		const Ptr third = g.Start(&npc, 5, 10.3f, how);
		assert(how == Start::Woken && third == first && g.made == 1);
		g.Stop(third, 200);
		// Its speech is another source (another place), as is another object's shot.
		const Ptr speech = g.Start(&npc, 2, 11.f, how);
		const Ptr theirs = g.Start(&other, 5, 10.f, how);
		assert(speech != first && theirs != first && theirs != speech && g.made == 3);
		g.Stop(speech, 200);
		g.Stop(theirs, 200);
		// Idle a few seconds: it goes; the next shot makes a new one.
		g.Expire(3200);
		assert(!first->released);
		g.Expire(3201);
		assert(first->released && !first->use.owned);
		const Ptr later = g.Start(&npc, 5, 10.f, how);
		assert(how == Start::Fresh && later != first);
		g.Stop(later, 4000);
		std::puts("PASS burst sharing, idle keep, class split, expiry");
	}
	{
		// One acoustic place per playing source: it refuses a voice that is occluded differently (a hit behind a wall
		// carries its shooter); that voice has a source of its own, gone with it. A clear one far off joins and moves it.
		// A silent source moves to the next voice wherever it is.
		Game g(128);
		Start how;
		const Ptr shot = g.Start(&npc, 0, 0.f, how, 1.f);
		const Ptr hit = g.Start(&npc, 0, 30.f, how, 0.f);
		assert(how == Start::Fresh && hit != shot && !hit->use.owned && shot->x == 0.f);
		const Ptr clear = g.Start(&npc, 0, 30.f, how, 6.f / 7.f); // one of seven rays blocked: the same place
		assert(how == Start::Joined && clear == shot && shot->x == 30.f);
		const Ptr partial = g.Start(&npc, 0, 31.f, how, 3.f / 7.f); // partial cover at a corner: still the same place
		assert(how == Start::Joined && partial == shot);
		// Stepping from partial cover into blocked while direct_occlusion is still 1.0 must NOT inherit 1.0 (and vice versa).
		const Ptr blocked = g.Start(&npc, 0, 32.f, how, 0.f);
		assert(how == Start::Fresh && blocked != shot && !blocked->use.owned);
		g.Stop(blocked, 10);
		assert(blocked->released);
		// Stationary source behind a closed dynamic door (static seed stays 1.0, simulated direct is 0.0) keeps its result.
		assert(SameAcousticPlace(true, true, 1.f, 0.f, 1.f));
		assert(!SameAcousticPlace(true, true, 3.f / 7.f, 0.f, 1.f));
		g.Stop(partial, 10);
		g.Stop(clear, 10);
		g.Stop(hit, 10);
		assert(hit->released);
		g.Stop(shot, 10);
		const Ptr moved = g.Start(&npc, 0, 60.f, how, 0.f);
		assert(how == Start::Woken && moved == shot && shot->x == 60.f);
		g.Stop(moved, 20);
		// No owner: always its own.
		const Ptr loose = g.Start(nullptr, 0, 0.f, how);
		assert(how == Start::Fresh && !loose->use.owned);
		g.Stop(loose, 20);
		assert(loose->released);
		std::puts("PASS acoustic-place refusal, follow newest voice, private sources, silent move");
	}
	{
		// The owner dies or despawns mid-burst: its playing voices keep the source; it never expires while they play,
		// then goes like any idle one. Never simulated for a voice that is not there (voices 0).
		Game g(128);
		Start how;
		const Ptr a = g.Start(&npc, 5, 0.f, how);
		const Ptr b = g.Start(&npc, 5, 0.f, how);
		g.Expire(1000000);
		assert(!a->released && a->use.voices == 2);
		g.Stop(a, 1000000);
		g.Stop(b, 1000001);
		assert(!b->released && b->use.voices == 0);
		g.Expire(1003002);
		assert(b->released);
		std::puts("PASS lifetime across owner loss");
	}
	{
		// The cap: a new owner takes the place of the source silent the longest; with every one playing, a voice has its own.
		Game g(2);
		Start how;
		int o[4];
		const Ptr s0 = g.Start(&o[0], 0, 0.f, how);
		const Ptr s1 = g.Start(&o[1], 0, 0.f, how);
		g.Stop(s1, 50);
		g.Stop(s0, 60);
		const Ptr s2 = g.Start(&o[2], 0, 0.f, how);
		assert(how == Start::Fresh && s2->use.owned && s1->released && !s0->released);
		const Ptr s3 = g.Start(&o[3], 0, 0.f, how); // s0 is silent: it goes
		assert(s3->use.owned && s0->released);
		int o4;
		const Ptr s4 = g.Start(&o4, 0, 0.f, how); // s2 and s3 play: s4 is its own
		assert(how == Start::Fresh && !s4->use.owned && !s2->released && !s3->released);
		g.Stop(s4, 70);
		assert(s4->released);
		// Silent since just before the clock wrapped is older than silent since just after.
		g.Stop(s2, UINT32_MAX - 5);
		g.Stop(s3, 5);
		const Ptr s5 = g.Start(&o[0], 0, 0.f, how);
		assert(s2->released && !s3->released && s5->use.owned);
		g.Stop(s5, 10);
		g.Expire(3004);
		assert(!s3->released && !s5->released);
		g.Expire(3006);
		assert(s3->released && !s5->released);
		std::puts("PASS cap eviction, all-playing fallback, clock wrap");
	}
	{
		// Steam Audio stopping: the kept sources go; one still playing goes with its last voice.
		Game g(128);
		Start how;
		const Ptr idle = g.Start(&npc, 0, 0.f, how);
		g.Stop(idle, 1);
		const Ptr playing = g.Start(&other, 0, 0.f, how);
		g.sources.Clear([](Source& s) { s.released = !s.use.voices; });
		assert(idle->released && !playing->released && !playing->use.owned);
		g.Stop(playing, 2);
		assert(playing->released);
		const Ptr fresh = g.Start(&npc, 0, 0.f, how);
		assert(how == Start::Fresh && fresh != idle);
		g.Stop(fresh, 3);
		std::puts("PASS clear on stop");
	}
	{
		// The sound thread starts, the audio thread stops and the simulation thread expires at once.
		Game g(8);
		std::vector<Ptr> mine;
		std::thread expire(
			[&]
			{
				for (uint32_t t = 0; t < 20000; ++t)
					g.Expire(t * 10);
			});
		static int objects[16];
		for (int round = 0; round < 20000; ++round)
		{
			Start how;
			mine.push_back(g.Start(&objects[round % 16], round % 3, float(round % 2), how));
			if (mine.size() > 6)
			{
				g.Stop(mine.front(), uint32_t(round));
				mine.erase(mine.begin());
			}
		}
		for (const Ptr& s : mine)
			g.Stop(s, 0);
		expire.join();
		g.sources.Clear([](Source& s) { assert(!s.use.voices); s.released = true; });
		for (const Ptr& s : mine)
			assert(s->released && !s->use.voices);
		std::puts("PASS concurrent start/stop/expire");
	}
}
