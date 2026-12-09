#include "stdafx.h"
#pragma hdrstop

#include "steam_audio_internal.h"

// The audio thread and its helpers: every voice rendered into one stereo mix, streamed to one OpenAL source.
namespace SteamAudio
{
// The longest decay the responses showed lately (audio threads raise it), and the response length simulated from it
// (simulation thread): 1.5 times that decay, between kMinSimulated and snd_steam_audio_duration. A small room is
// simulated for a second, a hall for its whole tail.
std::atomic<float> g_rt_peak{ 0.f };
std::atomic<float> g_sim_duration{ 1.f };
Worker g_workers[kWorkers];

// The frame being rendered: helpers wait for a new generation, take voices until none are left, and report done.
std::mutex g_work_mutex;
std::condition_variable g_work_start[kWorkers - 1], g_work_done; // one start signal per helper: only the working ones wake
bool g_work_quit = false;
std::thread g_helpers[kWorkers - 1];

namespace
{
// snd_steam_audio_dump: the mix as raw PCM, for the live test. Audio thread.
FILE* g_dump = nullptr;
FILE* g_room_dump = nullptr; // beside it: the room reverb's input and its omni output, float pairs
FILE* g_trace = nullptr; // and per frame, each world voice's energy per branch (text)
int g_dump_id = 0;

float Energy(const float* x)
{
	float e = 0.f;
	for (int i = 0; i < kFrame; ++i)
		e += x[i] * x[i];
	return e;
}

void DumpRoom(const float* in, const float* out)
{
	if (!g_room_dump)
		return;
	float pairs[kFrame * 2];
	for (int i = 0; i < kFrame; ++i)
		pairs[i * 2] = in ? in[i] : 0.f, pairs[i * 2 + 1] = out ? out[i] : 0.f;
	fwrite(pairs, sizeof(pairs), 1, g_room_dump);
}

float SmoothTo(float current, float target)
{
	return current + (target - current) * 0.25f;
}

// Hybrid reflections: the first snd_steam_audio_transition seconds as traced, then a smooth reverb fitted to them.
// A fully traced tail is grainy at real-time ray counts.
void PrepareReflections(IPLReflectionEffectParams& r)
{
	const float duration = std::clamp(Cfg().duration, 0.1f, kMaxDuration);
	r.type = IPL_REFLECTIONEFFECTTYPE_HYBRID;
	r.numChannels = g_channels;
	r.irSize = int(std::ceil(std::clamp(Cfg().transition, 0.05f, duration) * kRate));
}

// An emitter's reflections: the traced response as it is, convolved whole.
void PrepareOwnReflections(IPLReflectionEffectParams& r)
{
	AtomicMax(g_rt_peak, std::max({ r.reverbTimes[0], r.reverbTimes[1], r.reverbTimes[2] }));
	r.type = IPL_REFLECTIONEFFECTTYPE_CONVOLUTION;
	r.numChannels = g_channels;
}

// Reads one frame of input at the voice's pitch. Returns false when there was not enough input.
bool ReadInput(Voice& v)
{
	const u32 seq = v.flush_seq.load(std::memory_order_acquire);
	if (seq != v.flush_seen)
	{
		v.flush_seen = seq;
		v.read.store(v.flush_to.load(), std::memory_order_release);
		v.read_fraction = 0.0;
	}
	const double pitch = std::clamp(double(v.pitch.load()), 0.25, 2.0);
	const u32 needed = u32(std::ceil(kFrame * pitch + v.read_fraction)) + 2;
	if (v.Available() < needed)
	{
		for (int c = 0; c < v.channels; ++c)
			std::fill(v.in[c], v.in[c] + kFrame, 0.f);
		return false;
	}
	if (!v.mixed)
	{
		v.mixed = true;
		if (!v.stock)
		{
			const float ms = MsSince(v.started);
			AtomicAdd(g_stats.start_mix_ms, ms);
			AtomicMax(g_stats.start_mix_max, ms);
			++g_stats.start_mix_count;
		}
	}
	const u32 base = v.read.load(std::memory_order_relaxed);
	const int ch = v.channels;
	double position = v.read_fraction;
	for (int i = 0; i < kFrame; ++i)
	{
		const u32 index = base + u32(position);
		const float t = float(position - std::floor(position));
		for (int c = 0; c < ch; ++c)
		{
			const float a = v.ring[((index) & (kRingFrames - 1)) * ch + c];
			const float b = v.ring[((index + 1) & (kRingFrames - 1)) * ch + c];
			v.in[c][i] = a + (b - a) * t;
		}
		position += pitch;
	}
	const u32 whole = u32(position);
	v.read_fraction = position - whole;
	v.read.store(base + whole, std::memory_order_release);
	return true;
}

void Scale(float* data, float gain)
{
	for (int i = 0; i < kFrame; ++i)
		data[i] *= gain;
}

void Accumulate(float* to, const float* from, float gain)
{
	for (int i = 0; i < kFrame; ++i)
		to[i] += from[i] * gain;
}
Bus g_bus;

// A 2D voice: as authored, and the player's own sounds also into the room reverb.
void RenderFlat(Voice& v, Worker& w)
{
	const bool got = ReadInput(v);
	if (!got && !v.target)
		++v.tail_frames;
	// On the stock path the engine plays it: only the room reverb's input here.
	const float gain = v.stock ? 0.f : v.gain_direct.load();
	if (v.channels == 1)
	{
		// Mono in the middle at -3 dB per side, as OpenAL pans a centred source.
		Accumulate(w.bus.l, v.in[0], gain * 0.7071f);
		Accumulate(w.bus.r, v.in[0], gain * 0.7071f);
		if (v.kind == Kind::Body)
			Accumulate(w.bus.send, v.in[0], v.gain_send.load());
	}
	else
	{
		Accumulate(w.bus.l, v.in[0], gain);
		Accumulate(w.bus.r, v.in[1], gain);
		if (v.kind == Kind::Body)
		{
			Accumulate(w.bus.send, v.in[0], v.gain_send.load() * 0.5f);
			Accumulate(w.bus.send, v.in[1], v.gain_send.load() * 0.5f);
		}
	}
}

// The frame's input as it reaches the listener now: emitted distance / c ago (Propagation). The delay moves at most a
// fifth of the frame per frame (a Doppler shift up to about that); a jump (a teleport, a long-lost voice) crossfades
// from the old reading to the new instead of sweeping the pitch.
void Propagate(Voice& v, const IPLVector3& position, const IPLVector3& listener)
{
	v.PushHistory(v.in[0]);
	if (!Cfg().propagation)
	{
		v.delay = v.delay_tail = 0.f;
		return;
	}
	float target = Distance(position, listener) / kSpeedOfSound * kRate;
	if (target > v.MaxDelay() && v.history_long < 0)
		v.BorrowHistory();
	if (target > v.MaxDelay())
		target = v.MaxDelay();
	if (v.delay_fresh)
		v.delay = target, v.delay_fresh = false;
	if (std::abs(target - v.delay) > 0.25f * kRate)
	{
		float before[kFrame];
		v.ReadHistory(v.delay, v.delay, before);
		v.ReadHistory(target, target, v.in[0]);
		for (int i = 0; i < kFrame; ++i)
		{
			const float t = float(i + 1) / kFrame;
			v.in[0][i] = before[i] * (1.f - t) + v.in[0][i] * t;
		}
		v.delay = target;
	}
	else
	{
		const float step = 0.2f * kFrame;
		const float next = v.delay + std::clamp(target - v.delay, -step, step);
		v.ReadHistory(v.delay, next, v.in[0]);
		v.delay = next;
	}
	v.delay_tail = v.delay;
}

// Another reading of the history (an echo), `target` samples late: it glides like Propagate's and crossfades
// on a jump the same way. `delay` < 0: the first, read at the target.
void ReadTap(Voice& v, float& delay, float target, float* out)
{
	if (delay < 0.f)
		delay = target;
	if (std::abs(target - delay) > 0.25f * kRate)
	{
		float before[kFrame];
		v.ReadHistory(delay, delay, before);
		v.ReadHistory(target, target, out);
		for (int i = 0; i < kFrame; ++i)
		{
			const float t = float(i + 1) / kFrame;
			out[i] = before[i] * (1.f - t) + out[i] * t;
		}
		delay = target;
	}
	else
	{
		const float next = delay + std::clamp(target - delay, -0.2f * kFrame, 0.2f * kFrame);
		v.ReadHistory(delay, next, out);
		delay = next;
	}
	v.delay_tail = std::max(v.delay_tail, delay);
}

void RenderWorld(Voice& v, const IPLCoordinateSpace3& listener, Worker& w)
{
	std::fill(std::begin(v.trace), std::end(v.trace), 0.f);
	const bool got_input = ReadInput(v);
	if (v.channels == 2)
		for (int i = 0; i < kFrame; ++i)
			v.in[0][i] = (v.in[0][i] + v.in[1][i]) * 0.5f;
	if (v.loudspeaker)
		v.loudspeaker_effect.Apply(v.in[0], kFrame);
	if (!got_input)
	{
		if (!v.target)
			++v.tail_frames;
		else if (v.rendering && !v.stopping.load())
		{
			// playing and starved; a paused or stopped sound has left its target. since_feed tells a slow sound thread
			// from a stalled one.
			++g_stats.underruns;
			static std::atomic<int> logged{ 0 };
			if (Cfg().stats && logged++ < 40)
				Msg("[STEAM-AUDIO] underrun %s available=%u pitch=%.2f since_feed_ms=%.0f", v.name.c_str(), v.Available(), v.pitch.load(),
					MsSince(v.last_feed.load()));
		}
	}

	IPLDirectEffectParams params{};
	IPLVector3 position{};
	bool pathing = false;
	bool reflections_ready = false;
	bool directional = false;
	int echoes = 0;
	IPLVector3 echo_point[kMaxEchoes];
	float echo_delay[kMaxEchoes], echo_gain[kMaxEchoes][IPL_NUM_BANDS];
	// A voice with its own traced reflections already has every return within their duration: only later echoes add.
	const float traced = v.reflection_slot >= 0 && v.own_mix > 0.f ? std::clamp(Cfg().duration, 0.1f, kMaxDuration) : 0.f;
	bool simulated = false;
	{
		std::lock_guard<std::mutex> guard(v.sim->lock);
		simulated = v.sim->direct_simulated;
		if (v.sim->direct_valid)
			params = v.sim->direct;
		else
		{
			params.occlusion = 1.f;
			for (int b = 0; b < IPL_NUM_BANDS; ++b)
				params.transmission[b] = params.airAbsorption[b] = 1.f;
		}
		position = v.position;
		pathing = v.sim->pathing;
		reflections_ready = v.sim->reflections_ready;
		directional = v.sim->directional;
		echoes = v.sim->echoes;
		for (int i = 0; i < echoes; ++i)
		{
			echo_point[i] = v.sim->echo_point[i];
			echo_delay[i] = v.sim->echo_delay[i];
			memcpy(echo_gain[i], v.sim->echo_gain[i], sizeof(echo_gain[i]));
			if (echo_delay[i] < traced) // kept in its place (its slot's delay follows it), silent
				memset(echo_gain[i], 0, sizeof(echo_gain[i]));
		}
		for (int b = 0; b < IPL_NUM_BANDS; ++b)
		{
			// The part through the obstacle by its thickness, and the ground and wind on the way.
			// Only where the level's own geometry blocks the line: a body alone (soft, not in those rays) keeps Steam
			// Audio's transmission.
			if (v.sim->thick_valid && v.sim->thick[b] < 0.999f)
				params.transmission[b] = std::min(params.transmission[b], v.sim->thick[b]);
			if (Cfg().outdoor)
				params.airAbsorption[b] *= v.sim->outdoor[b];
		}
		if (v.ambient) // unblocked: the air between still absorbs, and no routes round (they scale with the occlusion)
		{
			params.occlusion = 1.f;
			for (int b = 0; b < IPL_NUM_BANDS; ++b)
				params.transmission[b] = 1.f;
		}
	}
	Propagate(v, position, listener.origin);
	// Stolen (StealTravelling): this frame fades out; silent from then on until the audio thread releases it (a refill can
	// render more than one frame before it does).
	const bool fading_out = v.steal == SteamAudioSlots::Steal::Fading;
	if (fading_out)
		SteamAudioSlots::FadeOut(v.in[0], kFrame), v.steal = SteamAudioSlots::Steal::Faded;
	else if (v.steal == SteamAudioSlots::Steal::Faded)
		std::fill(v.in[0], v.in[0] + kFrame, 0.f);
	if (g_trace)
		v.trace[4] = Energy(v.in[0]);
	if (!directional)
		params.directivity = 1.f;
	// The simulation runs at 30 Hz: smooth its steps over a few frames.
	// A voice starts on SeedDirect's stand-in; the simulation's first result within kStartSnapMs replaces it whole
	// instead of gliding to it like a sound going behind something (a seed that was clear would otherwise muffle
	// over ~0.3 s, heard as the sound changing just after it starts).
	if (!v.smooth_valid || (simulated && !v.direct_simulated && MsSince(v.started) < kStartSnapMs))
		v.smooth = params, v.smooth_valid = true;
	v.direct_simulated = v.direct_simulated || simulated;
	// Going behind something the direct sound fades over ~0.3 s, the time the routes round it take to be found and come
	// in, so the blocked part hands over to them instead of dropping out first; coming back into view is quicker.
	{
		const float next = SmoothTo(v.smooth.occlusion, params.occlusion);
		v.smooth.occlusion = next < v.smooth.occlusion ? std::max(next, v.smooth.occlusion - kOcclusionFall) : next;
	}
	for (int b = 0; b < IPL_NUM_BANDS; ++b)
	{
		v.smooth.transmission[b] = SmoothTo(v.smooth.transmission[b], params.transmission[b]);
		v.smooth.airAbsorption[b] = SmoothTo(v.smooth.airAbsorption[b], params.airAbsorption[b]);
	}
	const float gain_direct = v.gain_direct.load(std::memory_order_relaxed);
	const float gain_send = v.gain_send.load(std::memory_order_relaxed);
	const float gain_own = v.gain_own.load(std::memory_order_relaxed);
	const float gain_path = v.gain_path.load(std::memory_order_relaxed);
	const float gain_path_level = v.gain_path_level.load(std::memory_order_relaxed);
	const float gain_path_send = v.gain_path_send.load(std::memory_order_relaxed);
	const float gain_path_fallback = v.gain_path_fallback.load(std::memory_order_relaxed);
	const float gain_priority = v.gain_priority.load(std::memory_order_relaxed);
	const bool path_audible = Cfg().pathing && gain_path_level * (1.f - v.smooth.occlusion) >= 5e-4f;
	const bool quiet = gain_direct < 5e-4f && !path_audible && v.reflection_slot < 0 && gain_send < 5e-4f;

	IPLDirectEffectParams direct = v.smooth;
	// A layer recorded far away already has the distance in it.
	direct.flags = IPLDirectEffectFlags(IPL_DIRECTEFFECTFLAGS_APPLYOCCLUSION | IPL_DIRECTEFFECTFLAGS_APPLYTRANSMISSION |
		(v.sim->distant ? 0 : IPL_DIRECTEFFECTFLAGS_APPLYAIRABSORPTION));
	direct.transmissionType = IPL_TRANSMISSIONTYPE_FREQDEPENDENT;
	direct.distanceAttenuation = 1.f;
	// Directivity glides too: an NPC turning away dims over a few frames.
	v.smooth.directivity = SmoothTo(v.smooth.directivity, params.directivity);
	direct.directivity = v.smooth.directivity;
	direct.flags = IPLDirectEffectFlags(direct.flags | IPL_DIRECTEFFECTFLAGS_APPLYDIRECTIVITY);

	const float trans_max = std::max({ direct.transmission[0], direct.transmission[1], direct.transmission[2] });
	const float direct_eff = direct.occlusion + (1.f - direct.occlusion) * trans_max;

	// Under -66 dB with nothing of its own in the reflections: inaudible, and a firefight is full of them (far casings
	// and steps). Its input is read and it feeds the room reverb; the effects are skipped. A path is no louder than the
	// direct sound at that distance.
	if (quiet)
	{
		++g_stats.skipped;
		if (gain_send * direct_eff > 0.f)
			Accumulate(w.bus.send, v.in[0], gain_send * direct_eff);
		return;
	}

	// Direct path: occlusion, transmission and air absorption, then HRTF from the source direction.
	// Keep the unscaled direct-filtered mono signal in direct_unscaled so the room-reverb fallback
	// only excites the listener's room with sound that actually reaches it (not sealed-off sources).
	float direct_unscaled[kFrame];
	const bool direct_silent = direct_eff * std::max(gain_direct, gain_send) < 1e-4f;
	if (direct_silent)
	{
		if (!v.direct_was_silent)
		{
			api.iplDirectEffectReset(v.direct);
			api.iplBinauralEffectReset(v.binaural);
			v.direct_was_silent = true;
		}
		std::fill(direct_unscaled, direct_unscaled + kFrame, 0.f);
	}
	else
	{
		v.direct_was_silent = false;
		IPLAudioBuffer in{ 1, kFrame, &v.in[0] };
		IPLAudioBuffer out{ 1, kFrame, &v.direct_out };
		api.iplDirectEffectApply(v.direct, &direct, &in, &out);
		std::copy(v.direct_out, v.direct_out + kFrame, direct_unscaled);
		Scale(v.direct_out, gain_direct);
		IPLBinauralEffectParams bp{};
		bp.direction = api.iplCalculateRelativeDirection(g_context, position, listener.origin, listener.ahead, listener.up);
		bp.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
		bp.spatialBlend = 1.f;
		bp.hrtf = w.hrtf;
		IPLAudioBuffer stereo{ 2, kFrame, v.stereo };
		api.iplBinauralEffectApply(v.binaural, &bp, &out, &stereo);
		// Within a metre the head shadows the far ear more than the far-field HRTF does (listener space: x right, y up,
		// Steam Audio's ahead is -z).
		float left = 1.f;
		float right = 1.f;
		if (Cfg().near_field)
			Physics::NearField(
				Physics::Vec3{ bp.direction.x, bp.direction.y, -bp.direction.z }, Distance(position, listener.origin), left, right);
		Accumulate(w.bus.l, v.stereo[0], left);
		Accumulate(w.bus.r, v.stereo[1], right);
		if (g_trace)
			v.trace[0] = Energy(v.stereo[0]) * left * left + Energy(v.stereo[1]) * right * right;
	}

	// Distant echoes of a loud sound: each the sound again from where a facade, cliff or tree line throws it back, its
	// delay after the direct sound later, with its loss per band (spreading over the longer way, the air, the surface).
	if (echoes > 0 && v.echo_slot < 0 && (v.history_long >= 0 || v.BorrowHistory()))
		v.TakeEchoes();
	if (!echoes && v.echo_slot >= 0)
		v.ReleaseEchoes();
	if (v.echo_slot >= 0 && echoes > 0)
	{
		EchoSlot& slot = g_echo_slots[v.echo_slot];
		float tap[kFrame], mono[kFrame], st_l[kFrame], st_r[kFrame];
		for (int i = 0; i < echoes; ++i)
		{
			const float target = std::min(v.delay + echo_delay[i] * kRate, v.MaxDelay());
			ReadTap(v, slot.delay[i], target, tap);
			if (echo_gain[i][0] + echo_gain[i][1] + echo_gain[i][2] <= 0.f)
				continue;
			if (v.steal == SteamAudioSlots::Steal::Faded) // stolen: its echoes fade with it (set this frame) or are silent
			{
				if (fading_out)
					SteamAudioSlots::FadeOut(tap, kFrame);
				else
					continue;
			}
			Scale(tap, gain_direct);
			IPLDirectEffectParams ep{};
			ep.flags = IPLDirectEffectFlags(
				IPL_DIRECTEFFECTFLAGS_APPLYTRANSMISSION | IPL_DIRECTEFFECTFLAGS_APPLYOCCLUSION | IPL_DIRECTEFFECTFLAGS_APPLYAIRABSORPTION);
			ep.transmissionType = IPL_TRANSMISSIONTYPE_FREQDEPENDENT;
			ep.distanceAttenuation = 1.f;
			ep.directivity = 1.f;
			ep.occlusion = 0.f;
			for (int b = 0; b < IPL_NUM_BANDS; ++b)
			{
				ep.transmission[b] = echo_gain[i][b];
				ep.airAbsorption[b] = v.smooth.airAbsorption[b];
			}
			float* tap_p = tap;
			float* mono_p = mono;
			IPLAudioBuffer ein{ 1, kFrame, &tap_p };
			IPLAudioBuffer eout{ 1, kFrame, &mono_p };
			api.iplDirectEffectApply(slot.direct[i], &ep, &ein, &eout);
			IPLBinauralEffectParams eb{};
			eb.direction = api.iplCalculateRelativeDirection(g_context, echo_point[i], listener.origin, listener.ahead, listener.up);
			eb.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
			eb.spatialBlend = 1.f;
			eb.hrtf = w.hrtf;
			float* st[2] = { st_l, st_r };
			IPLAudioBuffer est{ 2, kFrame, st };
			api.iplBinauralEffectApply(slot.binaural[i], &eb, &eout, &est);
			Accumulate(w.bus.l, st_l, 1.f);
			Accumulate(w.bus.r, st_r, 1.f);
		}
	}

	// Pathing: the sound that goes round the occluder. Only the occluded part of the direct sound is replaced, so a
	// source in view is not doubled. The path carries its own distance loss, like the reflections. A pathing run
	// comes a few times a second: the path fades in and out and its coefficients glide, so a path found or lost
	// does not switch the sound on and off.
	bool path_found = false;
	if (Cfg().pathing && pathing)
	{
		float eq[IPL_NUM_BANDS], sh[kMaxAmbisonicChannels];
		{
			std::lock_guard<std::mutex> guard(v.sim->lock);
			path_found = v.sim->path_valid;
			memcpy(eq, v.sim->path_eq, sizeof(eq));
			memcpy(sh, v.sim->path_sh, sizeof(sh));
		}
		if (path_found && !v.path_smooth_valid)
		{
			memcpy(v.path_eq, eq, sizeof(eq));
			memcpy(v.path_sh, sh, sizeof(sh));
			v.path_smooth_valid = true;
		}
		else if (path_found)
		{
			for (int b = 0; b < IPL_NUM_BANDS; ++b)
				v.path_eq[b] = SmoothTo(v.path_eq[b], eq[b]);
			for (int c = 0; c < g_channels; ++c)
				v.path_sh[c] = SmoothTo(v.path_sh[c], sh[c]);
		}
	}
	if (path_found && v.path_mix <= 0.f && MsSince(v.started) < kStartSnapMs)
		v.path_mix = 1.f; // its first path (kStartSnapMs)
	else
		v.path_mix = std::clamp(v.path_mix + (path_found ? 0.15f : -0.1f), 0.f, 1.f);
	bool path_rendered = false;
	if (v.path_mix > 0.f && v.path_smooth_valid)
	{
		IPLPathEffectParams pp{};
		for (int b = 0; b < IPL_NUM_BANDS; ++b)
			pp.eqCoeffs[b] = v.path_eq[b];
		pp.shCoeffs = v.path_sh;
		pp.order = g_order;
		pp.binaural = IPL_FALSE;
		pp.listener = listener;
		pp.normalizeEQ = IPL_TRUE;
		std::copy(v.in[0], v.in[0] + kFrame, v.scratch);
		Scale(v.scratch, gain_path * (1.f - v.smooth.occlusion) * v.path_mix);
		IPLAudioBuffer in{ 1, kFrame, &v.scratch };
		IPLAudioBuffer out{ g_channels, kFrame, v.path_out };
		api.iplPathEffectApply(v.path, &pp, &in, &out);
		for (int c = 0; c < g_channels; ++c)
			Accumulate(g_path_decode_ready ? w.bus.paths[c] : w.bus.ambi[c], v.path_out[c], 1.f);
		path_rendered = true;
		if (g_trace)
			v.trace[1] = Energy(v.path_out[0]);
	}
	else if (v.path_mix <= 0.f)
		v.path_smooth_valid = false;

	const bool fresh = v.fresh;
	v.fresh = false;
	if (!Cfg().reflections || v.sim->distant)
		return;
	// Reflections: its emitter's once that has a response, the room reverb otherwise, crossfaded. A sound that
	// starts with one goes in whole, bang and all.
	ReflectionSlot* e = v.reflection_slot >= 0 ? &g_reflection_slots[v.reflection_slot] : nullptr;
	// A retiring emitter is still fed while the voice fades over to the room reverb: the two add up throughout.
	const bool feedable = e && e->sim && e->sim->reflections_ready.load();
	const bool ready = feedable && !e->life.Retired();
	if (fresh && v.loud)
		++(ready ? g_stats.shots_own : g_stats.shots_room);
	if (ready && fresh)
		v.own_mix = 1.f;
	else
		v.own_mix = std::clamp(v.own_mix + (ready ? 0.05f : -0.05f), 0.f, 1.f);
	if (feedable && v.own_mix > 0.f)
	{
		const float gain = gain_own * v.own_mix;
		std::lock_guard<std::mutex> guard(e->input_lock);
		Accumulate(e->input, v.in[0], gain);
		if (g_trace)
			v.trace[2] = Energy(v.in[0]) * gain * gain;
		e->fed = true;
		// Ranked by its voices' priority (level at the listener with loudness), matching AssignReflections.
		e->level = std::max(e->level, gain_priority * v.own_mix);
	}
	const float direct_send = gain_send * (1.f - v.own_mix);
	// Smoothly crossfade the diffracted doorway wavefront's listener-room send between full fallback
	// (own_mix == 0) and body_send calibration (own_mix == 1), undoing Y_0^0 via gain_path_*.
	const float path_send = path_rendered ? gain_path_fallback * (1.f - v.own_mix) + gain_path_send * v.own_mix : 0.f;
	if (g_trace)
	{
		for (int i = 0; i < kFrame; ++i)
		{
			const float s = direct_unscaled[i] * direct_send + (path_send > 0.f ? v.path_out[0][i] * path_send : 0.f);
			v.scratch[i] = s;
			w.bus.send[i] += s;
		}
		v.trace[3] = Energy(v.scratch);
	}
	else
	{
		if (direct_send > 0.f)
			Accumulate(w.bus.send, direct_unscaled, direct_send);
		if (path_send > 0.f)
			Accumulate(w.bus.send, v.path_out[0], path_send);
	}
}

// One emitter's reflections for the frame, into the worker's mixer: its voices' input, or silence while its tail
// rings out. Audio threads, each emitter on one.
void RenderEmitter(ReflectionSlot& e, Worker& w)
{
	e.traced_out = 0.f;
	if (!e.sim)
		return;
	const bool active = e.Active();
	if (!active) // silent: its response is heard by no one until it plays again (re-trace order)
		e.sim->loudness.store(0.f, std::memory_order_relaxed);
	std::lock_guard<std::mutex> guard(e.sim->lock); // the simulation thread takes it before it releases the source
	// An idle prepared emitter consumes each publication too, so its first speech does not
	// crossfade from the old room's IR.
	if (!active && e.response_consumed == e.sim->response_published)
		return;
	IPLSimulationOutputs outputs{};
	if (e.sim->source && e.sim->reflections_ready.load())
		outputs.reflections = e.sim->reflections;
	if (outputs.reflections.ir)
	{
		PrepareOwnReflections(outputs.reflections);
		float* in_data = e.input;
		float* ambi[kMaxAmbisonicChannels];
		for (int c = 0; c < g_channels; ++c)
			ambi[c] = w.bus.ambi_tmp[c];
		IPLAudioBuffer in{ 1, kFrame, &in_data };
		IPLAudioBuffer out{ g_channels, kFrame, ambi };
		if (!active)
		{
			// Its tail has fully drained and input is silent. Prime the existing effect once
			// per publication; no audible buffer, reset, new source or active-voice budget.
			api.iplReflectionEffectApply(e.effect, &outputs.reflections, &in, &out, nullptr);
			e.response_consumed = e.sim->response_published;
			++g_stats.idle_prepared;
			return;
		}
		if (g_trace) // a copy without the mixer, for its energy alone
		{
			api.iplReflectionEffectApply(e.effect, &outputs.reflections, &in, &out, nullptr);
			e.traced_out = Energy(ambi[0]);
			for (int c = 0; c < g_channels; ++c)
				Accumulate(w.bus.ambi[c], ambi[c], 1.f);
		}
		else
			api.iplReflectionEffectApply(e.effect, &outputs.reflections, &in, &out, w.mixer);
		w.mixed = true;
		e.response_consumed = e.sim->response_published;
		++w.own;
	}
	e.life.Advance(e.fed);
	e.fed = false;
	e.level *= 0.98f;
	e.sim->loudness.store(e.level, std::memory_order_relaxed);
	std::fill(e.input, e.input + kFrame, 0.f);
}

bool TailDone(const Voice& v)
{
	// Reflections ring out in the emitter and the room reverb by themselves: a voice is free once its effects have
	// drained, or a firefight fills the pool.
	if (v.kind == Kind::Muted)
		return !v.target;
	// A world voice also until what it emitted has travelled to the listener.
	return !v.target && v.tail_frames * kFrame > g_bus_count * kFrame + int(v.delay_tail);
}

// The room reverb: the response at the listener, fed by every voice without its own reflections.
void RenderRoom()
{
	const std::shared_ptr<SimShared> room = std::atomic_load(&g_room_sim); // replaced on a level change
	if (!g_room_reflection || !room || !Cfg().reflections)
		return;
	std::lock_guard<std::mutex> guard(room->lock); // see RenderWorld
	IPLSimulationOutputs outputs{};
	if (room->source && room->reflections_ready)
		outputs.reflections = room->reflections; // copied after the run
	float in_peak = 0.f;
	for (int i = 0; i < kFrame; ++i)
		in_peak = std::max(in_peak, std::abs(g_bus.send[i]));
	g_stats.room_in.store(std::max(g_stats.room_in.load(), in_peak));
	if (!outputs.reflections.ir)
	{
		++g_stats.room_missing;
		DumpRoom(g_bus.send, nullptr);
		return;
	}
	float room_in[kFrame];
	std::copy(g_bus.send, g_bus.send + kFrame, room_in);
	g_stats.room_rt.store(outputs.reflections.reverbTimes[1], std::memory_order_relaxed);
	AtomicMax(g_rt_peak,
		std::max({ outputs.reflections.reverbTimes[0], outputs.reflections.reverbTimes[1], outputs.reflections.reverbTimes[2] }));
	PrepareReflections(outputs.reflections);
	// Voices already carry reflections_gain in gain_send (SteamAudioGains::ComputeFlat/ComputeWorld).
	float* ambi[kMaxAmbisonicChannels];
	for (int c = 0; c < g_channels; ++c)
		ambi[c] = g_bus.ambi_tmp[c];
	float* send = g_bus.send;
	IPLAudioBuffer in{ 1, kFrame, &send };
	IPLAudioBuffer out{ g_channels, kFrame, ambi };
	api.iplReflectionEffectApply(g_room_reflection, &outputs.reflections, &in, &out, nullptr);
	for (int c = 0; c < g_channels; ++c)
		Accumulate(g_bus.ambi[c], g_bus.ambi_tmp[c], 1.f);
	float out_peak = 0.f;
	for (int i = 0; i < kFrame; ++i)
		out_peak = std::max(out_peak, std::abs(g_bus.ambi_tmp[0][i]));
	g_stats.room_out.store(std::max(g_stats.room_out.load(), out_peak));
	if (g_trace)
		g_stats.room_energy.store(Energy(g_bus.ambi_tmp[0]));
	DumpRoom(room_in, g_bus.ambi_tmp[0]);
}

void ClearBus(Bus& bus)
{
	std::fill(bus.l, bus.l + kFrame, 0.f);
	std::fill(bus.r, bus.r + kFrame, 0.f);
	std::fill(bus.send, bus.send + kFrame, 0.f);
	for (auto& c : bus.ambi)
		std::fill(c, c + kFrame, 0.f);
	for (auto& c : bus.paths)
		std::fill(c, c + kFrame, 0.f);
}
u64 g_work_generation = 0;
int g_work_pending = 0;
int g_work_active = 1; // the workers of the current phase, the audio thread included
std::atomic<size_t> g_next_voice{ 0 };
IPLCoordinateSpace3 g_work_listener{};

// CPU time excludes periods when the OS deschedules or blocks this thread.
double CurrentThreadCpuMs()
{
	FILETIME created, exited, kernel, user;
	if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user))
		return -1.0;
	const auto ticks = [](const FILETIME& t)
	{
		return (u64(t.dwHighDateTime) << 32) | t.dwLowDateTime;
	};
	return double(ticks(kernel) + ticks(user)) * 0.0001;
}

