#ifndef SH_TEXTURE_H
#define SH_TEXTURE_H
#pragma once

#include "../../xrCore/xr_resource.h"
#include "reticle_glow_settings.h"

class ENGINE_API CAviPlayerCustom;
class CTheoraSurface;
class CGIFAnimationPlayer;
struct TextureStreamSequence;

class ECORE_API CTexture : public xr_resource_named
{
public:
	//	Since DX10 allows up to 128 unique textures, 
	//	distance between enum values should be at leas 128
	enum ResourceShaderType //	Don't change this since it's hardware-dependent
	{
		rstPixel = 0,
		//	Default texture offset
		rstVertex = D3DVERTEXTEXTURESAMPLER0,
		rstGeometry = rstVertex + 256,
		rstHull = rstGeometry + 256,
		rstDomain = rstHull + 256,
		rstCompute = rstDomain + 256,
		rstInvalid = rstCompute + 256
	};

public:
	void __stdcall apply_load(u32 stage);
	void __stdcall apply_theora(u32 stage);
	void __stdcall apply_avi(u32 stage);
	void __stdcall apply_seq(u32 stage);
    void __stdcall apply_gif(u32 stage);
	void __stdcall apply_normal(u32 stage);

#if defined(USE_DX10) || defined(USE_DX11)
    std::atomic<bool> loadQueued{false};
    u64 transitionSourceKey = 0;
    u64 ReuseSourceKey() const;
#ifdef USE_DX11
    // Texture streaming (dx11TextureStreaming.inl). Published with the initial load;
    // subsequent changes are render-thread only. Mips index the full source chain.
    u64 streamSourceKey = 0; // 0: not streamed
    u32 streamAccountedBytes = 0;
    u32 streamMip = 0; // most detailed resident mip
    u32 streamMinimumMip = 0;
    u32 streamBaseMip = 0;
    u32 streamValidMips = 0; // bitmask of D3D11-valid top mips (BC formats require 4x4 alignment)
    u32 streamDemand = 0;
    u32 streamStableDemand = 0;
    u32 streamDemandSince = 0;
    u32 streamWidth = 0;
    u32 streamHeight = 0;
    u32 streamHintFrame = 0;
    u32 streamLastVisible = 0;
    u32 streamFadeStart = 0;
    float streamPriority = 0.f;
    float streamFade = 0.f; // MinLOD fade: >0 from this LOD down to 0, <0 from 0 up to -streamFade
    bool streamTracked = false;
    bool streamRequested = false;
    bool streamDdsOnly = false;
    TextureStreamSequence* streamSequence = nullptr;
    ID3DBaseTexture* TryLoadStreamBase(u32& bytes);
    void AdoptStreamTexture(ID3DBaseTexture* surface, ID3DShaderResourceView* view,
        u32 mip, u32 bytes, ID3DBaseTexture*& oldSurface, ID3DShaderResourceView*& oldView);
    void SetStreamMinLOD(float lod);
    void CancelStreaming();
    void stream_request(); // texture_stream::request, deferred to the main thread from a recording worker
    bool LoadStreamSequence(LPCSTR path);
    void ApplyStreamSequence(u32 stage);
    void ReleaseStreamSequence();
#endif
#endif
    bool IsLoading() const {
#if defined(USE_DX10) || defined(USE_DX11)
        if(loadQueued.load(std::memory_order_acquire)) return true;
#endif
        return bLoading.load(std::memory_order_acquire);
    }
	void Preload();
	void Load();
	void PostLoad();
	void Unload(void);
	//	void								Apply			(u32 dwStage);

	void surface_set(ID3DBaseTexture* surf);
	ID3DBaseTexture* surface_get();

	IC BOOL isUser() { return flags.bUser; }
	IC u32 get_Width()
	{
		desc_enshure();
#ifdef USE_DX11
        if (streamAccountedBytes || streamSequence) return streamWidth;
#endif
		return desc.Width;
	}

	IC u32 get_Height()
	{
		desc_enshure();
#ifdef USE_DX11
        if (streamAccountedBytes || streamSequence) return streamHeight;
#endif
		return desc.Height;
	}

