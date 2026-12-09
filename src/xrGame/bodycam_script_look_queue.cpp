#include "stdafx.h"
#include "bodycam_script_look_queue.h"
#include "bodycam_camera.h"
#include "../xrEngine/CameraBase.h"
#include "xr_level_controller.h"

namespace Bodycam
{
namespace
{
constexpr float kMaxScriptLookDelta = PI_DIV_2;

u32 NextScriptCameraDeltaId()
{
	static u32 next_id = 1;
	const u32 id = next_id++;
	if (next_id == 0)
		next_id = 1;
	return id;
}

}

u32 ScriptLookQueue::Queue(float yaw_delta, float pitch_delta, bool mouse_look)
{
	if (!_valid(yaw_delta) || !_valid(pitch_delta) || m_pending_count >= kPendingCapacity)
		return 0;

	Request& request = m_pending[m_pending_count++];
	request.id = NextScriptCameraDeltaId();
	request.mouse_look = mouse_look;
	request.delta.set(
		clampr(yaw_delta, -kMaxScriptLookDelta, kMaxScriptLookDelta), clampr(pitch_delta, -kMaxScriptLookDelta, kMaxScriptLookDelta));
	return request.id;
}

bool ScriptLookQueue::Poll(u32 request_id, Status& status, Fvector2& applied)
{
	if (request_id == 0)
		return false;

	for (u32 i = 0; i < m_pending_count; ++i)
	{
		if (m_pending[i].id != request_id)
			continue;

		status = Pending;
		applied.set(0.f, 0.f);
		return true;
	}

	for (u32 i = 0; i < m_result_count; ++i)
	{
		Result& result = m_results[i];
		if (result.id != request_id)
			continue;

		status = result.status;
		applied = result.applied;
		for (u32 j = i + 1; j < m_result_count; ++j)
			m_results[j - 1] = m_results[j];
		m_results[--m_result_count] = {};
		return true;
	}

	return false;
}

bool ScriptLookQueue::Cancel(u32 request_id)
{
	for (u32 i = 0; i < m_pending_count; ++i)
	{
		if (m_pending[i].id != request_id)
			continue;

		StoreResult(request_id, Cancelled, Fvector2{ 0.f, 0.f });
		for (u32 j = i + 1; j < m_pending_count; ++j)
			m_pending[j - 1] = m_pending[j];
		m_pending[--m_pending_count] = {};
		return true;
	}

	return false;
}

void ScriptLookQueue::StoreResult(u32 request_id, Status status, const Fvector2& applied)
{
	// Results are kept oldest first: a full store drops the oldest.
	if (m_result_count == kResultCapacity)
	{
		for (u32 j = 1; j < m_result_count; ++j)
			m_results[j - 1] = m_results[j];
		--m_result_count;
	}
	Result& result = m_results[m_result_count++];
	result.id = request_id;
	result.status = status;
	result.applied = applied;
}

void ScriptLookQueue::CancelAll()
{
	for (u32 i = 0; i < m_pending_count; ++i)
	{
		StoreResult(m_pending[i].id, Cancelled, Fvector2{ 0.f, 0.f });
		m_pending[i] = {};
	}
	m_pending_count = 0;
}

void ScriptLookQueue::Apply(CCameraBase& camera, CBodycam& bodycam)
{
	for (u32 i = 0; i < m_pending_count; ++i)
	{
		const Request& request = m_pending[i];
		const float old_yaw = camera.yaw;
		const float old_pitch = camera.pitch;
		if (!fis_zero(request.delta.x))
			camera.Move(request.delta.x > 0.f ? kRIGHT : kLEFT, _abs(request.delta.x));
		if (!fis_zero(request.delta.y))
			camera.Move(request.delta.y > 0.f ? kUP : kDOWN, _abs(request.delta.y));

		Fvector2 applied;
		applied.set(angle_difference_signed(camera.yaw, old_yaw), angle_difference_signed(camera.pitch, old_pitch));
		if (request.mouse_look)
		{
			// Same as mouse look (CActor::ApplyMouseLook): the observer takes
			// the turn the camera took. Preserve follow/spring history.
			bodycam.AddMouseLookDelta(applied.x, applied.y);
		}
		else
			bodycam.RebaseLookDelta(applied.x, applied.y);
		StoreResult(request.id, Applied, applied);
		m_pending[i] = {};
	}
	m_pending_count = 0;
}
} // namespace Bodycam
