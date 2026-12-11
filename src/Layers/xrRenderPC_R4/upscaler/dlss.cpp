// DLSS Super Resolution through NGX on D3D11.
// Adapted from Dlss/DlssD3D11.* of github.com/smoke-0n-the-water/stalker-dlss-fg-bodycam-pip.
// This software contains source code provided by NVIDIA Corporation.
#include "stdafx.h"
#include "dlss.h"
#include "../../../3rd party/DLSS/include/nvsdk_ngx_helpers.h"

#pragma comment(lib, "nvsdk_ngx_d.lib")

namespace Upscaler
{
static NVSDK_NGX_PerfQuality_Value Quality(u32 mode)
{
	static const NVSDK_NGX_PerfQuality_Value values[] = { NVSDK_NGX_PerfQuality_Value_DLAA, NVSDK_NGX_PerfQuality_Value_MaxQuality,
		NVSDK_NGX_PerfQuality_Value_Balanced, NVSDK_NGX_PerfQuality_Value_MaxPerf };
	return values[mode - 1];
}

static unsigned int RenderPreset(u32 preset)
{
	static const NVSDK_NGX_DLSS_Hint_Render_Preset values[] = {
		NVSDK_NGX_DLSS_Hint_Render_Preset_Default,
		NVSDK_NGX_DLSS_Hint_Render_Preset_J,
		NVSDK_NGX_DLSS_Hint_Render_Preset_K,
		NVSDK_NGX_DLSS_Hint_Render_Preset_L,
		NVSDK_NGX_DLSS_Hint_Render_Preset_M
	};
	constexpr size_t count = sizeof(values) / sizeof(values[0]);
	return static_cast<unsigned int>(preset < count ? values[preset] : NVSDK_NGX_DLSS_Hint_Render_Preset_Default);
}

bool Dlss::Check(int result, const char* stage)
{
	if (NVSDK_NGX_SUCCEED(NVSDK_NGX_Result(result)))
		return true;
	Msg("! [UPSCALER] %s failed: 0x%08x", stage, unsigned(result));
	return false;
}

bool Dlss::Initialize(ID3D11Device* d3d_device, const wchar_t* cache_path)
{
	if (device == d3d_device)
		return parameters != nullptr;
	Shutdown();
	ID3D11Device1* device1 = nullptr;
	ID3D11DeviceContext* immediate = nullptr;
	d3d_device->GetImmediateContext(&immediate);
	bool d3d11_1 = SUCCEEDED(d3d_device->QueryInterface(IID_PPV_ARGS(&device1))) &&
		SUCCEEDED(immediate->QueryInterface(IID_PPV_ARGS(&context)));
	_RELEASE(immediate);
	if (d3d11_1)
	{
		const D3D_FEATURE_LEVEL level = d3d_device->GetFeatureLevel();
		d3d11_1 = SUCCEEDED(device1->CreateDeviceContextState(
			0, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr, &state));
	}
	_RELEASE(device1);
	if (!d3d11_1)
	{
		Msg("! [UPSCALER] DLSS needs D3D11.1 context states");
		Shutdown();
		return false;
	}
	device = d3d_device;
	if (!Check(NVSDK_NGX_D3D11_Init_with_ProjectID("cc1ed889-bb63-47db-9e7b-5829b8d32af0", NVSDK_NGX_ENGINE_TYPE_CUSTOM,
			"xray-monolith", cache_path, device), "NGX initialization") ||
		!Check(NVSDK_NGX_D3D11_GetCapabilityParameters(&parameters), "NGX capabilities"))
	{
		Shutdown();
		return false;
	}
	int available = 0;
	if (NVSDK_NGX_FAILED(parameters->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available)) || !available)
	{
		Msg("! [UPSCALER] DLSS is not available on this GPU or driver");
		Shutdown();
		return false;
	}
	return true;
}

