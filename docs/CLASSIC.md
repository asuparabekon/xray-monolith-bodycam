# Classic bodycam

Classic mode adds camera and weapon handling on top of GAMMA's own first-person
animations. It does not replace an authored animation; it moves the camera, adds
offsets to the HUD, and solves the arms around the weapon.

Each feature has its own switch and works with the others off. Camera Decoupling
has two lag models, Deadzone and Reference follow
(`camera_continuous_follow_enable`); its tab shows only the selected model's
settings. Camera Decoupling also carries the head roll and shake, which have no
switch of their own. Sprint Transition is one switch for the sprint start, its
gun bob and the sprint camera sway.

## Features

| Feature (UI tab) | Enable setting | What it does | Code |
| --- | --- | --- | --- |
| Mouse Smoothing | `mouse_smoothing_enable` | Optional input smoothing before Classic decoupling; response in milliseconds, on by default (30.5 ms). | `bodycam_mouse_smoothing.h`, `ActorInput.cpp` |
| Camera Decoupling | `camera_decoupling_enable` | The camera trails the aim, inside a deadzone and soft zone (Deadzone) or continuously with the Reference camera lag (Reference follow); its position shifts with the lag and with movement. Includes Reference head roll and shake. | `bodycam_camera_rig.*`, `bodycam_actor_camera.cpp`, follow lag in `bodycam_reference/classic_follow.h` |
| Footstep Camera | `footstep_camera_enable` | Recorded Reference head motion on the native footstep schedule. Replaces native head bob while it moves the view; freelook keeps native bob. | `bodycam_camera_rig.*`, `bodycam_reference/classic_footstep_camera.h` |
| Sprint Transition | `sprint_transition_enable` | Holds the hand-off to the sprint presentation until full sprint speed, adds the sprint camera sway and the gun step bob (below). | `bodycam_sprint_start.h`, `bodycam_actor_movement.cpp`; sway in `bodycam_simulation.*`; gun bob in `bodycam_reference/classic_sprint_bob.h`, `bodycam_camera.cpp` |
| Movement Inertia | `movement_inertia_enable` | Acceleration and deceleration time, with braking strides. | `bodycam_movement_response.*`, `bodycam_actor_movement.cpp` |
| Movement Physics | `movement_physics_enable` | Momentum in the player's character controller: low edges ridden over, step-downs walked, falls with the speed kept. | `src/xrPhysics/bodycam_movement_physics.h`, `bodycam_movement_physics_host.cpp` |
| Viewmodel Lowering | `vm_lowering_enable` | Lowers the weapon while walking. | `bodycam_simulation.*` |
| Fire Impulse (Recoil) | `fire_impulse_enable` | A sprung kick of the weapon per shot; the kick shape per unit of power is set by the `fire_impulse_kick_*` settings. | `bodycam_simulation.*` |
| Arm Inverse Kinematics | `arm_ik_enable` | Weapon and hands turn as one controller with the mouse; adds authored walk motion where the weapon's animation has little. With the arm chain (`arm_ik_chain_enable`) the shoulders follow the displayed camera as a spring, the clavicle turns toward a hand the arm can barely reach, and the hands stay on the gun. Tension (aiming, sprinting, stamina, weapon weight) scales the wrist and shoulder springs. | `bodycam_simulation.*`, `bodycam_hud_arms.*`, `bodycam_reference/arm_chain.h` |
| Reference regrip (Regrip) | `classic_regrip_enable` | Reference regrip clips on the Classic rig. | `bodycam_hud_arms.*` |
| Reference recoil (Recoil) | `classic_recoil_enable` | Reference gun recoil on the Classic rig. | `bodycam_hud_arms.*` |
| Mouse-driven arm settling (Weapon Handling) | `directional_weapon_inertia_enable` | The elbows settle after look movement. | `bodycam_hud_arms.*` |
| Movement-linked handling (Weapon Handling) | `movement_linked_handling_enable` | The weapon reacts to steps and velocity changes. | `classic_handling.h`, `bodycam_hud_arms.*` |
| NPCs | `npc_enable` | NPCs follow the Classic rules: aim settle, raise and ADS time, recoil, movement-linked spread, reaction delay. See [NPCs](#npcs). | `bodycam_npc_handling.*`, `bodycam_npc_rules.h` |

### Mouse Smoothing

F11 → Bodycam → Mouse Smoothing is a Classic input filter, on by default.
Response Time is 0–60 ms (default 30.5 ms); higher values reduce rapid jitter
but add aiming delay and a short settling tail. Zero is a bypass. It preserves
total mouse rotation after settling, including ADS/PiP sensitivity and
inversion. It adds no acceleration.

The filter runs once before Classic camera/weapon decoupling, including the
Reference follow lag model. Full Reference motion mode, freelook, third person,
scripted camera turns and recoil are not filtered. Pending movement is discarded
when gameplay input is interrupted by menus, focus loss, pause or a mode change.
Response is time based rather than a fixed number of frames.

Console: `bodycam_mouse_smoothing_enable 1` and
`bodycam_mouse_smoothing_time_ms 30.5` (the defaults). These settings use the normal
Bodycam save/preset system. The Disabled preset turns smoothing off; the others enable it.

### Movement Physics

F11 → Bodycam → Movement Physics changes how the player's character controller
reaches, keeps and leaves the movement speed. The speed itself stays the
game's: GAMMA speed modifiers, stamina, hit slowdown and Movement Inertia set
it as before. World gravity stays 2 g, and fall damage still comes from the
impact speed. The presets turn it on; the Disabled preset turns it off. Off, the
controller runs the stock code.

| Setting | Default | What it does |
| --- | --- | --- |
| Step Height (`movement_physics_step_height`) | 0.35 m | While the movement keys are held, the feet follow the walkable ground ahead within this height. Anything walked into whose top is lower (a step, a kerb, a corner, a stair, the ledges of a mound, a low static prop) is risen onto without losing speed, whatever the angle of the contact (a face too steep to stand on is followed up to its top): the contact never reaches the physics, and the rise is spread over the ground covered to the top, so there is no pop, hop or dip. A rise needs room for the character over the top (overhangs, low ceilings). Loose objects are pushed as before, except low ones lying on the ground that a push would only press into it (a dropped weapon, a can): those are stepped onto. Slopes, walls and anything taller stay as they are. Ground (level geometry, or an object such as a prop, a body or a crate) this far below the feet keeps the ground state: the character walks down under gravity, with no fall, no landing and the jump still allowed, and does not rise off it. A deeper drop is a fall. |

While the movement keys are held, the speed limit applies to horizontal
speed and, separately, to rising speed, so climbing a step or a slope no
longer costs horizontal speed. Over the limit the speed is cut and the body
is put where the cut speed takes it, horizontally, as the stock limiter
does, so the game's speed is never exceeded; a climb keeps its height. With
the keys released (also during Movement Inertia's eased stop) the controller
is stock in every part: limiter, ledge snap, control loss and contacts. In the air the game passes only the key direction, and the
speed limit it implies (about 0.1 m/s) is not used: until the game's next
ground request, the last one applies, so a landing keeps its speed up to
that limit instead of being cut for a frame. The stock 7 g pull toward the
ground while briefly airborne is gone; past the step height, control is
lost as in stock and the fall keeps its speed.

Stopping, air steering and jumping are unchanged: releasing the keys stops
as in stock, or with Movement Inertia's eased stop when that feature is on,
also right after a landing; air steering is the game's (`air_control_param`).

Landings are presented by the GAMMA patch: Weapon Inertia Expanded and Camera
Reanimation INERTIA scale their landing animation by the impact speed (none
at 2 m/s, full at 8 m/s) while this feature is on in Classic, so a step-down
plays none.

The rules apply to the actor's character only (`State::scope`, set in
`CPHActorCharacter`); NPC characters keep the stock controller. In Reference
mode the stock controller runs. `bodycam_movement_probe 1` logs the
controller per physics step (`[F7-PHYS]`, `mp=1` while the feature is on).

### Sprint Transition gun bob

From the entry decision (on the first frame of the start) until the hand-off, a
weapon without its own run-to-sprint clip bobs on the native footstep
schedule. The bob is sized by the Reference step cycle at the current speed:
translation, a depth push, and pitch, yaw and roll about the grip (fixed
ratios in `classic_sprint_bob.h`). It fades in over half a step and out over
one step, and resets on a mode or camera change. A weapon switched in during
the start makes its own entry decision.

### Per-action regrip

The Regrip tab has independent switches and chances for entering ADS, leaving
ADS, switching sights, finishing fire, reload, ammo check and inspection.
The settings are `classic_regrip_<action>_enable` and
`classic_regrip_<action>_chance`, where action is `aim_in`, `aim_out`,
`sight_switch`, `fire`, `reload`, `ammo_check` or `inspect`. Chance ranges from
0 (never) to 1 (always request); a disabled action never requests regardless
of chance. The global regrip switch disables the whole feature.

Each eligible transition draws once, independent of frame rate and repeated
PiP rendering. Reload/check/inspection finishes before regrip takes the hands;
an unrelated item animation or disabling regrip cancels pending completion.
Changing an action policy clears queued requests and fades an active regrip.
Firing keeps its random end-fire delay and idle cooldown. Concurrent requests
go through the regrip scheduler, so they do not stack duplicate clips.
Variation intensity controls strength only, independently of action chance.

### NPCs

F11 → Bodycam → NPCs puts stalker NPCs under the same rules as the player. It
is on in every built-in preset except Disabled. Each rule has its
own switch and works with the others and every player feature off.

| Rule | Switch | What it does | Match Player takes |
| --- | --- | --- | --- |
| Aim settle | `npc_aim_settle_enable` | The aim turns to the head's target with a critically damped spring, capped by the head's turn speed; with no turn error it comes within 5 % of a turn in the settle time (`npc_aim_settle_time`, 0.45 s). Each turn starts it short by `npc_turn_error` (15 %) of the turn, and the shortfall decays with the same spring (at 15 %, within 5 % of the turn after 1.2 settle times). While the NPC looks at an enemy it sees, the enemy's bearing change carries the aim along, so a moving enemy is tracked without lag. Without an enemy the aim follows the head, so idle NPCs look as stock and the aim eases back to the head after an enemy is lost. The first shots after a turn miss and walk onto the target. It replaces the engine's fine-aim slowdown (`select_speed` with `ai_aim_min_speed`, `ai_aim_min_angle`, `ai_aim_max_angle`, which GAMMA's hardcore AI aim tunes) for the shots (sniper fire mode included), the fire gate, the line-of-fire and ally check and the visible aim, so a fast lock-on cannot reach them; the head and vision keep the engine's turn. | Camera Decoupling's hip follow: ln 20 / (follow speed × damping) |
| Raise and ADS time | `npc_raise_enable` | The first shot waits for the weapon's aim blend time (`zoom_rotate_time` with its attachments) after a new target, a reload and a run; after a run also the sprint-to-fire time (`npc_sprint_exit_time`, 0.48 s). After a new target it adds to the reaction delay. An NPC does not fire while it runs. | Sprint Transition's exit time |
| Recoil | `npc_recoil_enable` | Each shot kicks the aim with the Reference controller recoil (the character recoil asset), scaled by the weapon's recoil family scale and `npc_recoil_strength` (30 %). During a burst the NPC pulls against the kick as a player pulls the mouse, at the rate the recoil recovers after a burst (the asset's damping, 15/s) over the rank factor, so a burst climbs a little and then holds: an experienced NPC holds an SMG burst fired down the sights about 0.2 deg above its aim, a novice 0.3 deg, a veteran 0.13 deg. After the burst the rest recovers. The engine's NPC shot recoil is skipped for that shot. | Reference recoil's hip or ADS intensity |
| Movement-linked spread | `npc_movement_spread_enable` | Speeding up, stopping (the Movement-linked handling spring on the NPC's measured velocity, over a 0.5 m lever) and turning (0.02 s of the head's turn rate) add to the spread. GAMMA's stance spread (`disp_*`) stays. | — |
| Reaction delay | `npc_reaction_enable` | The first aimed shot at a new target waits `npc_reaction_time` (0.25 s), plus the raise time when Raise and ADS time is on. Both are counted from when the target is acquired. | — |

Under Match Player (`npc_match_player`, on) a rule takes the player feature's
settings while that feature is on, and its own value while it is off. Strength
(`npc_strength`, 100 %) and rank scale every time and error; 0 % leaves the
engine's own NPC aim. Rank comes from GAMMA's rank ratings (`game_relations`
`rating`): at Rank Scale 50 % (`npc_rank_scale`) a novice takes 1.5 times the
times and errors and a legend 0.75 times. GAMMA's rank and accuracy settings
and the `CAI_Stalker__GetWeaponAccuracy` script hook still apply on top.
Scripted fire (`set_item` fire orders) skips the fire gate but keeps the aim,
recoil and spread rules. The aim settle and recoil move the NPC's visible aim
(head, shoulders, spine, weapon), its shots and the fire checks that must
agree with them (fire angle, line of fire, allies in the way), not the head
angles the AI sees, picks sight targets and turns its body with.

The work is C++ per NPC: one spring step per frame, a few multiply-adds per
shot. With `npc_enable` off each hook is one branch and NPCs behave as before.
`bodycam_npc_probe 1` logs `[F9-NPC]` lines for every NPC shot, hit and target
change.

## Where features meet

- A shot notifies both lowering (recovery timers) and the fire impulse.
- Arm Inverse Kinematics reads Camera Decoupling's displayed camera; the arm chain keeps the
  arm ends off screen only while it is on. With Arm IK off, decoupling still works but the
  open ends of the arm models can show during fast turns.
- The camera position spring carries the sprint sway, so the sway uses the camera follow speed.
- The Footstep Camera replaces native head bob on the frames it moves the view and silences the sprint camera sway.
- Reference recoil takes a share of the Fire Impulse (`classic_recoil_fire_impulse_share`).
  The two share the Recoil tab and the shot event, nothing else.
- Regrip, recoil and look settling share one Reference source rig (calibration data only).
  Without the regrip clip bank only regrip stops.
- During a weapon action no new regrip clip starts, and a playing one fades out
  over 0.2 s. Recoil and the handling offset settle through the action instead
  of stopping. Recoil moves both hands, including a hand holding a magazine
  during a reload.
- A script animation resets the handling offset and hides the recoil while it
  plays. The recoil keeps settling underneath and shows again afterwards.
- Braking strides belong to Movement Inertia.
- Movement Inertia shapes the control acceleration; Movement Physics only changes how the controller
  follows it. With both on, the inertia curve does the stop.
- With only Movement Inertia on, the per-actor simulation does not run.

## Scope eye

With PiP scope effects (`g_svp_scope_effects`), the lag model also chooses the scope eye
(`svp_scope_effects.cpp`, `SelectScopeEyeModel`). Under Deadzone the
eye follows a tracked pupil: the camera's offset from the gun's aimed eye is
eased back to the centre. Under Reference follow the scope shows the
current eye, as Reference mode does, so the camera shift with movement, the
sprint sway and the regrip camera move the exit pupil. Camera Decoupling off
counts as Deadzone. Switching models while aimed hands over without a jump:
leaving Deadzone, the tracked eye returns to the current eye at the tracker's
speed; entering it, tracking starts from the current eye. Scopes drawn without
the scope effects (display sights, thermal overlays, MSAA or HDR10, effects
off) keep the stock eye tracking under both models.

## Diagnostics

`r__svp_cop_diag 2` writes these log lines for as long as it is set.

| Tag | Written |
| --- | --- |
| `[BODYCAM-CAMERA]`, `[BODYCAM-VIEWMODEL]`, `[BODYCAM-ARM]` | every frame the simulation runs |
| `[BODYCAM-FOOTSTEP]` | every frame the Footstep Camera runs |
| `[BODYCAM-SPRINT-START]` | while sprinting, and on the frame a held lowering commits |
| `[BODYCAM-SPRINT-BOB]` | every frame the Sprint Transition gun bob moves the gun |
| `[BODYCAM-BRAKE]` | during a braking stride |
| `[BODYCAM-ADS]` | when the aim blend jumps by more than 0.3 in one frame |
| `[BODYCAM-REGRIP]`, `[BODYCAM-REGRIP-CLIP]` | every frame the arm controller solves; one clip line per playing regrip clip |
| `[BODYCAM-RECOIL]` | while firing or while the recoil pose is active |
| `[BODYCAM-SHOT]` | per shot |
| `[BODYCAM-CONTACT]` | every 60 arm solves: the largest hand-to-grip error since the last line |

The code layout and the order the camera is applied in are in [BODYCAM_PORTING.md](BODYCAM_PORTING.md).
