#include "stdafx.h"
#include "dx10StateManager.h"

#include "../dx10StateUtils.h"
#include "dx10StateCache.h"

dx10StateManager StateManagerImm;

//	DX10: TODO: Implement alpha referense control

dx10StateManager::dx10StateManager()
{
	//	If dx10StateManager would ever own any object
	//	implement correct state manager
	Reset();
}

dx10StateManager::~dx10StateManager()
{
	//	Don't own any object so no release is needed
}

//	Set all states to default
void dx10StateManager::Reset()
{
	UnmapConstants();

	m_pRState = 0;
	m_pDepthStencilState = 0;
	m_pBlendState = 0;

	m_uiStencilRef = 0;
	m_uiAlphaRef = 0;

	m_bRSNeedApply = true;
	m_bDSSNeedApply = true;
	m_bBSNeedApply = true;

	m_bRSChanged = false;
	m_bDSSChanged = false;
	m_bBSChanged = false;

	m_bRDInvalid = false;
	m_bDSDInvalid = false;
	m_bBDInvalid = false;

	dx10StateUtils::ResetDescription(m_RDesc);
	dx10StateUtils::ResetDescription(m_DSDesc);
	dx10StateUtils::ResetDescription(m_BDesc);

	m_bOverrideScissoring = false;
	m_bOverrideScissoringValue = FALSE;
	m_uiStencilMark = 0;
	m_uiSampleMask = 0xffffffff;
#ifdef USE_DX11
	m_premultipliedTargets = 0;
	m_premultipliedAdditive = false;
#endif
	m_BlendFactor[0] = m_BlendFactor[1] = m_BlendFactor[2] = m_BlendFactor[3] = 0.f;
}

void dx10StateManager::UnmapConstants()
{
	m_cAlphaRef = 0;
}

void dx10StateManager::SetRasterizerState(ID3DRasterizerState* pRState)
{
	m_bRSChanged = false;
	m_bRDInvalid = true;

	if (pRState != m_pRState)
	{
		m_pRState = pRState;
		m_bRSNeedApply = true;
	}

	if (m_bOverrideScissoring)
		EnableScissoring(m_bOverrideScissoringValue);
}

void dx10StateManager::SetDepthStencilState(ID3DDepthStencilState* pDSState)
{
	m_bDSSChanged = false;
	m_bDSDInvalid = true;

	if (pDSState != m_pDepthStencilState)
	{
		m_pDepthStencilState = pDSState;
		m_bDSSNeedApply = true;
	}
}

void dx10StateManager::SetBlendState(ID3DBlendState* pBlendState)
{
	m_bBSChanged = false;
	m_bBDInvalid = true;

	if (pBlendState != m_pBlendState)
	{
		m_pBlendState = pBlendState;
		m_bBSNeedApply = true;
	}
}

#ifdef USE_DX11
void dx10StateManager::SetPremultipliedTargets(u32 mask, bool additive)
{
	if (mask != m_premultipliedTargets || additive != m_premultipliedAdditive)
	{
		m_premultipliedTargets = mask;
		m_premultipliedAdditive = additive;
		m_bBSNeedApply = true;
	}
}
#endif

void dx10StateManager::SetStencilRef(UINT uiStencilRef)
{
	if (m_uiStencilRef != uiStencilRef)
	{
		m_uiStencilRef = uiStencilRef;
		m_bDSSNeedApply = true;
	}
}

void dx10StateManager::SetAlphaRef(UINT uiAlphaRef)
{
	if (m_uiAlphaRef != uiAlphaRef)
	{
		m_uiAlphaRef = uiAlphaRef;
		if (m_cAlphaRef) RCache.set_c(m_cAlphaRef, (float)m_uiAlphaRef / 255.0f);
	}
}

void dx10StateManager::BindAlphaRef(R_constant* C)
{
	m_cAlphaRef = C;
	if (m_cAlphaRef) RCache.set_c(m_cAlphaRef, (float)m_uiAlphaRef / 255.0f);
}

void dx10StateManager::ValidateRDesc()
{
	if (m_bRDInvalid)
	{
		if (m_pRState)
			m_pRState->GetDesc(&m_RDesc);
		else
			dx10StateUtils::ResetDescription(m_RDesc);

		m_bRDInvalid = false;
	}
}

void dx10StateManager::ValidateDSDesc()
{
	if (m_bDSDInvalid)
	{
		if (m_pDepthStencilState)
			m_pDepthStencilState->GetDesc(&m_DSDesc);
		else
			dx10StateUtils::ResetDescription(m_DSDesc);

		m_bDSDInvalid = false;
	}
}

