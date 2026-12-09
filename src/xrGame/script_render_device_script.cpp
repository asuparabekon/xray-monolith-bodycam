////////////////////////////////////////////////////////////////////////////
//	Module 		: script_render_device_script.cpp
//	Created 	: 28.06.2004
//  Modified 	: 28.06.2004
//	Author		: Dmitriy Iassenev
//	Description : Script render device script export
////////////////////////////////////////////////////////////////////////////

#include "pch_script.h"
#include "script_render_device.h"

using namespace luabind;

// Copies of the frame's main camera (CRenderDevice::frame_camera), not the viewport the render thread is drawing.
static Fvector cam_pos(CRenderDevice* d) { return d->frame_camera.position; }
static Fvector cam_dir(CRenderDevice* d) { return d->frame_camera.direction; }
static Fvector cam_top(CRenderDevice* d) { return d->frame_camera.top; }
static Fvector cam_right(CRenderDevice* d) { return d->frame_camera.right; }
static u32 width(CRenderDevice* d) { return d->frame_camera.width; }
static u32 height(CRenderDevice* d) { return d->frame_camera.height; }
static float fov(CRenderDevice* d) { return d->frame_camera.fov; }
static float aspect_ratio(CRenderDevice* d) { return d->frame_camera.aspect; }

bool is_device_paused(CRenderDevice* d)
{
	return !!Device.Paused();
}

void set_device_paused(CRenderDevice* d, bool b)
{
	Device.Pause(b, TRUE, FALSE, "set_device_paused_script");
}

extern ENGINE_API BOOL bShowPauseString;

void set_device_paused_ex(CRenderDevice* d, bool b)
{
	Device.Pause(b, TRUE, TRUE, "set_device_paused_ex_script");
	bShowPauseString = FALSE;
}

extern ENGINE_API BOOL g_appLoaded;

bool is_app_ready()
{
	return !!g_appLoaded;
}

u32 time_global(const CRenderDevice* self)
{
	THROW(self);
	return (self->dwTimeGlobal);
}

u32 time_continual(const CRenderDevice* self)
{
	THROW(self);
	return (self->dwTimeContinual);
}

extern ENGINE_API float psCamAttachedFOV;

void set_cam_attached_fov(CRenderDevice* self, float deg)
{
	psCamAttachedFOV = deg > 0.f ? _min(_max(deg, 5.f), 170.f) : 83.f;
}

float get_cam_attached_fov(const CRenderDevice* self)
{
	return psCamAttachedFOV;
}

#pragma optimize("s",on)
void CScriptRenderDevice::script_register(lua_State* L)
{
	module(L)
	[
		class_<CRenderDevice>("render_device")
		.property("width", &width)
		.property("height", &height)
		.def_readonly("time_delta", &CRenderDevice::dwTimeDelta)
		.def_readonly("f_time_delta", &CRenderDevice::fTimeDelta)
		.property("cam_pos", &cam_pos)
		.property("cam_dir", &cam_dir)
		.property("cam_top", &cam_top)
		.property("cam_right", &cam_right)
		//			.def_readonly("view",					&CRenderDevice::mView)
		//			.def_readonly("projection",				&CRenderDevice::mProject)
		//			.def_readonly("full_transform",			&CRenderDevice::mFullTransform)
		.property("fov", &fov)
		.property("aspect_ratio", &aspect_ratio)
		.def("time_global", &time_global)
		.def("time_continual", &time_continual)
		.def("set_cam_attached_fov", &set_cam_attached_fov)
		.def("get_cam_attached_fov", &get_cam_attached_fov)
		.def_readonly("precache_frame", &CRenderDevice::dwPrecacheFrame)
		.def_readonly("frame", &CRenderDevice::dwFrame)
		.def("is_paused", &is_device_paused)
		.def("pause", &set_device_paused)
		.def("pause_ex", &set_device_paused_ex),
		def("app_ready", &is_app_ready)
	];
}
