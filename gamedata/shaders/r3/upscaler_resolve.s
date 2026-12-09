function normal(shader, t_base, t_second, t_detail)
	shader:begin("stub_notransform_t", "upscaler_resolve")
	: zb(true, true)
	shader:dx10texture("s_scene_depth", "$user$baseZB")
	shader:dx10texture("s_scene_position", "$user$upscaler_scene_position")
	shader:dx10texture("s_scene_albedo", "$user$upscaler_scene_albedo")
	shader:dx10texture("s_scene_motion", "$user$upscaler_scene_motion")
end
