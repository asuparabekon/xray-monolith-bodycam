#include "stdafx.h"
#include "../xrCore/perf_alloc.h"
#include "../xrCore/perf_slow_event.h"
#include "perf_secondary.h"
#include "bodycam_reference_projection.h"
#include "../xrCDB/frustum.h"
#include "xr_ioconsole.h"
#include "xr_input.h"
#include "../xrCore/profiler.h"

#pragma warning(disable:4995)
// mmsystem.h
#define MMNOSOUND
#define MMNOMIDI
#define MMNOAUX
#define MMNOMIXER
#define MMNOJOY
#include <mmsystem.h>
// d3dx9.h
#include <d3dx9.h>
#pragma warning(default:4995)

#include "x_ray.h"
#include "discord\discord.h"
#include "render.h"
#include "renderdoc_integration.h"
#include <chrono>

// must be defined before include of FS_impl.h
#define INCLUDE_FROM_ENGINE
#include "../xrCore/FS_impl.h"

#ifdef INGAME_EDITOR
# include "../include/editor/ide.hpp"
# include "engine_impl.hpp"
#endif // #ifdef INGAME_EDITOR

#include "xrSash.h"
#include "igame_persistent.h"
#include "shader_bus.h"

#include "CustomHUD.h"
#include "EngineThreading.h"
#include "IGame_Level.h"

#include "Rain.h"
#include "../Layers/xrRender/render_counters.h"
#include "../Layers/xrRender/svp_console.h"

#pragma comment( lib, "d3dx9.lib" )

ENGINE_API CRenderDevice Device;
ENGINE_API CLoadScreenRenderer load_screen_renderer;
namespace
{
bool perf_wait_game_present = false;
unsigned perf_postload_frames = 0;
u32 perf_postload_previous = 0;
u32 perf_postload_max = 0;
void perf_load_ready(const char* event)
{
	if (perf_capture::enabled())
		Msg("[LOAD-READY] event=%s async=%u frame=%u", event, Device.TimerAsync_MMT(), Device.dwFrame);
}
}
ENGINE_API CRenderDevice* DevicePtr = nullptr;

ENGINE_API xr_atomic_bool g_bRendering = false;
#if XRCORE_PROFILER == PROFILER_OPTICK
// Frames left in a profiler capture started by prof_capture
ENGINE_API int g_prof_capture_frames = 0;
#endif
extern ENGINE_API float psHUD_FOV;
extern float psCAM_ATTACHED_FOV;
extern ENGINE_API float psCamAttachedFOV;

BOOL g_bLoaded = FALSE;
ref_light precache_light = 0;

BOOL mt_calc_bones = TRUE;
BOOL psLua_ParallelGC = TRUE;
BOOL psLua_ParallelGC_debug = FALSE;

extern discord::Core* discord_core;
extern bool use_discord;

extern Fvector4 ps_ssfx_grass_interactive;

#ifdef ECO_RENDER
std::chrono::high_resolution_clock::time_point tlastf = std::chrono::high_resolution_clock::now(), tcurrentf = std::
	                                               chrono::high_resolution_clock::now();
std::chrono::duration<float> time_span;
ENGINE_API float refresh_rate = 0;

// The frame loop marks a frame to pace; End() waits just before Present, so frames are shown at an even interval
// (pacing the start of rendering let each frame's render time shift its Present).
extern int ps_framelimiter;
float GetMonitorRefresh();
static bool eco_pace_frame = false;
static void eco_render_wait()
{
	PROF_EVENT("Eco Render");

	if (refresh_rate == 0)
		refresh_rate = GetMonitorRefresh();

	float rr;

	if (ps_framelimiter)
		rr = 1.f / ps_framelimiter;
	else
		rr = refresh_rate;

	tcurrentf = std::chrono::high_resolution_clock::now();
	time_span = std::chrono::duration_cast<std::chrono::duration<float>>(tcurrentf - tlastf);
	while (time_span.count() < rr)
	{
		// sleep while more than 2 ms remain (a sleep can overshoot by about a millisecond), spin the rest: the same
		// present time without holding a core at full load for the whole wait
		if (rr - time_span.count() > 0.002f)
			Sleep(1);
		tcurrentf = std::chrono::high_resolution_clock::now();
		time_span = std::chrono::duration_cast<std::chrono::duration<float>>(tcurrentf - tlastf);
	}
	tlastf = std::chrono::high_resolution_clock::now();
}
#endif // ECO_RENDER


BOOL CRenderDevice::Begin()
{
	PROF_EVENT("Render: Begin", PROF_CAT(Rendering));

#ifndef DEDICATED_SERVER
	switch (m_pRender->GetDeviceState())
	{
	case IRenderDeviceRender::dsOK:
		break;

	case IRenderDeviceRender::dsLost:
		// If the device was lost, do not render until we get it back
		Sleep(33);
		return FALSE;
		break;

	case IRenderDeviceRender::dsNeedReset:
		// Check if the device is ready to be reset
		Reset();
		break;

	default:
		R_ASSERT(0);
	}

	m_pRender->Begin();

	FPU::m24r();
	g_bRendering = true;
#endif
	return TRUE;
}

void CRenderDevice::Clear()
{
	m_pRender->Clear();
}


