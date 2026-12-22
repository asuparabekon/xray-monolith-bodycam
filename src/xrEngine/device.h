#pragma once

// Note:
// ZNear - always 0.0f
// ZFar - always 1.0f

//class ENGINE_API CResourceManager;
//class ENGINE_API CGammaControl;

#include <functional>
#include <atomic>

#include "pure.h"
#include "../xrCore/xrSyncronize.h"
//#include "hw.h"
#include "../xrcore/ftimer.h"
#include "stats.h"
//#include "shader.h"
//#include "R_Backend.h"

#include "../3rd party/streamline-sdk-v2.11.1/include/sl_helpers.h"

#include "../build_config_defines.h"

#define VIEWPORT_NEAR  Device.ViewportNear //0.2f
#define R_VIEWPORT_NEAR 0.005f

// Shared projection volume for 3D UI icons. X/Y placement and model fitting
// use the same height, so the value defines a coordinate system rather than
// the final on-screen size.
constexpr float UI_3D_ICON_ORTHO_HEIGHT = 2.f;
constexpr float UI_3D_ICON_NEAR_PLANE = 0.01f;
constexpr float UI_3D_ICON_FAR_PLANE = 100.f;
constexpr float UI_3D_ICON_DISTANCE = 10.f;

#define DEVICE_RESET_PRECACHE_FRAME_COUNT 10

// demonized: toggle bone optimization
//#define OPTIMIZE_CALCULATE_BONES

#include "../Include/xrRender/FactoryPtr.h"
#include "../Include/xrRender/RenderDeviceRender.h"
#include "imgui_base.h"

#ifdef INGAME_EDITOR
# include "../Include/editor/interfaces.hpp"
#endif // #ifdef INGAME_EDITOR

class engine_impl;

class IRenderDevice
{
public:
	virtual CStatsPhysics* _BCL StatPhysics() = 0;
	virtual void _BCL AddSeqFrame(pureFrame* f, bool mt) = 0;
	virtual void _BCL RemoveSeqFrame(pureFrame* f) = 0;
};

class ENGINE_API CRenderDeviceData
{
public:
	u32 dwWidth;
	u32 dwHeight;
	u32 clientWidth;
	u32 clientHeight;

    u32 Target_Width;
    u32 Target_Height;
    u32 Real_Width;
    u32 Real_Height;

    float Current_RenderScale = 1.0f;

    typedef enum Upscalers
    {
        NONE = 0,
        FSR = 1,
        DLSS = 2,
    };

    sl::FrameToken* PCL_currentFrame{ 0 };
    bool slDoPCL = false;

	u32 dwPrecacheFrame;
	BOOL b_is_Ready;
	BOOL b_is_Active;
	BOOL b_hide_cursor;
public:

	// Engine flow-control
	u32 dwFrame;
	// Current ordinary Reference pose uses scene-space geometry, not stock HUD FOV.
	u32 reference_hud_projection_frame = u32(-1);
	float reference_hud_nearwall_scale = 1.f;
	float reference_hud_clip_scale = 1.f;

	// cache-clear key, bumped per viewport in SVP mode
	u32 dwViewport = 0;
	// sampled once per frame from r__svpscope, gates the hybrid IsSVPFrame
	bool true_pip_on = false;
	// The camera jumped (teleport, camera switch): temporal history of the previous frame no longer applies.
	// CameraCut may run on any thread; on_idle latches it for the frame whose camera shows the jump.
	void CameraCut() { camera_cut_pending = true; }
	bool camera_cut = false;
	std::atomic<bool> camera_cut_pending{ false };

	float fTimeDelta;
	// Unsmoothed application seconds for reference motion; not native physics dt.
	double ApplicationDelta() const { return application_delta; }
	float fTimeGlobal;
	u32 dwTimeDelta;
	u32 dwTimeGlobal;
	u32 dwTimeContinual;

