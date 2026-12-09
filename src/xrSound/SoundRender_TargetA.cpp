#include "stdafx.h"
#pragma hdrstop

#include "soundrender_TargetA.h"
#include "soundrender_emitter.h"
#include "soundrender_source.h"
#include "steam_audio.h"

xr_vector<u8> g_target_temp_data;
xr_vector<u8> g_target_temp_data_16;

CSoundRender_TargetA::CSoundRender_TargetA(): CSoundRender_Target()
{
	cache_gain = 0.f;
	cache_pitch = 1.f;
	pSource = 0;
	Slot = u32(-1);
}

CSoundRender_TargetA::~CSoundRender_TargetA()
{
}

void CSoundRender_TargetA::SetSlot(ALuint NewSlot)
{
	Slot = NewSlot;
}

BOOL CSoundRender_TargetA::_initialize()
{
	inherited::_initialize();
	// initialize buffer
	A_CHK(alGenBuffers (sdef_target_count, pBuffers));
	alGenSources(1, &pSource);
	ALenum error = alGetError();
	if (AL_NO_ERROR == error)
	{
		A_CHK(alSourcei (pSource, AL_LOOPING, AL_FALSE));
		A_CHK(alSourcef (pSource, AL_MIN_GAIN, 0.f));
		A_CHK(alSourcef (pSource, AL_MAX_GAIN, 1.f));
		A_CHK(alSourcef (pSource, AL_GAIN, cache_gain));
		A_CHK(alSourcef (pSource, AL_PITCH, cache_pitch));
		return TRUE;
	}
	else
	{
		Msg("! sound: OpenAL: Can't create source. Error: %s.", (LPCSTR)alGetString(error));
		return FALSE;
	}
}

void CSoundRender_TargetA::_destroy()
{
	SteamAudio::TargetDestroy(this); // Steam Audio voices and mix bus (steam_audio.cpp)
	// clean up target
	if (alIsSource(pSource))
		alDeleteSources(1, &pSource);
	A_CHK(alDeleteBuffers (sdef_target_count, pBuffers));
	inherited::_destroy();
}

void CSoundRender_TargetA::_restart()
{
	_destroy();
	_initialize();
}

void CSoundRender_TargetA::start(CSoundRender_Emitter* E)
{
	inherited::start(E);

	// Calc storage
	buf_block = sdef_target_block * E->source()->m_wformat.nAvgBytesPerSec / 1000;
	g_target_temp_data.resize(buf_block);
	g_target_temp_data_16.resize(buf_block * 2);
	SteamAudio::TargetStart(this, E); // claims sounds rendered by Steam Audio (steam_audio.cpp)
}

void CSoundRender_TargetA::render()
{
	if (SteamAudio::TargetRender(this)) // rendered by Steam Audio (steam_audio.cpp)
	{
		inherited::render();
		return;
	}
	for (u32 buf_idx = 0; buf_idx < sdef_target_count; buf_idx++)
		fill_block(pBuffers[buf_idx]);

	A_CHK(alSourceQueueBuffers(pSource, sdef_target_count, pBuffers));
	if (Slot != u32(-1) && !m_pEmitter->r.bIntro)
	{
		A_CHK(alSource3i(pSource, AL_AUXILIARY_SEND_FILTER, Slot, 0, AL_FILTER_NULL));
	}
	// demonized: explicitly disable effects by sending sounds to null slot, ie. not sending
	else
	{
		A_CHK(alSource3i(pSource, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, 0, NULL));
	}
	A_CHK(alSourcePlay(pSource));

	inherited::render();
}

void CSoundRender_TargetA::stop()
{
	SteamAudio::TargetStop(this); // a Steam Audio voice plays its tail out (steam_audio.cpp)
	if (rendering)
	{
		A_CHK(alSourceStop(pSource));
		A_CHK(alSourcei (pSource, AL_BUFFER, NULL));
		A_CHK(alSourcei (pSource, AL_SOURCE_RELATIVE, TRUE));
	}
	inherited::stop();
}

void CSoundRender_TargetA::rewind()
{
	inherited::rewind();
	if (SteamAudio::TargetRewind(this)) // rendered by Steam Audio (steam_audio.cpp)
		return;

	A_CHK(alSourceStop(pSource));
	A_CHK(alSourcei (pSource, AL_BUFFER, NULL));
	for (u32 buf_idx = 0; buf_idx < sdef_target_count; buf_idx++)
		fill_block(pBuffers[buf_idx]);
	A_CHK(alSourceQueueBuffers (pSource, sdef_target_count, pBuffers));
	A_CHK(alSourcePlay (pSource));
}

void CSoundRender_TargetA::update()
{
	inherited::update();
	if (SteamAudio::TargetUpdate(this)) // rendered by Steam Audio (steam_audio.cpp)
		return;

	ALint processed;
	// Get status
	A_CHK(alGetSourcei(pSource, AL_BUFFERS_PROCESSED, &processed));

	if (processed > 0)
	{
		while (processed)
		{
			ALuint BufferID;
			A_CHK(alSourceUnqueueBuffers(pSource, 1, &BufferID));
			fill_block(BufferID);
			A_CHK(alSourceQueueBuffers(pSource, 1, &BufferID));
			--processed;
		}

		ALint state;
		A_CHK(alGetSourcei(pSource, AL_SOURCE_STATE, &state));
		if (state == AL_STOPPED)
		A_CHK(alSourcePlay(pSource));
	}
	else
	{
		// processed == 0
		// check play status -- if stopped then queue is not being filled fast enough
		ALint state;
		A_CHK(alGetSourcei(pSource, AL_SOURCE_STATE, &state));
		if (state != AL_PLAYING)
		{
			//			Log		("Queuing underrun detected.");
			A_CHK(alSourcePlay(pSource));
		}
	}
}

