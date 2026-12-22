# Weapon lowering during HUD animations

A scripted HUD animation can scale down Bodycam's weapon lowering while it plays.
While the blended influence is below full (0.999), the Classic arm layers
(regrip with its camera motion, Reference recoil and movement-linked handling)
are off as well; Arm Inverse Kinematics stays. In Reference mode the influence
blends the Reference arm motion toward the engine's own pose (`0` keeps the
engine pose exactly).

## Full HUD motions

```lua
game.play_hud_motion_bodycam(
    hand,
    section,
    animation,
    mix_in,
    speed,
    lowering_influence
)
```

## HUD animation layers

```lua
game.play_hud_anm_bodycam(
    animation,
    part,
    speed,
    power,
    looped,
    no_restart,
    pivot_bone,
    lowering_influence
)
```

`lowering_influence` is clamped to `0..1`. A value of `0` removes the
lowering layer while the animation is fully blended in; `1` preserves normal
Bodycam behavior. The engine uses the animation's native blend weight, restores
lowering automatically when it ends or is interrupted, and applies the lowest
influence when explicit animation layers overlap.

The original `game.play_hud_motion` and `game.play_hud_anm` functions remain
unchanged and use an influence of `1`.

LAM2 animation actions (`lam2.script`, in the Bodycam GAMMA Patch) may set:

```lua
action.bodycam_lowering_influence = 0
```

Beef's NVG script in the Bodycam GAMMA Patch turns lowering off during its NVG and
headlamp toggle animations. Reloads, healing animations, persistent inertia overlays and other
untagged HUD actions keep normal lowering.