bool Dlss::OptimalSize(u32 mode, u32 width, u32 height, u32& out_width, u32& out_height, u32* min_width, u32* min_height,
	u32* max_width, u32* max_height)
{
	u32 max_w, max_h, min_w, min_h;
	float sharpness;
	if (!Check(NGX_DLSS_GET_OPTIMAL_SETTINGS(parameters, width, height, Quality(mode), &out_width, &out_height, &max_w, &max_h,
					&min_w, &min_h, &sharpness),
			"DLSS optimal settings") ||
		!out_width || !out_height || out_width > width || out_height > height)
		return false;
	// a mode without a dynamic range reports zeros or the optimal size: the range is that one size
	if (min_width)
		*min_width = min_w && min_w <= out_width ? min_w : out_width;
	if (min_height)
		*min_height = min_h && min_h <= out_height ? min_h : out_height;
	if (max_width)
		*max_width = max_w >= out_width && max_w <= width ? max_w : out_width;
	if (max_height)
		*max_height = max_h >= out_height && max_h <= height ? max_h : out_height;
	return true;
}

bool Dlss::Create(Feature& feature, u32 mode, u32 preset, u32 in_width, u32 in_height, u32 width, u32 height, bool hdr)
{
	Release(feature);
	const unsigned int render_preset = RenderPreset(preset);
	parameters->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, render_preset);
	parameters->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, render_preset);
	parameters->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, render_preset);
	parameters->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, render_preset);
	parameters->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, render_preset);
	parameters->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality, render_preset);

	NVSDK_NGX_DLSS_Create_Params create = {};
	create.Feature.InWidth = in_width;
	create.Feature.InHeight = in_height;
	create.Feature.InTargetWidth = width;
	create.Feature.InTargetHeight = height;
	create.Feature.InPerfQualityValue = Quality(mode);
	// the scene projection is jittered, so motion vectors carry the difference of two jitters
	create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_MVJittered;
	if (hdr)
		create.InFeatureCreateFlags |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;

	ID3DDeviceContextState* previous = nullptr;
	context->SwapDeviceContextState(state, &previous);
	const NVSDK_NGX_Result result = NGX_D3D11_CREATE_DLSS_EXT(context, &feature.handle, parameters, &create);
	context->ClearState();
	context->SwapDeviceContextState(previous, nullptr);
	_RELEASE(previous);
	if (!Check(result, "DLSS feature creation"))
	{
		feature.handle = nullptr;
		return false;
	}
	return true;
}

bool Dlss::Evaluate(const Feature& feature, const Frame& frame)
{
	NVSDK_NGX_D3D11_DLSS_Eval_Params eval = {};
	eval.Feature.pInColor = frame.color;
	eval.Feature.pInOutput = frame.output;
	eval.pInDepth = frame.depth;
	eval.pInMotionVectors = frame.motion;
	eval.InJitterOffsetX = frame.jitter_x;
	eval.InJitterOffsetY = frame.jitter_y;
	// SSS writes current minus previous UV; NGX wants current to previous in render pixels
	eval.InMVScaleX = -float(frame.render_width);
	eval.InMVScaleY = -float(frame.render_height);
	eval.InRenderSubrectDimensions = { frame.render_width, frame.render_height };
	eval.InReset = frame.reset;
	eval.InFrameTimeDeltaInMsec = frame.delta_ms;
	eval.InPreExposure = eval.InExposureScale = 1.f;

	ID3DDeviceContextState* previous = nullptr;
	context->SwapDeviceContextState(state, &previous);
	const NVSDK_NGX_Result result = NGX_D3D11_EVALUATE_DLSS_EXT(context, feature.handle, parameters, &eval);
	context->ClearState();
	context->SwapDeviceContextState(previous, nullptr);
	_RELEASE(previous);
	return Check(result, "DLSS evaluation");
}

void Dlss::Release(Feature& feature)
{
	if (feature.handle)
		Check(NVSDK_NGX_D3D11_ReleaseFeature(feature.handle), "DLSS feature release");
	feature = {};
}

void Dlss::Shutdown()
{
	if (parameters)
		Check(NVSDK_NGX_D3D11_DestroyParameters(parameters), "NGX parameter release");
	parameters = nullptr;
	if (device)
		Check(NVSDK_NGX_D3D11_Shutdown1(device), "NGX shutdown");
	device = nullptr;
	_RELEASE(state);
	_RELEASE(context);
}
}
