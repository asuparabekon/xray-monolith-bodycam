#include "stdafx.h"
#pragma hdrstop

#include "SoundRender_Emitter.h"
#include "SoundRender_Core.h"
#include "SoundRender_Source.h"
#include "SoundRender_Target.h"
#include "steam_audio.h"

XRSOUND_API extern float psSoundCull;

inline u32 calc_cursor(const float& fTimeStarted, float& fTime, const float& fTimeTotal, const WAVEFORMATEX& wfx)
{
	if (fTime < fTimeStarted)
		fTime = fTimeStarted; // Андрюха посоветовал, ассерт что ниже вылетел из за паузы как то хитро
	R_ASSERT((fTime-fTimeStarted)>=0.0f);
	while ((fTime - fTimeStarted) > fTimeTotal) //looped
	{
		fTime -= fTimeTotal;
	}
	u32 curr_sample_num = iFloor((fTime - fTimeStarted) * wfx.nSamplesPerSec);
	return curr_sample_num * (wfx.wBitsPerSample / 8) * wfx.nChannels;
}

static float type_volume(esound_type type)
{
	return type == st_Effect ? psSoundVEffects * psSoundVFactor : psSoundVMusic * psSoundVMusicFactor;
}

// Game half, game thread: the lifetime as the clock and the API decide it. Playing and simulating are one state here;
// which of the two a playing sound is, is the render half's (render).
void CSoundRender_Emitter::update(float dt)
{
	PROF_EVENT("CSoundRender_Emitter::update", PROF_CAT(Audio));
	float fTime = SoundRender->fTimer_Value;
	float fDeltaTime = SoundRender->fTimer_Delta;

	VERIFY2(!!(owner_data) || (!(owner_data)&&(m_current_state==stStopped)), "owner");
	VERIFY2(owner_data?*(int*)(&owner_data->feedback):1, "owner");

	if (m_current_state != stStopped && !_valid(p_source.position))
	{
		// release the target, the stopped emitter gets deleted this frame
		if (target) SoundRender->i_stop(this);
		m_current_state = stStopped;
	}

	if (need_preplay_update && m_current_state < stPlaying && starting_delay == 0.f)
	{
		PROF_EVENT("Sound: distance delay", PROF_CAT(Audio));
		if (_valid(p_source.position) && !p_source.position.similar(Fvector().set(0.f, 0.f, 0.f)) && owner_data && game_source() &&
			(game_source()->channels_num() == 1 || !b2D) && !SoundRender->r_delays_world_sounds.load())
		{
			static auto CalculateSmoothSoundDelay = [](float distance, float speedOfSound, float rampStart, float rampRange)
			{
				if (distance <= rampStart)
					return 0.0f;

				float delay = distance / speedOfSound;

				float t = std::clamp((distance - rampStart) / rampRange, 0.0f, 1.0f);

				float smoothT = t * t * t * (t * (t * 6 - 15) + 10);

				return delay * smoothT;
			};

			float speedOfSound = 343.f;
			auto delay = CalculateSmoothSoundDelay(p_source.position.distance_to(SoundRender->listener_position()), speedOfSound, soundSmoothingParams::distanceBasedDelayMinDistance, 60);

			delay = std::clamp(delay, 0.f, 3.5f);

			delay *= soundSmoothingParams::distanceBasedDelayPower;
			if (delay > 0.f)
			{
				if (m_current_state == stStarting || m_current_state == stStartingLooped)
				{
					starting_delay = delay;
					m_current_state = m_current_state == stStarting ? stStartingDelayed : stStartingLoopedDelayed;
					fTimeToPropagade = fTime;
				}
				else
				{
					starting_delay += delay;
				}
				need_preplay_update = false;
			}
		}
	}
	else
	{
		need_preplay_update = false;
	}

	switch (m_current_state)
	{
	case stStopped:
		break;
	case stStartingDelayed:
	{
		PROF_EVENT("Sound: delayed start", PROF_CAT(Audio));
		if (iPaused) break;
		starting_delay -= dt;
		if (starting_delay <= 0)
			m_current_state = stStarting;
		break;
	}
	case stStarting:
		if (iPaused) break;
		fTimeStarted = fTime;
		fTimeToStop = fTime + (get_length_sec() / psSpeedOfSound);
		fTimeToPropagade = fTime;
		fade_volume = 1.f;
		update_fade(dt);
		m_current_state = stPlaying; // the render half decides between playing and simulating (render)
		++start_seq;
		break;
	case stStartingLoopedDelayed:
	{
		PROF_EVENT("Sound: delayed looped start", PROF_CAT(Audio));
		if (iPaused) break;
		starting_delay -= dt;
		if (starting_delay <= 0)
			m_current_state = stStartingLooped;
		break;
	}
	case stStartingLooped:
		if (iPaused) break;
		fTimeStarted = fTime;
		fTimeToStop = 0xffffffff;
		fTimeToPropagade = fTime;
		fade_volume = 1.f;
		update_fade(dt);
		m_current_state = stPlayingLooped;
		++start_seq;
		break;
	case stPlaying:
		if (iPaused)
		{
			fTimeStarted += fDeltaTime;
			fTimeToStop += fDeltaTime;
			fTimeToPropagade += fDeltaTime;
			break;
		}
		if (fTime >= fTimeToStop)
			m_current_state = stStopped; // the render half stops its target
		else
			update_fade(dt);
		break;
	case stPlayingLooped:
		if (iPaused)
		{
			fTimeStarted += fDeltaTime;
			fTimeToPropagade += fDeltaTime;
			break;
		}
		update_fade(dt);
		break;
	default:
		FATAL("SOUND: Invalid emitter state");
		break;
	}

	if (bStopping && fis_zero(fade_volume))
		i_stop();

	VERIFY2(!!(owner_data) || (!(owner_data)&&(m_current_state==stStopped)), "owner");
	VERIFY2(owner_data?*(int*)(owner_data->feedback):1, "owner");

	if (m_current_state != stStopped)
	{
		if (fTime >= fTimeToPropagade)
			Event_Propagade();
	}
	else if (owner_data)
	{
		VERIFY(this==owner_data->feedback);
		owner_data->feedback = 0;
		owner_data = 0;
	}
}

