-- Steam Audio on the Rostok megaphone (2026-10-26). A megaphone line plays, looped, at the Duty megaphone in
-- l05_bar (GAMMA's propaganda lines are silent stubs, so the scenario plays a real one itself). The listener stands
-- at spots on a ring round it (walked along the AI graph), facing it, then close by facing it, with it on the left
-- and with it on the right, and once with Steam Audio off. The run is at night, when the megaphone's own lines
-- are silent. Each case dumps the Steam Audio mix (snd_steam_audio_dump <case>) and the engine
-- logs what was simulated once a second ([STEAM-AUDIO] voice). Judge with:
--   python3 tools/audio/tests/steam_audio_report.py <out>/log.txt <appdata>
local MEGAPHONE = vector():set(157.98, 13.72, 115.62)
local LINES = {
	'characters_voice\\scenario\\bar\\megafon\\duty_gunfire_mega_1',
	'characters_voice\\scenario\\bar\\megafon\\duty_gunfire_mega_2',
	'characters_voice\\scenario\\bar\\megafon\\megaphone_duty_alarm',
}
local SETTLE_S, HOLD_S, TAIL_S = 1.5, 6, 2.5
-- Cases with a screenshot of the path overlay (snd_steam_audio_debug).
local SHOTS = { near_front = true, far270 = true, inside_bar = true, container_inside = true, far270_paths_yaw090 = true }
-- The first voice needs its pathing probes baked before the cases are judged.
local BAKE_LIMIT_S = 150

local line, snd
local muted_announcer
local function isolate_announcer()
	if muted_announcer then
		return
	end
	for id = 1, 65534 do
		local o = level.object_by_id(id)
		if o and o:name() == 'dolg_megafon' then
			assert(xr_sound and xr_sound.stop_sounds_by_id and xr_sound.set_sound_play, 'announcer control API unavailable')
			muted_announcer = id
			local original = xr_sound.set_sound_play
			xr_sound.set_sound_play = function(owner, ...)
				if owner ~= muted_announcer then
					return original(owner, ...)
				end
			end
			xr_sound.stop_sounds_by_id(id)
			live.log('[LIVE-ISOLATION] muted natural announcer id=%d', id)
			return
		end
	end
	error('natural announcer not found; refusing contaminated comparison')
end
local function pick_line()
	for _, name in ipairs(LINES) do
		if getFS():exist('$game_sounds$', name .. '.ogg') then
			return name
		end
	end
	error('no megaphone line found')
end

local function stop_line()
	if snd and snd:playing() then
		snd:stop()
	end
end

local function start_line()
	stop_line()
	snd = sound_object(line)
	snd:play_at_pos(db.actor, MEGAPHONE, 0, sound_object.s3d + sound_object.looped)
end

local container -- found by find_container() in the first case
local function valid(id)
	return id and id < 4294967295
end

-- A spot on the AI graph: walked from the node 8 m from the megaphone (the base) for `radius` metres in direction
-- `angle` (degrees, 0 = +z), or the base itself for radius 0.
local base
local function spot(angle, radius, smart, inside)
	if inside ~= nil then
		if not container then
			return nil
		end
		if inside then
			return container.pos
		end
		return vector():set(container.pos.x + container.open.x * 3.5, container.pos.y, container.pos.z + container.open.z * 3.5)
	end
	if smart then
		local terrain = SIMBOARD and SIMBOARD.smarts_by_names and SIMBOARD.smarts_by_names[smart]
		return terrain and level.vertex_position(terrain.m_level_vertex_id)
	end
	if not base then
		local id = level.vertex_id(vector():set(MEGAPHONE.x, MEGAPHONE.y, MEGAPHONE.z + 8))
		base = valid(id) and id or nil
		if not base then
			return nil
		end
	end
	if radius == 0 then
		return level.vertex_position(base)
	end
	local a = math.rad(angle)
	local id = level.vertex_in_direction(base, vector():set(math.sin(a), 0, math.cos(a)), radius)
	if not valid(id) or id == base then
		return nil
	end
	return level.vertex_position(id)
end

-- The open shipping container in front of the megaphone: a spot 1.2 m above the ground with a metal roof, metal
-- walls in most directions within 3 m and at least one open side. Scanned on a 1 m grid (a prop has no AI nodes
-- inside); its opening is the mean of the open directions.
local function find_container()
	local function hit(origin, dir, range)
		local pick = ray_pick(origin, dir, range, rq_target.rqtBoth, db.actor)
		if not pick:query() then
			return nil
		end
		return pick:get_distance(), pick:get_result().material_name or ''
	end
	local function metal(name)
		return name and (name:find('metal') or name:find('tin'))
	end
	local candidates = {}
	for dx = -20, 20 do
		for dz = -20, 20 do
			local top = vector():set(MEGAPHONE.x + dx, MEGAPHONE.y + 6, MEGAPHONE.z + dz)
			local down = hit(top, vector():set(0, -1, 0), 40)
			if down then
				local ground = vector():set(top.x, top.y - down, top.z)
				local origin = vector():set(ground.x, ground.y + 1.2, ground.z)
				local roof_range, roof = hit(origin, vector():set(0, 1, 0), 3)
				if metal(roof) then
					local walls, opens, open = 0, 0, vector():set(0, 0, 0)
					for k = 0, 7 do
						local a = k * math.pi / 4
						local dir = vector():set(math.sin(a), 0, math.cos(a))
						local range, name = hit(origin, dir, 6)
						if range and range < 3 and metal(name) then
							walls = walls + 1
						elseif not range then
							opens = opens + 1
							open:add(dir)
						end
					end
					if walls >= 3 and opens >= 1 then
						candidates[#candidates + 1] = {
							pos = ground,
							walls = walls,
							opens = opens,
							roof = roof_range,
							dist = ground:distance_to(MEGAPHONE),
							open = open:normalize(),
						}
					end
				end
			end
		end
	end
	table.sort(candidates, function(a, b)
		return a.walls > b.walls or a.walls == b.walls and a.dist < b.dist
	end)
	for i = 1, math.min(5, #candidates) do
		local c = candidates[i]
		live.log(
			'[LIVE-CONTAINER] scenario=rostok_steam_audio rank=%s x=%.1f y=%.1f z=%.1f walls=%s opens=%s roof=%.1f dist=%.1f open=%.2f,%.2f',
			i,
			c.pos.x,
			c.pos.y,
			c.pos.z,
			c.walls,
			c.opens,
			c.roof,
			c.dist,
			c.open.x,
			c.open.z
		)
	end
	if #candidates == 0 then
		live.log('[LIVE-CONTAINER] scenario=rostok_steam_audio found=0')
	end
	return candidates[1]
end

-- Objects near the megaphone anchor, to see where the speaker itself is.
local function log_nearby()
	for id = 1, 65534 do
		local o = level.object_by_id(id)
		if o and o:position():distance_to(MEGAPHONE) < 6 then
			live.log(
				'[LIVE-NEARBY] scenario=rostok_steam_audio id=%s section=%s name=%s dist=%.2f x=%.2f y=%.2f z=%.2f',
				id,
				o:section(),
				o:name(),
				o:position():distance_to(MEGAPHONE),
				o:position().x,
				o:position().y,
				o:position().z
			)
		end
	end
end

local function status()
	return get_console():get_integer('snd_steam_audio_status')
end

local cases = { { name = 'warmup', angle = 0, radius = 0, steam = 1, turn = 0, warmup = true } }
for angle = 0, 315, 45 do
	cases[#cases + 1] = { name = string.format('ring%03d', angle), angle = angle, radius = 30, steam = 1, turn = 0 }
end
for angle = 0, 270, 90 do
	cases[#cases + 1] = { name = string.format('far%03d', angle), angle = angle, radius = 60, steam = 1, turn = 0 }
end
-- Inside the 100 Rads bar: the megaphone is behind walls.
cases[#cases + 1] = { name = 'inside_bar', smart = 'bar_visitors', steam = 1, turn = 0 }
-- Propagation: at the two blocked spots, what pathing adds (paths off, reflections off), and where the path sound
-- comes from (reflections off, four headings). The same sweep at the open spot checks the method.
local function sweep(prefix, base_case)
	for turn = 0, 270, 90 do
		local case = { name = string.format('%s_paths_yaw%03d', prefix, turn), steam = 1, turn = turn, reflections = 0 }
		for key, value in pairs(base_case) do
			case[key] = case[key] or value
		end
		cases[#cases + 1] = case
	end
end
for _, blocked in ipairs({ { 'far270', { angle = 270, radius = 60 } }, { 'inside_bar', { smart = 'bar_visitors' } } }) do
	local prefix, where = blocked[1], blocked[2]
	cases[#cases + 1] =
		{ name = prefix .. '_paths_off', steam = 1, turn = 0, pathing = 0, angle = where.angle, radius = where.radius, smart = where.smart }
	cases[#cases + 1] = {
		name = prefix .. '_reflections_off',
		steam = 1,
		turn = 0,
		reflections = 0,
		angle = where.angle,
		radius = where.radius,
		smart = where.smart,
	}
	sweep(prefix, where)
end
sweep('open', { angle = 0, radius = 0 })
-- In the container, and just outside its opening.
cases[#cases + 1] = { name = 'container_inside', inside = true, steam = 1, turn = 0 }
cases[#cases + 1] = { name = 'container_inside_paths_off', inside = true, steam = 1, turn = 0, pathing = 0 }
cases[#cases + 1] = { name = 'container_inside_reflections_off', inside = true, steam = 1, turn = 0, reflections = 0 }
cases[#cases + 1] = { name = 'container_outside', inside = false, steam = 1, turn = 0 }
cases[#cases + 1] = { name = 'container_outside_reflections_off', inside = false, steam = 1, turn = 0, reflections = 0 }
cases[#cases + 1] = { name = 'near_front', angle = 0, radius = 0, steam = 1, turn = 0 }
cases[#cases + 1] = { name = 'near_turned_left', angle = 0, radius = 0, steam = 1, turn = 90 }
cases[#cases + 1] = { name = 'near_turned_right', angle = 0, radius = 0, steam = 1, turn = -90 }
cases[#cases + 1] = { name = 'stock', angle = 0, radius = 0, steam = 0, turn = 0 }

local skipped = false
live.run({
	name = 'rostok_steam_audio',
	diagnostics = 0,
	stationary = true,
	budget_ms = 900000,
	-- Into Rostok at the bar_visitors smart terrain, looked up when the harness travels.
	travel = setmetatable({ level = 'l05_bar', yaw = 0, pitch = 0 }, {
		__index = function(_, key)
			local smart = SIMBOARD and SIMBOARD.smarts_by_names and SIMBOARD.smarts_by_names['bar_visitors']
			if not smart then
				return nil
			end
			if key == 'pos' then
				return smart.position
			end
			if key == 'lvid' then
				return smart.m_level_vertex_id
			end
			if key == 'gvid' then
				return smart.m_game_vertex_id
			end
		end,
	}),
	settings = {},
	cases = cases,
	enter = function(case)
		local c = get_console()
		if case.warmup then
			-- Night: the Duty megaphone's own lines only play by day and would mix into the dumps.
			local minutes = (2 * 60 - level.get_time_hours() * 60 - level.get_time_minutes() + 1440) % 1440
			level.change_game_time(0, math.floor(minutes / 60), minutes % 60)
			isolate_announcer()
			log_nearby()
			container = find_container()
		end
		line = line or pick_line()
		stop_line()
		c:execute('snd_steam_audio_dump 0')
		c:execute('snd_steam_audio_stats 1')
		c:execute('snd_steam_audio_debug 1')
		c:execute('snd_steam_audio ' .. case.steam)
		c:execute('snd_steam_audio_scope 0') -- the megaphone only: these checks judge its sound alone
		if case.warmup then
			c:execute('snd_steam_audio 0')
			case.scope_flushed = false
		end
		c:execute('snd_steam_audio_pathing ' .. (case.pathing or 1))
		c:execute('snd_steam_audio_reflections ' .. (case.reflections or 1))
		skipped = false
		local position = spot(case.angle, case.radius, case.smart, case.inside)
		if not position then
			skipped = true
			live.log('[LIVE-CASE] scenario=rostok_steam_audio case=%s name=%s skipped=1', live.index, case.name)
			return
		end
		db.actor:set_actor_position(position)
		local to_megaphone = vector():sub(MEGAPHONE, position)
		db.actor:set_actor_direction(-(to_megaphone:getH() + math.rad(case.turn)), 0)
		live.log(
			'[LIVE-CASE] scenario=rostok_steam_audio case=%s name=%s steam=%s turn=%s pathing=%s reflections=%s dist=%.1f x=%.1f y=%.1f z=%.1f line=%s',
			live.index,
			case.name,
			case.steam,
			case.turn,
			case.pathing or 1,
			case.reflections or 1,
			position:distance_to(MEGAPHONE),
			position.x,
			position.y,
			position.z,
			line
		)
	end,
	update = function(case, phase, elapsed)
		-- Scope affects new admissions: release already-playing ambient loops before the controlled source starts.
		if case.warmup and not case.scope_flushed then
			if elapsed < 2 then
				return
			end
			get_console():execute('snd_steam_audio 1')
			case.scope_flushed = true
			live.log('[LIVE-ISOLATION] inherited voices released before capture')
			live.set_phase('reset')
			return
		end
		if skipped then
			if elapsed >= 0.1 then
				live.next_case()
			end
			return
		end
		-- The first case waits for the scene and the mix bus: a line started before them plays the stock way.
		if phase == 'reset' and case.steam ~= 0 and status() % 4 ~= 3 then
			assert(elapsed <= 60, 'rostok_steam_audio: Steam Audio scene and mix bus not ready after 60 s')
		elseif phase == 'reset' and elapsed >= SETTLE_S then
			start_line()
			live.set_phase(case.warmup and 'bake' or 'settle')
		elseif phase == 'bake' then
			-- status: 1 scene, 2 mix bus, 4 x baked pathing regions
			if (status() >= 4 + 3 and elapsed >= 5) or elapsed >= BAKE_LIMIT_S then
				live.log('[LIVE-BAKE] scenario=rostok_steam_audio status=%s waited=%.1f', status(), elapsed)
				live.set_phase('settle')
			end
		elseif phase == 'settle' and elapsed >= 1 then
			local cam = device().cam_dir
			local to = vector():sub(MEGAPHONE, device().cam_pos):normalize()
			live.log(
				'[LIVE-FACING] scenario=rostok_steam_audio case=%s dot=%.2f cross_y=%.2f',
				live.index,
				cam:dotproduct(to),
				cam.z * to.x - cam.x * to.z
			)
			get_console():execute('snd_steam_audio_dump ' .. live.index)
			live.set_phase('hold')
		elseif phase == 'hold' and SHOTS[case.name] and not case.shot and elapsed >= 3 then
			-- The path overlay, with the paths of this spot drawn.
			case.shot = true
			live.screenshot()
		elseif phase == 'hold' and elapsed >= HOLD_S then
			stop_line()
			live.set_phase('tail')
		elseif phase == 'tail' and elapsed >= TAIL_S then
			get_console():execute('snd_steam_audio_dump 0')
			live.next_case()
		end
	end,
})
