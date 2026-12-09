function normal(shader, t_base, t_second, t_detail)
    shader:begin("reflex_glass_tint_soft", "reflex_glass_tint")
        :fog(false):zb(true, false):blend(true, blend.zero, blend.srccolor)
        :sorting(2, true)
end
