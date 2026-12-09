-- normal: horizontal reach dilation (tile max -> tmp), l_point: vertical (tmp -> reach)
function normal(shader, t_base, t_second, t_detail)
	shader:begin("stub_notransform_t", "svp_nearblur_dilate")
	: zb(false, false)
	shader:dx10texture("s_nb_tile", "$user$svp_nb_reach")
end

function l_point(shader, t_base, t_second, t_detail)
	shader:begin("stub_notransform_t", "svp_nearblur_dilate")
	: zb(false, false)
	shader:dx10texture("s_nb_tile", "$user$svp_nb_reach_tmp")
end