// The fade of update_culling, which ends a deferred stop: it moves only where update_culling moved it (a 3D sound
// beyond its range keeps its fade, so a deferred stop there waits until it is back in range).
void CSoundRender_Emitter::update_fade(float dt)
{
	if (b2D)
	{
		fade_volume += dt * 10.f * (bStopping ? -1.f : 1.f);
	}
	else
	{
		float dist = SoundRender->listener_position().distance_to(p_source.position);
		if (dist > p_source.max_distance)
			return;
		float fade_scale = bStopping || (p_source.base_volume * p_source.volume * type_volume(owner_data->s_type) < psSoundCull) ? -1.f : 1.f;
		fade_volume += dt * 10.f * fade_scale;
	}
	clamp(fade_volume, 0.f, 1.f);
}

// Game half -> render half. Game thread, audio thread idle (SoundRender_Core::update).
void CSoundRender_Emitter::publish()
{
	r.p_source.position = p_source.position;
	r.p_source.curVelocity = p_source.curVelocity;
	r.p_source.base_volume = p_source.base_volume;
	r.p_source.volume = p_source.volume;
	r.p_source.freq = p_source.freq;
	r.p_source.min_distance = p_source.min_distance;
	r.p_source.max_distance = p_source.max_distance;
	r.p_source.max_ai_distance = p_source.max_ai_distance;
	r.b2D = b2D;
	r.bIntro = bIntro;
	r.bMoved = bMoved;
	bMoved = FALSE;
	r.priority_scale = priority_scale;
	r.fade_volume = fade_volume;
	r.fTimeStarted = fTimeStarted;
	r.fTimeToStop = fTimeToStop;
	r.iPaused = iPaused;
	r.game_state = m_current_state;
	r.start_seq = start_seq;
	r.rewind_seq = rewind_seq;
	r.freq_seq = freq_seq;
	r.dead = m_current_state == stStopped;
	if (owner_data)
	{
		r.source = game_source();
		for (int i = 0; i < 2; ++i)
			r.tails[i] = owner_data->fn_attached[i].size() ? SoundRender->i_create_source(owner_data->fn_attached[i].c_str()) : nullptr;
		r.s_type = owner_data->s_type;
		r.g_type = owner_data->g_type;
		r.g_object = owner_data->g_object;
		r.up = owner_data->g_up;
		r.bytes_total = owner_data->dwBytesTotal;
		r.length = owner_data->fTimeTotal;
	}
}