void CRenderDevice::End(void)
{
	PROF_EVENT("Render: End", PROF_CAT(Rendering));

#ifndef DEDICATED_SERVER


#ifdef INGAME_EDITOR
    bool load_finished = false;
#endif // #ifdef INGAME_EDITOR
	if (dwPrecacheFrame)
	{
		// Finish precache once 12 frames in a row took under 25 ms: the rest only repeat finished warm-up.
		// -precache_full keeps the whole count.
		static const bool precache_full = strstr(Core.Params, "-precache_full") != nullptr;
		static CTimer precache_frame_timer;
		static u32 cheap_frames = 0;
		if (dwPrecacheFrame == dwPrecacheTotal)
			cheap_frames = 0;
		else
			cheap_frames = precache_frame_timer.GetElapsed_ms() < 25 ? cheap_frames + 1 : 0;
		precache_frame_timer.Start();
		// Stop at 6, not 1: CGamePersistent binds game_loaded() at frame 5 (loading-screen script
		// callbacks, crash saving, tutorial XML), and jumping past it skipped all of that.
		if (!precache_full && cheap_frames >= 12 && dwPrecacheFrame > 6)
			dwPrecacheFrame = 6;

		::Sound->set_master_volume(0.f);
		dwPrecacheFrame--;

		if (!dwPrecacheFrame)
		{
#ifdef INGAME_EDITOR
            load_finished = true;
#endif // #ifdef INGAME_EDITOR

			perf_load_ready("precache_frames_done");
			PERF_SCOPE("load_tail", "precache cleanup", dwFrame);
			m_pRender->updateGamma();

			if (precache_light)
			{
				precache_light->set_active(false);
				precache_light.destroy();
			}
			::Sound->set_master_volume(1.f);

			m_pRender->ResourcesDestroyNecessaryTextures();

			Msg("* [x-ray]: Handled Necessary Textures Destruction");
			{
				PERF_SCOPE("load_tail", "memory compaction", dwFrame);
				Memory.mem_compact();
			}
			perf_load_ready("precache_cleanup_done");
			//Msg("* MEMORY USAGE: %lld K", Memory.mem_usage() / 1024);
			//Msg("* End of synchronization A[%d] R[%d]", b_is_Active, b_is_Ready);

#ifdef FIND_CHUNK_BENCHMARK_ENABLE
            g_find_chunk_counter.flush();
#endif // FIND_CHUNK_BENCHMARK_ENABLE
		}
	}

	g_bRendering = false;
	// end scene
	// Present goes here, so call OA Frame end.
	if (g_SASH.IsBenchmarkRunning())
		g_SASH.DisplayFrame(Device.fTimeGlobal);
#ifdef ECO_RENDER
	if (eco_pace_frame)
	{
		eco_pace_frame = false;
		eco_render_wait();
	}
#endif
	m_pRender->End();
	if (perf_wait_game_present && !dwPrecacheFrame && !load_screen_renderer.b_registered)
	{
		perf_wait_game_present = false;
		perf_postload_frames = 60;
		perf_postload_previous = TimerAsync_MMT();
		perf_postload_max = 0;
		perf_alloc_snapshot("first_present");
		Msg("[LOAD-READY] event=first_game_present async=%u frame=%u", TimerAsync_MMT(), dwFrame);
	}
	else if (perf_postload_frames)
	{
		const u32 now = TimerAsync_MMT();
		perf_postload_max = (std::max)(perf_postload_max, now - perf_postload_previous);
		perf_postload_previous = now;
		if (!--perf_postload_frames)
			Msg("[LOAD-READY] event=postload_60_frames async=%u frame=%u max_interval_ms=%u", now, dwFrame, perf_postload_max);
	}

# ifdef INGAME_EDITOR
    if (load_finished && m_editor)
        m_editor->on_load_finished();
# endif // #ifdef INGAME_EDITOR
#endif
}

void CRenderDevice::PreCache(u32 amount, bool b_draw_loadscreen, bool b_wait_user_input)
{
#ifdef DEDICATED_SERVER
    amount = 0;
#else
	if (m_pRender->GetForceGPU_REF())
		amount = 0;
#endif

	dwPrecacheFrame = dwPrecacheTotal = amount;
	if (perf_capture::enabled())
		Msg("[LOAD-READY] event=precache_start async=%u frame=%u amount=%u", TimerAsync_MMT(), dwFrame, amount);
	if (amount && !precache_light && g_pGameLevel && g_loading_events.empty())
	{
		precache_light = ::Render->light_create();
		precache_light->set_shadow(false);
		precache_light->set_position(vCameraPosition);
		precache_light->set_color(255, 255, 255);
		precache_light->set_range(5.0f);
		precache_light->set_active(true);
	}

	if (amount && b_draw_loadscreen && !load_screen_renderer.b_registered)
	{
		load_screen_renderer.start(b_wait_user_input);
	}
}

int g_svDedicateServerUpdateReate = 100;

ENGINE_API xr_list<LOADING_EVENT> g_loading_events;

extern bool IsMainMenuActive(); //ECO_RENDER add

static HMONITOR g_StartupMonitor = NULL;

#include "MonitorList.h"

static void InitMonitor()
{
	if (g_StartupMonitor)
		return;

	HMONITOR chosen = ResolveSelectedMonitor();
	if (chosen)
	{
		MONITORINFO mi;
		mi.cbSize = sizeof(mi);
		if (GetMonitorInfoA(chosen, &mi))
		{
			g_StartupMonitor = chosen;
			return;
		}
		Msg("! vid_monitor: resolved handle is invalid, using Auto");
	}

	POINT cursorPos;
	GetCursorPos(&cursorPos);
	g_StartupMonitor = MonitorFromPoint(cursorPos, MONITOR_DEFAULTTOPRIMARY);
}

ENGINE_API void ResetStartupMonitor()
{
	g_StartupMonitor = NULL;
}

ENGINE_API void SetStartupMonitor(HMONITOR h)
{
	g_StartupMonitor = h;
}

ENGINE_API HMONITOR GetStartupMonitor()
{
	InitMonitor();
	return g_StartupMonitor;
}