    Fvector2 HaltonJittering[72];

	Fvector vCameraPosition;
	Fvector vCameraDirection;
	Fvector vCameraTop;
	Fvector vCameraRight;

	// The frame's main camera, copied before the game thread starts. The render thread rewrites the camera fields
	// above (and the size, FOV and aspect) per viewport and pass while scripts, the scheduler, the bone thread and the
	// UI update run (Engine::GameThread): game code that is not drawing reads this copy.
	struct FrameCamera
	{
		Fvector position, direction, top, right;
		Fmatrix view, inv_view, inv_project, project_hud, project_cam;
		Fmatrix full_transform, full_transform_hud; // the HUD one in the HUD frame of hud_origin (F8)
		Fvector hud_origin;
		u32 width, height;
		float fov, aspect;
	} frame_camera;

	// F8: HUD matrices are stored relative to this origin with world axes (world = hud + vHudOrigin), so
	// far from the level origin they keep full float precision. The game writes it each frame; zero
	// stores the HUD in world space exactly as before.
	Fvector vHudOrigin = {};
	// The origin and main render eye mViewHud / mFullTransformHud were last built with. During the game
	// update they lag vHudOrigin by one frame, so world positions projected with them use this origin.
	Fvector vHudOriginView = {};
	// The origin the previous frame's HUD view and HUD matrices were built with (their _prev pairs).
	Fvector vHudOriginPrev = {};
	Fvector vCameraPositionHud = {};
	// The main render eye in the HUD frame (vHudEye) and the world eye it describes (vHudEyeWorld), published
	// by the camera rig for frame vHudEyeFrame. The rig composes vHudEye from small terms, so it keeps the
	// precision eye - vHudOrigin loses once the eye is rounded to a world float. Only the main eye uses it.
	Fvector vHudEye = {};
	Fvector vHudEyeWorld = {};
	u32 vHudEyeFrame = u32(-1);
	// True while a HUD-frame view and eye are bound (CHudInitializer HUD modes, SvpHudFrameView).
	bool hud_frame_active = false;

	IC void PublishHudEye(const Fvector& world, const Fvector& eye)
	{
		vHudEyeWorld = world;
		vHudEye = eye;
		vHudEyeFrame = dwFrame;
	}
	IC bool hud_frame_relative() const { return vHudOrigin.x != 0.f || vHudOrigin.y != 0.f || vHudOrigin.z != 0.f; }
	IC Fvector hud_frame_to_world(const Fvector& p) const { return Fvector().add(p, vHudOrigin); }
	IC Fmatrix hud_frame_to_world(const Fmatrix& m) const
	{
		Fmatrix result = m;
		result.c.add(vHudOrigin);
		return result;
	}
	IC Fvector world_to_hud_frame(const Fvector& p) const { return Fvector().sub(p, vHudOrigin); }
	IC Fmatrix world_to_hud_frame(const Fmatrix& m) const
	{
		Fmatrix result = m;
		result.c.sub(vHudOrigin);
		return result;
	}
	// Any world eye in the HUD frame. The main eye is vCameraPositionHud, built once per frame in on_idle.
	IC Fvector hud_frame_eye(const Fvector& eye) const { return world_to_hud_frame(eye); }
	// A rigid view with the rotation of view and its eye at (x, y, z). Double keeps the small eye - origin
	// offset from rounding with the large world terms.
	static Fmatrix rigid_view(const Fmatrix& view, double x, double y, double z)
	{
		Fmatrix result = view;
		result._41 = float(-(view._11 * x + view._21 * y + view._31 * z));
		result._42 = float(-(view._12 * x + view._22 * y + view._32 * z));
		result._43 = float(-(view._13 * x + view._23 * y + view._33 * z));
		return result;
	}
	// The view of a world eye moved into the HUD frame of origin.
	static Fmatrix hud_frame_view_at(const Fmatrix& view, const Fvector& eye, const Fvector& origin)
	{
		return rigid_view(view, double(eye.x) - origin.x, double(eye.y) - origin.y, double(eye.z) - origin.z);
	}
	Fmatrix hud_frame_view(const Fmatrix& view, const Fvector& eye) const
	{
		return hud_frame_relative() ? hud_frame_view_at(view, eye, vHudOrigin) : view;
	}
	// Live HUD-frame view coherent with the current FrameMove() mView, vCameraPosition, vHudOrigin, and vHudEye.
	// Unlike cached mViewHud (rebuilt after FrameMove() returns), this never mixes previous-frame rotation with live mInvView.
	Fmatrix current_hud_view() const
	{
		const bool composed_eye = hud_frame_relative() && vHudEyeFrame == dwFrame &&
			vHudEyeWorld.x == vCameraPosition.x && vHudEyeWorld.y == vCameraPosition.y && vHudEyeWorld.z == vCameraPosition.z;
		return composed_eye ? rigid_view(mView, vHudEye.x, vHudEye.y, vHudEye.z) : hud_frame_view(mView, vCameraPosition);
	}