// Render half -> game half: what the render update changed that the game sees. Game thread, audio thread idle.
void CSoundRender_Emitter::take_render_results()
{
	if (r.out_time_to_stop_set)
	{
		// a target's pitch end time (SoundRender_TargetA::fill_parameters), unless set_frequency, rewind or attach_tail
		// moved the end time since (freq_seq)
		if (r.out_time_to_stop_seq == freq_seq && m_current_state != stStopped)
			fTimeToStop = r.out_time_to_stop;
		r.out_time_to_stop_set = false;
	}
	if (r.out_volume_zero)
	{
		p_source.volume = 0.f; // Steam Audio dropped a recorded tail (steam_audio.cpp TargetStart)
		r.out_volume_zero = false;
	}
	// velocity is smoothed by the render half (update_environment); get_params() shows it as before
	p_source.velocity = r.p_source.velocity;
	p_source.accVelocity = r.p_source.accVelocity;
	for (; r.out_tail_switches; --r.out_tail_switches)
	{
		if (!owner_data || !owner_data->fn_attached[0].size())
			continue;
		owner_data->handle = SoundRender->i_create_source(owner_data->fn_attached[0].c_str());
		owner_data->fn_attached[0] = owner_data->fn_attached[1];
		owner_data->fn_attached[1] = "";
	}
}

// Render half, audio thread: playing with a target or simulating without one, from the published copy.
void CSoundRender_Emitter::render(float dt)
{
	PROF_EVENT("CSoundRender_Emitter::render");
	float fTime = SoundRender->r_timer_value;

	if (r.dead)
	{
		if (target)
			SoundRender->i_stop(this);
		r.state = stStopped;
		return;
	}

	if (r.rewind_seen != r.rewind_seq)
	{
		r.rewind_seen = r.rewind_seq;
		set_cursor(0);
		if (target) SoundRender->i_rewind(this);
	}

	const bool looped = r.game_state == stPlayingLooped;
	if (r.game_state != stPlaying && !looped)
		return; // starting, or waiting out its delay

	if (r.start_seen != r.start_seq)
	{
		r.start_seen = r.start_seq;
		r.end_pitch = 0.f;
		occluder_volume = own_sound() ? 1.f : SoundRender->get_occlusion(r.p_source.position, .2f, occluder);
		smooth_volume = r.p_source.base_volume * r.p_source.volume * type_volume(r.s_type) * (r.b2D ? 1.f : occluder_volume);
		if (update_culling(dt))
		{
			r.state = looped ? stPlayingLooped : stPlaying;
			set_cursor(0);
			SoundRender->i_start(this);
		}
		else
			r.state = looped ? stSimulatingLooped : stSimulating;
		return;
	}

	switch (r.state)
	{
	case stPlaying:
	case stPlayingLooped:
		if (r.iPaused)
		{
			if (target)
			{
				SoundRender->i_stop(this);
				r.state = looped ? stSimulatingLooped : stSimulating;
			}
			break;
		}
		if (!update_culling(dt))
		{
			r.state = looped ? stSimulatingLooped : stSimulating; // switch state
			SoundRender->i_stop(this);
		}
		else
		{
			update_environment(dt);
		}
		break;
	case stSimulating:
	{
		if (r.iPaused)
			break;
		u32 ptr = calc_cursor(r.fTimeStarted, fTime, r.length, source()->m_wformat);
		set_cursor(ptr);
		if (update_culling(dt))
		{
			r.state = stPlaying;
			SoundRender->i_start(this);
		}
		break;
	}
	case stSimulatingLooped:
		if (r.iPaused)
			break;
		if (update_culling(dt))
		{
			r.state = stPlayingLooped; // switch state
			u32 ptr = calc_cursor(r.fTimeStarted, fTime, r.length, source()->m_wformat);
			set_cursor(ptr);
			SoundRender->i_start(this);
		}
		break;
	default:
		break;
	}
}

