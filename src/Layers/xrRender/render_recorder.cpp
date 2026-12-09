#include "stdafx.h"
#pragma hdrstop

#ifdef USE_DX11
#include "render_recorder.h"
void tree_wind_frame_update(); // FTreeVisual.cpp
#include "ResourceManager.h"
#include "dxRenderDeviceRender.h"
#include "../xrRenderDX10/dx10ConstantBuffer.h"
#include "../xrRenderDX10/StateManager/dx10StateManager.h"
#include "../xrRenderDX10/StateManager/dx10ShaderResourceStateCache.h"
#include "../xrRenderDX10/StateManager/dx10SamplerStateCache.h"

void dsgraph_tree_ring_restart();

render_recorder g_render_recorder;

namespace
{
ID3D11Texture2D* s_verify_stage[2] = {};
D3D11_TEXTURE2D_DESC s_verify_desc = {};
}

bool render_recorder::create()
{
	if (FAILED(HW.pDevice->CreateDeferredContext(0, &m_deferred)))
	{
		Msg("! [RECORDER] no deferred context, recorded passes draw in place");
		m_deferred = nullptr;
		return false;
	}
	m_ctx.index = render_context::RECORDER;
	m_ctx.backend = xr_new<CBackend>();
	m_ctx.state = xr_new<dx10StateManager>();
	m_ctx.srvs = xr_new<dx10ShaderResourceStateCache>();
	m_ctx.samplers = xr_new<dx10SamplerStateCache>();
	m_ctx.context = m_deferred;
	m_ctx.touched = &m_touched;
	m_ctx.stream_requests = &m_stream_requests;
	render_context* prev = g_render_ctx;
	g_render_ctx = &m_ctx; // the backend's streams and debug geometry belong to the recorder
	m_ctx.backend->OnDeviceCreate();
	g_render_ctx = prev;
	return true;
}

void render_recorder::destroy()
{
	_RELEASE(s_verify_stage[0]);
	_RELEASE(s_verify_stage[1]);
	s_verify_desc = {};
	if (!m_deferred)
		return;
	for (List& l : m_lists)
	{
		_RELEASE(l.list);
		l.constants.clear();
		l.stream_requests.clear();
	}
	m_touched.clear();
	m_stream_requests.clear();
	m_recorded = 0;
	render_context* prev = g_render_ctx;
	g_render_ctx = &m_ctx;
	m_ctx.backend->OnDeviceDestroy();
	g_render_ctx = prev;
	xr_delete(m_ctx.backend);
	xr_delete(m_ctx.state);
	xr_delete(m_ctx.srvs);
	xr_delete(m_ctx.samplers);
	_RELEASE(m_deferred);
}

void render_recorder::fork()
{
	VERIFY(m_deferred && !m_prev);
	const bool same_frame = m_fork_frame == Device.dwFrame;
	bool pending = false;
	for (u32 i = 0; i < m_recorded; ++i)
		if (m_lists[i].list)
		{
			if (same_frame) // recorded this frame, executed later this frame
			{
				pending = true;
				continue;
			}
			_RELEASE(m_lists[i].list); // recorded but never executed (an aborted frame): its work is dropped
			m_lists[i].constants.clear();
			m_lists[i].stream_requests.clear();
		}
	if (!pending)
		m_recorded = 0;
	m_fork_frame = Device.dwFrame;
	tree_wind_frame_update(); // the recorded trees then only read the frame's wind
	*m_ctx.state = StateManagerImm;
	m_ctx.light = g_render_ctx_imm.light;
	m_ctx.samplers->ShareStatesFrom(SSManagerImm);
	DEV->RecorderSeedConstantBuffers();
	read(m_start, HW.pContext);
}

void render_recorder::begin(int phase)
{
	VERIFY(m_deferred && !m_prev && m_recorded < MAX_LISTS);
	m_prev = g_render_ctx;
	g_render_ctx = &m_ctx;
	m_ctx.phase = phase;
	m_ctx.svp_pass = false;
	// a deferred context starts every list at its defaults: send everything again
	m_ctx.state->ReapplyAll();
	m_ctx.srvs->ResetDeviceState();
	m_ctx.samplers->ResetDeviceState();
	RCache.Invalidate();
	bind(m_start);
	RCache.Vertex.Flush(); // a command list's first map of a dynamic buffer must discard
	RCache.Index.Flush();
	dsgraph_tree_ring_restart();
}

u32 render_recorder::end()
{
	VERIFY(g_render_ctx == &m_ctx);
	List& l = m_lists[m_recorded];
	read(l.targets, m_deferred);
	m_start = l.targets;
	l.state = *m_ctx.state;
	l.light = m_ctx.light;
	l.constants.resize(m_touched.size());
	for (u32 i = 0; i < m_touched.size(); ++i)
	{
		l.constants[i].cb = m_touched[i];
		m_touched[i]->RecorderTake(l.constants[i].data, l.constants[i].lines);
	}
	m_touched.clear();
	l.stream_requests.assign(m_stream_requests.begin(), m_stream_requests.end());
	m_stream_requests.clear();
	CHK_DX(m_deferred->FinishCommandList(FALSE, &l.list));
	g_render_ctx = m_prev;
	m_prev = nullptr;
	return m_recorded++;
}