	// demonized: Cam has fixed 83 fov, Hud is psHUD_FOV * 83.f
	Fmatrix mView;
	Fmatrix mViewHud;
	Fmatrix mViewCam;
	Fmatrix mProject;
	Fmatrix mProjectHud;
	Fmatrix mProjectCam;
	Fmatrix mFullTransform;
	Fmatrix mFullTransformHud;
	Fmatrix mFullTransformCam;
	Fmatrix mProjectCamAttached;
	Fmatrix mProject3DIcons;
	Fmatrix mFullTransformCamAttached;
	Fmatrix mFullTransform3DIcons;

	Fmatrix mView_prev;
	Fmatrix mViewHud_prev;
	Fmatrix mViewCam_prev;
	Fmatrix mProject_prev;
	Fmatrix mProjectHud_prev;
	Fmatrix mProjectCam_prev;
	Fmatrix mFullTransform_prev;
	Fmatrix mFullTransformHud_prev;
	Fmatrix mFullTransformCam_prev;

	Fvector4 wind_anim_prev;
	Fvector4 wind_anim_saved;

	// Copies of corresponding members. Used for synchronization.
	Fvector vCameraPosition_saved;

	Fmatrix mView_saved;
	Fmatrix mProject_saved;
	Fmatrix mFullTransform_saved;

	float fFOV;
	float fASPECT;
	float ViewportNear = 0.2f;

	// per-viewport camera data, [0] = main, [1] = SVP
	struct MatrixData
	{
		Fmatrix mView;
		Fmatrix mProject;
		Fmatrix mProjectHud;
	};
	MatrixData matrices[2];
	MatrixData matrices_previous[2];
protected:

	u32 Timer_MM_Delta;
	CTimer_paused Timer;
	CTimer_paused TimerGlobal;
	CTimer_paused application_timer;
	double application_delta = 0.0;

	//AVO: 
	CTimer frame_timer; //TODO: ïðîâåðèòü, íå äóáëèðóåòñÿ-ëè ñõîæèé òàéìåð (alpet)
	//-AVO

public:

	// Registrators
	CRegistrator<pureRender> seqRender;
	CRegistrator<pureAppActivate> seqAppActivate;
	CRegistrator<pureAppDeactivate> seqAppDeactivate;
	CRegistrator<pureAppStart> seqAppStart;
	CRegistrator<pureAppEnd> seqAppEnd;
	CRegistrator<pureFrame> seqFrame;
	CRegistrator<pureScreenResolutionChanged> seqResolutionChanged;

	HWND m_hWnd;
	// CStats* Statistic;
};

class ENGINE_API CRenderDeviceBase :
	public IRenderDevice,
	public CRenderDeviceData
{
public:
};