void GetMonitorResolution(u32& horizontal, u32& vertical)
{
	InitMonitor();

	MONITORINFO mi;
	mi.cbSize = sizeof(mi);
	if (GetMonitorInfoA(g_StartupMonitor, &mi))
	{
		horizontal = mi.rcMonitor.right - mi.rcMonitor.left;
		vertical = mi.rcMonitor.bottom - mi.rcMonitor.top;
	}
	else
	{
		RECT desktop;
		const HWND hDesktop = GetDesktopWindow();
		GetWindowRect(hDesktop, &desktop);
		horizontal = desktop.right - desktop.left;
		vertical = desktop.bottom - desktop.top;
	}
}

void GetMonitorPosition(int& x, int& y)
{
	InitMonitor();

	MONITORINFO mi;
	mi.cbSize = sizeof(mi);
	if (GetMonitorInfoA(g_StartupMonitor, &mi))
	{
		x = mi.rcMonitor.left;
		y = mi.rcMonitor.top;
	}
	else
	{
		x = 0;
		y = 0;
	}
}

float GetMonitorRefresh()
{
	DEVMODE lpDevMode;
	memset(&lpDevMode, 0, sizeof(DEVMODE));
	lpDevMode.dmSize = sizeof(DEVMODE);
	lpDevMode.dmDriverExtra = 0;

	if (EnumDisplaySettings(NULL, ENUM_CURRENT_SETTINGS, &lpDevMode) == 0)
	{
		return 1.f / 60.f;
	}
	else
		return 1.f / lpDevMode.dmDisplayFrequency;
}

float perf_capture::secondary_ms[perf_capture::SECONDARY_COUNT] = {};

std::atomic<DWORD> g_perf_game_thread{ 0 }; // the thread running this frame's GameThread task

// Perf trace frame breakdown (bodycam_perf_main.csv): main-thread time per seqFrame entry (by class) and per
// PERF_SCOPE kind, averaged over 30-frame windows, to rank what the main thread spends a frame on.
namespace
{
DWORD s_breakdown_thread = 0;
xr_unordered_map<xr_string, float> s_breakdown, s_breakdown_game; // main thread, game thread (read after its join)
u32 s_breakdown_frames = 0;

void breakdown_scope(const char* kind, float ms)
{
	const DWORD thread = GetCurrentThreadId();
	if (thread == s_breakdown_thread)
		s_breakdown[kind] += ms;
	else if (thread == g_perf_game_thread.load(std::memory_order_relaxed))
		s_breakdown_game[kind] += ms;
}

// seqFrame.Process with each entry timed (same order, capture and removal rules)
void process_frame_timed()
{
	auto& seq = Device.seqFrame;
	seq.in_process = true;
	if (!seq.R.empty())
	{
		auto run = [](_REG_INFO& info)
		{
			CTimer timer;
			timer.Start();
			pureFrame* object = (pureFrame*)info.Object;
			rp_Frame(object);
			s_breakdown[xr_string("frame:") + typeid(*object).name()] += timer.GetElapsed_ms_f();
		};
		if (seq.R[0].Prio == REG_PRIORITY_CAPTURE)
			run(seq.R[0]);
		else
			for (u32 i = 0; i < seq.R.size(); i++)
				if (seq.R[i].Prio != REG_PRIORITY_INVALID)
					run(seq.R[i]);
	}
	if (seq.changed)
		seq.Resort();
	seq.in_process = false;
}

void breakdown_end_frame(u32 frame)
{
	if (++s_breakdown_frames < 30)
		return;
	static perf_capture::stream file("bodycam_perf_main.csv", "frame,frames,name,ms_per_frame\n");
	for (auto& entry : s_breakdown)
		file.row("%u,%u,%s,%.4f\n", frame, s_breakdown_frames, entry.first.c_str(), entry.second / s_breakdown_frames);
	for (auto& entry : s_breakdown_game)
		file.row("%u,%u,game:%s,%.4f\n", frame, s_breakdown_frames, entry.first.c_str(), entry.second / s_breakdown_frames);
	s_breakdown.clear();
	s_breakdown_game.clear();
	s_breakdown_frames = 0;
}
}

extern int ps_framelimiter;
extern u32 g_screenmode;

CTimer FreezeTimer;
void mt_FreezeThread(void *ptr) {
	float freezetime = 0.f;
	float repeatcheck = 500.f;

	while (true)
	{
		PROF_EVENT(PROF_CAT(Debug));

		if (g_loading_events.size())
			freezetime = 25000.0f;
		else
			freezetime = 5000.0f;

		repeatcheck = 500.f;

		START_PROFILE("Check timer", PROF_CAT(Debug));
		if (FreezeTimer.GetElapsed_sec()*1000.f > freezetime)
		{
			xrLogger::FlushLog();
			repeatcheck = 5000.f;
		}
		STOP_PROFILE;

		Sleep(repeatcheck);
	}
}

void CRenderDevice::SetStreamlineMarker(sl::PCLMarker marker)
{
#if defined(STATIC_RENDERER_R4)
	if (PCL_currentFrame)
		slPCLSetMarker(marker, *PCL_currentFrame);
#else
	(void)marker;
#endif
}

