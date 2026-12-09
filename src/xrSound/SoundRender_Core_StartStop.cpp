#include "stdafx.h"
#pragma hdrstop

#include "SoundRender_Core.h"
#include "SoundRender_Emitter.h"
#include "SoundRender_Target.h"
#include "SoundRender_Source.h"

void CSoundRender_Core::i_start(CSoundRender_Emitter* E)
{
	R_ASSERT(E);

	// Search lowest-priority target
	float Ptest = E->priority();
	float Ptarget = flt_max;
	CSoundRender_Target* T = 0;
	for (u32 it = 0; it < s_targets.size(); it++)
	{
		CSoundRender_Target* Ttest = s_targets[it];
		if (Ttest->priority < Ptarget)
		{
			T = Ttest;
			Ptarget = Ttest->priority;
		}
	}

	// Stop currently playing
	if (T->get_emitter())
		T->get_emitter()->cancel();

	// Associate
	E->target = T;
	E->target->start(E);
	T->priority = Ptest;
	
	//v2v3v4 in
	if (E->target->get_emitter())
	{
		float dist = SoundRender->render_listener_position().distance_to(E->target->get_emitter()->r.p_source.position);
		if (dist > E->target->get_emitter()->r.p_source.max_distance && !E->target->get_emitter()->r.b2D)
			E->target->get_emitter()->cancel();
	}
	//v2v3v4 out
}

void CSoundRender_Core::i_stop(CSoundRender_Emitter* E)
{
	// Msg					("- %10s : %3d[%1.4f] : %s","i_stop",E->dbg_ID,E->priority(),E->source->fname);
	R_ASSERT(E);
	R_ASSERT(E == E->target->get_emitter());
	E->target->stop();
	E->target = NULL;
}

void CSoundRender_Core::i_rewind(CSoundRender_Emitter* E)
{
	// Msg					("- %10s : %3d[%1.4f] : %s","i_rewind",E->dbg_ID,E->priority(),E->source->fname);
	R_ASSERT(E);
	R_ASSERT(E == E->target->get_emitter());
	E->target->rewind();
}

CSoundRender_Target* CSoundRender_Core::steam_audio_borrow_target()
{
	// The Steam Audio mix bus plays through one idle target's OpenAL source (steam_audio.cpp).
	for (auto it = s_targets.rbegin(); it != s_targets.rend(); ++it)
	{
		CSoundRender_Target* T = *it;
		if (!T->get_emitter() && s_targets.size() > 1)
		{
			s_targets.erase(std::next(it).base());
			return T;
		}
	}
	return nullptr;
}

void CSoundRender_Core::steam_audio_return_target(CSoundRender_Target* T)
{
	T->priority = -1;
	s_targets.push_back(T);
}

BOOL CSoundRender_Core::i_allow_play(CSoundRender_Emitter* E)
{
	// Search available target
	float Ptest = E->priority();
	for (u32 it = 0; it < s_targets.size(); it++)
	{
		CSoundRender_Target* T = s_targets[it];
		if (T->priority < Ptest) return TRUE;
	}
	return FALSE;
}
