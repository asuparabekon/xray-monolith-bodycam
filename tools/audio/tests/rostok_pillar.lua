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

-- A radio behind a pillar (2026-10-27): the owner heard a radio fully muffled by a pillar with open space round it.
-- The search finds spots on the AI map round Rostok's centre where the straight line from the listener to a source
-- 4-10 m away is blocked, but lines 1.2 m to either side are clear (a pillar-sized obstacle), and one with a clear
-- line at a similar distance (the control). Each case plays a looped radio there with the listener on the far side;
-- [STEAM-AUDIO] voice lines give its occlusion and path, and the mix dump its level.
local function valid(id)
	return id and id < 4294967295
end

local function snap(p)
	local id = level.vertex_id(p)
	return valid(id) and level.vertex_position(id) or p
end

-- A megaphone line: [steam_audio] sources lists the megaphone, so with snd_steam_audio_scope 0 it is the only sound
-- Steam Audio mixes and the mix dump holds it alone (everything else plays the stock way).
local RADIO = 'characters_voice\\scenario\\bar\\megafon\\mega_duty_propaganda_34'
local found = {}
local function clear(a, b)
	local d = vector():set(b.x - a.x, b.y - a.y, b.z - a.z)
	local length = d:magnitude()
	if length < 0.01 then
		return true
	end
	d:mul(1 / length)
	local rp = ray_pick()
	rp:set_position(a)
	rp:set_direction(d)
	rp:set_range(length)
	rp:set_flags(2) -- rq_target.rqtStatic
	return not rp:query()