void RenderVoices(Worker& w)
{
	for (size_t i; (i = g_next_voice.fetch_add(1, std::memory_order_relaxed)) < g_voices.size();)
	{
		Voice* v = g_voices[i];
		const double cpu_begin = Cfg().stats ? CurrentThreadCpuMs() : 0.0;
		const Clock::time_point begin = Clock::now();
		v->UseFrame(w.voice_frame);
		if (v->kind == Kind::World && v->sim)
			RenderWorld(*v, g_work_listener, w), ++w.world;
		else if (v->kind == Kind::Muted)
			continue;
		else
			RenderFlat(*v, w), ++(v->kind == Kind::Body ? w.body : w.dry);
		const float elapsed = MsSince(begin);
		AtomicMax(g_stats.voice_max, elapsed);
		if (Cfg().stats && elapsed > 8.f)
			Msg("[STEAM-AUDIO] slow voice wall_ms=%.3f cpu_ms=%.3f mxcsr=%x name=%s", elapsed, CurrentThreadCpuMs() - cpu_begin,
				_mm_getcsr(), v->name.c_str());
	}
}

// Phase 2: the emitters, each on one worker, after every voice has fed them.
std::atomic<int> g_next_emitter{ 0 };
void RenderEmitters(Worker& w)
{
	for (int i; (i = g_next_emitter.fetch_add(1, std::memory_order_relaxed)) < kReflectionPool;)
	{
		const Clock::time_point begin = Clock::now();
		RenderEmitter(g_reflection_slots[i], w);
		AtomicMax(g_stats.emitter_max, MsSince(begin));
	}
}

