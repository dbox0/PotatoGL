# Scripting

Gameplay code comes in two forms. Both use the same registry.

| | Scripts | Systems |
| --- | --- | --- |
| Use for | Logic on specific objects | Behaviour shared by many entities |
| Written as | Struct with hook methods | Component struct + free function |
| Lives in | The project's `assets/` (made in the editor) or its sources | The game's sources (Sandbox: `samples/Sandbox/src/`) |
| Cost | One loop per script type and hook | One loop over the components it needs |
| Feels like | Unity `MonoBehaviour` | ECS / Unity DOTS |

Start with a script. When a behaviour ends up on hundreds of entities or needs several
components at once, turn it into a system (see the end of this page).

## Quick start

1. In the **Project** panel, open the folder you want (say `Assets/Scripts`), right-click
   and pick **Create > Script**.
2. Type a name, for example `Bobber`, and press **Create**. The editor writes
   `Bobber.h` and `Bobber.cpp` from a template and selects the `.cpp`. Double-click it to
   open it in your code editor.
3. Write the script (below) and save it. The editor notices, compiles the scripts in the
   background (the menu bar shows *Compiling scripts...*) and reloads them, all without
   leaving the scene. See [Hot reload](#hot-reload).
4. Select an object, then in the **Inspector** click **Add Script > Bobber**.
5. Press **Play**.

The name has to be a valid C++ type name (letters, digits, `_`, not starting with a
digit) and can't match an existing component, script or script file. The dialog says
why when it can't be used.

Anything ending in `.cpp` or `.h` under `assets/` is compiled into the game, so you can
also make or copy script files by hand. New files are picked up on the next build
(in the editor, as soon as they're saved) without editing `CMakeLists.txt`.

## Hot reload

In the editor, scripts under `assets/` are built into a shared library, `<game>_scripts`,
separate from the editor itself. When a script file is saved, created or deleted, the
editor rebuilds that library in the background and swaps it in:

- **Edit mode**: it reloads as soon as the build is done. Every script component keeps
  its field values, and objects, selection, undo history and unsaved changes stay as
  they were. Fields a script gained start at their defaults. Fields it lost are dropped.
  `onCreate` runs again for each script, as it does when a scene loads.
- **Play mode**: the build still runs, but the reload waits until you press **Stop**.
- **Build errors**: the menu bar shows *Script build failed*. Click it, or open
  **File > Script Build Output**, to see the compiler output. The old scripts keep
  running until a build works.
- **A deleted or renamed script**: its components are removed and the status bar names
  it. The editor keeps their values for this session, so they come back if the type
  returns.

**File > Recompile Scripts** rebuilds and reloads on demand.

Limits:

- Hot reload needs Linux and CMake 3.27 or newer, with `POTATO_HOT_RELOAD` on (the
  default). Elsewhere the scripts are linked into the editor, and the menu bar offers
  **Scripts changed: Rebuild & Restart** instead.
- Scripts in the game's own sources (the `SOURCES` of `potato_add_game`, e.g. Sandbox's
  `src/scripts/`) are part of the executable and don't reload. Those sources can use a
  script type's inline members but can't call functions defined in a script's `.cpp`.
- Data a script keeps in storage that only script code uses (a component type defined
  in a script file and never registered) is dropped on reload. So is anything a script
  put in `registry.ctx()`.
- Changing engine headers needs a full rebuild and restart, since the editor has the old
  engine compiled in.
- The packaged game and non-editor builds link the scripts in as usual.

## Writing a script

A script is a plain struct with data members and any of the hooks below. No base
class, no virtual functions. One include gives you everything:

```cpp
// assets/Scripts/Bobber.h
#pragma once

#include <Potato/Script.h>

struct Bobber
{
    float height = 0.5f;  // in fields(): shown in the Inspector, saved with the scene
    float speed = 2.0f;
    float baseY = 0.0f;   // not in fields(): internal state, reset on load

    void onStart(ScriptContext& ctx);
    void onUpdate(ScriptContext& ctx);

    static void fields(ComponentInfo& info);
};
```

```cpp
// assets/Scripts/Bobber.cpp
#include "Bobber.h"

#include <cmath>

REGISTER_SCRIPT(Bobber);

void Bobber::fields(ComponentInfo& info)
{
    info.field<&Bobber::height>("height", 0.01f).field<&Bobber::speed>("speed", 0.05f);
}

void Bobber::onStart(ScriptContext& ctx)
{
    baseY = ctx.transform().getPos().y;
}

void Bobber::onUpdate(ScriptContext& ctx)
{
    Math::Vec3 pos = ctx.transform().getPos();
    pos.y = baseY + height * std::sin(Time::time() * speed);
    ctx.transform().setPos(pos);
}
```

`<Potato/Script.h>` brings in `ScriptContext`, `GameObject`, `Transform`, the
built-in components, `Input`, `AnimationEvent`, `REGISTER_SCRIPT`, `Time` and `Math` (`potato::Math`:
`Math::Vec3`, `Math::lerp`, `Math::DegToRad`, ...).

`REGISTER_SCRIPT(Bobber)` registers the script at startup under its type name. It goes
in the `.cpp`, once. `potato_add_game` compiles game code as an `OBJECT` library on purpose: in a static
library the linker would drop the registrar, since nothing references it.

## Hooks

All hooks are optional. A type without a hook gets no loop for it.

| Hook | When | Unity |
| --- | --- | --- |
| `void onCreate(ScriptContext&)` | As soon as the script is added, also when a scene loads in Edit mode | `Awake` |
| `void onStart(ScriptContext&)` | Once, before the script's first update | `Start` |
| `void onUpdate(ScriptContext&)` | Every frame while playing | `Update` |
| `void onFixedUpdate(ScriptContext&)` | Every fixed step (60 Hz by default) | `FixedUpdate` |
| `void onLateUpdate(ScriptContext&)` | Every frame, after all updates and fixed steps (camera follow etc.) | `LateUpdate` |
| `void onDestroy(ScriptContext&)` | When the script is removed or its object destroyed | `OnDestroy` |
| `void onTriggerEnter(ScriptContext&, GameObject other)` | A trigger collider of this object or `other` started touching the other's colliders | `OnTriggerEnter` |
| `void onTriggerStay(ScriptContext&, GameObject other)` | Every fixed step they keep touching | `OnTriggerStay` |
| `void onTriggerExit(ScriptContext&, GameObject other)` | They stopped touching; `other` may be destroyed already | `OnTriggerExit` |
| `void onCollisionEnter(ScriptContext&, const Collision&)` | This object's body started touching another body (one of them a dynamic `Rigidbody`) | `OnCollisionEnter` |
| `void onCollisionStay(ScriptContext&, const Collision&)` | Every fixed step they keep touching while awake | `OnCollisionStay` |
| `void onCollisionExit(ScriptContext&, const Collision&)` | They stopped touching; `collision.other` may be destroyed already | `OnCollisionExit` |

The three update hooks can also take the step as a second parameter,
`onUpdate(ScriptContext& ctx, float dt)`. `dt` is the same value as `Time::deltaTime()`.

Objects that are inactive (tagged `Disabled`, see `setActive`) are skipped by every update,
trigger and collision hook. Colliders, Rigidbodies, raycasts, triggers and collisions are
covered in [Physics.md](Physics.md).

Execution order between script types comes from an optional `static constexpr int order`
on the struct. Lower runs first, default 0. Types with the same order run by name.

## Getting components

Every hook gets a `ScriptContext` for its own object. These work like Unity's:

```cpp
// On this object. nullptr if it doesn't have one.
if (MeshRenderer* mesh = ctx.getComponent<MeshRenderer>())
    mesh->mesh = "assets/Duck.glb";

if (ctx.hasComponent<Bobber>()) { /* ... */ }

PlayerHealth& health = ctx.addComponent<PlayerHealth>();  // replaces one it already has
ctx.removeComponent<Bobber>();                             // once the current hooks finish

// This object or the nearest parent that has one
Animator* animator = ctx.getComponentInParent<Animator>();
// This object or the first child, grandchild, ... that has one
SkinnedMeshRenderer* skin = ctx.getComponentInChildren<SkinnedMeshRenderer>();
```

Your own scripts are components too: `ctx.getComponent<PlayerHealth>()` gets the
`PlayerHealth` script on the same object.

Each object holds at most one of each component type, so there's no
`GetComponents<T>()`.

## Other objects: GameObject

`GameObject` (`src/engine/script/GameObject.h`) is a handle to an object in the scene.
It's cheap to copy and compare. A handle with no object, or whose object was destroyed,
is `false`, so check it before using it:

```cpp
GameObject player = ctx.find("Player");                  // first object with that name
if (player) {
    if (PlayerHealth* health = player.getComponent<PlayerHealth>())
        health->damage(ctx, 10.0f);
    player.findChild("Body/Hat").setActive(false);       // a path goes deeper
}

PlayerHealth* any = ctx.findObjectOfType<PlayerHealth>(); // some object's, or nullptr
for (GameObject enemy : ctx.findObjectsOfType<Enemy>())   // every object with an Enemy
    enemy.destroy();

GameObject self = ctx.gameObject();                       // this script's object
GameObject bullet = ctx.createGameObject("Bullet");       // new empty object, top level
bullet.transform().setPos(ctx.transform().getPos());
```

| `GameObject` call | Does |
| --- | --- |
| `getComponent<T>()`, `hasComponent<T>()`, `addComponent<T>()`, `removeComponent<T>()` | As on `ctx`, for that object |
| `getComponentInParent<T>()`, `getComponentInChildren<T>()` | As on `ctx`, for that object |
| `transform()` | Its local `Transform` |
| `name()`, `setName(name)` | Its name in the Hierarchy |
| `activeSelf()`, `setActive(bool)` | Inactive objects' scripts and gameplay systems don't run |
| `tag()`, `compareTag(tag)`, `setTag(tag)` | Its tag, `"Untagged"` by default |
| `layer()`, `setLayer(index)` | Its layer, 0-31, 0 = Default |
| `destroy()` | Destroys it and its children at the end of the gameplay step |
| `parent()` | Its parent; empty for a top-level object |
| `children()` | Its direct children |
| `findChild("Arm/Hand")` | A child by name, or a path; empty if not found |
| `setParent(other)` | Reparents it, keeping its local transform; empty = top level. Once the current hooks finish |
| `valid()`, `if (obj)` | Whether the object still exists |
| `entity()` | The raw `entt::entity` |

### Referencing objects from the Inspector

Store an `entt::entity` member and list it in `fields()`. The Inspector shows an object
slot that takes drops from the Hierarchy, and the reference survives saving and loading.
Wrap it with `ctx.gameObject(e)` to use it:

```cpp
struct Follow
{
    entt::entity target = entt::null;
    float speed = 3.0f;

    void onLateUpdate(ScriptContext& ctx)
    {
        GameObject t = ctx.gameObject(target);
        if (!t)
            return;
        const Math::Vec3 from = ctx.transform().getPos();
        const Math::Vec3 to = t.transform().getPos();
        ctx.transform().setPos(Math::lerp(from, to, std::min(speed * Time::deltaTime(), 1.0f)));
    }
    static void fields(ComponentInfo& info) { info.field<&Follow::target>("target").field<&Follow::speed>("speed"); }
};
```

Keep references as `entt::entity` or `GameObject`, never as pointers. Components move
in memory when others are added or removed, so a `T*` from `getComponent` is only good
until the hook returns.

## Time

`Time` (`<Potato/Core/Time.h>`) works from anywhere. Times are in seconds.

| Call | Value |
| --- | --- |
| `Time::deltaTime()` | Since the last frame, scaled by `timeScale()`. Inside `onFixedUpdate` it's `fixedDeltaTime()`. 0 in Edit mode and while paused |
| `Time::unscaledDeltaTime()` | Like `deltaTime()` but ignores `timeScale()`, for pause menus and UI animation |
| `Time::time()` | Scaled time since Play started |
| `Time::unscaledTime()` | Unscaled time since Play started |
| `Time::realtimeSinceStartup()` | Real time since the program started, even in Edit mode (`double`) |
| `Time::timeScale()`, `Time::setTimeScale(s)` | 1 = normal, 0.5 = slow motion, 0 = frozen. Reset to 1 when Play starts |
| `Time::fixedDeltaTime()`, `Time::setFixedDeltaTime(s)` | Fixed step, 1/60 by default |
| `Time::maximumDeltaTime()`, `Time::setMaximumDeltaTime(s)` | Longest one frame may advance time (0.25 by default), so a stall doesn't make things jump |
| `Time::frameCount()` | Frames since the program started |
| `Time::inFixedTimeStep()` | True while `onFixedUpdate` runs |

Multiply speeds by `Time::deltaTime()` so movement doesn't depend on frame rate:

```cpp
ctx.transform().rotate(degreesPerSec * Math::DegToRad * Time::deltaTime(), Math::Vec3(0, 1, 0));
```

With `timeScale` 0, `onUpdate` still runs (with `deltaTime()` 0) but no fixed steps
happen. Animation follows the scaled time too.

## Math

`Math::` (`<Potato/Math.h>`) has the vector types (`Vec2`, `Vec3`, `Vec4`, `Quat`,
`Mat4`), constants (`Pi`, `TwoPi`, `HalfPi`, `DegToRad`, `RadToDeg`), interpolation
(`lerp`, `smoothstep`, `slerp`, `damp`, `moveTowards`, ...) and trig:

| Call | Does |
| --- | --- |
| `sin`, `cos`, `tan`, `atan`, `atan2(y, x)` | Radians; also per component on `Vec2/3/4` |
| `asin`, `acos` | Input clamped to [-1, 1], so no NaN |
| `sinDeg`, `cosDeg`, `tanDeg` | Degrees |
| `sinCos(a)` | Both at once: `auto [s, c] = Math::sinCos(a);` |
| `radians(deg)`, `degrees(rad)` | Conversions |
| `wrapAngle(a)` | Into (-Pi, Pi] |
| `direction(a)` | `Vec2(cos a, sin a)` |
| `fastSin`, `fastCos` | Approximations, error up to about 0.001, for wobbles and waves |

```cpp
ctx.transform().translate(Math::Vec3(0.0f, Math::sin(Time::time() * 2.0f) * Time::deltaTime(), 0.0f));
```

## Input

For gameplay, read **Input Actions** ([Input.md](Input.md)): named actions such as Move and
Jump, bound to keyboard, mouse and gamepad in an `.inputactions` asset. Put a `PlayerInput`
on the player, then:

```cpp
const glm::vec2 move = ctx.action("Move").readVector2();
if (ctx.action("Jump").wasPressedThisFrame()) ...
```

`ctx.input()` gives the raw keyboard, mouse and gamepad state. It reports nothing while
the editor has keyboard focus, so click the Game view first.

| Call | Does |
| --- | --- |
| `isKeyDown(SDL_SCANCODE_SPACE)` | Key held this frame |
| `isMouseDown(SDL_BUTTON_LEFT)` | Button held |
| `mousePressed(b)`, `mouseReleased(b)` | Button went down / up this frame |
| `mousePosition()` | Pointer position in pixels |
| `mouseWheel()` | Wheel movement this frame |
| `mouseDelta()` | Pointer movement this frame, screen points, +Y down |
| `gamepadCount()`, `gamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH)`, `gamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX)` | Gamepads in connection order; sticks -1..1, triggers 0..1 |
| `pointerOverUi` | The pointer is over UI; ignore gameplay clicks while it's set |

`Input` has no key-pressed edge; Input Actions do (`wasPressedThisFrame`).

## More on ScriptContext

| Call | Does |
| --- | --- |
| `ctx.transform()` | This object's local transform: `getPos`, `setPos`, `getRot`, `setRot`, `setScale`, `setEulerAngles`, `translate`, `rotate`, `lookAt`. Looked up once per hook, then cached |
| `ctx.destroy()` | Destroys this object and its children at the end of the gameplay step |
| `ctx.emit(e)`, `ctx.enqueue(e)`, `ctx.on<E, &Script::method>()` | Events, see [Events.md](Events.md) |
| `ctx.invoke(s, fn)`, `ctx.startCoroutine(...)`, `ctx.tweenPosition(...)` | Timers, coroutines and tweens owned by this object. See [Coroutines.md](Coroutines.md) |
| `ctx.settings()` | Window mode, resolution, vsync, quality, volumes. See [Settings.md](Settings.md) |
| `ctx.saves()` | Save slots: `save("slot1")`, `load("slot1")`, `list()`. `Prefs::setInt` etc. keep small values. See [SaveGame.md](SaveGame.md) |
| `ctx.defer(fn)` | Runs `fn(Scene&)` once the current hooks finish. Captures must fit 64 bytes (no heap allocation) |
| `ctx.get<T>()`, `ctx.tryGet<T>()`, `ctx.has<T>()`, `ctx.add<T>()` | Lower-level versions of the component calls. `get` asserts the component exists instead of returning `nullptr` |
| `ctx.scene`, `ctx.self`, `ctx.registry()` | Full access to the `Scene`, this object's `entt::entity`, and the EnTT registry |

## Inspector fields

Members listed in `fields()` show up in the Inspector and are saved with the scene:

```cpp
void Turret::fields(ComponentInfo& info)
{
    info.field<&Turret::range>("range", 0.1f)                       // key, drag speed
        .field<&Turret::rate>("rate", "Shots/sec", 0.05f)            // key, label, drag speed
        .field<&Turret::tint>("tint").color()                       // Vec3/Vec4 as a color picker
        .field<&Turret::bullet>("bullet").asset(AssetKind::Prefab)  // std::string as an asset slot
        .field<&Turret::mode>("mode").options({"idle", "aim", "fire"}); // enum: a dropdown, names in value order
}
```

- **The key** (first argument) is what scene files store. Write it as the member's
  name. Renaming it breaks saved scenes.
- **The label** defaults to the nicified key (`degreesPerSec` becomes *Degrees Per Sec*).
- **Field types:** `float`, `int`, `bool`, `glm::vec2`, `glm::vec3`, `glm::vec4`,
  `glm::quat`, `std::string`, `entt::entity` and enums. Anything else fails to compile at
  `.field<>()`.
- **Modifiers** apply to the field added just before them: `.color()`, `.asset(kind)`,
  `.multiline()`, `.options({...})` (the dropdown names for an enum or int, from value 0; an
  enum needs them), `.hidden()` (saved but not
  shown), `.notSaved()` (shown but not saved).
- Members not listed are internal state: not shown, not saved, reset to their default
  values on load. `fields()` itself is optional.

## Attaching scripts

In the editor, select one or more objects and use **Add Script** in the Inspector.
Remove a script with the × on its header.

In code, scripts are added like any component:

```cpp
registry.emplace<Bobber>(duck);
registry.emplace<Rotator>(duckling, glm::vec3(1, 0, 0), 180.0f);  // aggregate init, in member order
// or, from a script:
other.addComponent<Bobber>();
```

## Rules

- **Don't add the calling script's own type during its hooks**, on any object. The
  runner is iterating that storage. `removeComponent` is deferred, so it's safe.
  To spawn an object that carries the same script, go through `ctx.defer`:

  ```cpp
  ctx.defer([](Scene& scene) {
      GameObject spawned(scene, scene.createGameObject("Spawned"));
      spawned.addComponent<Bobber>();
  });
  ```

- **Destroy through `destroy()`** (on `ctx` or a `GameObject`), never
  `registry.destroy`, so nothing is destroyed while a loop runs and the hierarchy stays
  linked.
- **Every script needs at least one data member.** Empty structs are tags in EnTT and
  have no instance to call hooks on. This is a compile error with a clear message.
- **The script's type name is its id in scene files.** Renaming the struct breaks
  scenes that use it.
- **`onCreate` sees the saved values.** On load the component is filled in before it's
  added. Subscribe to events in `onStart`, not `onCreate`, so loading a scene in Edit
  mode doesn't subscribe.
- **Components must stay movable.** EnTT packs them tightly and moves them on removal,
  so don't keep pointers to `this` or to other components.

## Writing a system instead

Shared behaviour is a component plus a free function:

```cpp
// samples/Sandbox/src/Components.h
struct Bob { float height = 0.5f, speed = 2.0f; };

// samples/Sandbox/src/Systems.cpp
void bobSystem(entt::registry& registry, float dt)
{
    for (auto [e, transform, bob] : registry.view<Transform, Bob>(entt::exclude<Disabled>).each()) {
        // ...
    }
}
```

Call it from your `potato::Game`'s `fixedUpdate` (Sandbox: `samples/Sandbox/src/Gameplay.cpp`)
in the order you want, and register the component in its `init` (Sandbox:
`registerGameComponents` in `Components.cpp`) to edit it in the Inspector:

```cpp
components.add<Bob>("Bob").field<&Bob::height>("height", 0.01f);
```

Tips for hot loops:

- Put requirements in the view (`view<A, B>(entt::exclude<C>)`) instead of `has` /
  `try_get` checks inside the loop.
- Use empty tag structs (`Disabled`, `Dead`, `Player`) for yes/no state.
- Keep components small and split by use so each loop touches only what it needs.

## Reflection for your own components

`ComponentRegistry` (`src/engine/reflect/ComponentRegistry.h`) describes types for the
Inspector and the scene serializer. `components.add<T>("Id")` takes the id scene files
use. The display name is the nicified id (`MeshRenderer` becomes *Mesh Renderer*), or
set it with `.label("...")`.

Members behind getters/setters, or values that need converting, use `.property()`:

```cpp
components.add<Health>("Health")
    .property("percent", "Percent", FieldType::Float,
              [](const void* c) -> FieldValue { return static_cast<const Health*>(c)->ratio() * 100.0f; },
              nullptr);  // nullptr setter = read-only, never saved
```

`.locked()` hides a component from *Add Component* and removes its × button. Set
`.addable = false` alone for components that need constructor data.

Components that aren't registered (`WorldTransform`, `Selected`, `Dead`) are never saved.

Animators, Animator Controllers and animation events have their own page:
[Animation.md](Animation.md).
