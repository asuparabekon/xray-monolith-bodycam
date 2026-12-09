#pragma once
// Records draws on a D3D11 deferred context through its own backend and state caches (render_context::RECORDER),
// for the immediate context to execute at the point the draws would have run.
//   main thread:      fork()                 the immediate state recording starts from
//   recording thread: begin() ... end()      one command list; repeat for consecutive passes
//   main thread:      execute(list)          in order, where each pass would have been drawn
// Each list continues from the previous list's end state (the first from the fork). Executing a list hands its end
// state back to the immediate context: state objects, targets, transforms, viewport and the constant lines it wrote,
// so the work behaves as if drawn in place.
#ifdef USE_DX11
#include "render_context.h"
#include "../xrRenderDX10/StateManager/dx10StateManager.h"

class render_recorder
{
public:
	enum { MAX_LISTS = 16 };

	bool create(); // false: no deferred context, callers draw in place
	void destroy();
	bool ready() const { return m_deferred != nullptr; }
	u32 free_lists() const { return MAX_LISTS - m_recorded; }

	void fork(); // a second fork in the same frame keeps that frame's lists that are not executed yet
	void begin(int phase); // the phase the recorded pass draws in
	u32 end();
	void execute(u32 list);

private:
	struct Targets
	{
		ID3DRenderTargetView* rt[4] = {};
		ID3DDepthStencilView* zb = nullptr;
		Fmatrix w, v, p;
		UINT viewports = 0;
		D3D11_VIEWPORT viewport[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
	};
	struct Constants
	{
		dx10ConstantBuffer* cb;
		xr_vector<u8> data;
		xr_vector<u64> lines;
	};
	struct List
	{
		ID3D11CommandList* list = nullptr;
		dx10StateManager state;
		Targets targets;
		render_context::object_light light;
		xr_vector<Constants> constants;
		xr_vector<ref_texture> stream_requests; // made by the main thread when the list executes
	};

	void bind(const Targets& t); // into the current backend and context
	void read(Targets& t, ID3D11DeviceContext* context);

	ID3D11DeviceContext* m_deferred = nullptr;
	render_context m_ctx = {};
	render_context* m_prev = nullptr;
	xr_vector<dx10ConstantBuffer*> m_touched;
	xr_vector<CTexture*> m_stream_requests;
	Targets m_start; // what the next list starts from
	List m_lists[MAX_LISTS];
	u32 m_recorded = 0;
	u32 m_fork_frame = u32(-1);
};

extern render_recorder g_render_recorder;

// r__sun_record verify: copies the depth target after the recorded draw (step 0), then after the same draw done
// directly (step 1) and logs how many texels differ ([RECORDER-VERIFY])
void recorder_verify_depth(ID3D11Texture2D* depth, u32 step, u32 label);
#endif
