#include "stdafx.h"
#pragma hdrstop

#include "SoundRender_Core.h"
#include "SoundRender_Emitter.h"
#include "SoundRender_Source.h"

void CSoundRender_Emitter::start(ref_sound* _owner, BOOL _loop, float delay)
{
	PROF_EVENT("CSoundRender_Emitter::start", PROF_CAT(Audio));
	starting_delay = delay;

	VERIFY(_owner);
	owner_data = _owner->_p;
	VERIFY(owner_data);
	//	source					= (CSoundRender_Source*)owner_data->handle;
	p_source.position.set(0, 0, 0);
	p_source.min_distance = game_source()->m_fMinDist; // DS3D_DEFAULTMINDISTANCE;
    p_source.max_distance = game_source()->m_fMaxDist * psSoundMaxDistanceMultiplier; // 300.f;
	p_source.base_volume = game_source()->m_fBaseVolume; // 1.f
	p_source.volume = 1.f; // 1.f
	set_frequency(1.f);
    p_source.max_ai_distance = SoundRender->ai_range(owner_data->g_type, game_source()->m_fMaxAIDist * psSoundMaxAIDistanceMultiplier); // 300.f;

	if (fis_zero(delay, EPS_L))
	{
		m_current_state = _loop ? stStartingLooped : stStarting;
	}
	else
	{
		m_current_state = _loop ? stStartingLoopedDelayed : stStartingDelayed;
		fTimeToPropagade = SoundRender->Timer.GetElapsed_sec();
	}
	bStopping = FALSE;
}

// Game half: the sound is over for the game at once; the render half stops its target at its next update.
void CSoundRender_Emitter::i_stop()
{
	if (owner_data)
	{
		Event_ReleaseOwner();
		VERIFY(this==owner_data->feedback);
		owner_data->feedback = NULL;
		owner_data = NULL;
	}
	m_current_state = stStopped;
}

void CSoundRender_Emitter::stop(BOOL bDeffered)
{
	if (bDeffered) bStopping = TRUE;
	else i_stop();
}

void CSoundRender_Emitter::rewind()
{
	bStopping = FALSE;

	float fTime = SoundRender->Timer.GetElapsed_sec();
	float fDiff = fTime - fTimeStarted;
	fTimeStarted += fDiff;
	fTimeToStop += fDiff;
	fTimeToPropagade = fTime;

	++rewind_seq; // the render half moves the cursor back: the decode state is its own (render)
	++freq_seq;
}

void CSoundRender_Emitter::pause(BOOL bVal, int id)
{
	if (bVal)
	{
		if (0 == iPaused) iPaused = id;
	}
	else
	{
		if (id == iPaused)iPaused = 0;
	}
}

void CSoundRender_Emitter::cancel()
{
	// Msg		("- %10s : %3d[%1.4f] : %s","cancel",dbg_ID,priority(),source->fname);
	switch (r.state)
	{
	case stPlaying:
		// switch to: SIMULATE
		r.state = stSimulating; // switch state
		SoundRender->i_stop(this);
		break;
	case stPlayingLooped:
		// switch to: SIMULATE
		r.state = stSimulatingLooped; // switch state
		SoundRender->i_stop(this);
		break;
	default:
		FATAL("Non playing ref_sound forced out of render queue");
		break;
	}
}
