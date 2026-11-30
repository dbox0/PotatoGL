# Input

Gameplay reads named **actions** ("Move", "Jump") instead of keys, like Unity's Input
System. An Input Actions asset (`.inputactions`) binds each action to keyboard, mouse and
gamepad controls; a `PlayerInput` component points an object at one.

## Quick start

1. In the **Project** window, right-click and pick **Create > Input Actions**. The new
   asset comes with a `Player` map: Move (WASD, arrows, left stick), Look (mouse, right
   stick), Jump (Space, South / A), Sprint (Left Shift, left stick press) and Fire (left
   mouse button, right trigger).
2. Double-click it to open the **Input Actions** window (also under **Window**).
3. Select the player object, **Add Component > Input > PlayerInput**, and drop the asset in
   its **Actions** field.
4. In a script on the player (or on any object, see [lookup](#which-playerinput)):

```cpp
void onUpdate(ScriptContext& ctx)
{
    const glm::vec2 move = ctx.action("Move").readVector2();  // +X right, +Y forward
    if (ctx.action("Jump").wasPressedThisFrame())
        jump();
    const bool sprinting = ctx.action("Sprint").isPressed();
}
```

In the editor, the game only gets keyboard and gamepad input while the **Game** view has
focus: click it after pressing Play.

## The asset

```
asset  -> action maps       ("Player", "UI"): one is active per PlayerInput
map    -> actions            Button, Axis or Vector2
action -> bindings           a control, a 1D axis or a 2D vector composite
```

| Action type | Read with | Value |
| --- | --- | --- |
| Button | `isPressed()`, `wasPressedThisFrame()`, `wasReleasedThisFrame()` | `readFloat()`: 0..1. Pressed at `pressPoint` (0.5) or more, so triggers and sticks work as buttons |
| Axis | `readFloat()` | -1..1 for sticks and composites; mouse delta is unbounded |
| Vector2 | `readVector2()` | +X right, +Y up |

Every action also has `isPressed()` and the edges: for Axis and Vector2 they mean "not at
rest".

Bindings:

- **Binding**: one control (a key, a mouse button, Mouse Delta, a gamepad stick ...).
- **1D Axis**: a negative and a positive control; the value is positive - negative.
- **2D Vector** (Vector2 actions): up, down, left and right controls. **Normalize** (on by
  default) keeps diagonals at length 1.
- **Scale** multiplies the binding's value: mouse sensitivity, or -1 to invert an axis.

When several bindings are active the strongest wins: holding W and pushing the stick
halfway reads 1.

The **deadzone** (0.15) applies to gamepad sticks and triggers: below it they read 0, above
it they're rescaled to 0..1. A stick's deadzone is radial.

Controls are stored as paths: `Keyboard/W`, `Keyboard/LeftShift`, `Mouse/Left`,
`Mouse/Delta`, `Gamepad/South`, `Gamepad/LeftStick`, `Gamepad/LeftStickUp`,
`Gamepad/RightTrigger`. Gamepad buttons are named by position (South is A on Xbox, Cross on
PlayStation); sticks report +Y up. Directions such as `LeftStickUp` read 0..1 and suit
buttons and composite parts.

## The Input Actions window

Three columns: action maps, the selected map's actions with their bindings, and the
properties of what's selected.

- **+** adds a map or an action. Double-click a map, or press F2, to rename it.
- Right-click an action: Add Binding, Add Positive / Negative Binding, Add Up / Down / Left /
  Right Binding (Vector2 actions), Rename, Duplicate, Delete.
- A binding's control: click it to pick from the list (with search), or **Listen** and press
  the key, mouse button or gamepad button. Pushing a stick binds it the way the binding
  needs it: the whole stick for a Vector2 action, its X or Y for an Axis, the pushed
  direction for a button or a composite's part. Esc cancels. Mouse movement and scrolling
  are picked from the list.
- Del deletes the selection, Ctrl+Z / Ctrl+Y undo and redo in the window.

Edits apply at once, in Play mode too, and the file is saved when you let go.

## PlayerInput

| Field | Default | |
| --- | --- | --- |
| `actions` | | The `.inputactions` asset |
| `defaultMap` | first map | The map it starts on |
| `gamepad` | Any | Any connected gamepad, the First ... Fourth connected, or None |
| `keyboardMouse` | on | Reads keyboard and mouse bindings |

Only the current map's actions update; the others read zero. Switch with
`ctx.playerInput()->switchCurrentMap("UI")`. `action("UI/Submit")` names an action of
another map (it reads zero unless that map is current).

Local multiplayer: one PlayerInput per player, with `gamepad` set to First, Second ... and
`keyboardMouse` on for at most one of them.

### Which PlayerInput

`ctx.action(name)` reads the PlayerInput on the script's object, else on its nearest
ancestor that has one, else the scene's first. `ctx.playerInput()` returns that component
(or `nullptr`). A missing action reads zero, and the console names it once.

## Timing

Actions update once per frame, before `onUpdate`. Read `wasPressedThisFrame` and
`wasReleasedThisFrame` in `onUpdate`: `onFixedUpdate` runs zero or several times per frame,
so it would miss or repeat the edge. Held state and values (`isPressed`, `readVector2`) are
fine anywhere.

## Raw input

`ctx.input()` is the device state the actions read: `isKeyDown(SDL_SCANCODE_W)`, mouse
buttons, `mouseDelta()`, `mouseWheel()`, `gamepadCount()`, `gamepadButton(pad, button)`,
`gamepadAxis(pad, axis)`, `gamepadName(pad)`. See [Scripting.md](Scripting.md#input).

Systems outside scripts call `findPlayerInput(scene, entity)`, or read a `PlayerInput`
component directly.