// refs
#include "svp_state.h" // pip the SVP cross-thread data bus
class ENGINE_API CRenderDevice : public CRenderDeviceBase
{
public:
	// pip the SVP cross-thread data bus lives in svp_state.h, the alias keeps qualified names resolving
	using CSecondVPParams = ::CSecondVPParams;
	
private:
	// Main objects used for creating and rendering the 3D scene
	u32 m_dwWindowStyle;
	RECT m_rcWindowBounds;
	RECT m_rcWindowClient;

	//u32 Timer_MM_Delta;
	//CTimer_paused Timer;
	//CTimer_paused TimerGlobal;
	CTimer TimerMM;

	void _Create(LPCSTR shName);
	void _Destroy(BOOL bKeepTextures);
	void _SetupStates();
	void UpdateFrameCameraDimensions();
public:
	// HWND m_hWnd;
	LRESULT MsgProc(HWND, UINT, WPARAM, LPARAM);

	// u32 dwFrame;
	// u32 dwPrecacheFrame;
	u32 dwPrecacheTotal;

	// u32 dwWidth, dwHeight;
	float fWidth_2, fHeight_2;
	// BOOL b_is_Ready;
	// BOOL b_is_Active;
	void OnWM_Activate(WPARAM wParam, LPARAM lParam);
public:
	//ref_shader m_WireShader;
	//ref_shader m_SelectionShader;

	IRenderDeviceRender* m_pRender;

	BOOL m_bNearer;

	void SetNearer(BOOL enabled)
	{
		if (enabled && !m_bNearer)
		{
			m_bNearer = TRUE;
			mProject._43 -= EPS_L;
		}
		else if (!enabled && m_bNearer)
		{
			m_bNearer = FALSE;
			mProject._43 += EPS_L;
		}
		m_pRender->SetCacheXform(mView, mProject);
		//R_ASSERT(0);
		// TODO: re-implement set projection
		//RCache.set_xform_project (mProject);
	}

	void DumpResourcesMemoryUsage() { m_pRender->ResourcesDumpMemoryUsage(); }
	void prepare_matrices();
public:
	// Registrators
	//CRegistrator <pureRender > seqRender;
	// CRegistrator <pureAppActivate > seqAppActivate;
	// CRegistrator <pureAppDeactivate > seqAppDeactivate;
	// CRegistrator <pureAppStart > seqAppStart;
	// CRegistrator <pureAppEnd > seqAppEnd;
	//CRegistrator <pureFrame > seqFrame;
	CRegistrator<pureFrame> seqFrameMT;
	CRegistrator<pureDeviceReset> seqDeviceReset;
	xr_vector<xr_delegate<void()>> seqParallel;

	// ForserX: Pre-Render sequence
	xr_vector<xr_delegate<void()>> seqParallelRender;
	xr_vector<xr_delegate<void()>> seqParallelBeforRender;

	// seqParallelBeforRender is filled from the particle worker thread
	// (CParticleGroup::SItem::OnFrame) and drained on the main thread in
	// CRenderDevice::on_idle(). Guard every access with this section.
	// Same pattern as CEventAPI::CS and CEffect_Rain::rainCS.
	xrCriticalSection seqParallelBeforRenderCS;

	xr_delegate<void()> ParticleWorkerCallback;
	xr_delegate<void()> ModelDefferClear;

	std::atomic<bool> isRendering{ false };

	// CPU stamps of one frame for the perf hub, written only while frame_record_on
	// Each field has one writer, and the hub reads them after the join
	struct FrameRecord
	{
		enum { task_pre_render, task_parallel_render, task_bones, task_game, task_count };

		u32 frame;
		u64 start;
		u64 cap[2];
		u64 present[2];
		u64 join[2];
		u64 task[task_count][2];
		// Ticks the render thread spun on GPU readbacks, none block in this renderer
		u64 wait;
		bool presented;
	};
	FrameRecord frame_record;
	bool frame_record_on;