void CRenderDevice::on_idle()
{
#if defined(STATIC_RENDERER_R4)
    if (slGetNewFrameToken(PCL_currentFrame) != sl::Result::eOk)
        PCL_currentFrame = nullptr;

    if (Device.slDoPCL)
    {
        SetStreamlineMarker(sl::PCLMarker::ePCLatencyPing);
        Device.slDoPCL = false;
    }
#endif

	FreezeTimer.Start();
	const bool trace = perf_capture::enabled();
	CTimer trace_timer;
	float pre_ms = 0.f;
	float update_ms = 0.f;
	float particles_ms = 0.f;
	float prepare_ms = 0.f;
	float render_ms = 0.f;
	// Stores the time since the previous lap and restarts the timer.
	const auto lap = [&](float& out)
	{
		if (!trace)
			return;
		out = trace_timer.GetElapsed_ms_f();
		trace_timer.Start();
	};
	if (trace)
	{
		trace_timer.Start();
		for (float& value : perf_capture::secondary_ms)
			value = 0.f;
	}

	if (!b_is_Ready)
	{
		Sleep(100);
		return;
	}

	PROF_FRAME("Main Thread");

#if XRCORE_PROFILER == PROFILER_OPTICK
	if (g_prof_capture_frames > 0 && --g_prof_capture_frames == 0)
	{
		PROF_STOP_CAPTURE();
		string_path fn;
		FS.update_path(fn, "$logs$", "optick.opt");
		FILETIME before;
		GetSystemTimeAsFileTime(&before);
		PROF_SAVE_CAPTURE(fn);
		// Optick reports success even when it cannot open the file, so the file itself is checked
		WIN32_FILE_ATTRIBUTE_DATA fa;
		if (GetFileAttributesExA(fn, GetFileExInfoStandard, &fa) && CompareFileTime(&fa.ftLastWriteTime, &before) >= 0 && (fa.nFileSizeLow || fa.nFileSizeHigh))
			Msg("~ profiler capture saved to %s", fn);
		else
			Msg("! profiler capture could not be saved to %s", fn);
	}
#endif

#ifdef DEDICATED_SERVER
    u32 FrameStartTime = TimerGlobal.GetElapsed_ms();
#endif

	START_PROFILE("Set stat gathering", PROF_CAT(Debug));
	if (psDeviceFlags.test(rsStatistic))
		g_bEnableStatGather = TRUE;
	else g_bEnableStatGather = FALSE;
	STOP_PROFILE;

	if (g_loading_events.size())
	{
		// Loads lower the perf hub's gate, so the hub skips the frames they span
		frame_record_on = false;
		{
			PROF_EVENT("Loading...", PROF_CAT(UI));
			if (g_loading_events.front()())
				g_loading_events.pop_front();
		}
		float load_ms = 0.f;
		lap(load_ms);
		PROF_EVENT("LoadDraw", PROF_CAT(UI));
		pApp->LoadDraw();
		if (trace)
		{
			static perf_capture::stream loading("bodycam_perf_loading.csv", "async_ms,remaining_events,load_ms,draw_ms\n");
			loading.row("%u,%u,%.6f,%.6f\n", TimerAsync_MMT(), unsigned(g_loading_events.size()), load_ms, trace_timer.GetElapsed_ms_f());
			// A load may produce fewer than the normal 60-row flush interval.
			loading.flush();
		}
		return;
	}

	if (!Device.dwPrecacheFrame && !g_SASH.IsBenchmarkRunning() && g_bLoaded)
	{
		PROF_EVENT("Start xrSASH Benchmark", PROF_CAT(Debug));
		g_SASH.StartBenchmark();
	}

	if (Device.ModelDefferClear)
	{
		Device.ModelDefferClear();
	}

	{
		PROF_EVENT("seqParallelBeforRender", PROF_CAT(GameLogic));
		xrCriticalSectionGuard guard(&Device.seqParallelBeforRenderCS);

		// A callback invoked here can destroy an object that owns a particle
		// group, and PS::CParticleGroup::SItem::~SItem cancels its own pending
		// entry in this very vector. That cancellation clears the entry in
		// place instead of erasing it, so the vector never changes size while
		// we walk it. Skip the cleared entries; the clear() below drops them.
		// Index by position and copy each delegate before invoking it, so an
		// entry appended by a callback is still handled safely.
		for (size_t it = 0; it < Device.seqParallelBeforRender.size(); ++it)
		{
			auto Callback = Device.seqParallelBeforRender[it];
			if (Callback)
				Callback();
		}

		Device.seqParallelBeforRender.clear();
	}

	lap(pre_ms);
	// The perf hub raises the gate in seqFrame, so it holds from FrameMove to the next
	if (frame_record_on)
		frame_record.start = CPU::QPC();
	FrameMove();
	const bool record = frame_record_on;
	lap(update_ms);

    if (g_pGamePersistent != nullptr)
    {
        PROF_EVENT("Update Particles", PROF_CAT(VFX));
        g_pGamePersistent->UpdateParticles();
    }
	lap(particles_ms);

	// Precache
	if (dwPrecacheFrame)
	{
		// Precache frames are part of the load for the perf hub too
		frame_record_on = false;
		PROF_EVENT("Precache frame", PROF_CAT(Rendering));
		float factor = float(dwPrecacheFrame) / float(dwPrecacheTotal);
		float angle = PI_MUL_2 * factor;
		vCameraDirection.set(_sin(angle), 0, _cos(angle));
		vCameraDirection.normalize();
		vCameraTop.set(0, 1, 0);
		vCameraRight.crossproduct(vCameraTop, vCameraDirection);

		mView.build_camera_dir(vCameraPosition, vCameraDirection, vCameraTop);
	}

	// Matrices
	START_PROFILE("Matrices", PROF_CAT(Camera));
	camera_cut = camera_cut_pending.exchange(false);
	mFullTransform.mul(mProject, mView);
	mFullTransform3DIcons.mul(mProject3DIcons, mView);
	m_pRender->SetCacheXform(mView, mProject);

	// advance per-viewport history and store the main camera in slot 0
	// slot 1 = SVP, filled by svpCamera in the render layer
	Device.matrices_previous[0] = Device.matrices[0];
	Device.matrices_previous[1] = Device.matrices[1];
	Device.matrices[0].mView = mView;
	Device.matrices[0].mProject = mProject;
	Device.matrices[0].mProjectHud = mProjectHud;

	mViewHud_prev = mViewHud;
	mProjectHud_prev = mProjectHud;
	mFullTransformHud_prev = mFullTransformHud;
	mViewCam_prev = mViewCam;
	mProjectCam_prev = mProjectCam;
	mFullTransformCam_prev = mFullTransformCam;

	// Previous frame data -- 
	mView_prev = mView_saved;
	mProject_prev = mProject_saved;
	mFullTransform_prev = mFullTransform_saved; // Unused?

	m_pRender->SetCacheXform_prev(mView_prev, mProject_prev);

	mProjectHud.build_projection(deg2rad(BodycamReference::DeviceHudFov(*this, psHUD_FOV)), fASPECT, R_VIEWPORT_NEAR,
		g_pGamePersistent->Environment().CurrentEnv->far_plane);
	BodycamReference::ApplyHudClipScale(mProjectHud, *this);
	mProjectCam.build_projection(deg2rad(psCamAttachedFOV * psCAM_ATTACHED_FOV), fASPECT, R_VIEWPORT_NEAR, g_pGamePersistent->Environment().CurrentEnv->far_plane);
	mProjectCamAttached = mProjectCam;
	
	// F8: the HUD view pairs with HUD-frame matrices. The main eye takes the rig's composed eye when the rig
	// published one for this frame and the camera still stands where it said; a later move is reported.
	bool composed_eye = hud_frame_relative() && vHudEyeFrame == dwFrame;
	if (composed_eye && (vHudEyeWorld.x != vCameraPosition.x || vHudEyeWorld.y != vCameraPosition.y || vHudEyeWorld.z != vCameraPosition.z))
	{
		static u32 s_moved_frame = 0;
		if (dwFrame - s_moved_frame > 600)
		{
			s_moved_frame = dwFrame;
			Msg("! [F8] the main camera moved after the HUD eye publish, frame %u: HUD eye falls back to world - origin", dwFrame);
		}
		composed_eye = false;
	}
	mViewHud = composed_eye ? rigid_view(mView, vHudEye.x, vHudEye.y, vHudEye.z) : hud_frame_view(mView, vCameraPosition);
	vHudOriginPrev = vHudOriginView;
	vHudOriginView = vHudOrigin;
	vCameraPositionHud = composed_eye ? vHudEye : world_to_hud_frame(vCameraPosition);
	mViewCam.set(mView);
	mFullTransformHud.mul(mProjectHud, mViewHud);
	mFullTransformCam.mul(mProjectCam, mViewCam);
	Device.matrices[0].mProjectHud = mProjectHud; // PiP: SetActive builds the main view from slot 0
	frame_camera = { vCameraPosition, vCameraDirection, vCameraTop, vCameraRight, mView, mInvView, mInvProject, mProjectHud, mProjectCamAttached,
		mFullTransform, mFullTransformHud, vHudOriginView, dwWidth, dwHeight, fFOV, fASPECT };
	mFullTransformCamAttached = mFullTransformCam;
	secondary_tasks.run(&XRay::Engine::PreRenderThread);

	// Save previous frame grass benders data
	IGame_Persistent::grass_data& GData = g_pGamePersistent->grass_shader_data;

	GData.prev_pos[0].set(Device.vCameraPosition.x, Device.vCameraPosition.y, Device.vCameraPosition.z, -1);
	GData.prev_dir[0].set(0.0f, -99.0f, 0.0f, 1.0f);

	for (int pBend = 1; pBend < _min(16, ps_ssfx_grass_interactive.y + 1); pBend++)
	{
		GData.prev_pos[pBend].set(GData.pos[pBend].x, GData.pos[pBend].y, GData.pos[pBend].z, GData.radius_curr[pBend]);
		GData.prev_dir[pBend].set(GData.dir[pBend].x, GData.dir[pBend].y, GData.dir[pBend].z, GData.str[pBend]);
	}

	// Save wind animation position
	wind_anim_prev = wind_anim_saved;
	wind_anim_saved = g_pGamePersistent->Environment().wind_anim;

	//RCache.set_xform_view ( mView );
	//RCache.set_xform_project ( mProject );
	D3DXMatrixInverse((D3DXMATRIX*)&mInvFullTransform, 0, (D3DXMATRIX*)&mFullTransform);

	vCameraPosition_saved = vCameraPosition;
	mFullTransform_saved = mFullTransform;
	mView_saved = mView;
	mProject_saved = mProject;

	STOP_PROFILE;

    // TODO: Try to move this upper
    secondary_tasks.run(&XRay::Engine::PreRenderPostTransformsThread);
	if (mt_calc_bones)
		secondary_tasks.run(&XRay::Engine::CalculateBonesThread);
	else
		XRay::Engine::CalculateBonesThread();

	Device.isRendering = true;
	Device.LuaGCDone = false;
	Device.LuaGCCount = 0;

#if defined(STATIC_RENDERER_R4)
    if (PCL_currentFrame)
        slReflexSleep(*PCL_currentFrame);
#endif

	secondary_tasks.run(&XRay::Engine::GameThread);
	
	if (record)
		frame_record.cap[0] = CPU::QPC();
#ifdef ECO_RENDER // ECO_RENDER START
	// Precache frames after a load are not paced: they repeat the same warm-up work, waiting adds load time.
	// The wait itself runs in End(), before Present.
	eco_pace_frame = (Device.Paused() || IsMainMenuActive() || ps_framelimiter) && !dwPrecacheFrame;
#endif // ECO_RENDER END
	if (record)
		frame_record.cap[1] = CPU::QPC();

#ifndef DEDICATED_SERVER
	lap(prepare_ms);
    SetStreamlineMarker(sl::PCLMarker::eRenderSubmitStart);

	Statistic->RenderTOTAL_Real.FrameStart();
	Statistic->RenderTOTAL_Real.Begin();

	if (b_is_Active && Begin())
	{
		START_PROFILE("Process seqRender", PROF_CAT(Rendering));
		seqRender.Process(rp_Render);
		STOP_PROFILE;

		if (psDeviceFlags.test(rsCameraPos) || psDeviceFlags.test(rsStatistic) || Statistic->errors.size())
		{
			PROF_EVENT("Draw statistics", PROF_CAT(Debug));
			RENDER_SCOPE(stats);
			Statistic->Show();
		}

		End();
	}
	Statistic->RenderTOTAL_Real.End();
	Statistic->RenderTOTAL_Real.FrameEnd();
	Statistic->RenderTOTAL.accum = Statistic->RenderTOTAL_Real.accum;

    SetStreamlineMarker(sl::PCLMarker::eRenderSubmitEnd);
#endif
	Device.isRendering = false;
	lap(render_ms);

	// pip wall time of the secondary task join, read by the fps audit overlay
	{
		extern int ps_r__svp_stats;
		extern float svp_stats_join_ms;
		const bool timed = trace || ps_r__svp_stats != 0;
		CTimer join_timer;
		if (timed)
			join_timer.Start();
		if (record)
			frame_record.join[0] = CPU::QPC();
		{
			PROF_EVENT("secondary_tasks.wait", PROF_CAT(Wait));
			secondary_tasks.wait();
		}
		if (record)
		{
			frame_record.join[1] = CPU::QPC();
			frame_record.frame = dwFrame;
		}
		if (timed)
			svp_stats_join_ms = join_timer.GetElapsed_ms_f();
		if (trace)
		{
			static perf_capture::stream secondary("bodycam_perf_secondary.csv",
				"frame,async_ms,rain_ms,particles_ms,post_transforms_ms,bones_ms,hud_ms,sound_dispatch_ms,"
				"scheduler_ms,parallel_ms,frame_mt_ms,lua_gc_ms\n");
			const auto& s = perf_capture::secondary_ms;
			secondary.row("%u,%u,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f\n", dwFrame, TimerAsync_MMT(), s[0], s[1], s[2], s[3],
				s[4], s[5], s[6], s[7], s[8], s[9]);
			extern float svp_stats_present_ms;
			static perf_capture::stream frames("bodycam_perf_cpu.csv",
				"frame,async_ms,previous_interval_ms,pre_ms,update_ms,particles_ms,prepare_ms,"
				"render_including_present_ms,present_ms,join_ms\n");
			frames.row("%u,%u,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f\n", dwFrame, TimerAsync_MMT(), application_delta * 1000.0, pre_ms,
				update_ms, particles_ms, prepare_ms, render_ms, svp_stats_present_ms, svp_stats_join_ms);
			breakdown_end_frame(dwFrame);
		}
	}

	if (psLua_ParallelGC_debug && psLua_ParallelGC && Device.LuaGCDebug)
	{
		Device.LuaGCDebug();
	}

#ifdef DEDICATED_SERVER
    u32 FrameEndTime = TimerGlobal.GetElapsed_ms();
    u32 FrameTime = (FrameEndTime - FrameStartTime);
    u32 DSUpdateDelta = 1000 / g_svDedicateServerUpdateReate;
    if (FrameTime < DSUpdateDelta)
        Sleep(DSUpdateDelta - FrameTime);
#endif
	if (!b_is_Active)
		Sleep(1);
}