int g_work_phase = 0; // 0 the voices, 1 the emitters
void RunPhase(Worker& w)
{
	if (g_work_phase == 0)
		RenderVoices(w);
	else
		RenderEmitters(w);
}

// Every voice of the frame, on the audio thread and the helpers. Called with g_voices_mutex held, which keeps the
// voice list still while they read it.
void RunParallel(int phase)
{
	const int active = std::clamp(Cfg().workers, 1, kWorkers);
	if (active == 1)
	{
		g_work_phase = phase; // the helpers are idle: the last phase waited for them
		RunPhase(g_workers[0]);
		return;
	}
	{
		std::lock_guard<std::mutex> guard(g_work_mutex);
		g_work_phase = phase;
		g_work_active = active;
		++g_work_generation;
		g_work_pending = active - 1;
	}
	for (int i = 1; i < active; ++i)
		g_work_start[i - 1].notify_one();
	RunPhase(g_workers[0]);
	std::unique_lock<std::mutex> lock(g_work_mutex);
	g_work_done.wait(lock, [] { return g_work_pending == 0; });
}

// The voices, then the emitters they fed.
void RenderVoicesParallel(const IPLCoordinateSpace3& listener)
{
	g_work_listener = listener;
	g_next_voice.store(0, std::memory_order_relaxed);
	g_next_emitter.store(0, std::memory_order_relaxed);
	for (Worker& w : g_workers)
	{
		ClearBus(w.bus);
		w.mixed = false;
		w.world = w.body = w.dry = w.own = 0;
	}
	RunParallel(0);
	RunParallel(1);
}

