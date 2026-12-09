#ifndef SoundRender_EmitterH
#define SoundRender_EmitterH
#pragma once

#include "soundrender.h"
#include "SoundRender_Core.h"
#include "soundrender_environment.h"

// An emitter has two halves. The game half (the fields below without r.)
// is everything the game and scripts can see: the API, the clock-driven lifetime, the deferred-stop fade and the AI
// events; the game thread updates it (update). The render half (r) is audibility, targets, decode and volume
// smoothing; the audio thread updates it (render) from a copy the game publishes each frame (publish). Render code
// never reads the game half or owner_data.
class CSoundRender_Emitter : public CSound_emitter
{
	float starting_delay;
public:
	enum State
	{
		stStopped = 0,

		stStartingDelayed,
		stStartingLoopedDelayed,

		stStarting,
		stStartingLooped,

		stPlaying,
		stPlayingLooped,

		stSimulating,
		stSimulatingLooped,

		stFORCEDWORD = u32(-1)
	};

private:
	bool need_preplay_update;

public:
#ifdef DEBUG
	u32							dbg_ID;
#endif

	ref_sound_data_ptr owner_data;
	CSoundRender_Source* game_source() { return (CSoundRender_Source*)owner_data->handle; }

	float get_length_sec() const;

	// Game half. m_current_state is the lifetime: stopped, starting (delayed) or playing (looped); the game never
	// simulates, that is the render half's word for playing without a target.
	float priority_scale;
	float fade_volume;
	State m_current_state;
	CSound_params p_source;
	int iPaused;
	BOOL bMoved;
	BOOL b2D;
	bool bIntro;
	BOOL bStopping;
	float fTimeStarted; // time of "Start"
	float fTimeToStop; // time to "Stop"
	float fTimeToPropagade;
	u32 start_seq; // bumped when the game starts it, so the render half starts it the same frame
	u32 rewind_seq; // bumped by rewind
	u32 freq_seq; // bumped when the game moves fTimeToStop (set_frequency, rewind, attach_tail): a target's pitch end time
	              // (r.out_time_to_stop) older than it is dropped

	// Render half: the published copy and the audio thread's own state.
	struct Render
	{
		CSound_params p_source; // position, volumes, ranges and freq published; velocity smoothed here
		BOOL b2D = FALSE;
		bool bIntro = false;
		BOOL bMoved = FALSE;
		float priority_scale = 1.f;
		float fade_volume = 1.f;
		float fTimeStarted = 0.f;
		float fTimeToStop = 0.f;
		int iPaused = 0;
		State state = stStopped; // stStopped, stPlaying(Looped) with a target, stSimulating(Looped) without
		State game_state = stStopped; // the published lifetime
		u32 start_seq = 0, start_seen = 0;
		u32 rewind_seq = 0, rewind_seen = 0;
		u32 freq_seq = 0;
		// owner copies: the audio thread never touches ref_sound_data
		CSoundRender_Source* source = nullptr;
		CSoundRender_Source* tails[2] = {};
		esound_type s_type = st_Effect;
		int g_type = 0;
		CObject* g_object = nullptr;
		Fvector up{ 0.f, 0.f, 0.f };
		u32 bytes_total = 0;
		float length = 0.f;
		float end_pitch = 0.f; // the pitch fTimeToStop was last set with, 0 at its start
		bool dead = false; // the game ended it: the target goes, then the game deletes it
		// what the render half tells the game half, taken at the next game update (SoundRender_Core::update)
		float out_time_to_stop = 0.f;
		u32 out_time_to_stop_seq = 0;
		bool out_time_to_stop_set = false;
		bool out_volume_zero = false;
		u32 out_tail_switches = 0;
	} r;

	// Render half fields the targets and Steam Audio use under their old names.
	CSoundRender_Target* target;
	IC CSoundRender_Source* source() { return r.source; }
	float smooth_volume;
	float occluder_volume; // USER
	Fvector occluder [3];
	u32 m_stream_cursor;
	u32 m_cur_handle_cursor;
	u32 marker;

	void i_stop();

	void set_cursor(u32 p);
	u32 get_cursor(bool b_absolute) const;
	void move_cursor(int offset);

public:
	void Event_Propagade();
	void Event_ReleaseOwner();
	BOOL isPlaying(void) { return m_current_state != stStopped; }

	virtual BOOL is_2D() { return b2D; }
	virtual void switch_to_2D();
	virtual void switch_to_Intro() override;
	virtual void switch_to_3D();
	virtual void set_position(const Fvector& pos);

	virtual void set_frequency(float scale)
	{
		VERIFY(_valid(scale));
		p_source.freq = scale;

		// demonized: if the sound is short, apply pitch variation, so that stuff like music and most of speech won't be randomized
		if (get_length_sec() < 10)
			p_source.freq *= (1.f + p_source.pitch_variation);

		if (fTimeToStop != 0.f)
			fTimeToStop = SoundRender->fTimer_Value + ((get_length_sec() - (SoundRender->fTimer_Value - fTimeStarted)) / (scale * psSpeedOfSound));
		++freq_seq;
	}

	virtual void set_range(float min, float max)
	{
		VERIFY(_valid(min)&&_valid(max));
		p_source.min_distance = min;
		p_source.max_distance = max;
	}

	virtual void set_volume(float vol)
	{
		if (!_valid(vol)) vol = 0.0f;
		p_source.volume = vol;
	}

	virtual void set_priority(float p) { priority_scale = p; }
	virtual const CSound_params* get_params() { return &p_source; }

	void fill_block(void* ptr, u32 size);
	void fill_data(u8* ptr, u32 offset, u32 size);

	float priority();
	void start(ref_sound* _owner, BOOL _loop, float delay);
	void cancel(); // manager forces out of rendering
	void update(float dt); // game half: lifetime, fade, events
	void update_fade(float dt);
	void publish(); // game half -> r, with the audio thread idle
	void take_render_results(); // r.out_* -> game half, with the audio thread idle
	void render(float dt); // render half, audio thread
	BOOL update_culling(float dt);
	bool own_sound() const; // played by the listener's own body (CSound_manager_interface::set_listener_object)
	void update_environment(float dt);
	void rewind();
	virtual void stop(BOOL bDeffered);
	void pause(BOOL bVal, int id);

	virtual u32 play_time();

	CSoundRender_Emitter();
	~CSoundRender_Emitter();
};
#endif