#ifdef INGAME_EDITOR
void CRenderDevice::message_loop_editor()
{
    m_editor->run();
    m_editor_finalize(m_editor);
    xr_delete(m_engine);
}
#endif // #ifdef INGAME_EDITOR

void CRenderDevice::Screenshot()
{
	PROF_EVENT(PROF_CAT(IO));
	Render->Screenshot();
}

void CRenderDevice::message_loop()
{
#ifdef INGAME_EDITOR
    if (editor())
    {
        message_loop_editor();
        return;
    }
#endif
	MSG msg;
	PeekMessage(&msg, NULL, 0U, 0U, PM_NOREMOVE);
	while (msg.message != WM_QUIT)
	{
		if (PeekMessage(&msg, NULL, 0U, 0U, PM_REMOVE))
		{
			TranslateMessage(&msg);

#if defined(STATIC_RENDERER_R4)
            if (Device.PCL_currentFrame)
            {
                sl::ReflexState state{};
                if (SL_SUCCEEDED(res, slReflexGetState(state)))
                {
                    if (state.statsWindowMessage == msg.message)
                        Device.slDoPCL = true;
                }
            }
#endif

			DispatchMessage(&msg);
			continue;
		}
		on_idle();
	}
}

void mt_DiscordThread(void*)
{
	while (true)
	{
		if (!pApp)
		{
			Msg("[Discord] pApp destroyed, killing thread");
			return;
		}

		//Discord
		if (use_discord && psDeviceFlags2.test(rsDiscord))
		{
			START_PROFILE("Discord", PROF_CAT(Network));
			discord_core->RunCallbacks();
			updateDiscordPresence();
			STOP_PROFILE;
			Sleep(int(discord_update_rate * 1000));
		}
		else
		{
			Sleep(1000); // Sleep for 1 second if Discord is not used or disabled
		}
	}
}

