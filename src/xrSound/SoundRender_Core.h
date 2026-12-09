#pragma once

#include "SoundRender.h"
#include "SoundRender_Environment.h"
#include "SoundRender_Cache.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

class CNotificationClient;

class CSoundRender_Core : public CSound_manager_interface
{
	volatile BOOL bLocked;
protected:
	virtual void _create_data(ref_sound_data& S, LPCSTR fName, esound_type sound_type, int game_type);
	virtual void _destroy_data(ref_sound_data& S);
	CNotificationClient* pSysNotification = nullptr;
public:
	std::atomic<bool> bPendingDefaultDeviceSwitch{false};
	std::atomic<bool> bPendingDeviceListRefresh{false};
protected:
	BOOL bListenerMoved;

	CSoundRender_Environment e_current;
	CSoundRender_Environment e_identity;
	CSoundRender_Environment* e_target_ptr;

public:
	typedef std::pair<ref_sound_data_ptr, float> event;
	xr_vector<event> s_events;
public:
	BOOL bPresent;
	BOOL bUserEnvironment;
	std::atomic<BOOL> bReady; // the audio thread clears it during a device switch
	bool m_is_supported = false; // Boolean variable to indicate presence of EFX Extension

	CTimer Timer;
	float fTimer_Value; // game half (SoundRender_Emitter.h)
	float fTimer_Delta;
	float r_timer_value = 0.f; // render half: the published copies
	float r_timer_delta = 0.f;
	sound_event* Handler;
	xr_map<int, std::pair<float, float>> s_ai_ranges; // game_type -> (min_m, max_m), written by script, read once at emitter start
protected:
	// Collider
#ifndef _EDITOR
	CDB::COLLIDER geom_DB; // game thread (get_occlusion_to, the AI event handler)
	CDB::COLLIDER geom_DB_render; // audio thread (get_occlusion, get_environment)
#endif
	CRandom render_random; // audio thread: ::Random is the game's (Event_Propagade)
	CDB::MODEL* geom_SOM;
	CDB::MODEL* geom_MODEL;
	CDB::MODEL* geom_ENV;

	// Containers
	xr_unordered_map<xr_string, CSoundRender_Source*> s_sources;
	xr_vector<CSoundRender_Emitter*> s_emitters; // game half: the live emitters
	xr_vector<CSoundRender_Emitter*> s_emitters_ended; // ended this game update: their targets go in its render, then they are deleted
	xr_vector<CSoundRender_Emitter*> r_emitters; // render half: the published list
	Fvector g_listener_position{}; // game half: where the listener was at the last update (listener_position)
	u32 s_emitters_u; // emitter update marker
	xr_vector<CSoundRender_Target*> s_targets;
	xr_vector<CSoundRender_Target*> s_targets_defer;
	u32 s_targets_pu; // parameters update
	SoundEnvironment_LIB* s_environment;
	CSoundRender_Environment s_user_environment;

	int m_iPauseCounter;
public:
	// Cache
	CSoundRender_Cache cache;
	u32 cache_bytes_per_line;

	// Audio thread. render_mutex is held by each render and by anything else
	// that touches render state (targets, OpenAL, cache, geometry); game_mutex by the game update and the API calls
	// that change the emitter list, which scripts may make from the main thread.
	std::recursive_mutex render_mutex;
	std::recursive_mutex game_mutex;
protected:
	std::thread audio_thread;
	std::mutex render_signal_mutex;
	std::condition_variable render_signal;
	bool render_pending = false; // with render_signal_mutex: published, not rendered yet
	bool render_quit = false;
	Fvector r_P{}, r_D{}, r_N{};
	float r_dt = 0.f;
public:
	// Steam Audio delays world sounds itself (SteamAudio::DelaysWorldSounds), as of the last render: the game half's
	// distance delay reads it (Steam Audio's state and settings copies are the audio thread's)
	std::atomic<bool> r_delays_world_sounds{ false };
protected:
	void audio_thread_main();
	void render_update(); // one render of the published frame, render_mutex held
	void wait_render(); // until the published frame is rendered
public:
	void start_audio_thread();
	void stop_audio_thread();

public:
	CSoundRender_Core();
	virtual ~CSoundRender_Core();