// Fills one bus buffer. Called with g_voices_mutex held.
void RenderBusBuffer(ALuint buffer, int frame_index)
{
	UpdateDump(Cfg().dump);
	const Clock::time_point start = Clock::now();
	const double cpu_begin = Cfg().stats ? CurrentThreadCpuMs() : -1.0;
	IPLCoordinateSpace3 listener;
	{
		std::lock_guard<std::mutex> guard(g_listener_mutex);
		listener = g_listener;
	}
	static float pcm[kFrame * 2];
	if (frame_index % 4 == 0)
		AssignReflections();
	const float t_assign = MsSince(start);
	RenderVoicesParallel(listener);
	const float t_voices = MsSince(start);
	// Sum the workers: their dry mix, the room reverb's input, and their own reflections through their mixers.
	ClearBus(g_bus);
	int world = 0;
	int body = 0;
	int dry = 0;
	int own = 0;
	float emitters_energy = 0.f;
	for (Worker& w : g_workers)
	{
		Accumulate(g_bus.l, w.bus.l, 1.f);
		Accumulate(g_bus.r, w.bus.r, 1.f);
		Accumulate(g_bus.send, w.bus.send, 1.f);
		for (int c = 0; c < g_channels; ++c)
		{
			Accumulate(g_bus.ambi[c], w.bus.ambi[c], 1.f);
			Accumulate(g_bus.paths[c], w.bus.paths[c], 1.f);
		}
		if (w.mixer && w.mixed)
		{
			float* ambi[kMaxAmbisonicChannels];
			for (int c = 0; c < g_channels; ++c)
				ambi[c] = g_bus.ambi_tmp[c];
			IPLReflectionEffectParams mp{};
			mp.type = IPL_REFLECTIONEFFECTTYPE_CONVOLUTION;
			mp.numChannels = g_channels;
			IPLAudioBuffer out{ g_channels, kFrame, ambi };
			api.iplReflectionMixerApply(w.mixer, &mp, &out);
			for (int c = 0; c < g_channels; ++c)
				Accumulate(g_bus.ambi[c], g_bus.ambi_tmp[c], 1.f);
			if (g_trace)
				emitters_energy += Energy(g_bus.ambi_tmp[0]);
		}
		world += w.world, body += w.body, dry += w.dry, own += w.own;
	}
	const float t_mixers = MsSince(start);
	RenderRoom();
	const float t_room = MsSince(start);
	if (g_trace)
	{
		const std::shared_ptr<SimShared> room = std::atomic_load(&g_room_sim);
		const float room_energy = g_stats.room_energy.exchange(0.f);
		// Where the listener is, about once a second: to place a moment of the trace in the level.
		if (frame_index % (kRate / kFrame) == 0)
		{
			const Fvector at = FromSteam(listener.origin);
			fprintf(g_trace, "# listener %d %.2f %.2f %.2f indoor=%.2f\n", frame_index, at.x, at.y, at.z, g_listener_indoor.load());
		}
		for (Voice* v : g_voices)
			if (v->kind == Kind::World && v->sim && v->rendering)
			{
				IPLVector3 at;
				{
					std::lock_guard<std::mutex> guard(v->sim->lock);
					at = v->position;
				}
				const ReflectionSlot* e = v->reflection_slot >= 0 ? &g_reflection_slots[v->reflection_slot] : nullptr;
				// How old its emitter's response is, and how far the voice and the listener are from where it was traced.
				float age = -1.f, moved = -1.f, listener_moved = -1.f;
				if (e && e->sim)
				{
					std::lock_guard<std::mutex> guard(e->sim->lock);
					if (e->sim->simulated)
						age = MsSince(e->sim->simulated_time), moved = Distance(at, e->sim->simulated_at),
						listener_moved = Distance(listener.origin, e->sim->simulated_listener);
				}
				fprintf(g_trace, "%d %s %.2f %.3f %.3f %.3f | %.3g %.3g %.3g %.3g | %.3g %.3g %d | %.3g %d %d %.3g %.0f %.1f %.1f\n", frame_index, v->name.c_str(),
					Distance(at, listener.origin), v->smooth.occlusion, v->path_mix, v->own_mix, v->trace[0], v->trace[1], v->trace[2],
					v->trace[3], emitters_energy, room_energy, int(room && room->simulated_baked), v->trace[4], v->reflection_slot,
					int(e && e->sim && e->sim->reflections_ready.load()), e ? e->traced_out : 0.f, age, moved, listener_moved);
			}
	}
	{
		float* ambi[kMaxAmbisonicChannels];
		for (int c = 0; c < g_channels; ++c)
			ambi[c] = g_bus.ambi[c];
		float* decoded[2] = { g_bus.decoded[0], g_bus.decoded[1] };
		IPLAmbisonicsDecodeEffectParams dp{};
		dp.order = g_order;
		dp.hrtf = g_workers[0].hrtf; // the audio thread's: its voices are done
		dp.orientation = listener;
		dp.binaural = IPL_TRUE;
		IPLAudioBuffer in{ g_channels, kFrame, ambi };
		IPLAudioBuffer out{ 2, kFrame, decoded };
		api.iplAmbisonicsDecodeEffectApply(g_decode, &dp, &in, &out);
		Accumulate(g_bus.l, g_bus.decoded[0], 1.f);
		Accumulate(g_bus.r, g_bus.decoded[1], 1.f);
		if (g_path_decode_ready)
		{
			for (int c = 0; c < g_channels; ++c)
				ambi[c] = g_bus.paths[c];
			g_path_decoder.Apply(api, listener, in, out);
			Accumulate(g_bus.l, g_bus.decoded[0], 1.f);
			Accumulate(g_bus.r, g_bus.decoded[1], 1.f);
		}
	}
	// Float, like the engine's own sources after OpenAL's mixing: a burst over full scale reaches OpenAL's output
	// limiter, the one every stock sound goes through, instead of being clamped here first.
	for (int i = 0; i < kFrame; ++i)
		pcm[i * 2] = g_bus.l[i], pcm[i * 2 + 1] = g_bus.r[i];
	alBufferData(buffer, AL_FORMAT_STEREO_FLOAT32, pcm, sizeof(pcm), kRate);
	if (g_dump)
		fwrite(pcm, sizeof(pcm), 1, g_dump);
	const float ms = MsSince(start);
	AtomicMax(g_stats.stage_max[0], t_assign);
	AtomicMax(g_stats.stage_max[1], t_voices - t_assign);
	AtomicMax(g_stats.stage_max[2], t_mixers - t_voices);
	AtomicMax(g_stats.stage_max[3], t_room - t_mixers);
	AtomicMax(g_stats.stage_max[4], ms - t_room);
	++g_stats.frames;
	AtomicAdd(g_stats.audio_ms, ms);
	AtomicMax(g_stats.audio_max_ms, ms);
	if (Cfg().stats && ms > 15.f)
		Msg("[STEAM-AUDIO] slow callback frame=%d wall_ms=%.3f mixer_thread_cpu_ms=%.3f dump=%d", frame_index, ms,
			cpu_begin >= 0.0 ? CurrentThreadCpuMs() - cpu_begin : -1.0, int(g_dump != nullptr));
	g_stats.world = world, g_stats.body = body, g_stats.dry = dry, g_stats.own = own;
}
} // namespace