void CRenderDevice::Run()
{
	// DUMP_PHASE;
	g_bLoaded = FALSE;
	Log("Starting engine...");
	thread_name("X-RAY Primary thread");
	// Startup timers and calculate timer delta
	dwTimeGlobal = 0;
	Timer_MM_Delta = 0;
	{
		u32 time_mm = timeGetTime();
		while (timeGetTime() == time_mm); // wait for next tick
		u32 time_system = timeGetTime();
		u32 time_local = TimerAsync();
		Timer_MM_Delta = time_system - time_local;
	}

	// Start extra threads
	thread_spawn(mt_FreezeThread, "Freeze detecting thread", 0, 0);
	thread_spawn(mt_DiscordThread, "X-RAY Discord thread", 0, 0);

	// Message cycle
	seqAppStart.Process(rp_AppStart);

	//m_pRender->ClearTarget();
	SetForegroundWindow(m_hWnd);
	message_loop();

	seqAppEnd.Process(rp_AppEnd);

	secondary_tasks.wait();
	ParticleWorkerCallback.clear();
}

u32 app_inactive_time = 0;
u32 app_inactive_time_start = 0;

void CRenderDevice::FrameMove()
{
	PROF_EVENT("Render: Frame Move", PROF_CAT(Rendering));

	if (InterlockedExchange(&g_monitor_list_dirty, 0))
		refresh_vid_monitor_list();

	dwFrame++;
	Core.dwFrame = dwFrame;
	// Sample once, before any viewport or actor work. This timer remains at unit
	// rate and participates in pause management, independently of gameplay time.
	application_delta = Paused() ? 0.0 :
		(psDeviceFlags.test(rsConstantFPS) ? 0.033 :
			double(application_timer.GetElapsed_ticks()) / double(CPU::qpc_freq));
	application_timer.Start();
	renderdoc_poll_captures();
	dwTimeContinual = TimerMM.GetElapsed_ms() - app_inactive_time;
	if (psDeviceFlags.test(rsConstantFPS))
	{
		PROF_EVENT("Constant FPS", PROF_CAT(Debug));

		// 20ms = 50fps
		//fTimeDelta = 0.020f;
		//fTimeGlobal += 0.020f;
		//dwTimeDelta = 20;
		//dwTimeGlobal += 20;
		// 33ms = 30fps
		fTimeDelta = 0.033f;
		fTimeGlobal += 0.033f;
		dwTimeDelta = 33;
		dwTimeGlobal += 33;
	}
	else
	{
		PROF_EVENT("Timer FPS", PROF_CAT(Debug));

		// Timer
		float fPreviousFrameTime = Timer.GetElapsed_sec();
		Timer.Start(); // previous frame
		fTimeDelta = 0.1f * fTimeDelta + 0.9f * fPreviousFrameTime;
		// smooth random system activity - worst case ~7% error
		//fTimeDelta = 0.7f * fTimeDelta + 0.3f*fPreviousFrameTime; // smooth random system activity
		if (fTimeDelta > .1f)
			fTimeDelta = .1f; // limit to 15fps minimum
		if (fTimeDelta <= 0.f)
			fTimeDelta = EPS_S + EPS_S; // limit to 15fps minimum
		if (Paused())
			fTimeDelta = 0.0f;
		// u64 qTime = TimerGlobal.GetElapsed_clk();
		fTimeGlobal = TimerGlobal.GetElapsed_sec(); //float(qTime)*CPU::cycles2seconds;
		u32 _old_global = dwTimeGlobal;
		dwTimeGlobal = TimerGlobal.GetElapsed_ms();
		dwTimeDelta = dwTimeGlobal - _old_global;
	}

	// Frame move
	Statistic->EngineTOTAL.Begin();

	ShaderBus::frame_latch();
	
	START_PROFILE("Process seqFrame", PROF_CAT(GameLogic));
	if (perf_capture::enabled())
	{
		if (!s_breakdown_thread)
			s_breakdown_thread = GetCurrentThreadId(), perf_capture::scope_sink = breakdown_scope;
		process_frame_timed();
	}
	else
		Device.seqFrame.Process(rp_Frame);
	ShaderBus::frame_latch_late();
	STOP_PROFILE;
	
	g_bLoaded = TRUE;
	
	Statistic->EngineTOTAL.End();
}