end
local function search()
	local centre = vector():set(150, 0, 70)
	local tried = 0
	for i = 1, 4000 do
		if #found >= 8 then
			break
		end
		local a = i * 2.39996
		local r = 5 + (i * 37 % 60)
		local id = level.vertex_id(vector():set(centre.x + math.sin(a) * r, 0, centre.z + math.cos(a) * r))
		if valid(id) then
			local lp = level.vertex_position(id)
			local l = vector():set(lp.x, lp.y + 1.6, lp.z)
			for k = 0, 11 do
				local dir = k * 0.5236
				local d = 4 + (i + k) % 7
				local sid = level.vertex_id(vector():set(lp.x + math.sin(dir) * d, lp.y, lp.z + math.cos(dir) * d))
				if valid(sid) then
					local sp = level.vertex_position(sid)
					local s = vector():set(sp.x, sp.y + 1.2, sp.z)
					if math.abs(sp.y - lp.y) < 1 then
						tried = tried + 1
						local px, pz = math.cos(dir), -math.sin(dir) -- perpendicular, horizontal
						local function off(p, o)
							return vector():set(p.x + px * o, p.y, p.z + pz * o)
						end
						local blocked = not clear(l, s)
						local sides = clear(off(l, 1.2), s) and clear(off(l, -1.2), s)
						local kind = blocked and sides and 'pillar' or (not blocked and 'open')
						local have = 0
						for _, f in ipairs(found) do
							if f.kind == kind then
								have = have + 1
							end
						end
						if kind and ((kind == 'pillar' and have < 3) or (kind == 'open' and have < 2)) then
							found[#found + 1] = { kind = kind, l = l, s = s, lp = lp, d = l:distance_to(s) }
							if kind == 'pillar' then
								-- The same spot 1.2 m aside, where the line is clear: one step past the pillar.
								local bl = off(l, 1.2)
								found[#found + 1] =
									{ kind = 'beside', l = bl, s = s, lp = vector():set(bl.x, lp.y, bl.z), d = bl:distance_to(s) }
							end
							live.log(
								'[LIVE-PILLAR] found kind=%s listener=%.1f,%.1f,%.1f source=%.1f,%.1f,%.1f dist=%.1f',
								kind,
								l.x,
								l.y,
								l.z,
								s.x,
								s.y,
								s.z,
								l:distance_to(s)
							)
						end
					end
				end
			end
		end
	end
	live.log('[LIVE-PILLAR] searched pairs=%d found=%d', tried, #found)
end

local cases = {
	{ name = 'warmup', hold = 3, search = true },
}
for i = 1, 8 do
	cases[#cases + 1] = { name = 'radio' .. i, index = i, hold = 12 }
end

local playing
live.run({
	name = 'rostok_pillar',
	diagnostics = 0,
	stationary = true,
	budget_ms = 900000,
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
		live.release_all()
		if case.name == 'warmup' then
			local minutes = (2 * 60 - level.get_time_hours() * 60 - level.get_time_minutes() + 1440) % 1440
			level.change_game_time(0, math.floor(minutes / 60), minutes % 60)
			isolate_announcer()
		end
		c:execute('snd_steam_audio 1')
		c:execute('snd_steam_audio_stats 1')
		c:execute('snd_steam_audio_scope 0')
		if case.name == 'warmup' then
			c:execute('snd_steam_audio 0')
			case.scope_flushed = false
		end
		c:execute('snd_steam_audio_dump 0')
		if playing then
			playing:stop()
			playing = nil
		end
		local f = case.index and found[case.index]
		if f then
			db.actor:set_actor_position(f.lp)
			local d = vector():set(f.s.x - f.l.x, 0, f.s.z - f.l.z)
			db.actor:set_actor_direction(-math.atan2(d.x, d.z), 0)
		end
		live.log('[LIVE-CASE] scenario=rostok_pillar case=%s name=%s kind=%s', live.index, case.name, f and f.kind or '-')
	end,
	update = function(case, phase, elapsed)
		if case.name == 'warmup' and not case.scope_flushed then
			if elapsed < 2 then
				return
			end
			get_console():execute('snd_steam_audio 1')
			case.scope_flushed = true
			live.log('[LIVE-ISOLATION] inherited voices released before capture')
			live.set_phase('reset')
			return
		end
		if phase == 'reset' then
			if case.name == 'warmup' and get_console():get_integer('snd_steam_audio_status') < 7 then
				assert(elapsed < 120, 'rostok_pillar: Steam Audio scene, bus and baked pathing not ready after 120 s')
				return
			end
			if elapsed < 2 then
				return
			end
			if case.search then
				search()
			end
			local f = case.index and found[case.index]
			assert(not case.index or f, 'rostok_pillar: no fixture position found for case ' .. case.name)
			if f then
				local actual = device().cam_pos
				local visible = clear(actual, f.s)
				if f.kind == 'beside' and not visible then
					-- Collision can push the actor off the requested point. Check the real camera after settling.
					local offsets = { -1.2, 1.8, -1.8, 2.4, -2.4, 3, -3, 4 }
					case.reposition = (case.reposition or 0) + 1
					assert(case.reposition <= #offsets, 'no physically clear adjacent control position')
					local base = found[case.index - 1]
					local dx, dz = f.lp.x - base.lp.x, f.lp.z - base.lp.z
					local length = math.sqrt(dx * dx + dz * dz)
					local offset = offsets[case.reposition]
					db.actor:set_actor_position(vector():set(base.lp.x + dx / length * offset, base.lp.y, base.lp.z + dz / length * offset))
					live.set_phase('reset')
					return
				end
				assert(f.kind ~= 'pillar' or not visible, 'pillar fixture has direct visibility at the actual camera')
				live.log(
					'[LIVE-PILLAR-VERIFY] index=%d kind=%s clear=%s camera=%.3f,%.3f,%.3f',
					case.index,
					f.kind,
					tostring(visible),
					actual.x,
					actual.y,
					actual.z
				)
				playing = sound_object(RADIO)
				playing:play_at_pos(db.actor, f.s, 0, sound_object.s3d + sound_object.looped)
				get_console():execute('snd_steam_audio_dump ' .. (20 + case.index))
				live.log('[LIVE-PILLAR] case=%d kind=%s dist=%.1f playing', case.index, f.kind, f.d)
			end
			live.set_phase('hold')
		elseif phase == 'hold' then
			if elapsed >= case.hold then
				get_console():execute('snd_steam_audio_dump 0')
				live.set_phase('tail')
			end
		elseif phase == 'tail' and elapsed >= 1 then
			if playing then
				playing:stop()
				playing = nil
			end
			live.next_case()
		end
	end,
})
