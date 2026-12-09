-- Natural bar-radio scan at the wooden counter. No source or bake is replaced.
local positions = {
    { 128, -5.1, 23.5 },
    { 129, -5.1, 23.5 },
    { 130, -5.1, 23.5 },
    { 131, -5.1, 23.5 },
    { 132, -5.1, 23.5 },
    { 133, -5.1, 23.5 },
}
local cases = { { name = 'warmup' } }
for i, p in ipairs(positions) do
    cases[#cases + 1] = { name = 'counter_' .. i, pos = p, capture = 420 + i }
end
local function objects()
    for id = 0, 65534 do
        local o = level.object_by_id(id)
        if o then
            local p = o:position()
            if p.x > 120 and p.x < 145 and p.z > 15 and p.z < 35 and p.y < 0 then
                live.log('[BAR-OBJECT] id=%d name=%s pos=%.3f,%.3f,%.3f', id, o:name(), p.x, p.y, p.z)
            end
        end
    end
end
live.run({
    name = 'bar_radio_counter',
    diagnostics = 0,
    stationary = true,
    budget_ms = 600000,
    travel = setmetatable({ level = 'l05_bar', yaw = 0, pitch = 0 }, {
        __index = function(_, key)
            local s = SIMBOARD and SIMBOARD.smarts_by_names and SIMBOARD.smarts_by_names['bar_visitors']
            if not s then
                return nil
            end
            if key == 'pos' then
                return s.position
            end
            if key == 'lvid' then
                return s.m_level_vertex_id
            end
            if key == 'gvid' then
                return s.m_game_vertex_id
            end
        end,
    }),
    settings = {},
    cases = cases,
    enter = function(case)
        local c = get_console()
        c:execute('snd_steam_audio 1')
        c:execute('snd_steam_audio_scope 2')
        c:execute('snd_steam_audio_stats 1')
        c:execute('snd_steam_audio_dump 0')
        local p = case.pos or positions[1]
        db.actor:set_actor_position(vector():set(p[1], p[2], p[3]))
        db.actor:set_actor_direction(math.pi, 0)
        live.log('[BAR-CASE] name=%s target=%.3f,%.3f,%.3f', case.name, p[1], p[2], p[3])
    end,
    update = function(case, phase, elapsed)
        if phase == 'reset' then
            if case.name == 'warmup' and get_console():get_integer('snd_steam_audio_status') < 7 then
                assert(elapsed < 90, 'bar_radio_counter: Steam Audio scene, bus and baked pathing not ready after 90 s')
                return
            end
            if elapsed < 4 then
                return
            end
            local p = device().cam_pos
            live.log('[BAR-LISTENER] name=%s pos=%.3f,%.3f,%.3f', case.name, p.x, p.y, p.z)
            if case.name == 'warmup' then
                objects()
            end
            if case.capture then
                get_console():execute('snd_steam_audio_dump ' .. case.capture)
            end
            live.set_phase('hold')
        elseif phase == 'hold' and elapsed > 8 then
            get_console():execute('snd_steam_audio_dump 0')
            live.next_case()
        end
    end,
})
