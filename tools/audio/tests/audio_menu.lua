-- Run with LuaJIT: audio_menu.lua <spatial_audio_imgui.script>.
local reads, writes = 0, {}
local values = { snd_steam_audio = 1, snd_steam_audio_status = 7, snd_steam_audio_hrtf = "default" }
local main, menu, action, last_item
local selected_tab = "Spatial"
local missing = false
local available_width = 980
local child_depth = 0
local function noop() end
function vector2()
    return {
        set = function(self, x, y)
            self.x, self.y = x, y
            return self
        end,
    }
end
local console = {}
function console:get_string(name)
    reads = reads + 1
    if missing and name == "snd_steam_audio" then
        return nil
    end
    return tostring(values[name] or 0)
end
function console:get_integer(name)
    reads = reads + 1
    return tonumber(values[name]) or 0
end
console.get_float = console.get_integer
-- registration ranges and defaults as the engine reports them; toggles are 0..1, on by default
local bounds = {
    snd_steam_audio_scope = { 0, 2, 2 },
    snd_steam_audio_echoes = { 0, 2, 1 },
    snd_steam_audio_order = { 1, 2, 1 },
    snd_steam_audio_direct_gain = { 0, 4, 1 },
    snd_steam_audio_workers = { 1, 4, 4 },
    snd_indoor_shot_boost = { 0, 12, 5 },
}
function console:get_variable_bounds(name)
    local b = bounds[name] or { 0, 1, 1 }
    return { min = b[1], max = b[2], default = b[3] }
end
function console:execute(command)
    writes[#writes + 1] = command
    local name, value = command:match("^(%S+) (.+)$")
    if name then
        values[name] = tonumber(value) or value
    end
end
function get_console()
    return console
end
ImGuiCond = { FirstUseEver = 1 }
ImGuiTableColumnFlags = { WidthStretch = 1 }
ImGuiSliderFlags = { AlwaysClamp = 1 }
ImGuiMouseButton = { Right = 1 }
ImGui = {
    Groups = {
        Main = {
            Widget = function(fn)
                assert(not main)
                main = fn
            end,
        },
        Mods = {
            Widget = function(fn)
                assert(not menu)
                menu = fn
            end,
        },
    },
}
for _, name in ipairs({
    "SetNextWindowFocus",
    "SetNextWindowSize",
    "SetNextWindowSizeConstraints",
    "SetNextWindowPos",
    "SetWindowPos",
    "End",
    "Text",
    "TextDisabled",
    "TextWrapped",
    "Separator",
    "TableNextRow",
    "TableSetColumnIndex",
    "SetNextItemWidth",
    "EndTable",
    "TableSetupColumn",
    "Spacing",
    "EndCombo",
    "SetItemDefaultFocus",
    "SameLine",
    "EndTooltip",
}) do
    ImGui[name] = noop
end
function ImGui.GetContentRegionAvail()
    return vector2():set(available_width, 500)
end
function ImGui.GetFrameHeightWithSpacing()
    return 24
end
function ImGui.BeginChild()
    child_depth = child_depth + 1
    return true
end
function ImGui.EndChild()
    child_depth = child_depth - 1
    assert(child_depth >= 0)
end
function ImGui.GetWindowPos()
    return vector2():set(16, 32)
end
function ImGui.GetWindowSize()
    return vector2():set(780, 620)
end
function ImGui.Begin(_, visible, flags)
    assert(type(flags) == "number")
    return true, visible
end
function ImGui.BeginTable(_, _, flags)
    assert(type(flags) == "number")
    return true
end
function ImGui.BeginItemTooltip()
    return false
end
function ImGui.IsItemClicked()
    return action and action.reset == last_item or false
end
function ImGui.Checkbox(name, value)
    last_item = name
    if action and action.id == name then
        return true, action.value
    end
    return false, value
end
ImGui.SliderFloat = ImGui.Checkbox
function ImGui.BeginCombo(name, _, flags)
    assert(type(flags) == "number")
    last_item = name
    return name == "##audio_section" or action and action.combo == name or false
end
function ImGui.Selectable(name)
    if name:find("##audio_nav_", 1, true) or name:find("##audio_compact_", 1, true) then
        return name:match("^(.-)##") == selected_tab
    end
    return action and action.choice == name or false
end
function ImGui.Button(name)
    return action and action.button == name or false
end
function ImGui.InputTextWithHint(_, _, text)
    return action and action.text or text, false
end
function ImGui.MenuItem(_, _, visible)
    return true, not visible
end
local module = setmetatable({}, { __index = _G })
setfenv(assert(loadfile(arg[1])), module)()
module.on_game_start()
module.on_game_start()
main()
assert(reads == 0 and #writes == 0, "Closed menu must not query audio")
menu()
for _, tab in ipairs({ "Spatial", "Reverb", "Gunfire", "Quality", "Diagnostics" }) do
    selected_tab = tab
    main()
end
available_width = 460
for _, tab in ipairs({ "Spatial", "Reverb", "Gunfire", "Quality", "Diagnostics" }) do
    selected_tab = tab
    main()
end
assert(child_depth == 0, "Unbalanced child windows")
available_width = 980
assert(#writes == 0, "Drawing settings must not change them")
local function edit(tab, input, expected)
    selected_tab, action = tab, input
    local before = #writes
    main()
    action = nil
    if expected then
        assert(#writes == before + 1 and writes[#writes] == expected, tostring(writes[#writes]))
    else
        assert(#writes == before, "Unexpected console write")
    end
end
edit("Spatial", { id = "Enable Spatial Audio Overhaul", value = false }, "snd_steam_audio 0")
edit("Spatial", { id = "##snd_steam_audio_pathing", value = false }, "snd_steam_audio_pathing 0")
edit("Spatial", { id = "##snd_steam_audio_direct_gain", value = 99 }, "snd_steam_audio_direct_gain 4")
edit("Quality", { id = "##snd_steam_audio_workers", value = 2.7 }, "snd_steam_audio_workers 3")
edit("Quality", { combo = "##snd_steam_audio_order", choice = "Second order" }, "snd_steam_audio_order 2")
edit("Gunfire", { reset = "##snd_indoor_shot_boost" }, "snd_indoor_shot_boost 5")
edit("Quality", { text = "bad\ncommand", button = "Apply HRTF" })
edit("Quality", { text = "audio\\head.sofa", button = "Apply HRTF" }, "snd_steam_audio_hrtf audio\\head.sofa")
edit("Quality", { button = "Use default HRTF" }, "snd_steam_audio_hrtf default")
edit("Quality", { button = "Restart audio" }, "snd_steam_audio_restart")
edit("Diagnostics", { button = "Save settings" }, "cfg_save")
missing = true
edit("Spatial", { id = "Enable Spatial Audio Overhaul", value = true })
menu()
local before = reads
main()
assert(reads == before, "Closed menu still reads settings")
print("Audio menu: idle, all sections, edits, bounds, reset, HRTF, save and restart passed")
