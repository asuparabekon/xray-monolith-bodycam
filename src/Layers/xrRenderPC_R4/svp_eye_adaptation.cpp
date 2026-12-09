#include "stdafx.h"
#include "svp_eye_adaptation.h"

namespace
{
constexpr unsigned ring = 3;
ID3DTexture2D* staging[ring] = {};
unsigned copies = 0;
float adapted = -1.f;
}

namespace SvpEyeAdaptation
{
void Capture(ID3DTexture2D* exposure)
{
	if (!exposure)
		return;
	ID3DTexture2D*& slot = staging[copies % ring];
	if (!slot)
	{
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R32_FLOAT;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_STAGING;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if (FAILED(HW.pDevice->CreateTexture2D(&desc, nullptr, &slot)))
			return;
	}
	HW.pContext->CopyResource(slot, exposure);
	++copies;
	// the oldest copy, ring - 1 frames back, is the next slot to be written
	ID3DTexture2D* oldest = staging[copies % ring];
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (copies < ring || !oldest || FAILED(HW.pContext->Map(oldest, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped)))
		return;
	const float scale = *static_cast<const float*>(mapped.pData);
	HW.pContext->Unmap(oldest, 0);
	// The luminance pass writes scale = middle grey / (adapted * amount + floor), its constants as
	// r4_rendertarget_phase_luminance.cpp sets them for the main view.
	const float amount = ps_r2_ls_flags.test(R2FLAG_TONEMAP) ? ps_r2_tonemap_amount : 0.f;
	if (amount <= 0.f || !_valid(scale) || scale <= 1e-6f)
		return;
	const float middle = 1.f + (ps_r2_tonemap_middlegray - 1.f) * amount;
	const float floor = 1.f + (ps_r2_tonemap_low_lum - 1.f) * amount;
	adapted = _max((middle / scale - floor) / amount, 0.f);
}

float AdaptedLuminance()
{
	return adapted;
}

namespace
{
constexpr float day_luminance = 0.28f, night_luminance = 0.044f, day_candela = 2500.f, night_candela = 0.25f;
float exponent()
{
	return logf(night_candela / day_candela) / logf(night_luminance / day_luminance);
}
}

float ToCandela(float luminance)
{
	return day_candela * powf(_max(luminance, 1e-6f) / day_luminance, exponent());
}

float FromCandela(float candela)
{
	return day_luminance * powf(_max(candela, 1e-6f) / day_candela, 1.f / exponent());
}

void Release()
{
	for (auto& texture : staging)
		_RELEASE(texture);
	copies = 0;
	adapted = -1.f;
}
}