	// LuaGC
	int LuaGCCount;
	bool LuaGCDone;
    xr_delegate<int()> LuaGC;
    xr_delegate<void()> LuaGCDebug;

	// Dependent classes
	//CResourceManager* Resources;

	CStats* Statistic;

	// Engine flow-control
	//float fTimeDelta;
	//float fTimeGlobal;
	//u32 dwTimeDelta;
	//u32 dwTimeGlobal;
	//u32 dwTimeContinual;

	// Cameras & projection
	//Fvector vCameraPosition;
	//Fvector vCameraDirection;
	//Fvector vCameraTop;
	//Fvector vCameraRight;

	//Fmatrix mView;
	//Fmatrix mProject;
	//Fmatrix mFullTransform;

	Fmatrix mInvView;
	Fmatrix mInvProject;
	Fmatrix mInvProjectHud;
	Fmatrix mInvFullTransform;

	CSecondVPParams m_SecondViewport;	//--#SM+#-- +SecondVP+

	//float fFOV;
	//float fASPECT;

	CRenderDevice()
		:
		m_pRender(0)
#ifdef INGAME_EDITOR
        , m_editor_module(0),
        m_editor_initialize(0),
        m_editor_finalize(0),
        m_editor(0),
        m_engine(0)
#endif // #ifdef INGAME_EDITOR
#ifdef PROFILE_CRITICAL_SECTIONS
        
#endif // #ifdef PROFILE_CRITICAL_SECTIONS
	{
		m_hWnd = NULL;
		b_is_Active = FALSE;
		b_is_Ready = FALSE;
		b_hide_cursor = FALSE;
		Timer.Start();
		m_bNearer = FALSE;
		frame_record_on = false;
		
		m_SecondViewport.SetSVPActive(false);
		m_SecondViewport.SetSVPFrameDelay(2);
		m_SecondViewport.isCamReady = false;
	};

	void Pause(BOOL bOn, BOOL bTimer, BOOL bSound, LPCSTR reason);
	bool Paused();

	// Scene control
	void PreCache(u32 amount, bool b_draw_loadscreen, bool b_wait_user_input);
	BOOL Begin();
	void Clear();
	void End();
	void FrameMove();

	void overdrawBegin();
	void overdrawEnd();

	//Console Screenshot
	void Screenshot();

	// Mode control
	void DumpFlags();
	IC CTimer_paused* GetTimerGlobal() { return &TimerGlobal; }
	u32 TimerAsync() { return TimerGlobal.GetElapsed_ms(); }
	u32 TimerAsync_MMT() { return TimerMM.GetElapsed_ms() + Timer_MM_Delta; }

	// Creation & Destroying
	void ConnectToRender();
	void Create(void);
	void Run(void);
	void Destroy(void);
	void Reset(bool precache = true);

	bool ChangeOutputMonitor(HMONITOR hTargetMon);

	void Initialize(void);
	void ShutDown(void);

public:
	void time_factor(const float& time_factor)
	{
		Timer.time_factor(time_factor);
		TimerGlobal.time_factor(time_factor);
	}

	IC const float& time_factor() const
	{
		VERIFY(Timer.time_factor() == TimerGlobal.time_factor());
		return (Timer.time_factor());
	}

	Fvector& hud_to_world(Fvector& v, const Fmatrix& p)
	{
		if (hud_frame_relative())
		{
			Fvector rel{ float(double(v.x) - double(vHudOrigin.x)), float(double(v.y) - double(vHudOrigin.y)),
				float(double(v.z) - double(vHudOrigin.z)) };
			hud_frame_view(mView, vCameraPosition).transform_tiny(rel);
			v = rel;
		}
		else
			mView.transform_tiny(v);
		p.transform_tiny(v);

		v.z -= ViewportNear;

		mInvProject.transform_tiny(v);
		mInvView.transform_tiny(v);

		return v;
	}

