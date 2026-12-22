-- the motion vectors (G-buffer glass tags in w) point-copied to the output size for the late passes
function normal(shader, t_base, t_second, t_detail)
	shader:begin("stub_notransform_t", "svp_glass_tags")
	: zb(false, false)
	shader:dx10texture("s_glass_tags", "$user$ssfx_motion_vectors")
end