	// General
	virtual void _initialize(int stage) =0;
	virtual void _clear() =0;
	virtual void _restart();
	virtual void switch_device(LPCSTR device_name) {}
	virtual void refresh_devices() {}

	// Sound interface
	void verify_refsound(ref_sound& S);
	virtual void create(ref_sound& S, LPCSTR fName, esound_type sound_type, int game_type);
	virtual void attach_tail(ref_sound& S, LPCSTR fName);

	virtual void clone(ref_sound& S, const ref_sound& from, esound_type sound_type, int game_type);
	virtual void destroy(ref_sound& S);
	virtual void stop_emitters();
	virtual void restart_emitters();
	virtual int pause_emitters(bool val);

	virtual void play(ref_sound& S, CObject* O, u32 flags = 0, float delay = 0.f);
	virtual void play_at_pos(ref_sound& S, CObject* O, const Fvector& pos, u32 flags = 0, float delay = 0.f);
	virtual void play_no_feedback(ref_sound& S, CObject* O, u32 flags = 0, float delay = 0.f, Fvector* pos = 0,
	                              float* vol = 0, float* freq = 0, Fvector2* range = 0);
	virtual void set_master_volume(float f) =0;
	virtual void set_geometry_env(IReader* I);
	virtual void set_geometry_som(IReader* I);
	virtual void set_geometry_occ(CDB::MODEL* M);
	virtual void set_handler(sound_event* E);
	virtual void set_ai_range(int game_type, float min_m, float max_m);
	virtual void clear_ai_ranges();
	float ai_range(int game_type, float max_ai_distance) const;

	virtual void update(const Fvector& P, const Fvector& D, const Fvector& N);
	virtual void set_listener_object(const CObject* O) { listener_object = O; }
	std::atomic<const CObject*> listener_object{ nullptr }; // game thread sets it, the audio thread's culling reads it
	virtual void update_events();
	virtual void statistic(CSound_stats* dest, CSound_stats_ext* ext);

	// listener
	virtual void update_listener(const Fvector& P, const Fvector& D, const Fvector& N, float dt)=0;
	virtual const Fvector& listener_position() { return g_listener_position; }
	virtual const Fvector& render_listener_position() = 0;
	
	//  EFX listener
	virtual void set_listener(const CSoundRender_Environment& env)=0;
	virtual void get_listener(CSoundRender_Environment& env)=0;
	virtual void commit()=0;

#ifdef _EDITOR
	virtual SoundEnvironment_LIB*		get_env_library			()																{ return s_environment; }
	virtual void						refresh_env_library		();
	virtual void						set_user_env			(CSound_environment* E);
	virtual void						refresh_sources			();
    virtual void						set_environment			(u32 id, CSound_environment** dst_env);
    virtual void						set_environment_size	(CSound_environment* src_env, CSound_environment** dst_env);
#endif
public:
	CSoundRender_Source* i_create_source(LPCSTR name);
	void i_destroy_source(CSoundRender_Source* S);
	CSoundRender_Emitter* i_play(ref_sound* S, BOOL _loop, float delay);
	void i_start(CSoundRender_Emitter* E);
	void i_stop(CSoundRender_Emitter* E);
	void i_rewind(CSoundRender_Emitter* E);
	BOOL i_allow_play(CSoundRender_Emitter* E);
	virtual BOOL i_locked() { return bLocked; }
	virtual BOOL is_ready() { return bReady; }

	virtual void object_relcase(CObject* obj);
	void i_create_all_sources();

	// An idle target lent to the Steam Audio mix bus and given back (steam_audio.cpp).
	CSoundRender_Target* steam_audio_borrow_target();
	void steam_audio_return_target(CSoundRender_Target* T);
	// How many targets the engine plays sounds on: Steam Audio sizes its voice pool from it.
	u32 steam_audio_target_count() const { return u32(s_targets.size()); }

	virtual float get_occlusion_to(const Fvector& hear_pt, const Fvector& snd_pt, float dispersion = 0.2f);
	float get_occlusion(Fvector& P, float R, Fvector* occ) override;
	bool get_output_loudness(float&, float&, float&) override { return false; }
	CSoundRender_Environment* get_environment(const Fvector& P);

	void env_load();
	void env_unload();
	void env_apply();
};

extern CSoundRender_Core* SoundRender;