	// F8: remap a HUD-frame position/matrix (relative to vHudOrigin) through HUD projection to world space
	// via current_hud_view() so fire/barrel rays avoid world-space float cancellation, match vHudEye,
	// and stay same-frame coherent with live mView/mInvView during FrameMove().
	Fvector& hud_frame_to_world_proj(Fvector& v, const Fmatrix& p)
	{
		current_hud_view().transform_tiny(v);
		p.transform_tiny(v);

		v.z -= ViewportNear;

		mInvProject.transform_tiny(v);
		mInvView.transform_tiny(v);

		return v;
	}

	Fmatrix& hud_frame_to_world_proj(Fmatrix& m, const Fmatrix& p)
	{
		hud_frame_to_world_proj(m.c, p);
		hud_to_world_dir(m.i, p).normalize();
		hud_to_world_dir(m.j, p).normalize();
		hud_to_world_dir(m.k, p).normalize();
		return m;
	}

	Fvector& hud_to_world(Fvector& v)
	{
		return hud_to_world(v, mProjectHud);
	}

	Fvector& hud_to_world_dir(Fvector& v, const Fmatrix& p)
	{
		mView.transform_dir(v);
		p.transform_dir(v);

		mInvProject.transform_dir(v);
		mInvView.transform_dir(v);

		return v;
	}

	Fvector& hud_to_world_dir(Fvector& v)
	{
		return hud_to_world_dir(v, mProjectHud);
	}

	Fmatrix& hud_to_world(Fmatrix& m, const Fmatrix& p)
	{
		hud_to_world(m.c, p);
		hud_to_world_dir(m.i, p).normalize();
		hud_to_world_dir(m.j, p).normalize();
		hud_to_world_dir(m.k, p).normalize();
		return m;
	}

	Fmatrix& hud_to_world(Fmatrix& m)
	{
		return hud_to_world(m, mProjectHud);
	}

	// pip explicit-camera variants, the defaults read the live device camera which demo_record
	// replaces with the fly camera, callers can remap through the actor's real eye instead
	Fvector& hud_to_world(Fvector& v, const Fmatrix& p, const Fmatrix& view, const Fmatrix& inv_view, const Fmatrix& inv_proj)
	{
		view.transform_tiny(v);
		p.transform_tiny(v);
		v.z -= ViewportNear;
		inv_proj.transform_tiny(v);
		inv_view.transform_tiny(v);
		return v;
	}

	Fvector& hud_to_world_dir(Fvector& v, const Fmatrix& p, const Fmatrix& view, const Fmatrix& inv_view, const Fmatrix& inv_proj)
	{
		view.transform_dir(v);
		p.transform_dir(v);
		inv_proj.transform_dir(v);
		inv_view.transform_dir(v);
		return v;
	}

	Fmatrix& hud_to_world(Fmatrix& m, const Fmatrix& p, const Fmatrix& view, const Fmatrix& inv_view, const Fmatrix& inv_proj)
	{
		hud_to_world(m.c, p, view, inv_view, inv_proj);
		hud_to_world_dir(m.i, p, view, inv_view, inv_proj).normalize();
		hud_to_world_dir(m.j, p, view, inv_view, inv_proj).normalize();
		hud_to_world_dir(m.k, p, view, inv_view, inv_proj).normalize();
		return m;
	}

	Fmatrix& cam_to_world(Fmatrix& m)
	{
		return hud_to_world(m, mProjectCamAttached);
	}
	Fvector& world_to_hud(Fvector& v, const Fmatrix& p)
	{
		mInvView.transform_tiny(v);
		mInvProject.transform_tiny(v);

		v.z += ViewportNear;

		p.transform_tiny(v);
		mView.transform_tiny(v);
		return v;
	}

	Fvector& world_to_hud(Fvector& v)
	{
		return world_to_hud(v, mProjectHud);
	}