// A pitch change moves the end of a sound that does not loop, whoever renders it.
void CSoundRender_TargetA::update_pitch()
{
	CSoundRender_Emitter::Render& r = m_pEmitter->r;
	float pitch = r.p_source.freq;
	clamp(pitch, EPS_L, 2.f);
	pitch *= psSpeedOfSound;
	if (!fsimilar(cache_pitch, pitch))
	{
		cache_pitch = pitch;
		A_CHK(alSourcef(pSource, AL_PITCH, cache_pitch));
	}
	// The sound's own, not the target's: a target plays one sound after another.
	if (fsimilar(r.end_pitch, pitch))
		return;
	r.end_pitch = pitch;
	// The game half takes the new end at its next update (take_render_results).
	if (!r.iPaused && (r.state == CSoundRender_Emitter::stStarting || r.state == CSoundRender_Emitter::stPlaying || r.state == CSoundRender_Emitter::stSimulating))
	{
		r.fTimeToStop = SoundRender->r_timer_value + ((r.length - (SoundRender->r_timer_value - r.fTimeStarted)) / pitch);
		r.out_time_to_stop = r.fTimeToStop;
		r.out_time_to_stop_seq = r.freq_seq;
		r.out_time_to_stop_set = true;
	}
}

void CSoundRender_TargetA::fill_parameters()
{
	CSoundRender_Emitter* SE = m_pEmitter;
	VERIFY(SE);

	inherited::fill_parameters();
	update_pitch();
	if (SteamAudio::TargetFillParameters(this)) // rendered by Steam Audio (steam_audio.cpp)
		return;

	// 3D params
	VERIFY2(m_pEmitter, SE->source()->file_name());
	A_CHK(alSourcef (pSource, AL_REFERENCE_DISTANCE, m_pEmitter->r.p_source.min_distance));

	VERIFY2(m_pEmitter, SE->source()->file_name());
	A_CHK(alSourcef (pSource, AL_MAX_DISTANCE, m_pEmitter->r.p_source.max_distance));

	VERIFY2(m_pEmitter, SE->source()->file_name ());
	A_CHK(alSource3f(pSource, AL_POSITION, m_pEmitter->r.p_source.position.x,m_pEmitter->r.p_source.position.y,-m_pEmitter->
		p_source.position.z));

	VERIFY2(m_pEmitter, SE->source()->file_name());
	A_CHK(alSource3f(pSource, AL_VELOCITY, m_pEmitter->r.p_source.velocity.x, m_pEmitter->r.p_source.velocity.y, -m_pEmitter->r.p_source.velocity.z));

	VERIFY2(m_pEmitter, SE->source()->file_name());
	A_CHK(alSourcei (pSource, AL_SOURCE_RELATIVE, m_pEmitter->r.b2D));

	A_CHK(alSourcef (pSource, AL_ROLLOFF_FACTOR, psSoundRolloff));

	VERIFY2(m_pEmitter, SE->source()->file_name());
	float _gain = m_pEmitter->smooth_volume;
	clamp(_gain, EPS_S, 1.f);
	if (!fsimilar(_gain, cache_gain, 0.01f))
	{
		cache_gain = _gain;
		A_CHK(alSourcef (pSource, AL_GAIN, _gain));
	}

	VERIFY2(m_pEmitter, SE->source()->file_name());
}

void CSoundRender_TargetA::fill_block(ALuint BufferID)
{
	R_ASSERT(m_pEmitter);
	ALuint format = (m_pEmitter->source()->m_wformat.nChannels == 1) ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16;
	if (format == AL_FORMAT_MONO16)
	{
		m_pEmitter->fill_block(&g_target_temp_data.front(), g_target_temp_data.size());
		SteamAudio::TargetBlock(this, &g_target_temp_data.front(), g_target_temp_data.size()); // a copy for the reverb (steam_audio.cpp)
		A_CHK(alBufferData(BufferID, format, &g_target_temp_data.front(), g_target_temp_data.size(), m_pEmitter->source()->m_wformat.nSamplesPerSec));
	}
	else
	{
		m_pEmitter->fill_block(&g_target_temp_data_16.front(), g_target_temp_data_16.size());
		SteamAudio::TargetBlock(
			this, &g_target_temp_data_16.front(), g_target_temp_data_16.size()); // a copy for the reverb (steam_audio.cpp)
		A_CHK(alBufferData(BufferID, format, &g_target_temp_data_16.front(), g_target_temp_data_16.size(), m_pEmitter->source()->m_wformat.nSamplesPerSec));
	}
}

void CSoundRender_TargetA::source_changed()
{
	dettach();
	attach();
}