void UpdateDump(int wanted)
{
	if (wanted == g_dump_id)
		return;
	if (g_dump)
		fclose(g_dump), g_dump = nullptr;
	if (g_room_dump)
		fclose(g_room_dump), g_room_dump = nullptr;
	if (g_trace)
		fclose(g_trace), g_trace = nullptr;
	g_dump_id = wanted;
	if (wanted > 0)
	{
		string_path name, path;
		xr_sprintf(name, "steam_audio_dump_%d.raw", wanted);
		FS.update_path(path, "$app_data_root$", name);
		g_dump = fopen(path, "wb");
		xr_sprintf(name, "steam_audio_room_%d.raw", wanted);
		FS.update_path(path, "$app_data_root$", name);
		g_room_dump = fopen(path, "wb");
		xr_sprintf(name, "steam_audio_trace_%d.txt", wanted);
		FS.update_path(path, "$app_data_root$", name);
		g_trace = fopen(path, "w");
		if (g_trace)
			fprintf(g_trace,
				"# frame voice dist occlusion path_mix own_mix | direct path own send | "
				"emitters room room_baked | input emitter_slot emitter_ready emitter_out response_age_ms moved_since_trace listener_moved\n");
	}
}

bool CreateWorkerHRTFs(IPLAudioSettings& audio, IPLHRTFSettings& settings)
{
	for (Worker& w : g_workers)
		if (IPL_STATUS_SUCCESS != api.iplHRTFCreate(g_context, &audio, &settings, &w.hrtf))
			return false;
	return true;
}

