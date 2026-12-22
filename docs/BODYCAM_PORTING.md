# Porting bodycam to another X-Ray build

Bodycam is split into files a port copies unchanged and hooks a port re-creates
in its own engine files. The hook table at the end is generated from the
source by name matching: it lists call sites and declarations that mention
bodycam names. Engine APIs the module depends on don't show up there; they are
under "Engine prerequisites".

## What to copy

| Files | Contents |
| --- | --- |
| `src/xrGame/bodycam_reference/` | Portable Reference library (C++17, own `CMakeLists.txt`, no engine dependency). Includes the `classic_*.h` and `native_*.h` policy headers and the generated data headers. |
| `src/xrGame/bodycam_simulation.*`, `bodycam_camera_rig.*`, `bodycam_smoothing.h`, `bodycam_camera.*`, `bodycam_math.*`, `bodycam_mouse_input.*`, `bodycam_mouse_smoothing.h`, `bodycam_movement_response.*`, `bodycam_viewmodel_profile.*`, `classic_handling.h` | Classic simulation, camera, movement and handling. See [Classic code layout](#classic-code-layout). |
| `src/xrGame/bodycam_camera_stop.h` | Camera stop for the HUD items' strafe and inertia returns (`UpdateHudAdditional` of `CWeapon`, `CPda` and `CCustomDevice`): an axis has stopped once its angle stays unchanged for longer than one missed report of a 125 Hz mouse (16 ms) and for more than one frame, so frames between mouse reports and one unchanged frame inside a turn take no return step at any frame rate. One state per axis, shared by all items. |
| `src/xrGame/bodycam_settings.*`, `bodycam_console.cpp`, `bodycam_script.cpp`, `bodycam_script_look_queue.*` | Settings registry, console commands, Lua bindings, script look requests. The registry is the one definition of a setting; Lua and XML refer to it by name. |
| `src/xrGame/bodycam_diagnostics.*` | Log diagnostics switch. Reads the scope renderer's `r__svp_cop_diag` console level. |
| `src/xrGame/bodycam_npc_handling.*`, `bodycam_npc_rules.h` | NPCs under the Classic rules (`npc_*` settings, [CLASSIC.md](CLASSIC.md#npcs)): per-NPC state keyed by id, the engine-free aim settle and rank scale in `bodycam_npc_rules.h`. Hooks: `CSightManager::Exec_Look`, `process_action` and `aiming_position`, `CAI_Stalker::g_fireParams` (aim), `CStalkerActionCombatBase::fire` (fire gate), `CAI_Stalker::on_weapon_shot_start` (recoil), `CAI_Stalker::GetWeaponAccuracy` (spread), `CAI_Stalker::net_Destroy`. Also the `[F9-NPC]` probe: one log line per NPC shot, hit and target change (`bodycam_npc_probe 1`, off by default, not saved), hooked in `CWeapon::FireTrace`, `CAI_Stalker::UpdateCL` and `CAI_Stalker::Hit`. |
| `src/xrPhysics/bodycam_movement_probe.*` | Movement probe: `[F7-PHYS]` log of the actor's character controller per physics step (`bodycam_movement_probe 1`, off by default). A friend of `CPHSimpleCharacter`; added to the xrPhysics project. |
| `src/xrPhysics/bodycam_movement_physics.h`, `bodycam_movement_physics_host.cpp` | Movement Physics (Classic): the settings struct, the per-character state and the engine-free rules (header), and `Host`, a friend of `CPHSimpleCharacter` that applies them. xrGame binds `RuntimeConfig::movement_physics`, the Classic test and the actor's movement input (`Bodycam::MovementInput`: keys held, ground speed request; set in `bodycam_actor_movement.cpp`) with `BodycamMovementPhysics::Bind` (`bodycam_settings.cpp`); xrPhysics includes no xrGame header. Added to the xrPhysics project. |
| `src/xrGame/bodycam_actor_camera.cpp` | `CActor` camera members: the camera rig's engine side (its frame input, `CameraRigHost`, applying the composed view, the HUD share), HUD offset, regrip publication. |
| `src/xrGame/bodycam_sprint_start.h` | Engine-free movement presentation: sprint start, run-loop pacing, held sprint lowering, braking stride. Talks to the engine through `SprintStartHost` and plain input structs. |
| `src/xrGame/bodycam_actor_movement.cpp` | Adapter for the above: gathers inputs from `CActor`, implements `SprintStartHost`, applies inertia. Also the Reference gait and speed rules that `g_cl_CheckControls` calls. This is the file a port edits. |
| `src/xrGame/bodycam_hud_arms.*` | Classic arm IK, regrip, recoil and handling on the HUD rig. |
| `src/xrGame/bodycam_hud_playback.cpp` | `CHudItem` and `player_hud` members: sprint-entry clip, one-shot scrub, loop pacing, script-only movement notification. |
| `src/xrGame/bodycam_steps.cpp` | `CStepManager` members: stride time, foot phase, locomotion-phase sync. |
| `src/xrGame/bodycam_reference_*.cpp/.h` | Reference mode hosts: frame adapter, arms, skeleton, asset loading, HUD bindings, action playback, the weapon's action aim and fire. |
| `src/xrGame/bodycam_pip_*`, `first_person_transform.*` | PiP adapter and the first-person transform API scripts read. |
| `gamedata/scripts/bodycam_imgui.script`, `options_modded_exes_bodycam.script`, `gamedata/configs/text/eng/st_bodycam_mcm.xml` | ImGui window, MCM options, MCM strings. |
| `gamedata/scripts/bodycam_weapon_hud_profiles.script` | Per-weapon hip viewmodel profiles. |
| `gamedata/configs/mod_system_bodycam_reference.ltx` | Reference config: `bodycam_reference_character` names the rig, regrip and recoil packets (installed under `bodycam_reference\character\`); `bodycam_reference_tuning` holds the host game's tuning (extra reload aliases, pistol hip offset, recoil budgets per family, script layers Reference skips), so set it for another game; `bodycam_reference_effects` is the scope effects profile. |
| `gamedata/bodycam_reference/` | Scope glass constants (`optics/source_glass_cb.bin`, `optics/selected_cb.bin`) and Reference character packets (`character/*.bin`). |

Steam Audio (`snd_steam_audio`) and the gunshot tails are a separate module with its own guide,
`docs/STEAM_AUDIO.md`.

The scope glass and PiP renderer (`svp_*` under `src/Layers` and `src/xrEngine`,
shaders under `gamedata/shaders/r3`) is a separate module that is not split
out from its own upstream; this guide does not cover it. Its scope effects
(`src/xrGame/svp_scope_effects.cpp`, switch `g_svp_scope_effects`) read the bodycam aimed eye, motion
mode and Classic lag model and publish the optics frame (`src/xrEngine/svp_reference_optics.h`); the
scope eye flags (`classicPupilTracking`, `classicFollowEye`) are read by `SvpReferencePupil::Eye`
(`src/Layers/xrRenderPC_R4/svp_reference_pupil_tracking.h`).

For a build without the engine, define `BODYCAM_STANDALONE` when compiling
`bodycam_simulation.cpp`, `bodycam_camera_rig.cpp` and `bodycam_mouse_input.cpp`.
The camera rig also needs the xrCore math headers.

## How the seam works

The implementations are members of the engine classes (`CActor`, `CHudItem`,
`player_hud`, `CStepManager`). They are defined in bodycam-owned files, and
the engine files keep only the calls. A port therefore needs:

1. The files above added to the game project.
2. The member declarations in the engine headers: the `(declarations)` rows
   of the `.h` files in the hook inventory. They are grouped under
   `Bodycam` / `cam_Bodycam` / `Reference` names.
3. The call sites listed in the hook inventory.

Movement presentation has no engine types at all: its logic is in
`bodycam_sprint_start.h`, and `bodycam_actor_movement.cpp` is only the
adapter. A port to a build with different member names rewrites the adapter
and leaves the logic alone. Everywhere else the seam is member functions of
engine classes, so such a build also needs edits inside the camera, arms,
steps and HUD playback files.
The Classic camera works the same way: `bodycam_camera_rig.*` holds the
camera logic with no engine state, and `bodycam_actor_camera.cpp` reads the
actor once per frame (`ActorFrame`), implements `CameraRigHost` and applies the
composed view.

## Engine prerequisites

These are engine changes the module relies on. They are not hooks and the
table does not list them.

| Area | Requirement |
| --- | --- |
| Camera manager and projection | The HUD projection and camera effector changes in `xrEngine/CameraManager.cpp` and `xrEngine/device.cpp`. |
| Script callbacks | `_G.CHudItem__PlayHUDMotion`, `_g.player_hud__OnMovementChanged` and `_G.CActor__FootstepCallback` must exist with the same meaning. |
| Weapon lowering | `CActor::set_safemode`, `kSAFEMODE` and the lowered HUD offset slot (index 4). |
| NPC raise time | `CWeapon::GetAimBlendTime` (`Weapon.h`): the aim blend time with the attachments' factors, used by `CWeapon::UpdateHudAdditional` and the NPC raise rule. |

## Hooks that are more than one call

| Hook | What it does inside the native code |
| --- | --- |
| Camera and HUD (`CActor::cam_Finalize`, `CActor::UpdateCL`) | The visual camera override keeps the native fallback branch, and the HUD camera receives the footstep offset before the HUD solve. After the HUD solve, `cam_BodycamApplyRegrip` applies the view again, turned by the regrip camera, and republishes; it must stay after `g_player_hud->update` (see [Camera frame](#camera-frame)). |
| Character controller (`CPHSimpleCharacter::PhTune`, `SafeAndLimitVelocity`) | Movement Physics replaces the stock "control lost" decision and the stock speed limiter behind one branch each (`else if` keeps the stock code); the stock -50 m/s² term gets `&& !bodycam_physics`. `CPHActorCharacter`'s constructor sets the scope. |
| Movement (`CActor::g_cl_CheckControls`) | `BodycamUpdateMovement` rewrites the control acceleration, so it must run where the native code has computed it and before physics consumes it. |
| Legs (`CActor::g_SetAnimation`) | The braking stride selects the leg clip inline, and the phase carry-over condition includes braking. |
| Idle clip selection (`CHudItem::TryPlayAnimIdle`, `CHudItem::PlayHUDMotion`) | The sprint gate and the sprint-entry probe sit inside the native selection. |
| Lowered pose (`CWeapon::UpdateHudAdditional`) | The HUD offset target is blended toward the lowered offset before the native interpolation. |
| Script lowering (`actor_set_safemode` in `level_script.cpp`) | A lowering requested during the sprint start is held before any native side effect. |
| NPC aim (`CSightManager::Exec_Look`, `process_action`, `aiming_position`; `CAI_Stalker::g_fireParams`) | `NpcAimEnd` runs after the four head turns and before `compute_aiming`; it keeps the aim offset in the rule state and leaves `m_head` as the engine turned it, so vision, sight targets, the body turn and the AI read the stock head. The offset is added only where the aim is shown and fired: the head, shoulder and spine pose in `process_action`, the aimers' point in `aiming_position`, and the fire direction in the three `g_fireParams` branches (standing still, moving, crouched), before the shot effector, for every caller: the shot, the AI's line-of-fire and ally check (`update_can_kill_info`) and scripts; in sniper fire mode the shot takes the head angles plus the offset instead of the head target while the settle aim runs (`NpcAimSettled`). Without an enemy the aim follows the head, so the offset eases to 0. `CStalkerActionCombatBase::fire` adds the offset to the head yaw for its fire-angle check. |
| NPC recoil (`CAI_Stalker::on_weapon_shot_start`) | The native shot effector's `SetRndSeed` and `Shot` run only when `NpcShot` does not take the shot, so `g_fireParams` adds no second kick. |

## Classic code layout

All under `src/xrGame`. The four simulation features each have a settings
struct with an enable flag, a state struct and an update function in
`bodycam_simulation.*`. Camera Decoupling and the Footstep Camera keep their
settings and state in the camera rig; the other features keep their settings in
`bodycam_settings.h`. Mouse-driven arm settling and Movement-linked handling
share one struct with two flags. The sprint gun bob's strength
(`sprint_transition_gun_bob`) is in `RuntimeConfig::sprint_start`; its switch
is the Sprint Transition's (`sprint_transition_enable`).

- `bodycam_simulation.*`: sprint sway, lowering, fire impulse and the Arm Inverse
  Kinematics wrist motion. Plain data in and out, no engine types.
- `bodycam_camera_rig.*`: the Classic camera: look lag, position shift, head
  roll and shake, footstep motion, the HUD offsets and the regrip turn. Both
  lag models update every frame and the selected one supplies the angles. Only
  xrCore math types, no engine state; `bodycam_actor_camera.cpp` gathers
  `CameraRigInput`, answers `CameraRigHost` (the footstep wall check) and
  applies the view.
- `bodycam_smoothing.h`: smoothing steps the simulation and the rig share.
- `bodycam_sprint_start.h`: sprint start, run-loop pacing, held lowering,
  braking stride. No engine types; the engine side is `SprintStartHost`,
  implemented in `bodycam_actor_movement.cpp`.
- `bodycam_settings.*`: the registry of settings (name, console name,
  storage, default, range). UI scripts refer to settings by name only.
- `bodycam_camera.*`: `CBodycam`, the per-actor host of the simulation and
  the camera rig. The actor reads the engine once per frame into an
  `ActorFrame`; `CBodycam::Update` derives the simulation input and the rig
  input from it.
- `bodycam_actor_camera.cpp`, `bodycam_actor_movement.cpp`,
  `bodycam_hud_playback.cpp`, `bodycam_steps.cpp`: members of engine classes,
  defined in bodycam-owned files.
- `bodycam_hud_arms.*`: the arm controller on the HUD rig.
- `bodycam_reference/`: the portable Reference library the Classic features
  borrow from (regrip, recoil, footstep camera, head motion, follow).

### Camera frame

In `CActor::cam_Finalize`, after the level camera manager has applied the raw
camera (`ActorCameras.cpp`), `cam_BodycamVisualUpdate` runs the rig and
applies its view, or the native camera when the rig does not compose; a held
PiP surround applies nothing. `FirstPerson::PublishCamera` publishes that
camera. The HUD update then solves the arms (regrip included). Last,
`cam_BodycamApplyRegrip` (`bodycam_actor_camera.cpp`, called from `Actor.cpp`) applies the view a second time, turned
by the regrip camera, only when regrip is on and this frame's HUD solve gave
a regrip camera; it then publishes the camera and the weapon's scope snapshot
again. Readers inside the HUD update therefore see the first apply.

### Camera-relative HUD

Far from the level origin a float world matrix loses precision, and the HUD weapon shakes (about 2 px
at 4 km at 4K, half from the game's world matrices and half from the renderer's float view times world
product). The HUD is therefore stored relative to its camera, with world axes:

    world = hud + Device.vHudOrigin

- `player_hud::begin_hud_frame` sets `Device.vHudOrigin` to the HUD camera's position each frame and
  returns the camera with a zero translation; `player_hud::update` and the Reference frame
  (`PrepareCameraAndHud`) pose the HUD on it. Matrices still in the last origin's frame are moved to the
  new one, so every HUD matrix is always in one frame. The Reference frame rebases its cameras
  (`PublishHud`) and the arm controller its eye and displayed camera
  (`ClassicParentFrame`, `UpdateArmChain`).
- `device.cpp` builds `mViewHud` as the render camera in that frame (rotation of `mView`, translation
  `-R*eye` in double, `CRenderDevice::hud_frame_view`), so the regrip and footstep camera offsets show
  exactly as before. The main view's eye in the HUD frame is `Device.vHudEye` when it was published for
  this frame (`Device.PublishHudEye`, which stamps `vHudEyeFrame`), otherwise `eye - origin`.
  `CActor::cam_BodycamPublishHudEye` publishes the camera rig's
  composed eye (`ClassicCameraRig::HudEye`: effector camera minus HUD camera plus the look shift, the shared
  footstep offset cancelling), which never passes through a world float. `eye - origin` alone would carry
  the eye's world-float rounding (about 1 px at 4 km with Camera Decoupling on). `vCameraPositionHud` is
  that eye and `vHudOriginView` the origin the HUD matrices were last built with (during the game update
  they are a frame behind `vHudOrigin`).
- Everything that needs world values converts once with `Device.hud_frame_to_world`: fire points
  (`attachable_hud_item::setup_firedeps`), the weapon rays, the scope pose snapshot, first-person
  publishing and the Lua HUD getters. World values projected with the HUD view subtract the origin
  (`world_to_hud_frame`).
- Renderer: HUD-mode `eye_position` is the HUD-frame eye (`CHudInitializer`), HUD items take their
  SSA, skeleton LOD and HOM box from the HUD-frame eye and origin (`r__dsgraph_build.cpp`), HUD
  particles bind `W = T(-origin)` (`ParticleEffect.cpp`), and the main target's `mFullTransformHud`
  uses `mViewHud` (`CRenderTarget::SetActive`). Lens values captured from HUD draws stay in the HUD
  frame; the PiP code converts where it meets world values (see [PIP_OPTICS.md](PIP_OPTICS.md#renderer-notes)).
- `bodycam_hud_relative 0` (console, not saved) keeps the origin at zero, which stores the HUD in world
  space exactly as before: the A/B switch.
- `bodycam_hud_precision_probe 1` logs `[F8-HUD]` lines: the HUD's jitter against its distance from the origin.

## Hook inventory

<!-- hooks:begin (generated by tools/bodycam-hooks.py) -->

55 engine files, 442 hook lines.

| Engine file | Hook lines | Functions that contain hooks |
| --- | ---: | --- |
| `src/Layers/xrRender/audio_test_textures.h` | 2 | `(declarations)` |
| `src/Layers/xrRender/CHudInitializer.cpp` | 5 | `CHudInitializer::SetHudMode`, `CHudInitializer::SetSvpHudMode` |
| `src/Layers/xrRender/dxRenderDeviceRender.cpp` | 2 | `(declarations)`, `dxRenderDeviceRender::DestroyHW` |
| `src/Layers/xrRender/light_shadow_stats.h` | 2 | `(declarations)` |
| `src/Layers/xrRender/ParticleEffect.cpp` | 2 | `CParticleEffect::Render` |
| `src/Layers/xrRender/r__dsgraph_build.cpp` | 1 | `InsertEye` |
| `src/Layers/xrRenderDX10/dx10Texture.cpp` | 2 | `(declarations)`, `CRender::texture_load` |
| `src/Layers/xrRenderDX10/dx11TextureStreaming.inl` | 2 | `(declarations)` |
| `src/Layers/xrRenderPC_R4/r4_3dss_reticle.cpp` | 1 | `reticle_3dss_console_init` |
| `src/Layers/xrRenderPC_R4/r4_reticle_vector.cpp` | 1 | `reticle_vector_console_init` |
| `src/Layers/xrRenderPC_R4/r4_tube_illumination.cpp` | 1 | `CRenderTarget::tube_illumination_composite` |
| `src/Layers/xrRenderPC_R4/scope_glass_head.cpp` | 1 | `scope_glass_head_bind` |
| `src/Layers/xrRenderPC_R4/scope_vslr_renderer.cpp` | 2 | `elapsed_ms` |
| `src/xrEngine/CameraManager.cpp` | 3 | `(declarations)`, `CCameraManager::ApplyDevice` |
| `src/xrEngine/device.cpp` | 15 | `(declarations)`, `GetMonitorRefresh`, `breakdown_end_frame`, `CRenderDevice::on_idle` |
| `src/xrEngine/device.h` | 36 | `(declarations)` |
| `src/xrEngine/EngineThreading.cpp` | 2 | `(declarations)`, `XRay::Engine::GameThread` |
| `src/xrGame/Actor.cpp` | 6 | `(declarations)`, `CActor::Load`, `CActor::UpdateCL` |
| `src/xrGame/Actor.h` | 59 | `(declarations)` |
| `src/xrGame/Actor_Movement.cpp` | 14 | `(declarations)`, `CActor::g_cl_CheckControls`, `CActor::CanSprint` |
| `src/xrGame/Actor_Network.cpp` | 1 | `CActor::net_Destroy` |
| `src/xrGame/Actor_Weapon.cpp` | 5 | `CActor::on_weapon_shot_start`, `CActor::on_weapon_shot_remove`, `CActor::on_weapon_shot_stop`, `CActor::on_weapon_hide` |
| `src/xrGame/ActorAnimation.cpp` | 14 | `(declarations)`, `CActor::g_SetAnimation` |
| `src/xrGame/ActorCameras.cpp` | 15 | `(declarations)`, `CActor::cam_Prepare`, `CActor::cam_Finalize` |
| `src/xrGame/ActorEffector.cpp` | 4 | `CActorCameraManager::UpdateReference`, `CActorCameraManager::ProcessCameraEffector` |
| `src/xrGame/ActorEffector.h` | 2 | `(declarations)` |
| `src/xrGame/ActorInput.cpp` | 2 | `CActor::IR_OnKeyboardHold`, `CActor::IR_OnMouseMove` |
| `src/xrGame/ai/stalker/ai_stalker.cpp` | 4 | `(declarations)`, `CAI_Stalker::net_Destroy`, `CAI_Stalker::UpdateCL` |
| `src/xrGame/ai/stalker/ai_stalker_fire.cpp` | 18 | `(declarations)`, `CAI_Stalker::GetWeaponAccuracy`, `CAI_Stalker::g_fireParams`, `CAI_Stalker::Hit`, `CAI_Stalker::on_weapon_shot_start` |
| `src/xrGame/console_commands.cpp` | 2 | `(declarations)`, `CCC_RegisterCommands` |
| `src/xrGame/CustomDevice.cpp` | 3 | `(declarations)`, `CCustomDevice::UpdateHudAdditional` |
| `src/xrGame/EffectorBobbing.cpp` | 2 | `(declarations)`, `CEffectorBobbing::ProcessCam` |
| `src/xrGame/HudItem.cpp` | 16 | `CHudItem::OnStateSwitch`, `CHudItem::UpdateCL`, `CHudItem::PlayHUDMotion`, `CHudItem::StopCurrentAnimWithoutCallback`, `CHudItem::TryPlayAnimIdle`, `CHudItem::RayTransform`, `CHudItem::Ray` |
| `src/xrGame/HudItem.h` | 7 | `(declarations)` |
| `src/xrGame/Level.cpp` | 1 | `CLevel::~CLevel` |
| `src/xrGame/level_script.cpp` | 2 | `get_hud_transform`, `actor_set_safemode` |
| `src/xrGame/PDA.cpp` | 3 | `(declarations)`, `CPda::UpdateHudAdditional` |
| `src/xrGame/player_hud.cpp` | 56 | `(declarations)`, `attachable_hud_item::setup_firedeps`, `attachable_hud_item::anim_play`, `player_hud::player_hud`, `player_hud::~player_hud`, `player_hud::load`, `player_hud::setup_hands`, `player_hud::set_hands_visuals`, `player_hud::solve_hand_ik`, `player_hud::render_hud`, `player_hud::begin_hud_frame`, `player_hud::update`, `player_hud::prepare_hud_pose`, `player_hud::finalize_hud_pose`, `player_hud::updateMovementLayerState`, `player_hud::PlayBlendAnm`, `player_hud::anim_play`, `player_hud::script_anim_play`, `player_hud::attach_item`, `player_hud::detach_item_idx`, `player_hud::OnMovementChanged`, `player_hud::OnFrame` |
| `src/xrGame/player_hud.h` | 44 | `(declarations)` |
| `src/xrGame/script_attachment_manager.cpp` | 4 | `script_attachment::OnUpdateXFORM`, `script_attachment::bone_transform`, `script_attachment::BoneShape` |
| `src/xrGame/script_game_object.cpp` | 2 | `CScriptGameObject::Xform`, `CScriptGameObject::bone_transform` |
| `src/xrGame/sight_manager.cpp` | 9 | `(declarations)`, `CSightManager::Exec_Look`, `CSightManager::aiming_position`, `CSightManager::process_action` |
| `src/xrGame/stalker_combat_action_base.cpp` | 5 | `(declarations)`, `CStalkerActionCombatBase::fire` |
| `src/xrGame/step_manager.cpp` | 3 | `CStepManager::on_animation_start`, `CStepManager::update` |
| `src/xrGame/step_manager.h` | 10 | `(declarations)` |
| `src/xrGame/Weapon.cpp` | 10 | `(declarations)`, `CWeapon::OnH_B_Independent`, `CWeapon::signal_HideComplete`, `CWeapon::Action`, `CWeapon::Reload`, `CWeapon::OnZoomIn`, `CWeapon::UpdateHudAdditional`, `CWeapon::RayTransform` |
| `src/xrGame/Weapon.h` | 9 | `(declarations)` |
| `src/xrGame/WeaponBinoculars.cpp` | 1 | `CWeaponBinoculars::OnZoomIn` |
| `src/xrGame/WeaponFire.cpp` | 3 | `(declarations)`, `CWeapon::FireTrace` |
| `src/xrGame/WeaponMagazined.cpp` | 2 | `CWeaponMagazined::OnZoomIn`, `CWeaponMagazined::OnZoomOut` |
| `src/xrPhysics/PHActorCharacter.cpp` | 1 | `CPHActorCharacter::CPHActorCharacter` |
| `src/xrPhysics/PHSimpleCharacter.cpp` | 14 | `CPHSimpleCharacter::PhDataUpdate`, `CPHSimpleCharacter::PhTune`, `CPHSimpleCharacter::SafeAndLimitVelocity`, `CPHSimpleCharacter::Disable`, `CPHSimpleCharacter::FootProcess` |
| `src/xrPhysics/PHSimpleCharacter.h` | 5 | `(declarations)` |
| `src/xrServerEntities/script_engine_export.cpp` | 3 | `(declarations)`, `export_classes` |
| `src/xrServerEntities/script_storage.cpp` | 1 | `CScriptStorage::do_file` |

<!-- hooks:end -->