void dx10StateManager::ValidateBDesc()
{
	if (m_bBDInvalid)
	{
		if (m_pBlendState)
			m_pBlendState->GetDesc(&m_BDesc);
		else
			dx10StateUtils::ResetDescription(m_BDesc);

		m_bBDInvalid = false;
	}
}

//	Sends states to DX10 runtime, creates new state objects if nessessary
void dx10StateManager::Apply()
{
	//	Apply rasterizer state
	if (m_bRSNeedApply || m_bRSChanged)
	{
		if (m_bRSChanged)
		{
			m_pRState = RSManager.GetState(m_RDesc);
			m_bRSChanged = false;
		}

		RContext()->RSSetState(m_pRState);
		m_bRSNeedApply = false;
	}

	//	Apply depth stencil state
	if (m_bDSSNeedApply || m_bDSSChanged)
	{
		if (m_bDSSChanged)
		{
			m_pDepthStencilState = DSSManager.GetState(m_DSDesc);
			m_bDSSChanged = false;
		}

		ID3DDepthStencilState* state = m_pDepthStencilState;
		UINT ref = m_uiStencilRef;
		if (m_uiStencilMark && state)
		{
			D3D_DEPTH_STENCIL_DESC desc;
			state->GetDesc(&desc);
			if (!desc.StencilEnable)
			{
				desc.StencilEnable = TRUE;
				desc.StencilReadMask = 0;
				desc.StencilWriteMask = u8(m_uiStencilMark);
				desc.FrontFace.StencilFunc = desc.BackFace.StencilFunc = D3D_COMPARISON_ALWAYS;
				desc.FrontFace.StencilPassOp = desc.BackFace.StencilPassOp = D3D_STENCIL_OP_REPLACE;
				desc.FrontFace.StencilFailOp = desc.BackFace.StencilFailOp = D3D_STENCIL_OP_KEEP;
				desc.FrontFace.StencilDepthFailOp = desc.BackFace.StencilDepthFailOp = D3D_STENCIL_OP_KEEP;
				state = DSSManager.GetState(desc);
				ref = m_uiStencilMark;
			}
		}
		RContext()->OMSetDepthStencilState(state, ref);
		m_bDSSNeedApply = false;
	}

	//	Apply blend state
	if (m_bBSNeedApply || m_bBSChanged)
	{
		if (m_bBSChanged)
		{
			m_pBlendState = BSManager.GetState(m_BDesc);
			m_bBSChanged = false;
		}

		ID3DBlendState* applied = m_pBlendState;
#ifdef USE_DX11
		if (m_premultipliedTargets)
		{
			// Derive a cached state without changing the material state. Disabling
			// the override must restore it even when the material does not change.
			D3D_BLEND_DESC desc;
			if (applied) applied->GetDesc(&desc);
			else dx10StateUtils::ResetDescription(desc);
			if (!desc.IndependentBlendEnable)
				for (u32 i = 1; i < 8; ++i) desc.RenderTarget[i] = desc.RenderTarget[0];
			desc.IndependentBlendEnable = TRUE;
			for (u32 i = 0; i < 8; ++i)
				if (m_premultipliedTargets & (1u << i))
				{
					auto& target = desc.RenderTarget[i];
					target.BlendEnable = m_premultipliedAdditive;
					target.SrcBlend = target.SrcBlendAlpha = D3D11_BLEND_ONE;
					target.DestBlend = target.DestBlendAlpha = m_premultipliedAdditive ? D3D11_BLEND_ONE : D3D11_BLEND_ZERO;
					target.BlendOp = target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
				}
			applied = BSManager.GetState(desc);
		}
#endif
		RContext()->OMSetBlendState(applied, m_BlendFactor, m_uiSampleMask);
		m_bBSNeedApply = false;
	}
}

