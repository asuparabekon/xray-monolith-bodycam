#ifndef	dx10SamplerStateCache_included
#define	dx10SamplerStateCache_included
#pragma once


class dx10SamplerStateCache
{
public:
	enum
	{
		hInvalidHandle = 0xFFFFFFFF
	};

	//	State handle
	typedef u32 SHandle;
	typedef xr_vector<SHandle> HArray;
public:
	dx10SamplerStateCache();
	~dx10SamplerStateCache();

	void ClearStateArray();

	SHandle GetState(D3D_SAMPLER_DESC& desc);

	void VSApplySamplers(HArray& samplers);
	void PSApplySamplers(HArray& samplers);
	void GSApplySamplers(HArray& samplers);
#ifdef USE_DX11
	void HSApplySamplers(HArray& samplers);
	void DSApplySamplers(HArray& samplers);
	void CSApplySamplers(HArray& samplers);
#endif

	void SetMaxAnisotropy(u32 uiMaxAniso);
	void SetMipLODBias(float uiMipLODBias);
	// UPSCALER: the main scene renders below display size and samples with this extra bias while it is in use
	void SetSceneMipBias(float bias);
	void UseSceneMipBias(bool use) { m_bSceneMipBias = use; }

	//	Marks all device sample as unused
	void ResetDeviceState();

	// a recorder's cache: the same states and settings as `from`, owned by `from`, nothing bound yet
	void ShareStatesFrom(const dx10SamplerStateCache& from);

	//	Private declarations
private:
	typedef ID3DSamplerState IDeviceState;
	typedef D3D_SAMPLER_DESC StateDecs;

	struct StateRecord
	{
		u32 m_crc;
		IDeviceState* m_pState;
		IDeviceState* m_pSceneState;
	};

private:
	void CreateState(StateDecs desc, IDeviceState** ppIState);
	void CreateSceneState(StateRecord& rec);
	SHandle FindState(const StateDecs& desc, u32 StateCRC);

	void PrepareSamplerStates(
		HArray& samplers,
		ID3DSamplerState* pSS[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT],
		SHandle pCurrentState[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT],
		u32& uiMin,
		u32& uiMax
	) const;

	//	Private data
private:
	//	This must be cleared on device destroy
	xr_vector<StateRecord> m_StateArray;

	SHandle m_aPSSamplers[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
	SHandle m_aVSSamplers[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
	SHandle m_aGSSamplers[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
#ifdef USE_DX11
	SHandle m_aHSSamplers[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
	SHandle m_aDSSamplers[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
	SHandle m_aCSSamplers[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT];
#endif

	u32 m_uiMaxAnisotropy;
	float m_uiMipLODBias;	
	float m_fSceneMipBias;
	bool m_bSceneMipBias;
	bool m_bSharedStates = false; // the states belong to another cache, never released here
};

extern dx10SamplerStateCache SSManagerImm;
#include "../../xrRender/render_context.h"
#define SSManager (*g_render_ctx->samplers)

#endif	//	dx10SamplerStateCache_included