// Leaves its emitter, which lingers for the object's next sound. With g_voices_mutex held.
void DetachEmitter(Voice& v)
{
	if (v.reflection_slot < 0)
		return;
	ReflectionSlot& e = g_reflection_slots[v.reflection_slot];
	e.life.Detach(NowMs());
	v.reflection_slot = -1;
	v.own_mix = 0.f;
}

void RecycleVoice(Voice* v)
{
	DetachEmitter(*v);
	if (v->sim && g_sources.Detach(*v->sim, NowMs()))
		v->sim->released = true;
	v->Reset();
	{
		std::lock_guard<std::mutex> guard(g_pool_mutex);
		g_pool_free.push_back(v);
	}
	--g_voice_count;
}

// A world voice outlives its target while what it emitted travels to the listener (TailDone), so in a firefight the
// travelling ones would take the voices the engine's next sounds need. Keeps kFreeHeadroom voices free by fading out the
// quietest travelling ones (the far end of a sound already over) over one frame, then letting them go
// (SteamAudioSlots::SelectSteals). With g_voices_mutex held, audio thread, before the frame renders.
void StealTravelling()
{
	size_t free;
	{
		std::lock_guard<std::mutex> guard(g_pool_mutex);
		free = g_pool_free.size();
	}
	static xr_vector<SteamAudioSlots::StealCandidate> candidates; // audio thread only: keep their storage
	static std::vector<size_t> chosen;
	candidates.clear();
	for (const Voice* v : g_voices)
		candidates.push_back({ !v->target && v->kind == Kind::World && v->sim, v->steal, v->gain_direct.load() });
	SteamAudioSlots::SelectSteals(candidates.data(), candidates.size(), free, kFreeHeadroom, chosen);
	for (size_t i : chosen)
		g_voices[i]->steal = SteamAudioSlots::Steal::Fading;
}

