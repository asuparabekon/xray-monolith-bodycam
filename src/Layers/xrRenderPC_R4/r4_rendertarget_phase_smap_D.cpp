#include "stdafx.h"

// 0 : SE_SUN_NEAR - 1 : SE_SUN_MIDDLE - 2 : SE_SUN_FAR, ssfx_core gives each sun cascade its own map
const ref_rt& CRenderTarget::sun_smap(u32 sub_phase) const
{
	return RImplementation.o.ssfx_core && sub_phase < 3 ? rt_sun_smap_depth[sub_phase] : rt_smap_depth;
}

void CRenderTarget::phase_smap_direct(light* L, u32 sub_phase)
{
	const ref_rt& shadow_rt = sun_smap(sub_phase);

	//	TODO: DX10: Check thst we will never need old SMap implementation
	// Targets
	if (RImplementation.o.HW_smap) u_setrt(rt_smap_surf, NULL, NULL, shadow_rt->pZRT);
		//else								u_setrt	(rt_smap_surf, NULL, NULL, rt_smap_ZB);
	else
		VERIFY(!"Use HW SMap only for DX10!");


	//	Don't have rect clear for DX10
	//	TODO: DX9:	Full clear must be faster for the near phase for SLI
	//	inobody clears this buffer _this_ frame.
	// Clear
	//if (SE_SUN_NEAR==sub_phase)			{
	// optimized clear
	//	D3DRECT		R;
	//	R.x1		= L->X.D.minX;
	//	R.x2		= L->X.D.maxX;
	//	R.y1		= L->X.D.minY;
	//	R.y2		= L->X.D.maxY;
	//	CHK_DX							(HW.pDevice->Clear( 1L, &R,	  D3DCLEAR_ZBUFFER,	0xFFFFFFFF, 1.0f, 0L));
	//} else {
	// full-clear
	//	CHK_DX							(HW.pDevice->Clear( 0L, NULL, D3DCLEAR_ZBUFFER,	0xFFFFFFFF, 1.0f, 0L));
	//}

	RContext()->ClearDepthStencilView(shadow_rt->pZRT, D3D_CLEAR_DEPTH, 1.0f, 0L);

	//	Prepare viewport for shadow map rendering
	if (sub_phase != SE_SUN_RAIN_SMAP)
		RImplementation.rmNormal();
	else
	{
		D3D_VIEWPORT VP = {
			(float)L->X.D.minX, (float)L->X.D.minY,
			(float)(L->X.D.maxX - L->X.D.minX),
			(float)(L->X.D.maxY - L->X.D.minY),
			0, 1
		};
		//CHK_DX								(HW.pDevice->SetViewport(&VP));
		RContext()->RSSetViewports(1, &VP);
	}

	// Stencil	- disable
	RCache.set_Stencil(FALSE);

	//	TODO: DX10:	Implement culling reverse for DX10
	// Misc		- draw only front/back-faces
	/*
	if (SE_SUN_NEAR==sub_phase)			RCache.set_CullMode			( CULL_CCW	);	// near
	else								{
		if (RImplementation.o.HW_smap)	RCache.set_CullMode			( CULL_CW	);	// far, reversed
		else							RCache.set_CullMode			( CULL_CCW	);	// far, front-faces
	}
	if (RImplementation.o.HW_smap)		RCache.set_ColorWriteEnable	( FALSE		);
	else								RCache.set_ColorWriteEnable	( );
	*/
}

void CRenderTarget::phase_smap_direct_tsh(light* L, u32 sub_phase)
{
	VERIFY(RImplementation.o.Tshadows);
	//u32		_clr						= 0xffffffff;	//color_rgba(127,127,12,12);
	FLOAT ColorRGBA[4] = {1.0f, 1.0f, 1.0f, 1.0f};
	RCache.set_ColorWriteEnable();
	//	Prepare viewport for shadow map rendering
	RImplementation.rmNormal();
	RContext()->ClearRenderTargetView(RCache.get_RT(0), ColorRGBA);
	//CHK_DX								(HW.pDevice->Clear( 0L, NULL, D3DCLEAR_TARGET,	_clr,	1.0f, 0L));
}

// what phase_smap_direct(L, sub_phase) does with a hardware shadow map, without writing this target's size or reading
// the active target: a recorder draws it while the main thread draws other passes
void CRenderTarget::phase_smap_direct_record(u32 sub_phase)
{
	const ref_rt& shadow_rt = sun_smap(sub_phase);
	VERIFY(RImplementation.o.HW_smap);
	RCache.set_RT(rt_smap_surf ? rt_smap_surf->pRT : nullptr, 0);
	RCache.set_RT(nullptr, 1);
	RCache.set_RT(nullptr, 2);
	RCache.set_RT(nullptr, 3); // a recorder forked during the G-buffer still has the motion vector target here
	RCache.set_ZB(shadow_rt->pZRT);
	RContext()->ClearDepthStencilView(shadow_rt->pZRT, D3D_CLEAR_DEPTH, 1.0f, 0L);
	const ref_rt& sized = rt_smap_surf ? rt_smap_surf : shadow_rt;
	const D3D_VIEWPORT VP = {0, 0, (float)sized->dwWidth, (float)sized->dwHeight, 0, 1.f};
	RContext()->RSSetViewports(1, &VP);
	RCache.set_Stencil(FALSE);
}