void dx10StateManager::SetStencil(u32 Enable, u32 Func, u32 Ref, u32 Mask, u32 WriteMask, u32 Fail, u32 Pass, u32 ZFail)
{
	ValidateDSDesc();

	// Simple filter
	//if (stencil_enable		!= _enable)		{ stencil_enable=_enable;		CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILENABLE,		_enable				)); }
	BOOL BEnable = (BOOL)Enable;
	if (m_DSDesc.StencilEnable != BEnable)
	{
		m_bDSSChanged = true;
		m_DSDesc.StencilEnable = BEnable;
	}

	if (!m_DSDesc.StencilEnable) return;

	//if (stencil_func		!= _func)		{ stencil_func=_func;			CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILFUNC,		_func				)); }
	D3D_COMPARISON_FUNC SFunc =
		dx10StateUtils::ConvertCmpFunction(D3DCMPFUNC(Func));

	if ((m_DSDesc.FrontFace.StencilFunc != SFunc)
		|| (m_DSDesc.BackFace.StencilFunc != SFunc))
	{
		m_bDSSChanged = true;
		m_DSDesc.FrontFace.StencilFunc = SFunc;
		m_DSDesc.BackFace.StencilFunc = SFunc;
	}

	//if (stencil_ref			!= _ref)		{ stencil_ref=_ref;				CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILREF,			_ref				)); }
	SetStencilRef(Ref);

	//if (stencil_mask		!= _mask)		{ stencil_mask=_mask;			CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILMASK,		_mask				)); }
	UINT8 SMask = (UINT8)Mask;
	if (m_DSDesc.StencilReadMask != SMask)
	{
		m_bDSSChanged = true;
		m_DSDesc.StencilReadMask = SMask;
	}

	//if (stencil_writemask	!= _writemask)	{ stencil_writemask=_writemask;	CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILWRITEMASK,	_writemask			)); }
	SMask = (UINT8)WriteMask;
	if (m_DSDesc.StencilWriteMask != SMask)
	{
		m_bDSSChanged = true;
		m_DSDesc.StencilWriteMask = SMask;
	}

	//if (stencil_fail		!= _fail)		{ stencil_fail=_fail;			CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILFAIL,		_fail				)); }
	D3D_STENCIL_OP SOp =
		dx10StateUtils::ConvertStencilOp(D3DSTENCILOP(Fail));
	if ((m_DSDesc.FrontFace.StencilFailOp != SOp)
		|| (m_DSDesc.BackFace.StencilFailOp != SOp))
	{
		m_bDSSChanged = true;
		m_DSDesc.FrontFace.StencilFailOp = SOp;
		m_DSDesc.BackFace.StencilFailOp = SOp;
	}

	//if (stencil_pass		!= _pass)		{ stencil_pass=_pass;			CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILPASS,		_pass				)); }
	SOp = dx10StateUtils::ConvertStencilOp(D3DSTENCILOP(Pass));
	if ((m_DSDesc.FrontFace.StencilPassOp != SOp)
		|| (m_DSDesc.BackFace.StencilPassOp != SOp))
	{
		m_bDSSChanged = true;
		m_DSDesc.FrontFace.StencilPassOp = SOp;
		m_DSDesc.BackFace.StencilPassOp = SOp;
	}

	//if (stencil_zfail		!= _zfail)		{ stencil_zfail=_zfail;			CHK_DX(HW.pDevice->SetRenderState	( D3DRS_STENCILZFAIL,		_zfail				)); }
	SOp = dx10StateUtils::ConvertStencilOp(D3DSTENCILOP(ZFail));
	if ((m_DSDesc.FrontFace.StencilDepthFailOp != SOp)
		|| (m_DSDesc.BackFace.StencilDepthFailOp != SOp))
	{
		m_bDSSChanged = true;
		m_DSDesc.FrontFace.StencilDepthFailOp = SOp;
		m_DSDesc.BackFace.StencilDepthFailOp = SOp;
	}
}


void dx10StateManager::SetDepthFunc(u32 Func)
{
	ValidateDSDesc();

	//if (z_func!=_func)
	//{
	//	z_func = _func;
	//	CHK_DX(HW.pDevice->SetRenderState( D3DRS_ZFUNC, _func));
	//}

	D3D_COMPARISON_FUNC DFunc =
		dx10StateUtils::ConvertCmpFunction(D3DCMPFUNC(Func));
	if (m_DSDesc.DepthFunc != DFunc)
	{
		m_bDSSChanged = true;
		m_DSDesc.DepthFunc = DFunc;
	}
}


void dx10StateManager::SetDepthEnable(u32 Enable)
{
	ValidateDSDesc();

	//if (z_enable != _enable)
	//{ 
	//	z_enable=_enable;
	//	CHK_DX(HW.pDevice->SetRenderState	( D3DRS_ZENABLE, _enable )); 
	//}

	BOOL BEnable = (BOOL)Enable;
	if (m_DSDesc.DepthEnable != BEnable)
	{
		m_bDSSChanged = true;
		m_DSDesc.DepthEnable = BEnable;
	}
}

