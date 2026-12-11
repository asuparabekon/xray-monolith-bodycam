// The scope image as the combine left it, before the draws that follow it in the scope pass.
void CRenderTarget::scope_reference_capture_baseline()
{
	svp_reference_target(rt_scope_reference_baseline, "$user$svp_reference_baseline", Width, Height, rt_Generic_0->fmt);
	HW.pContext->CopyResource(rt_scope_reference_baseline->pSurface, rt_Generic_0->pSurface);
}

// Everything the scope pass drew after the combine (reflections, water, rain, forward and volumetric draws, the bus,
// sunshafts) reaches the raw capture as the change of the scope image against its baseline, added in display space.
void CRenderTarget::scope_reference_capture_scene()
{
	if (!rt_scope_reference_baseline || !scope_reference_capture_begin())
		return;
	svp_reference_target(rt_scope_reference_scene_temp, "$user$svp_reference_scene_temp", Width, Height);
	if (!t_scope_reference_scene_source)
		t_scope_reference_scene_source.create("$user$svp_reference_scene_source");
	if (!t_scope_reference_scene)
		t_scope_reference_scene.create("$user$svp_reference_scene");
	if (!s_scope_reference_scene)
		s_scope_reference_scene.create("scope_reference_scene");
	svp_reference_unbind();
	t_scope_reference_scene_source->surface_set(rt_scope_reference_raw->pSurface);
	t_scope_reference_scene->surface_set(rt_Generic_0->pSurface);
	u_setrt(rt_scope_reference_scene_temp, nullptr, nullptr, nullptr);
	set_viewport_size(HW.pContext, float(Width), float(Height));
	RCache.set_Element(s_scope_reference_scene->E[0]);
	RCache.set_c("scope_reference_transfer", RImplementation.TargetMain->scope_reference_packet.toneMapInputGamma, 0.f, 0.f, 0.f);
	svp_reference_fullscreen(g_combine);
	svp_reference_unbind();
	HW.pContext->CopyResource(rt_scope_reference_raw->pSurface, rt_scope_reference_scene_temp->pSurface);
	SetActive(true);
}

void CRenderTarget::scope_reference_capture_distortion()
{
	if (!scope_reference_capture_begin())
		return;
	svp_reference_target(rt_scope_reference_scene_temp, "$user$svp_reference_scene_temp", Width, Height);
	if (!t_scope_reference_scene_source)
		t_scope_reference_scene_source.create("$user$svp_reference_scene_source");
	if (!s_scope_reference_distortion)
		s_scope_reference_distortion.create("scope_reference_distortion");
	svp_reference_unbind();
	t_scope_reference_scene_source->surface_set(rt_scope_reference_raw->pSurface);
	u_setrt(rt_scope_reference_scene_temp, nullptr, nullptr, nullptr);
	set_viewport_size(HW.pContext, float(Width), float(Height));
	RCache.set_Element(s_scope_reference_distortion->E[0]);
	svp_reference_fullscreen(g_combine);
	svp_reference_unbind();
	HW.pContext->CopyResource(rt_scope_reference_raw->pSurface, rt_scope_reference_scene_temp->pSurface);
	SetActive(true);
	u_setrt(rt_Generic_0, rt_Generic_1, rt_Heat, baseZB);
}

void CRenderTarget::scope_reference_capture_fog()
{
	if (!scope_reference_capture_begin())
		return;
	if (!s_scope_reference_fog)
		s_scope_reference_fog.create("scope_reference_fog");
	if (!s_scope_reference_fog_blur)
		s_scope_reference_fog_blur.create("scope_reference_fog_blur");
	if (!t_scope_reference_scene_source)
		t_scope_reference_scene_source.create("$user$svp_reference_scene_source");
	if (!t_scope_reference_fog_blur)
		t_scope_reference_fog_blur.create("$user$svp_reference_fog_blur");
	svp_reference_target(rt_scope_reference_scene_temp, "$user$svp_reference_scene_temp", Width, Height);
	const float gamma = RImplementation.TargetMain->scope_reference_packet.toneMapInputGamma;
	// Unbinds, points the scene-source alias at source and draws shader into target.
	auto draw = [&](const ref_rt& target, const ref_rt& source, const ref_shader& shader, bool prepare = false)
	{
		svp_reference_unbind();
		t_scope_reference_scene_source->surface_set(source->pSurface);
		u_setrt(target, nullptr, nullptr, nullptr);
		set_viewport_size(HW.pContext, float(target->dwWidth), float(target->dwHeight));
		RCache.set_Element(shader->E[0]);
		RCache.set_c("blur_setup", float(target->dwWidth), float(target->dwHeight), prepare ? 1.f : 0.f, 0.f);
		RCache.set_c("ssfx_scattering_setup", ps_ssfx_fog_scattering, 0.f, 0.f, 0.f);
		RCache.set_c("scope_reference_transfer", gamma, 0.f, 0.f, 0.f);
		svp_reference_fullscreen(g_combine);
	};
	// SSFX blurs the tone-mapped image. The first pass converts at full
	// resolution, so the bilinear taps of the later passes read display values.
	draw(rt_scope_reference_scene_temp, rt_scope_reference_raw, s_scope_reference_fog_blur, true);
	for (unsigned i = 0; i < 2; ++i)
	{
		const u32 divisor = i ? 2 : 4;
		svp_reference_target(rt_scope_reference_fog[i], i ? "$user$svp_reference_fog2" : "$user$svp_reference_fog4",
			std::max(1u, Width / divisor), std::max(1u, Height / divisor));
		draw(rt_scope_reference_fog[i], i ? rt_scope_reference_fog[0] : rt_scope_reference_scene_temp, s_scope_reference_fog_blur);
	}
	t_scope_reference_fog_blur->surface_set(rt_scope_reference_fog[1]->pSurface);
	draw(rt_scope_reference_scene_temp, rt_scope_reference_raw, s_scope_reference_fog);
	svp_reference_unbind();
	HW.pContext->CopyResource(rt_scope_reference_raw->pSurface, rt_scope_reference_scene_temp->pSurface);
	SetActive(true);
}
