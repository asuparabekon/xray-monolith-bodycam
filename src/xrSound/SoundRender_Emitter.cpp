#include "stdafx.h"
#pragma hdrstop

#include "SoundRender_Emitter.h"
#include "SoundRender_Core.h"
#include "SoundRender_Source.h"
#include "SoundRender_TargetA.h"

extern u32 psSoundModel;
extern float psSoundVEffects;

void CSoundRender_Emitter::set_position(const Fvector& pos)
{
	if (game_source()->channels_num() == 1)
		p_source.update_position(pos);
	else
		p_source.position.set(0, 0, 0);

	bMoved = TRUE;
}

CSoundRender_Emitter::CSoundRender_Emitter(void)
{
#ifdef DEBUG
	static	u32			incrementalID = 0;
	dbg_ID				= ++incrementalID;
#endif
	target = NULL;
	//.	source						= NULL;
	owner_data = NULL;
	smooth_volume = 1.f;
	occluder_volume = 1.f;
	fade_volume = 1.f;
	occluder[0].set(0, 0, 0);
	occluder[1].set(0, 0, 0);
	occluder[2].set(0, 0, 0);
	m_current_state = stStopped;
	set_cursor(0);
	bMoved = TRUE;
	b2D = FALSE;
	bStopping = FALSE;
	start_seq = 0;
	rewind_seq = 0;
	freq_seq = 0;
	iPaused = 0;
	fTimeStarted = 0.0f;
	fTimeToStop = 0.0f;
	fTimeToPropagade = 0.0f;
	marker = 0xabababab;
	starting_delay = 0.f;
	priority_scale = 1.f;
	m_cur_handle_cursor = 0;
	need_preplay_update = true;
}

CSoundRender_Emitter::~CSoundRender_Emitter(void)
{
	// try to release dependencies, events, for example
	Event_ReleaseOwner();
}

//////////////////////////////////////////////////////////////////////
void CSoundRender_Emitter::Event_ReleaseOwner()
{
	PROF_EVENT("CSoundRender_Emitter::Event_ReleaseOwner", PROF_CAT(Audio));
	if (!(owner_data)) return;

	for (u32 it = 0; it < SoundRender->s_events.size(); it++)
	{
		if (owner_data == SoundRender->s_events[it].first)
		{
			SoundRender->s_events.erase(SoundRender->s_events.begin() + it);
			it --;
		}
	}
}

void CSoundRender_Emitter::Event_Propagade()
{
	PROF_EVENT("CSoundRender_Emitter::Event_Propagade", PROF_CAT(Audio));
	fTimeToPropagade += ::Random.randF(s_f_def_event_pulse - 0.030f, s_f_def_event_pulse + 0.030f);
	if (!(owner_data)) return;
	if (0 == owner_data->g_type) return;
	if (0 == owner_data->g_object)return;
	if (0 == SoundRender->Handler)return;

	VERIFY(_valid(p_source.volume));
	// Calculate range
	float clip = p_source.max_ai_distance * p_source.volume;
	float range = _min(p_source.max_ai_distance, clip);
	if (range < 0.1f) return;

	// Inform objects
	SoundRender->s_events.push_back(mk_pair(owner_data, range));
}

void CSoundRender_Emitter::switch_to_2D()
{
	b2D = TRUE;
	set_priority(100.f);
}

void CSoundRender_Emitter::switch_to_Intro()
{
	bIntro = true;
	b2D = TRUE;
	set_priority(100.f);
}

void CSoundRender_Emitter::switch_to_3D()
{
	b2D = FALSE;
}

u32 CSoundRender_Emitter::play_time()
{
	if (m_current_state == stPlaying ||
		m_current_state == stPlayingLooped ||
		m_current_state == stSimulating ||
		m_current_state == stSimulatingLooped
	)
		return iFloor((SoundRender->fTimer_Value - fTimeStarted) * 1000.0f);
	else
		return 0;
}

void CSoundRender_Emitter::set_cursor(u32 p)
{
	m_stream_cursor = p;

	// Render half: attached tails play on from the published copies; the game half swaps owner_data at its next
	// update (take_render_results).
	if (r.tails[0])
	{
		u32 bt = r.source->dwBytesTotal;
		if (m_stream_cursor >= m_cur_handle_cursor + bt)
		{
			r.source = r.tails[0];
			r.tails[0] = r.tails[1];
			r.tails[1] = nullptr;
			++r.out_tail_switches;
			m_cur_handle_cursor = get_cursor(true);

			if (target)
				((CSoundRender_TargetA*)target)->source_changed();
		}
	}
}

u32 CSoundRender_Emitter::get_cursor(bool b_absolute) const
{
	if (b_absolute)
		return m_stream_cursor;
	else
	{
		VERIFY(m_stream_cursor-m_cur_handle_cursor >=0);
		return m_stream_cursor - m_cur_handle_cursor;
	}
}

void CSoundRender_Emitter::move_cursor(int offset)
{
	set_cursor(get_cursor(true) + offset);
}
