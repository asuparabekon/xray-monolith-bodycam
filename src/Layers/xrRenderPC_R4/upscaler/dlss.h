// DLSS Super Resolution through NGX on D3D11.
// Adapted from Dlss/DlssD3D11.* of github.com/smoke-0n-the-water/stalker-dlss-fg-bodycam-pip.
// This software contains source code provided by NVIDIA Corporation.
#pragma once
#include <d3d11_1.h>

struct NVSDK_NGX_Parameter;
struct NVSDK_NGX_Handle;

namespace Upscaler
{
class Dlss
{
public:
	// one upscaled view: the main scene or the scope image
	struct Feature
	{
		NVSDK_NGX_Handle* handle = nullptr;
	};

	struct Frame
	{
		ID3D11Resource* color; // render size, tone mapped
		ID3D11Resource* depth; // render size, D24S8
		ID3D11Resource* motion; // render size, current minus previous UV
		ID3D11Resource* output; // display size, UAV
		u32 render_width, render_height; // this frame's input size, within the feature's dynamic range
		float jitter_x, jitter_y; // render pixels, +y down
		float delta_ms;
		bool reset;
	};

	~Dlss() { Shutdown(); }
	bool Initialize(ID3D11Device* device, const wchar_t* cache_path);
	// mode is an r__upscaler value other than off; preset is r__upscaler_preset
	// min/max: the input sizes the feature accepts per frame for this output size (dynamic resolution)
	bool OptimalSize(u32 mode, u32 width, u32 height, u32& render_width, u32& render_height, u32* min_width = nullptr,
		u32* min_height = nullptr, u32* max_width = nullptr, u32* max_height = nullptr);
	// hdr: linear colour above 1, with auto exposure
	bool Create(Feature& feature, u32 mode, u32 preset, u32 render_width, u32 render_height, u32 width, u32 height, bool hdr);
	bool Evaluate(const Feature& feature, const Frame& frame);
	void Release(Feature& feature);
	// the features are released first
	void Shutdown();

private:
	bool Check(int result, const char* stage);

	ID3D11Device* device = nullptr;
	ID3D11DeviceContext1* context = nullptr;
	// NGX changes pipeline bindings; it runs inside a private context state so the engine's cached state stays valid
	ID3DDeviceContextState* state = nullptr;
	NVSDK_NGX_Parameter* parameters = nullptr;
};
}
