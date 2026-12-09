#include "stdafx.h"
#include "lut_identity.h"

namespace
{
// stock r3\lut.ps with comments and whitespace stripped, its body is a passthrough
const char* const LUT_IDENTITY_SRC = "#include\"common.h\"uniformfloatlut_control;"
									 "uniformTexture2Ds_lut_1;uniformTexture2Ds_lut_2;uniformTexture2Ds_lut_3;"
									 "uniformTexture2Ds_lut_4;uniformTexture2Ds_lut_5;"
									 "structv2p{float2tc0:TEXCOORD0;};"
									 "float4main(v2pI):SV_Target{float4final=s_image.Sample(smp_rtlinear,I.tc0);returnfinal;}";

// drops a leading bom, line and block comments, and every whitespace byte
void lean_strip_hlsl(const char* src, int len, xr_string& out)
{
	int i = 0;
	if (len >= 3 && u8(src[0]) == 0xEF && u8(src[1]) == 0xBB && u8(src[2]) == 0xBF)
		i = 3;
	bool line_cmt = false;
	bool blk_cmt = false;
	for (; i < len; ++i)
	{
		const char c = src[i];
		if (line_cmt)
		{
			if (c == '\n')
				line_cmt = false;
			continue;
		}
		if (blk_cmt)
		{
			if (c == '*' && i + 1 < len && src[i + 1] == '/')
			{
				blk_cmt = false;
				++i;
			}
			continue;
		}
		if (c == '/' && i + 1 < len && src[i + 1] == '/')
		{
			line_cmt = true;
			++i;
			continue;
		}
		if (c == '/' && i + 1 < len && src[i + 1] == '*')
		{
			blk_cmt = true;
			++i;
			continue;
		}
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f')
			continue;
		out += c;
	}
}
}

// verdict on the resolved lut shader, a read failure or any difference means run the pass
bool lean_lut_identity()
{
	static int verdict = -1;
	if (verdict >= 0)
		return verdict != 0;
	verdict = 0;
	string_path pname;
	strconcat(sizeof(pname), pname, ::Render->getShaderPath(), "lut.ps");
	IReader* R = FS.r_open("$game_shaders$", pname);
	if (R)
	{
		xr_string norm;
		lean_strip_hlsl((const char*)R->pointer(), R->length(), norm);
		FS.r_close(R);
		verdict = (0 == xr_strcmp(norm.c_str(), LUT_IDENTITY_SRC)) ? 1 : 0;
	}
	Msg("[SVP-LEAN] lut %s", verdict ? "identity" : "real");
	return verdict != 0;
}