void render_recorder::execute(u32 index)
{
	VERIFY(g_render_ctx == &g_render_ctx_imm && index < m_recorded);
	List& l = m_lists[index];
	HW.pContext->ExecuteCommandList(l.list, FALSE);
	_RELEASE(l.list);

	// the immediate context is back at its defaults: take over the list's end state, as if drawn in place
	StateManagerImm = l.state;
	StateManagerImm.ReapplyAll();
	g_render_ctx_imm.light = l.light;
	SRVSManagerImm.ResetDeviceState();
	SSManagerImm.ResetDeviceState();
	RCache.Invalidate();
	bind(l.targets);
	for (const Constants& c : l.constants)
		c.cb->RecorderCopyBack(c.data.data(), c.lines.data());
	l.constants.clear();
	for (const ref_texture& t : l.stream_requests)
		texture_stream::request(t);
	l.stream_requests.clear();
}

void render_recorder::bind(const Targets& t)
{
	for (u32 i = 0; i < 4; ++i)
		RCache.set_RT(t.rt[i], i);
	RCache.set_ZB(t.zb);
	RCache.set_xform_world(t.w);
	RCache.set_xform_view(t.v);
	RCache.set_xform_project(t.p);
	if (t.viewports)
		RContext()->RSSetViewports(t.viewports, t.viewport);
}

void render_recorder::read(Targets& t, ID3D11DeviceContext* context)
{
	for (u32 i = 0; i < 4; ++i)
		t.rt[i] = RCache.get_RT(i);
	t.zb = RCache.get_ZB();
	t.w = RCache.xforms.m_w;
	t.v = RCache.xforms.m_v;
	t.p = RCache.xforms.m_p;
	t.viewports = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
	context->RSGetViewports(&t.viewports, t.viewport);
}
#endif

#ifdef USE_DX11
void recorder_verify_depth(ID3D11Texture2D* depth, u32 step, u32 label)
{
	D3D11_TEXTURE2D_DESC desc;
	depth->GetDesc(&desc);
	if (!s_verify_stage[0] || desc.Width != s_verify_desc.Width || desc.Height != s_verify_desc.Height || desc.Format != s_verify_desc.Format)
	{
		_RELEASE(s_verify_stage[0]);
		_RELEASE(s_verify_stage[1]);
		s_verify_desc = desc;
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		desc.MiscFlags = 0;
		if (FAILED(HW.pDevice->CreateTexture2D(&desc, nullptr, &s_verify_stage[0])) ||
			FAILED(HW.pDevice->CreateTexture2D(&desc, nullptr, &s_verify_stage[1])))
		{
			_RELEASE(s_verify_stage[0]);
			_RELEASE(s_verify_stage[1]);
			return;
		}
	}
	HW.pContext->CopyResource(s_verify_stage[step], depth);
	if (step != 1)
		return;
	const bool d24 = s_verify_desc.Format == DXGI_FORMAT_R24G8_TYPELESS || s_verify_desc.Format == DXGI_FORMAT_D24_UNORM_S8_UINT;
	u32 mismatched = 0, worst = 0, cleared_a = 0, cleared_b = 0, center_a = 0, center_b = 0;
	const u32 clear = d24 ? 0xFFFFFF : 0x3F800000; // depth 1.0
	D3D11_MAPPED_SUBRESOURCE a, b;
	if (SUCCEEDED(HW.pContext->Map(s_verify_stage[0], 0, D3D11_MAP_READ, 0, &a)))
	{
		if (SUCCEEDED(HW.pContext->Map(s_verify_stage[1], 0, D3D11_MAP_READ, 0, &b)))
		{
			for (u32 y = 0; y < s_verify_desc.Height; ++y)
			{
				const u32* ra = (const u32*)((const u8*)a.pData + y * a.RowPitch);
				const u32* rb = (const u32*)((const u8*)b.pData + y * b.RowPitch);
				for (u32 x = 0; x < s_verify_desc.Width; ++x)
				{
					const u32 va = d24 ? ra[x] & 0xFFFFFF : ra[x];
					const u32 vb = d24 ? rb[x] & 0xFFFFFF : rb[x];
					if (va != vb)
						++mismatched, worst = _max(worst, va > vb ? va - vb : vb - va);
					cleared_a += va == clear, cleared_b += vb == clear;
					if (y == s_verify_desc.Height / 2 && x == s_verify_desc.Width / 2)
						center_a = va, center_b = vb;
				}
			}
			HW.pContext->Unmap(s_verify_stage[1], 0);
		}
		HW.pContext->Unmap(s_verify_stage[0], 0);
	}
	Msg("* [RECORDER-VERIFY] frame=%u pass=%u size=%ux%u format=%u mismatched=%u worst=%u cleared(recorded/direct)=%u/%u "
		"center=%08x/%08x", Device.dwFrame, label, s_verify_desc.Width, s_verify_desc.Height, u32(s_verify_desc.Format),
		mismatched, worst, cleared_a, cleared_b, center_a, center_b);
}
#endif