void dx10StateManager::SetDepthWriteEnable(u32 Enable)
{
	ValidateDSDesc();

	const bool write = m_DSDesc.DepthWriteMask != D3D_DEPTH_WRITE_MASK_ZERO;
	if (write != !!Enable)
	{
		m_bDSSChanged = true;
		m_DSDesc.DepthWriteMask = Enable ? D3D_DEPTH_WRITE_MASK_ALL : D3D_DEPTH_WRITE_MASK_ZERO;
	}
}

void dx10StateManager::SetColorWriteEnable(u32 WriteMask)
{
	ValidateBDesc();

	//if (colorwrite_mask		!= _mask)		{ 
	//	colorwrite_mask=_mask;		
	//	CHK_DX(HW.pDevice->SetRenderState	( D3DRS_COLORWRITEENABLE,	_mask	));	
	//	CHK_DX(HW.pDevice->SetRenderState	( D3DRS_COLORWRITEENABLE1,	_mask	));	
	//	CHK_DX(HW.pDevice->SetRenderState	( D3DRS_COLORWRITEENABLE2,	_mask	));	
	//	CHK_DX(HW.pDevice->SetRenderState	( D3DRS_COLORWRITEENABLE3,	_mask	));	
	//}

	UINT8 WMask = (UINT8)WriteMask;

	bool bNeedUpdate = false;
	for (int i = 0; i < 4; ++i)
	{
#ifdef USE_DX11
		if (m_BDesc.RenderTarget[i].RenderTargetWriteMask != WMask)
#else
		if (m_BDesc.RenderTargetWriteMask[i] != WMask)
#endif
			bNeedUpdate = true;
	}

	if (bNeedUpdate)
	{
		m_bBSChanged = true;
		for (int i = 0; i < 4; ++i)
#ifdef USE_DX11
			m_BDesc.RenderTarget[i].RenderTargetWriteMask = WMask;
#else
			m_BDesc.RenderTargetWriteMask[i] = WMask;
#endif
	}
}

void dx10StateManager::SetSampleMask(u32 SampleMask)
{
	if (m_uiSampleMask != SampleMask)
	{
		m_uiSampleMask = SampleMask;
		m_bBSNeedApply = true;
	}
}

void dx10StateManager::SetBlendFactor(float Factor)
{
	if (m_BlendFactor[0] != Factor)
	{
		m_BlendFactor[0] = m_BlendFactor[1] = m_BlendFactor[2] = m_BlendFactor[3] = Factor;
		m_bBSNeedApply = true;
	}
}

void dx10StateManager::SetFillMode(u32 Mode)
{
	ValidateRDesc();

	D3D_FILL_MODE CMode = dx10StateUtils::ConvertFillMode((D3DFILLMODE)Mode);
	if (m_RDesc.FillMode != CMode)
	{
		m_bRSChanged = true;
		m_RDesc.FillMode = CMode;
	}
}

void dx10StateManager::SetCullMode(u32 Mode)
{
	ValidateRDesc();
	//if (cull_mode		!= _mode)		{ cull_mode = _mode;			CHK_DX(HW.pDevice->SetRenderState	( D3DRS_CULLMODE,			_mode				)); }

	D3D_CULL_MODE CMode =
		dx10StateUtils::ConvertCullMode((D3DCULL)Mode);
	if (m_RDesc.CullMode != CMode)
	{
		m_bRSChanged = true;
		m_RDesc.CullMode = CMode;
	}
}

void dx10StateManager::SetMultisample(u32 Enable)
{
	ValidateRDesc();

	if (m_RDesc.MultisampleEnable != BOOL(Enable))
	{
		m_bRSChanged = true;
		m_RDesc.MultisampleEnable = BOOL(Enable);
	}
}

void dx10StateManager::EnableScissoring(BOOL bEnable)
{
	ValidateRDesc();

	if (m_RDesc.ScissorEnable != bEnable)
	{
		m_bRSChanged = true;
		m_RDesc.ScissorEnable = bEnable;
	}
}

void dx10StateManager::MarkStencil(u32 bit)
{
	m_uiStencilMark = bit;
	m_bDSSNeedApply = true;
}

void dx10StateManager::OverrideScissoring(bool bOverride, BOOL bValue)
{
	m_bOverrideScissoring = bOverride;
	m_bOverrideScissoringValue = bValue;

	if (m_bOverrideScissoring)
		EnableScissoring(m_bOverrideScissoringValue);
	else
	{
		if (m_bRSChanged)
		{
			D3D_RASTERIZER_DESC tmpDesc;

			if (m_pRState)
				m_pRState->GetDesc(&tmpDesc);
			else
				dx10StateUtils::ResetDescription(tmpDesc);

			m_RDesc.ScissorEnable = tmpDesc.ScissorEnable;
		}
	}
}