	Fvector& world_to_hud_dir(Fvector& v, const Fmatrix& p)
	{
		mInvView.transform_dir(v);
		mInvProject.transform_dir(v);

		p.transform_dir(v);
		mView.transform_dir(v);

		return v;
	}

	Fvector& world_to_hud_dir(Fvector& v)
	{
		return world_to_hud_dir(v, mProjectHud);
	}

	Fmatrix& world_to_hud(Fmatrix& m, const Fmatrix& p)
	{
		world_to_hud(m.c, p);
		world_to_hud_dir(m.i, p).normalize();
		world_to_hud_dir(m.j, p).normalize();
		world_to_hud_dir(m.k, p).normalize();
		return m;
	}

	Fmatrix& world_to_hud(Fmatrix& m)
	{
		return world_to_hud(m, mProjectHud);
	}

	Fvector& world_to_hud(Fvector& v, const Fmatrix& p, const Fmatrix& view, const Fmatrix& inv_view, const Fmatrix& inv_proj)
	{
		inv_view.transform_tiny(v);
		inv_proj.transform_tiny(v);
		v.z += ViewportNear;
		p.transform_tiny(v);
		view.transform_tiny(v);
		return v;
	}

	Fvector& world_to_hud_dir(Fvector& v, const Fmatrix& p, const Fmatrix& view, const Fmatrix& inv_view, const Fmatrix& inv_proj)
	{
		inv_view.transform_dir(v);
		inv_proj.transform_dir(v);
		p.transform_dir(v);
		view.transform_dir(v);
		return v;
	}

	Fmatrix& world_to_hud(Fmatrix& m, const Fmatrix& p, const Fmatrix& view, const Fmatrix& inv_view, const Fmatrix& inv_proj)
	{
		world_to_hud(m.c, p, view, inv_view, inv_proj);
		world_to_hud_dir(m.i, p, view, inv_view, inv_proj).normalize();
		world_to_hud_dir(m.j, p, view, inv_view, inv_proj).normalize();
		world_to_hud_dir(m.k, p, view, inv_view, inv_proj).normalize();
		return m;
	}

	// Multi-threading
	xr_task_group secondary_tasks;

	ICF void remove_from_seq_parallel(const xr_delegate<void()>& delegate)
	{
		xr_vector<xr_delegate<void()>>::iterator I = std::find(
			seqParallel.begin(),
			seqParallel.end(),
			delegate
		);
		if (I != seqParallel.end())
			seqParallel.erase(I);
	}

	//AVO: elapsed famed counter (by alpet)
	IC u32 frame_elapsed()
	{
		return frame_timer.GetElapsed_ms();
	}

	// demonized: Perceivable distance depending on FOV, so that objects will behave normal in binoculars
	IC float GetPerceivedDist(const Fvector& p, float* real_dist = nullptr)
	{
		float dist = frame_camera.position.distance_to(p);
		float fov_rad = deg2rad(frame_camera.fov);
		float perceived_dist = dist * tanf(fov_rad * 0.5f);
		if (real_dist) *real_dist = dist;
		return perceived_dist;
	}

	IC float CalcSSADynamic(const Fvector& C, float R)
	{
		Fvector4 v_res1, v_res2;
		frame_camera.full_transform.transform(v_res1, C);
		frame_camera.full_transform.transform(v_res2, Fvector(C).mad(frame_camera.right, R));
		return v_res1.sub(v_res2).magnitude();
	}

