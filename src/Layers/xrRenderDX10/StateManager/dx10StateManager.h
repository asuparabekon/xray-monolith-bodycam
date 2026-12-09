#ifndef	dx10StateManager_included
#define	dx10StateManager_included
#pragma once

class dx10StateManager
{
public:
	dx10StateManager();
	~dx10StateManager();

	//	Set all states to default
	void Reset();
	//	Send all three state objects again at the next Apply (the context they were sent to was reset or is new)
	void ReapplyAll() { m_bRSNeedApply = m_bDSSNeedApply = m_bBSNeedApply = true; }
	//	Sends states to DX10 runtime, creates new state objects if nesessary
	void Apply();

	//	Unmaps all constant bindings.
	void UnmapConstants();

	//	Set appropriate state. The fastest method. Prefer this code.
	void SetRasterizerState(ID3DRasterizerState* pRState);
	void SetDepthStencilState(ID3DDepthStencilState* pDSState);
	void SetBlendState(ID3DBlendState* pBlendState);
#ifdef USE_DX11
	// Override only selected MRTs; keep material blending on the other targets.
	void SetPremultipliedTargets(u32 mask, bool additive);
	u32 PremultipliedTargets() const { return m_premultipliedTargets; }
	bool PremultipliedAdditive() const { return m_premultipliedAdditive; }
#endif
	void SetStencilRef(UINT uiStencilRef);
	void SetAlphaRef(UINT uiAlphaRef);

	void BindAlphaRef(R_constant* C);

	//	The slowest (but finer) method
	//	Can create state objects in runtime
	//	These functions accept only DX9 style constants
	//	Don't use these directly. Only via RCache to allow it
	//	to route calls to DX9
	//	TODO: replace u32 with appropriate DX9 enums to avoid confusion
	void SetStencil(u32 Enable, u32 Func, u32 Ref, u32 Mask, u32 WriteMask, u32 Fail, u32 Pass, u32 ZFail);
	void SetDepthFunc(u32 Func);
	void SetDepthEnable(u32 Enable);
	void SetDepthWriteEnable(u32 Enable);
	void SetColorWriteEnable(u32 WriteMask);
	void SetFillMode(u32 Mode);
	void SetCullMode(u32 Mode);
	void SetMultisample(u32 Enable);
	void SetSampleMask(u32 Mask);
	void SetBlendFactor(float Factor);

	void EnableScissoring(BOOL bEnable = TRUE);

	//	Functions which override value even if new state was set up.
	//	Reset value to current state's value if override is disabled.
	void OverrideScissoring(bool bOverride = true, BOOL bValue = TRUE);
	// UPSCALER: draws whose state leaves the stencil off write this stencil bit; 0 stops
	void MarkStencil(u32 bit);

private:
	void ValidateRDesc();
	void ValidateDSDesc();
	void ValidateBDesc();

private:
	//	All states are supposed to live along all application lifetime
	ID3DRasterizerState* m_pRState; //	Weak link
	ID3DDepthStencilState* m_pDepthStencilState; //	Weak link
	ID3DBlendState* m_pBlendState; //	Weak link

#ifdef USE_DX11
	u32 m_premultipliedTargets = 0;
	bool m_premultipliedAdditive = false;
#endif
	UINT m_uiStencilRef;
	UINT m_uiAlphaRef;

	//	If will need more constants create support class instead
	R_constant* m_cAlphaRef;

	//	Appropriate state should be applied
	bool m_bRSNeedApply;
	bool m_bDSSNeedApply;
	bool m_bBSNeedApply;

	//	Appropriate state is invalid. 
	//	Get a new state from cache by description before apply.
	bool m_bRSChanged;
	bool m_bDSSChanged;
	bool m_bBSChanged;

	//	Appropriate description is invalid.
	//	Init description before changing.
	bool m_bRDInvalid;
	bool m_bDSDInvalid;
	bool m_bBDInvalid;

	//	Cached state descriptions
	//	Valid only if *Valid flag is set
	D3D_RASTERIZER_DESC m_RDesc;
	D3D_DEPTH_STENCIL_DESC m_DSDesc;
	D3D_BLEND_DESC m_BDesc;

	bool m_bOverrideScissoring;
	BOOL m_bOverrideScissoringValue;
	u32 m_uiStencilMark;
	UINT m_uiSampleMask;
	FLOAT m_BlendFactor[4];
};

extern dx10StateManager StateManagerImm;
#include "../../xrRender/render_context.h"
#define StateManager (*g_render_ctx->state)

#endif	//	dx10StateManager_included