void HelperThread(int index)
{
	// Recursive filters and convolution tails can decay into subnormal floats.
	// These are acoustically zero but can make a quiet voice much slower than a loud one.
	// Only this owned rendering thread changes mode: FTZ (bit 15), DAZ (bit 6).
	_mm_setcsr(_mm_getcsr() | (1u << 15) | (1u << 6));
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
	std::unique_lock<std::mutex> lock(g_work_mutex);
	u64 seen = g_work_generation; // a restart keeps the generation: wait for the next frame, not a stale one
	for (;;)
	{
		g_work_start[index - 1].wait(lock, [&] { return g_work_quit || (g_work_generation != seen && index < g_work_active); });
		if (g_work_quit)
			return;
		seen = g_work_generation;
		lock.unlock();
		RefreshSettings();
		RunPhase(g_workers[index]);
		lock.lock();
		if (--g_work_pending == 0)
			g_work_done.notify_one();
	}
}

// The voices the sound thread started since the last frame, into the mix. A gunshot or explosion joins its object's
// emitter at once (if the object sounded lately its response is ready and the bang goes into it), any other sound its
// object's ready one (JoinReadyEmitter). Audio thread, with g_voices_mutex held.
void TakeIncoming()
{
	static xr_vector<Voice*> incoming; // audio thread only; the two lists trade storage instead of allocating
	{
		std::lock_guard<std::mutex> guard(g_incoming_mutex);
		incoming.swap(g_incoming);
	}
	for (Voice* v : incoming)
	{
		if (v->kind == Kind::World && v->sim && !v->sim->distant)
			v->loud ? AttachEmitter(*v, true) : JoinReadyEmitter(*v);
		g_voices.push_back(v);
	}
	incoming.clear();
}

// The audio thread sleeps until there is work: the bus's oldest queued buffer played out (when, it reads from the
// source's own play position), a voice handed over (TargetStart) or new warm objects.
namespace
{
std::mutex g_wake_mutex;
std::condition_variable g_wake_cv;
bool g_wake = false; // with g_wake_mutex
constexpr int kIdleMs = 100; // silent: the emitters follow the warm objects, retire and go (AssignReflections)
} // namespace

void WakeAudio()
{
	{
		std::lock_guard<std::mutex> guard(g_wake_mutex);
		g_wake = true;
	}
	g_wake_cv.notify_one();
}

