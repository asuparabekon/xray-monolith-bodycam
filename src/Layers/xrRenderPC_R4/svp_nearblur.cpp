#include "stdafx.h"
#if defined(USE_DX11)
#include "svp_optics.h" // pip svp_optic_eye_coupled, the data driven eyepiece gate
#endif

#if defined(USE_DX11)

// pip near-field defocus pass, true when it dispatched else the caller copies
bool CRenderTarget::svp_nearblur_pass(const ref_rt& destination)
{
	// pip near-field defocus replaces the plain copy in the realism mode, an uncoupled display
	// and a live thermal sensor keep full depth of field so they take the plain copy
	if (ps_r__svp_near_blur > 0.01f && scope_svp_enabled >= 2 && svp_optic_eye_coupled() && !svp_thermal_overlay_active() && late_position() &&
		destination->pRT)
	{
		EnsureScopeShaders();
		// the gather reads the z copy and the per-tile reach, without either it takes the plain copy
		if (s_svp_nearblur && s_svp_nb_z && s_svp_nb_tile && s_svp_nb_dilate && s_svp_nb_dilate->E[2] && rt_svp_nb_z && rt_svp_nb_reach[0])
		{
			// pip prefilter the svp color into a mip chain so each sparse ring area-averages its cell
			if (m_svp_nb_mip_surf)
			{
				HW.pContext->CopySubresourceRegion(m_svp_nb_mip_surf, 0, 0, 0, 0, late_image()->pSurface, 0, nullptr);
				HW.pContext->GenerateMips(m_svp_nb_mip_tex->get_SRView());
			}
			{
				ref_texture t;
				t.create("$user$svp_nearblur_src");
				ID3DBaseTexture* src = m_svp_nb_mip_surf ? m_svp_nb_mip_surf : late_image()->pSurface;
				if (!t->surface_is(src))
					t->surface_set(src);
			}
			{
				ref_texture t;
				t.create("$user$svp_nearblur_pos");
				if (!t->surface_is(late_position()->pSurface))
					t->surface_set(late_position()->pSurface);
			}
			const float w = float(PostWidth);
			const float h = float(PostHeight);
			Fvector4 nb;
			// near-field defocus by the real thin-lens CoC of the objective aperture
			// y = k in px*m (CoC px = k * (1/z - 1/focus))
			{
				const float omm = Device.m_SecondViewport.svp_opt_obj_mm; // objective diameter mm
				const float A = (omm > 0.01f) ? omm * 0.001f : 0.024f; // typical 24mm when no per-scope data
				const float vfov = (Device.m_SecondViewport.svp_fov > 0.01f) ? Device.m_SecondViewport.svp_fov : 0.35f;
				const float k = A * h / vfov * _min(ps_r__svp_near_blur, 3.f);
				const float focus = 100.f; // parallax focus distance in meters
				// the near field ends at the muzzle, 1.5 m when the pose is stale, clamped to 0.5..3 m
				float md = 1.5f;
				CSecondVPParams::WeaponPoseSnapshot pose;
				if (Device.m_SecondViewport.ReadWeaponPose(pose) &&
					Device.m_SecondViewport.SnapshotExact(pose.frame, pose.session, Device.dwFrame) &&
					pose.muzzle_pos.square_magnitude() > EPS)
					md = clampr(pose.muzzle_pos.distance_to(Device.vCameraPosition), 0.5f, 3.f);
				// max radius is the physical coc at the svp near plane capped at the inscribed disc
				const float z_near = Device.m_SecondViewport.svp_near;
				const float coc_near = k * _max(1.f / _max(z_near, 0.05f) - 1.f / focus, 0.f);
				const float maxR = _min(coc_near, 0.5f * _min(w, h));
				nb = { focus, k, maxR, md };
				// pip proof that the pass ran, once a second while r__svp_diag is on
				static u32 s_nb_ms = 0;
				if (ps_r__svp_diag && Device.dwTimeGlobal - s_nb_ms > 1000)
				{
					s_nb_ms = Device.dwTimeGlobal;
					const float g_dbg = powf(_max(maxR, 1.f), 1.f / 150.f) - 1.f; // 150 mirrors the shader NB_TAP_BUDGET
					u32 mips = 0;
					if (m_svp_nb_mip_surf)
					{
						D3D_TEXTURE2D_DESC d;
						m_svp_nb_mip_surf->GetDesc(&d);
						mips = d.MipLevels;
					}
					PipMsg(
						"[SVP-NB] maxR=%.0fpx g=%.4f scatter=%d mips=%u", maxR, g_dbg, ps_r__svp_nearblur_scatter, mips);
				}
			}
			// fullscreen triangle over a w x h target
			auto draw = [this](ref_selement& e, float tw, float th) {
				u32 Offset = 0;
				const u32 C = color_rgba(255, 255, 255, 255);
				FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(3, g_combine->vb_stride, Offset);
				pv->set(0, th * 2, EPS_S, 1.f, C, 0.f, 2.f);
				pv++;
				pv->set(0, 0, EPS_S, 1.f, C, 0.f, 0.f);
				pv++;
				pv->set(tw * 2, 0, EPS_S, 1.f, C, 2.f, 0.f);
				pv++;
				RCache.Vertex.Unlock(3, g_combine->vb_stride);
				RCache.set_Geometry(g_combine);
				RCache.set_Element(e);
				return Offset;
			};
			// the tile and gather passes read depth from the packed z copy
			u_setrt(PostWidth, PostHeight, rt_svp_nb_z->pRT, nullptr, nullptr, nullptr);
			{
				const u32 Offset = draw(s_svp_nb_z->E[1], w, h);
				RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 3, 0, 1);
			}
			// per 16 px tile, the largest CoC that can reach it: tile max, then a horizontal and a
			// vertical dilation; the gather stops past it, which skips only zero-weight taps
			{
				const u32 tw = rt_svp_nb_reach[0]->dwWidth, th = rt_svp_nb_reach[0]->dwHeight;
				const float tiles = ceilf(nb.z / 16.f) + 1.f;
				u_setrt(tw, th, rt_svp_nb_reach[0]->pRT, nullptr, nullptr, nullptr);
				u32 Offset = draw(s_svp_nb_tile->E[1], float(tw), float(th));
				RCache.set_c("svp_nearblur_params", nb.x, nb.y, nb.z, nb.w);
				RCache.set_c("svp_nb_dims", w, h, float(tw), float(th));
				RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 3, 0, 1);
				// E[1] (normal) reads reach[0] into reach[1] horizontally, E[2] (l_point) reads it back vertically
				for (int axis = 0; axis < 2; axis++)
				{
					u_setrt(tw, th, rt_svp_nb_reach[axis ^ 1]->pRT, nullptr, nullptr, nullptr);
					Offset = draw(s_svp_nb_dilate->E[1 + axis], float(tw), float(th));
					RCache.set_c("svp_nb_dilate", axis ? 0.f : 1.f, axis ? 1.f : 0.f, tiles, 0.f);
					RCache.set_c("svp_nb_dims", w, h, float(tw), float(th));
					RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 3, 0, 1);
				}
			}
			u_setrt(PostWidth, PostHeight, destination->pRT, nullptr, nullptr, nullptr);
			const u32 Offset = draw(s_svp_nearblur->E[1], w, h);
			// set_c is stateful, screen_res must be the SVP dims for the SV_Position uv
			RCache.set_c("screen_res", w, h, 1.f / w, 1.f / h);
			RCache.set_c("svp_nearblur_params", nb.x, nb.y, nb.z, nb.w);
			RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 3, 0, 1);
			return true;
		}
	}
	return false;
}
#endif