IC void volume_lerp(float& c, float t, float s, float dt)
{
	float diff = t - c;
	float diff_a = _abs(diff);
	if (diff_a < EPS_S) return;
	float mot = s * dt;
	if (mot > diff_a) mot = diff_a;
	c += (diff / diff_a) * mot;
}

#include "..\xrServerEntities\ai_sounds.h"

bool CSoundRender_Emitter::own_sound() const
{
	return r.g_object && r.g_object == SoundRender->listener_object.load(std::memory_order_relaxed);
}

// Render half: audibility. The fade comes from the game half (update_fade).
BOOL CSoundRender_Emitter::update_culling(float dt)
{
	PROF_EVENT("CSoundRender_Emitter::update_culling", PROF_CAT(Audio));
	float volume_att = 1.f;

	if (r.b2D)
	{
		occluder_volume = 1.f;
		volume_att = r.p_source.volume;
	}
	else
	{
		// Check range
		float dist = SoundRender->render_listener_position().distance_to(r.p_source.position);
		if (dist > r.p_source.max_distance)
		{
			smooth_volume = 0;
			return FALSE;
		}

		// Calc attenuated volume
		//LostAlphaRus in
		float min_max = r.p_source.max_distance - r.p_source.min_distance;
		volume_att = (r.p_source.max_distance - dist) / min_max;
		clamp(volume_att, 0.f, r.p_source.volume);
		//LostAlphaRus out

		//v2v3v4 in
		if (dist > r.p_source.max_distance)
			volume_att -= 0.1f;
		//v2v3v4 out

		// Update occlusion
		const bool steam_audio = SteamAudio::Owns(this); // Steam Audio occludes it (steam_audio.cpp)
		float occ = (steam_audio || r.g_type == SOUND_TYPE_WORLD_AMBIENT || own_sound())
			? 1.0f
			: SoundRender->get_occlusion(r.p_source.position, .2f, occluder);
		volume_lerp(occluder_volume, occ, 1.f, dt);
		if (steam_audio)
			occluder_volume = 1.f;
		clamp(occluder_volume, 0.f, 1.f);
	}

	// Update smoothing
	//LostAlphaRus in
	smooth_volume = (r.p_source.base_volume * volume_att * type_volume(r.s_type) * occluder_volume * r.fade_volume);
	//LostAlphaRus out

	if (smooth_volume < psSoundCull)
		return FALSE;	// allow volume to go up

	// Here we has enought "PRIORITY" to be soundable
	// If we are playing already, return OK
	// --- else check availability of resources
	if (target)
		return TRUE;

	return SoundRender->i_allow_play(this);
}

float CSoundRender_Emitter::priority()
{
	float volume_att = 1.f;

	float dist = SoundRender->render_listener_position().distance_to(r.p_source.position);

	if (r.b2D)
	{
		volume_att = r.p_source.min_distance / (psSoundRolloff * dist);
		clamp(volume_att, 0.f, 1.f);
	}
	else
	{
		float min_max = r.p_source.max_distance - r.p_source.min_distance;
		volume_att = (r.p_source.max_distance - dist) / min_max;
		clamp(volume_att, 0.f, r.p_source.volume);
	}

	return	smooth_volume * volume_att * r.priority_scale;
}

void CSoundRender_Emitter::update_environment(float dt)
{
	if (r.bMoved) {
		r.p_source.update_velocity(dt);
	}
}
