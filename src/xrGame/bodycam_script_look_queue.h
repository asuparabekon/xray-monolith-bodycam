#pragma once

class CCameraBase;

namespace Bodycam
{
class CBodycam;

// Script-requested first-person look deltas, applied on the next camera update.
// Each request leaves a result until a script polls it. When results are full
// the oldest unpolled one is dropped; polling its id then finds nothing.
class ScriptLookQueue
{
public:
	enum Status : u8
	{
		Pending,
		Applied,
		Cancelled,
	};
	// Rejects non-finite input and clamps each axis to +-pi/2. Returns 0 when rejected or the pending queue is full.
	u32 Queue(float yaw_delta, float pitch_delta, bool mouse_look);
	bool Poll(u32 request_id, Status& status, Fvector2& applied);
	bool Cancel(u32 request_id);
	void CancelAll();
	void Apply(CCameraBase& camera, CBodycam& bodycam);
	bool Empty() const { return m_pending_count == 0; }

private:
	struct Request
	{
		u32 id = 0;
		Fvector2 delta = { 0.f, 0.f };
		bool mouse_look = false;
	};
	struct Result
	{
		u32 id = 0;
		Status status = Cancelled;
		Fvector2 applied = { 0.f, 0.f };
	};
	static constexpr u32 kPendingCapacity = 16;
	static constexpr u32 kResultCapacity = 32;
	void StoreResult(u32 request_id, Status status, const Fvector2& applied);
	Request m_pending[kPendingCapacity] = {};
	Result m_results[kResultCapacity] = {};
	u32 m_pending_count = 0;
	u32 m_result_count = 0;
};
} // namespace Bodycam
