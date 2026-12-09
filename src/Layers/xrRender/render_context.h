#pragma once
// The render context a thread records draws into: backend, state caches and device context. The main thread's is
// the immediate one (the global backend and caches, HW.pContext); a worker binds its own while it records, so code
// written against RCache, StateManager, SRVSManager, SSManager and RContext() records wherever it runs.

class CBackend;
class dx10StateManager;
class dx10ShaderResourceStateCache;
class dx10SamplerStateCache;
class dx10ConstantBuffer;
class CTexture;
struct ID3D11DeviceContext;

struct render_context
{
	enum { IMMEDIATE = 0, RECORDER = 1, COUNT = 2 };
	u32 index; // which per-context copy of shared resources (constant buffers, tree instance ring) it uses
	CBackend* backend;
	dx10StateManager* state;
	dx10ShaderResourceStateCache* srvs;
	dx10SamplerStateCache* samplers;
	ID3D11DeviceContext* context; // nullptr: the immediate context, HW.pContext

	// Renderer state the draw path reads that is the main thread's on the immediate context. A recorder draws one
	// pass while the main thread draws others, so it carries the values its pass would have seen.
	int phase = -1; // >= 0: the phase this context draws in, else CRender::phase
	bool svp_pass = false; // the SVP pass flag, for non-immediate contexts
	// apply_object's per-object lighting, read by the following draws of the same context
	struct object_light
	{
		float o_hemi = 0.f;
		float o_sun = 0.f;
		float o_hemi_cube[6] = {};
		bool o_hotness_own = false;
	} light;
	// constant buffers written since the recorder's last list ended, nullptr on the immediate context
	xr_vector<dx10ConstantBuffer*>* touched = nullptr;
	// streamed textures bound since the recorder's last list ended (the streaming lists are the main thread's),
	// nullptr on the immediate context
	xr_vector<CTexture*>* stream_requests = nullptr;
};

extern render_context g_render_ctx_imm;
extern thread_local render_context* g_render_ctx;

#define RContext() (g_render_ctx->context ? g_render_ctx->context : HW.pContext)