ENGINE_API BOOL bShowPauseString = TRUE;

void CRenderDevice::Pause(BOOL bOn, BOOL bTimer, BOOL bSound, LPCSTR reason)
{
	PROF_EVENT(PROF_CAT(GameLogic));

	static int snd_emitters_ = -1;

	if (g_bBenchmark)
		return;
#ifndef DEDICATED_SERVER
	if (bOn)
	{
		if (!Paused())
			bShowPauseString =
#ifdef INGAME_EDITOR
                editor() ? FALSE :
#endif // #ifdef INGAME_EDITOR
#ifdef DEBUG
                !xr_strcmp(reason, "li_pause_key_no_clip") ? FALSE :
#endif // DEBUG
				TRUE;

		if (bTimer && (!g_pGamePersistent || g_pGamePersistent->CanBePaused()))
		{
			g_pauseMngr().Pause(true);
#ifdef DEBUG
            if (!xr_strcmp(reason, "li_pause_key_no_clip"))
                TimerGlobal.Pause(FALSE);
#endif // DEBUG
		}

		if (bSound && ::Sound)
		{
			snd_emitters_ = ::Sound->pause_emitters(true);
#ifdef DEBUG
			// Log("snd_emitters_[true]",snd_emitters_);
#endif // DEBUG
		}
	}
	else
	{
		if (bTimer && g_pauseMngr().Paused())
		{
			fTimeDelta = EPS_S + EPS_S;
			g_pauseMngr().Pause(false);
		}

		if (bSound)
		{
			if (snd_emitters_ > 0) //avoid crash
			{
				snd_emitters_ = ::Sound->pause_emitters(false);
#ifdef DEBUG
				// Log("snd_emitters_[false]",snd_emitters_);
#endif
			}
			else
			{
#ifdef DEBUG
                Log("Sound->pause_emitters underflow");
#endif
			}
		}
	}

#endif
}

bool CRenderDevice::Paused()
{
	return g_pauseMngr().Paused();
}