void AudioThread()
{
	// Recursive filters and convolution tails can decay into subnormal floats.
	// These are acoustically zero but can make a quiet voice much slower than a loud one.
	// Only this owned rendering thread changes mode: FTZ (bit 15), DAZ (bit 6).
	_mm_setcsr(_mm_getcsr() | (1u << 15) | (1u << 6));
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
	int frame_index = 0;
	u32 last_warm_update = 0;
	// After the last voice goes, the bus keeps rendering until the emitters' and the room's tails have rung out (the
	// longest response, and the queue): stopping at once froze them mid-tail until the next sound.
	const int tail_frames = int(kMaxDuration * kRate / kFrame) + kBusBuffers + 1;
	int ring = 0; // frames left to render with no voice
	while (!g_quit)
	{
		bool playing = false;
		int next_buffer_us = 0;
		RefreshSettings();
		RefillStarved();
		{
			std::lock_guard<std::mutex> guard(g_voices_mutex);
			// New proximity information should not wait for the four-buffer ranking cadence.
			const u32 warm_update = g_warm_updated.load();
			if (warm_update != last_warm_update)
			{
				if (Cfg().enabled && Cfg().reflections && Cfg().full_voices > 0)
					WarmEmitters();
				last_warm_update = warm_update;
			}
			TakeIncoming();
			for (auto it = g_voices.begin(); it != g_voices.end();)
			{
				const bool stolen = (*it)->steal == SteamAudioSlots::Steal::Faded;
				if (stolen || TailDone(**it))
				{
					g_stats.stolen += stolen && !TailDone(**it);
					RecycleVoice(*it);
					it = g_voices.erase(it);
				}
				else
					++it;
			}
			StealTravelling();
			if (!g_voices.empty())
				ring = tail_frames;
			if (g_bus_source && ring > 0)
			{
				ALint processed = 0;
				alGetSourcei(g_bus_source, AL_BUFFERS_PROCESSED, &processed);
				const bool refilled = processed > 0 && !g_bus_idle;
				while (processed-- > 0)
				{
					ALuint buffer = 0;
					alSourceUnqueueBuffers(g_bus_source, 1, &buffer);
					RenderBusBuffer(buffer, frame_index++);
					alSourceQueueBuffers(g_bus_source, 1, &buffer);
					if (g_voices.empty())
						--ring;
				}
				while (g_bus_unqueued > 0)
				{
					ALuint buffer = g_bus_buffers[g_bus_count - g_bus_unqueued];
					RenderBusBuffer(buffer, frame_index++);
					alSourceQueueBuffers(g_bus_source, 1, &buffer);
					--g_bus_unqueued;
				}
				if (refilled)
				{
					// What is left to play before the queue runs dry, measured after rendering, so a slow render counts
					// (the offset counts the processed buffers still queued too). Nearly nothing: the audio threads were
					// held up; queue one more frame from now on.
					ALint done = 0, offset = 0;
					alGetSourcei(g_bus_source, AL_BUFFERS_PROCESSED, &done);
					alGetSourcei(g_bus_source, AL_SAMPLE_OFFSET, &offset);
					// A fully processed queue has no playable samples, even if OpenAL resets its offset.
					const int left = done >= g_bus_count ? 0 : std::max(g_bus_count * kFrame - int(offset), 0);
					AtomicMin(g_stats.queue_left_min, float(left) * 1000.f / kRate);
					if (left < kFrame / 4 && g_bus_count < kBusBuffers)
					{
						++g_bus_count, ++g_bus_unqueued, ++g_stats.queue_grown;
						while (g_bus_unqueued > 0)
						{
							ALuint buffer = g_bus_buffers[g_bus_count - g_bus_unqueued];
							RenderBusBuffer(buffer, frame_index++);
							alSourceQueueBuffers(g_bus_source, 1, &buffer);
							--g_bus_unqueued;
						}
					}
				}
				ALint state = 0;
				alGetSourcei(g_bus_source, AL_SOURCE_STATE, &state);
				if (state != AL_PLAYING)
				{
					// Stopped with voices playing: the queue ran dry. After an idle drain it is a normal start.
					if (state == AL_STOPPED && !g_bus_idle)
						++g_stats.bus_restarts;
					alSourcePlay(g_bus_source);
				}
				g_bus_idle = false;
				// The oldest queued buffer is played out once the play position (counted from it) passes one frame.
				ALint done = 0, offset = 0;
				alGetSourcei(g_bus_source, AL_BUFFERS_PROCESSED, &done);
				alGetSourcei(g_bus_source, AL_SAMPLE_OFFSET, &offset);
				next_buffer_us = done > 0 ? 0 : std::max(kFrame - int(offset), 0) * 1000000 / kRate;
				playing = true;
			}
			else if (g_bus_source && g_voices.empty())
			{
				g_stats.world = g_stats.body = g_stats.dry = g_stats.own = 0;
				// Silent: the emitters still follow the warm objects, retire when switched off, and go when idle.
				static Clock::time_point last_assign = Clock::now();
				if (MsSince(last_assign) >= float(kIdleMs))
					AssignReflections(), last_assign = Clock::now();
				// Nothing to play: drain, so the next voice starts with a fresh queue.
				ALint state = 0;
				alGetSourcei(g_bus_source, AL_SOURCE_STATE, &state);
				if (state == AL_STOPPED && g_bus_unqueued == 0)
				{
					alSourcei(g_bus_source, AL_BUFFER, 0);
					g_bus_count = std::clamp(Cfg().queue, 2, kBusBuffers);
					g_bus_unqueued = g_bus_count;
					g_bus_idle = true;
				}
			}
		}
		// Playing: until the oldest queued buffer is played out. Silent: kIdleMs. Either sooner for a new voice or new
		// warm objects.
		const std::chrono::microseconds wait = playing ? std::chrono::microseconds(next_buffer_us) : std::chrono::milliseconds(kIdleMs);
		std::unique_lock<std::mutex> lock(g_wake_mutex);
		g_wake_cv.wait_for(lock, wait, [] { return g_wake; });
		g_wake = false;
	}
}

// Takes an idle engine target for the bus: OpenAL Soft allows 256 sources and the engine pre-creates that many.
// Called with g_voices_mutex held, on the sound thread, outside the engine's target loops.
bool AcquireBus()
{
	if (g_bus_source)
		return true;
	CSoundRender_Target* target = SoundRender->steam_audio_borrow_target();
	if (!target)
		return false;
	g_bus_target = static_cast<CSoundRender_TargetA*>(target);
	g_bus_source = g_bus_target->pSource;
	alSourceStop(g_bus_source);
	alSourcei(g_bus_source, AL_BUFFER, 0);
	alGenBuffers(kBusBuffers, g_bus_buffers);
	alSourcei(g_bus_source, AL_SOURCE_RELATIVE, AL_TRUE);
	alSource3f(g_bus_source, AL_POSITION, 0.f, 0.f, 0.f);
	alSource3f(g_bus_source, AL_VELOCITY, 0.f, 0.f, 0.f);
	alSourcef(g_bus_source, AL_ROLLOFF_FACTOR, 0.f);
	alSourcef(g_bus_source, AL_GAIN, 1.f);
	alSourcef(g_bus_source, AL_PITCH, 1.f);
	alSourcei(g_bus_source, AL_LOOPING, AL_FALSE);
	alSource3i(g_bus_source, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, 0, AL_FILTER_NULL);
	if (alIsExtensionPresent("AL_SOFT_direct_channels"))
		alSourcei(g_bus_source, AL_DIRECT_CHANNELS_SOFT, AL_TRUE);
	g_bus_count = std::clamp(Cfg().queue, 2, kBusBuffers);
	g_bus_unqueued = g_bus_count;
	g_bus_idle = true;
	return true;
}

// Called with g_voices_mutex held.
void ReleaseBus()
{
	if (!g_bus_source)
		return;
	alSourceStop(g_bus_source);
	alSourcei(g_bus_source, AL_BUFFER, 0);
	alDeleteBuffers(kBusBuffers, g_bus_buffers);
	alSource3i(g_bus_source, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, 0, AL_FILTER_NULL);
	if (alIsExtensionPresent("AL_SOFT_direct_channels"))
		alSourcei(g_bus_source, AL_DIRECT_CHANNELS_SOFT, AL_FALSE);
	SoundRender->steam_audio_return_target(g_bus_target);
	g_bus_target = nullptr;
	g_bus_source = 0;
	g_bus_unqueued = 0;
}
} // namespace SteamAudio