	void video_Sync(u32 _time) { m_play_time = _time; }
	void video_Play(BOOL looped, u32 _time = 0xFFFFFFFF);
	void video_Pause(BOOL state);
	void video_Stop();
	BOOL video_IsPlaying();

	CTexture();
	virtual ~CTexture();

#if defined(USE_DX10) || defined(USE_DX11)
	ID3DShaderResourceView*				get_SRView() {return m_pSRView;}
	void								view_set(ID3DBaseTexture* surf, ID3DShaderResourceView* view);
#endif	//	USE_DX10

private:
	// a draw or size query on a texture still queued or loading blocks until it lands;
	// the out-of-line wait times it as a texture_wait slow event
	IC void wait_for_loading() const
	{
		if (IsLoading())
			wait_for_loading_slow();
	}
	void wait_for_loading_slow() const;
	IC BOOL desc_valid() { wait_for_loading(); return pSurface==desc_cache; }
	IC void desc_enshure() { wait_for_loading(); if (!desc_valid()) desc_update(); }
	void desc_update();
#if defined(USE_DX10) || defined(USE_DX11)
	void								Apply			(u32 dwStage);
	void								ProcessStaging();
	D3D_USAGE							GetUsage();
#endif	//	USE_DX10

	//	Class data
public: //	Public class members (must be encapsulated furthur)
	struct
	{
		u32 bLoaded : 1;
		u32 bUser : 1;
		u32 seqCycles : 1;
		u32 MemoryUsage : 27;
#if defined(USE_DX10) || defined(USE_DX11)
		u32					bLoadedAsStaging: 1;
#endif	//	USE_DX10
	} flags;
	std::atomic<bool> bLoading{ false };

    u32 dwLastUsedFrame = 0; // frame index of last Apply() call — used for eviction
    bool surface_is(const ID3DBaseTexture* surf) const { return pSurface == surf; }
	void surface_swap(CTexture& other); // UPSCALER: CRT::swap
    // Set by owners that copy the surface instead of applying it, eviction skips these
    bool bNoEvict = false;

	xr_delegate<void(u32)> bind;


	CAviPlayerCustom* pAVI;
	CTheoraSurface* pTheora;
	float m_material;
	shared_str m_bumpmap;

	bool m_is_hot = false;		//--DSR-- HeatVision
	bool m_is_glowing = false;	//--DSR-- SilencerOverheat

#if RENDER == R_R4
	// Reticle atlas metadata follows this resource's lifetime.
	ReticleGlowMetadata reticle_glow;
#endif

	union
	{
		u32 m_play_time; // sync theora time
		u32 seqMSPF; // Sequence data milliseconds per frame
	};

private:
	ID3DBaseTexture* pSurface;
	// Sequence data
	xr_vector<ID3DBaseTexture*> seqDATA;

	// Description
	ID3DBaseTexture* desc_cache;
	D3D_TEXTURE2D_DESC desc;

    CGIFAnimationPlayer* gifPlayer;

#if defined(USE_DX10) || defined(USE_DX11)
	ID3DShaderResourceView*			m_pSRView;
	// Sequence view data
	xr_vector<ID3DShaderResourceView*>m_seqSRView;
#endif	//	USE_DX10
};

struct resptrcode_texture : public resptr_base<CTexture>
{
	void create(LPCSTR _name);
	void destroy() { _set(NULL); }
	shared_str bump_get()
	{
		while (_get() && _get()->IsLoading())
		{
			SwitchToThread();
		}
		return _get()->m_bumpmap;
	}
	bool bump_exist()
	{
		while (_get() && _get()->IsLoading())
		{
			SwitchToThread();
		}
		return 0 != bump_get().size();
	}
};

typedef resptr_core<CTexture, resptrcode_texture>
ref_texture;

#ifdef USE_DX11
struct Shader;
namespace texture_stream {
    void hint(Shader* shader, float ssa, bool hud = false); // hud: full detail; HUD and scope-pass hints go first
    void request(const ref_texture& texture);
    void tick();
    void drain(); // join/cancel only at load/unload boundaries, never in Apply
}
#endif

#endif