void CRenderDevice::OnWM_Activate(WPARAM wParam, LPARAM lParam)
{
	u16 fActive = LOWORD(wParam);
	BOOL fMinimized = (BOOL)HIWORD(wParam);
	BOOL bActive = ((fActive != WA_INACTIVE) && (!fMinimized)) ? TRUE : FALSE;

	if (psDeviceFlags2.test(rsAlwaysActive) && g_screenmode != 2)
	{
		Device.b_is_Active = TRUE;

		if (Device.b_hide_cursor != bActive)
		{
			Device.b_hide_cursor = bActive;

			if (Device.b_hide_cursor)
			{
				ShowCursor(FALSE);
				if (m_hWnd)
				{
					RECT winRect;
					GetClientRect(m_hWnd, &winRect);
					MapWindowPoints(m_hWnd, nullptr, reinterpret_cast<LPPOINT>(&winRect), 2);
					ClipCursor(&winRect);
				}
				pInput->OnAppActivate();
			}
			else
			{
				ShowCursor(TRUE);
				ClipCursor(NULL);
				pInput->OnAppDeactivate();
			}
		}

		return;
	}

	if (bActive != Device.b_is_Active)
	{
		Device.b_is_Active = bActive;

		if (Device.b_is_Active)
		{
			Device.seqAppActivate.Process(rp_AppActivate);
			app_inactive_time += TimerMM.GetElapsed_ms() - app_inactive_time_start;

#ifndef DEDICATED_SERVER
# ifdef INGAME_EDITOR
            if (!editor())
# endif // #ifdef INGAME_EDITOR
			ShowCursor(FALSE);
			if (m_hWnd)
			{
				RECT winRect;
				GetClientRect(m_hWnd, &winRect);
				MapWindowPoints(m_hWnd, nullptr, reinterpret_cast<LPPOINT>(&winRect), 2);
				ClipCursor(&winRect);
			}
#endif // #ifndef DEDICATED_SERVER
		}
		else
		{
			app_inactive_time_start = TimerMM.GetElapsed_ms();
			Device.seqAppDeactivate.Process(rp_AppDeactivate);
			ShowCursor(TRUE);
			ClipCursor(NULL);
		}
	}
}

void CRenderDevice::AddSeqFrame(pureFrame* f, bool mt)
{
	PROF_EVENT(PROF_CAT(GameLogic));

	if (mt)
		seqFrameMT.Add(f, REG_PRIORITY_HIGH);
	else
		seqFrame.Add(f, REG_PRIORITY_LOW);
}

void CRenderDevice::RemoveSeqFrame(pureFrame* f)
{
	PROF_EVENT(PROF_CAT(GameLogic));

	seqFrameMT.Remove(f);
	seqFrame.Remove(f);
}

CLoadScreenRenderer::CLoadScreenRenderer()
	: b_registered(false)
{
}

void CLoadScreenRenderer::start(bool b_user_input)
{
	PROF_EVENT(PROF_CAT(UI));

	perf_load_ready("screen_start");
	Device.seqRender.Add(this, 0);
	b_registered = true;
	b_need_user_input = b_user_input;
}

void CLoadScreenRenderer::stop()
{
	PROF_EVENT(PROF_CAT(UI));

	if (!b_registered)
		return;
	perf_load_ready("screen_stop_begin");
	Device.seqRender.Remove(this);
	pApp->destroy_loading_shaders();
	b_registered = false;
	b_need_user_input = false;
	perf_wait_game_present = perf_capture::enabled();
	perf_load_ready("screen_stop_end");
}

void CLoadScreenRenderer::OnRender()
{
	PROF_EVENT(PROF_CAT(UI));
	RENDER_SCOPE(load_screen);

	pApp->load_draw_internal();
}

void CSecondVPParams::SetSVPActive(bool bState) //--#SM+#-- +SecondVP+
{
	const bool was_active = isActive.load(std::memory_order_acquire);
	if (scope_svp_enabled < 2)
	{
		if (bState != was_active)
		{
			if (!bState)
				isActive.store(false, std::memory_order_release);
			m_svp_session.fetch_add(1, std::memory_order_acq_rel);
			InvalidateOpticConfig();
			if (bState)
			{
				ClearWeaponPose();
				ClearSight();
				isActive.store(true, std::memory_order_release);
			}
		}
		if (!bState)
		{
			ClearWeaponPose();
			ClearSight();
		}
		if (g_pGamePersistent != NULL)
			g_pGamePersistent->m_pGShaderConstants->m_blender_mode.z = bState ? 1.0f : 0.0f;
		return;
	}
	if (bState != was_active)
	{
		if (!bState)
		{
			isActive.store(false, std::memory_order_release);
			m_svp_session.fetch_add(1, std::memory_order_acq_rel);
			InvalidateOpticConfig();
		}
		if (bState)
		{
			xrCriticalSectionGuard guard(m_snapshot_lock);
			m_weapon_pose = WeaponPoseSnapshot{};
			isActive.store(true, std::memory_order_release);
		}
	}
	if (!bState)
	{
		xrCriticalSectionGuard guard(m_snapshot_lock);
		m_weapon_pose = WeaponPoseSnapshot{};
		m_sight = SightSnapshot{};
	}
	if (g_pGamePersistent != NULL)
		g_pGamePersistent->m_pGShaderConstants->m_blender_mode.z = bState ? 1.0f : 0.0f;
}

bool CSecondVPParams::IsSVPFrame() //--#SM+#-- +SecondVP+
{
	if (Device.true_pip_on)
		return m_render_pass_is_svp;
	return IsSVPActive() && Device.dwFrame % frameDelay == 0;
}

void CRenderDevice::prepare_matrices()
{
	auto svp = m_SecondViewport.IsSVPFrame();
	// per-viewport previous matrices (0 = main, 1 = SVP) for motion vectors
	mView_prev = Device.matrices_previous[svp].mView;
	mProject_prev = Device.matrices_previous[svp].mProject;
	m_pRender->SetCacheXform_prev(mView_prev, mProject_prev);
	// grass + wind prev stay once-per-frame in the device frame fn, not here, because
	// prepare_matrices runs per SetActive and wind prev=saved/saved=cur is not idempotent
}