    IC void Device_CalcUpscaling()
    {
        extern u32 ps_r_upscaler_qual_token;
        extern int ps_ssfx_upscaler;

#if RENDER == R_R4
        extern u32 ps_r3_msaa;
        if (ps_r3_msaa > 0)
        {
            Msg("! UPSCALING ERROR : MSAA is enabled.");
            ps_ssfx_upscaler = 0;
        }
#else
        return;
#endif

        /*
            1.0f,	// DLAA/NativeAA
            0.77f,	// Ultra Quality
            0.666f, // Quality
            0.58f,	// Balanced
            0.5f,	// Performance
            0.33f	// Ultra Performance
        */

        if (ps_ssfx_upscaler == 0)
        {
            Real_Width = Target_Width;
            Real_Height = Target_Height;

            Msg("- UPSCALING : Resolution [ %ix%i ] -> [ %ix%i ]", Target_Width, Target_Height, Real_Width, Real_Height);
        }
        else
        {
            float render_scale = 1.0f;

            switch (ps_r_upscaler_qual_token)
            {
                //case 1:
                    //render_scale = 0.77f;
                    //break;
            case 2: // Quality
                render_scale = 0.666f;
                break;
            case 3: // Balanced
                render_scale = 0.58f;
                break;
            case 4: // Performance
                render_scale = 0.5f;
                break;
            case 5: // Ultra Performance
                render_scale = 0.33f;
                break;
            default: // DLAA/NativeAA
                render_scale = 1.0f;
            }

            Real_Width = Target_Width * render_scale;
            Real_Height = Target_Height * render_scale;

            Current_RenderScale = render_scale;

            Msg("- UPSCALING : Resolution [ %ix%i ] -> [ %ix%i ]", Target_Width, Target_Height, Real_Width, Real_Height);
        }
    }

public:
	void SetStreamlineMarker(sl::PCLMarker marker);
	void xr_stdcall on_idle();
	bool xr_stdcall on_message(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, LRESULT& result);

private:
	void message_loop();
	virtual void _BCL AddSeqFrame(pureFrame* f, bool mt);
	virtual void _BCL RemoveSeqFrame(pureFrame* f);
	virtual CStatsPhysics* _BCL StatPhysics() { return Statistic; }

private:
	xr_imgui::ide m_imgui;

public:
	xr_imgui::ide& imgui() { return m_imgui; }
	bool imgui_shown() const { return m_imgui.is_shown(); }
#ifdef INGAME_EDITOR
public:
    IC editor::ide* editor() const { return m_editor; }

private:
    void initialize_editor();
    void message_loop_editor();

private:
    typedef editor::initialize_function_ptr initialize_function_ptr;
    typedef editor::finalize_function_ptr finalize_function_ptr;

private:
    HMODULE m_editor_module;
    initialize_function_ptr m_editor_initialize;
    finalize_function_ptr m_editor_finalize;
    editor::ide* m_editor;
    engine_impl* m_engine;
#endif // #ifdef INGAME_EDITOR
};

extern ENGINE_API CRenderDevice Device;
extern ENGINE_API CRenderDevice* DevicePtr;

// pip clear a draw-list shared across the main + SVP passes only on the last pass to drain it
// svp_first = SVP pass drains before main (combine order), false = main first (gbuffer/wmark order)
inline bool svp_clear_shared_list(bool svp_first)
{
	if (!(Device.true_pip_on && Device.m_SecondViewport.IsSVPActive())) return true;
	return svp_first ? !Device.m_SecondViewport.m_render_pass_is_svp : Device.m_SecondViewport.m_render_pass_is_svp;
}

#ifndef _EDITOR
#define RDEVICE Device
#else
#define RDEVICE EDevice
#endif

#ifdef ECO_RENDER
extern ENGINE_API float refresh_rate;
#endif // ECO_RENDER

extern ENGINE_API bool g_bBenchmark;

typedef xr_delegate<bool()> LOADING_EVENT;
extern ENGINE_API xr_list<LOADING_EVENT> g_loading_events;

class ENGINE_API CLoadScreenRenderer : public pureRender
{
public:
	CLoadScreenRenderer();
	void start(bool b_user_input);
	void stop();
	virtual void OnRender();

	bool b_registered;
	bool b_need_user_input;

	bool IsActive() const {
		return b_registered;
	}
};

extern ENGINE_API CLoadScreenRenderer load_screen_renderer;
