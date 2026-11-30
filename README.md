# OpenGL Renderer

A small ECS-based engine on OpenGL 4.3 core, built to run well on old hardware.
Minimum target is Intel HD Graphics 4600 (Haswell), which tops out at GL 4.3 on Windows.

- SDL3 window, input and GL context; glad loader; glm math
- Entities and components via EnTT, with a parent/child scene graph
- One shared vertex/index buffer, one texture array and a per-draw SSBO: the whole
  opaque scene is a single `glMultiDrawElementsIndirect` call
- Lit materials (`.mat`): metallic workflow with GGX specular, Opaque or Transparent
  surfaces (see [Materials](#materials))
- glTF (`.gltf`/`.glb`) via cgltf, FBX/OBJ via ufbx, images via stb_image. Both formats
  import meshes, materials, skeletons and animation clips (see [Models](#models))
- Gameplay as C++ systems, plus Unity-style scripts stored as components
  (see [docs/Scripting.md](docs/Scripting.md))
- Physics on [Jolt](https://github.com/jrouwe/JoltPhysics): box, sphere and capsule
  colliders, Rigidbodies (dynamic, kinematic), raycasts, overlap queries, trigger and
  collision hooks, a Character Controller, and a physics debug view in the editor
  (see [docs/Physics.md](docs/Physics.md))
- Input Actions: named actions bound to keyboard, mouse and gamepad in `.inputactions`
  assets, edited in an Input Actions window, read through a `PlayerInput`
  (see [docs/Input.md](docs/Input.md))
- Timers, Unity-style coroutines (C++20 `co_await`) and tweens with easing for scripts
  (see [docs/Coroutines.md](docs/Coroutines.md))
- Settings backend: window mode, resolution, vsync, frame cap, quality presets and
  volumes, saved per user (see [docs/Settings.md](docs/Settings.md))
- Packaging: File > Build Game (or the `<game>_package` target) writes a release folder
  with the player and a `data.pak` of stripped, minified assets
  (see [docs/Building.md](docs/Building.md))
- Save slots (the scene plus the game's own values) and a PlayerPrefs-style `Prefs`
  store, both in the user's data folder (see [docs/SaveGame.md](docs/SaveGame.md))
- Skeletal animation: GPU skinning, Unity-style Animator Controllers (state machines,
  blend trees, layers with masks, clip events, root motion, IK goals), with an Animator
  window and an Animation Viewer / Poser (see [docs/Animation.md](docs/Animation.md))
- Optional Dear ImGui docking editor: Scene and Game views, Play/Pause, hierarchy,
  inspector, debug stats
- JSON scene files written through the component reflection; Play/Stop restores the scene
- Shader hot reload in Debug builds; GPU buffers grow on demand

## Building

Needs CMake 3.24+ and a C++20 compiler.

```sh
cmake -S . -B build
cmake --build build
./build/samples/Sandbox/Sandbox
```

With no `CMAKE_BUILD_TYPE` the build is `RelWithDebInfo`. Profile in it, not in Debug:
Debug runs unoptimized EnTT/glm and synchronous GL debug output. For a Debug build
(shader hot reload from the source tree, GL debug messages):

```sh
cmake -S . -B build-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug
./build-debug/samples/Sandbox/Sandbox
```

SDL3 and glm are used from the system if installed, otherwise downloaded and built
(SDL3 then links statically). cgltf, ufbx, stb, EnTT, Jolt and Dear ImGui are always
downloaded. Jolt is built for AVX2/FMA (Haswell and newer, the minimum target anyway).
glad is pre-generated in `src/third_party/glad`, so Python is not needed.

| CMake option | Default | Effect |
| --- | --- | --- |
| `POTATO_BUILD_EDITOR` | `ON` | Games open the ImGui editor on their project. `OFF` builds players only and drops ImGui entirely (not even downloaded). |
| `POTATO_BUILD_SAMPLES` | `ON` when top level | Builds `samples/Sandbox`. |
| `POTATO_BUILD_TESTS` | `OFF` | Builds the headless tests in `tests/`; run them with `ctest`. |

The engine's `shaders/` and built-in `assets/` (fonts, UI prefabs) and the game's
`assets/` are copied next to the executable on every build and loaded relative to it.
Debug and editor builds read them from the source trees instead, so saving a shader
hot reloads it. A shader that fails to compile keeps the previous program running.

## Making a game

The repository is the SDK; a game is its own CMake project with an `assets/` folder.
`samples/Sandbox` is one, and builds standalone too (`cmake -S samples/Sandbox -B build`).

```cmake
cmake_minimum_required(VERSION 3.24)
project(MyGame LANGUAGES C CXX)

add_subdirectory(path/to/potato potato)  # or FetchContent
potato_add_game(MyGame SOURCES src/main.cpp)
```

```cpp
// src/main.cpp
#include <Potato/Game.h>

int main(int, char**)
{
    potato::ProjectConfig project;
    project.name = "My Game";
    project.startupScene = "assets/Scenes/Main.scene";
    return potato::run(project);  // or potato::run(project, std::make_unique<MyGame>())
}
```

`potato_add_game` also compiles every `.cpp` under the project's `assets/`, so scripts
made in the editor need nothing else. A `potato::Game` subclass is only for components and
systems (see [docs/Scripting.md](docs/Scripting.md)); the engine runs the scripts, the
fixed step and loads the startup scene either way. Gameplay code includes the public
headers only: `<Potato/Script.h>` for scripts, `<Potato/Game.h>` for the game module and
systems, `<Potato/Potato.h>` for everything.

A file the project has under `assets/` wins over the engine's built-in of the same name.

## Controls

| Input | Action |
| --- | --- |
| Hold right mouse | Look, and fly with W A S D, Q / E up / down, Left Shift sprint (Scene view) |
| Left click | Select (Scene view); empty space clears the selection |
| Q / W / E / R | No gizmo / move / rotate / scale (Scene view) |
| X | Gizmo in local / global space |
| Hold Ctrl while dragging | Snap: 0.5 units, 15 degrees, 0.1 scale |
| Delete | Remove the selection (Scene view or Hierarchy) |
| Ctrl+Z / Ctrl+Y (or Ctrl+Shift+Z) | Undo / redo |
| F1 | Toggle editor; hidden, the game camera fills the window |
| Esc | Quit |

Editor (panels dock anywhere; the layout is saved to `imgui.ini`):

- **File** menu: New Scene (Ctrl+N), Open (Ctrl+O), Save (Ctrl+S), Save As
  (Ctrl+Shift+S). Disabled while playing.
- **Edit** menu: Undo / Redo. Covers gizmo drags, inspector edits (one step per drag
  or text edit), adding and removing components, and creating, deleting and reparenting
  objects. Selection changes are steps too, and every step restores the selection it had
(undoing a delete reselects the object). New and Open clear the history; edits made while playing have their own
  history, discarded on Stop.
- **Play / Pause** (top bar): the editor starts in Edit mode, where the game doesn't
  update. Play snapshots the scene, runs it and focuses the Game view, which then gets
  keyboard input. Stop restores the snapshot, like Unity.
- **Scene** view: the free editor camera. The selection (and its children) gets an
  orange outline and a transform gizmo. **Game** view: the first entity with a
  `Camera` component (Gameplay creates *Main Camera*).
- **Scene Hierarchy** (top right): click to select, drag onto another object to
  reparent, drag into empty space to move to the top level, right-click for
  Create / Delete, `Delete` key removes the selection.
- **Inspector** (bottom right): edit the selected object's components and scripts,
  remove them with the × on their header, add new ones with *Add Component* /
  *Add Script*.

## Scenes

The engine loads `ProjectConfig::startupScene` (`assets/Scenes/Main.scene`) at startup; if it
doesn't exist yet it calls `Game::buildDefaultScene` (the Sandbox builds a duck scene), and Ctrl+S saves it there. Scene files are JSON:

```json
{
  "version": 2,
  "entities": [
    {
      "uuid": "3f9c2a71d04b8e15",
      "parent": "a2b7c90e14f3d566",
      "components": {
        "Name": { "value": "Duck 0" },
        "Transform": { "position": [-11.25, 0.0, -11.25], "rotation": [0.0, 0.0, 0.0, 1.0], "scale": [1.0, 1.0, 1.0] },
        "MeshRenderer": { "mesh": "assets/Duck.glb" },
        "Spin": { "radiansPerSec": 0.5 }
      }
    }
  ]
}
```

Every registered component is saved with its fields (see *Reflection* in
[docs/Scripting.md](docs/Scripting.md)). Parents come before children, and siblings keep
their order. Each object has a stable `uuid`, kept across save/load, Play/Stop and undo;
`parent` and entity fields refer to it. Version 1 files (integer ids) still load and are
written as version 2 on the next save. Unknown components and fields are skipped with a warning, and missing fields
keep their defaults. `MeshRenderer` stores a model path; the `AssetCache` loads each path
once.

## Layout

```
cmake/
  PotatoGame.cmake  potato_add_game()
src/
  potato/Potato/ public headers games include: Script.h, Game.h, Core.h, Math.h
  launcher/      potato::run(), compiled into each game (+ Editor with POTATO_BUILD_EDITOR)
  engine/        lib Potato::Engine - never links ImGui
    app/         App (window, loop), Settings, CameraController, Game and Overlay interfaces
    assets/      file loaders producing ModelData / ImageData, no GL
    core/        Paths: resourcePath() (project, then built-ins), readFile() (pack, then disk); Pack, Prefs
    gfx/         thin GL wrappers: buffers, texture array, shaders, render targets
    reflect/     ComponentRegistry: runtime component/field descriptions for tools
    render/      Renderer: owns GPU buffers, uploads models, draws the scene
    scene/       Scene (registry + hierarchy), Transform, Camera, engine components
    script/      ScriptContext, ScriptRunner, Scheduler (timers, coroutines, tweens)
  editor/        lib Potato::Editor - the only code that touches ImGui; optional
  tools/         PotatoPack: packages a game (player + data.pak)
  third_party/   glad, single-header library implementation files
shaders/         GLSL 430
assets/          engine built-ins: fonts, UI prefabs
samples/Sandbox/ example game
  src/           gameplay components, systems, scripts, main()
  assets/        its scenes, models and textures
```

Dependencies only point one way: games and the editor depend on the engine, never the
reverse, and game code never sees ImGui. App talks to gameplay through the `Game`
interface and to the editor through the `Overlay` interface, so either can be swapped
out or left away (e.g. a shipping build without the editor).

## Frame

```
events -> editor UI -> camera -> game update (Play only) -> world transforms -> render sync
       -> draw Scene/Game views (or the game camera to the window) -> editor draw
```

Game update runs scripts' `onUpdate`, then a fixed 60 Hz step (systems, `onFixedUpdate`,
cleanup of `Dead` entities), then `onLateUpdate`.

## Scene

`Scene` owns the `entt::registry` and the hierarchy. Every object made with
`createGameObject` has `Name`, `Tag`, `Layer`, `Transform` (local), `WorldTransform` and
`Relationship` (an intrusive child list). Tag and Layer are set next to the name in the
inspector; their names are the project's, in `assets/ProjectSettings/TagsAndLayers.json`
(**Edit > Tags & Layers...**). `updateWorldTransforms()` walks the tree each frame; the
renderer only reads `WorldTransform`.

```cpp
entt::entity duck = scene.createGameObject("Duck", parent);
scene.registry().get<Transform>(duck).setPos({0, 1, 0});
scene.registry().emplace<MeshRenderer>(duck, duckModel);
scene.setParent(duck, otherParent);
scene.destroyRecursive(duck);
```

Models are added once with `renderer.addModel(*loadModel(resourcePath("assets/x.glb")))`
and referenced by `ModelId` from `MeshRenderer`.

## Materials

A `.mat` is the Lit shader's inputs: base color and map, metallic, smoothness, tiling,
offset and emission. Lighting is Lambert diffuse plus GGX specular (height-correlated
Smith visibility, Schlick Fresnel), with an analytic environment BRDF for the hemisphere
ambient and specular anti-aliasing from the normal's screen-space variance.
Roughness = 1 - smoothness, squared for GGX.

**Surface Type** puts each submesh in one of two buckets:

- **Opaque**: the indirect multi-draw; writes depth, casts shadows.
- **Transparent**: drawn after the opaque scene, one draw call per submesh, sorted back to
  front by bounding box center, blended with premultiplied alpha
  (`GL_ONE, GL_ONE_MINUS_SRC_ALPHA`). Alpha is base color alpha times the map's. Each one is
  drawn twice, back faces then front faces, so a closed mesh blends in order. It doesn't
  write depth or cast shadows. **Preserve Specular** (default on) lets alpha fade only the
  diffuse part, for glass and water; off, alpha fades everything.

Sorting is per object, not per triangle: intersecting transparent objects can sort
wrong. Sprites are blended after transparent meshes. glTF materials with
`alphaMode: BLEND` and FBX materials with opacity below 1 import as transparent.

## Models

`.glb`, `.gltf`, `.fbx` and `.obj` files load meshes (one per material part, named after
their node), materials (base color and map, metallic, smoothness, emission, opacity), a
skeleton for skinned meshes, and every animation clip resampled at 30 fps. An FBX file
with bones and animation but no meshes loads as **animation only**: its clips play on any
model whose joints have the same names.

Selecting a model in the Project view shows in the Inspector:

- **Meshes**: name, triangles, material, skinned.
- **Materials**: one slot per imported material. Putting a `.mat` in a slot replaces that
  material for every object using the model; empty uses the imported values. The slots are
  saved next to the model in `<model>.meta`, which moves with it, and whose references
  follow moved materials.
- **Extract Materials**: writes a `.mat` per imported material into `<model> Materials/`
  beside the model and fills the slots with them. Base maps that aren't project files go
  there too: a copy of the image file the model points at, or a PNG of an embedded one.
  Files already there are kept, so extracting again doesn't undo edits.
- **Animation Clips**: name, length, frames. Drag one onto an Animator's Clip or an
  Animator state; double-click previews it in the Animation Viewer.

Dropping a model file on the editor window imports it and extracts its materials, reading
the textures from next to the original file.

## Gameplay

The Sandbox's components and systems live in `samples/Sandbox/src`. `Gameplay::init`
registers its components, `Gameplay::fixedUpdate` runs systems in a fixed order. Prefer a component + system for
behaviour shared by many entities and a script for one-off logic; both are covered in
[docs/Scripting.md](docs/Scripting.md).

## GL 4.3 notes

No DSA (4.5), no `glBufferStorage` (4.4) and no `gl_DrawID` (4.6). The per-draw index
comes from `baseInstance` through an instanced vertex attribute. Buffers and texture
layers double when full (`glCopyBufferSubData` / `glCopyImageSubData`).

To regenerate glad:

```sh
pip install glad2
python -m glad --api "gl:core=4.3" --extensions "" --reproducible --out-path src/third_party/glad c
```

## License

MIT, see `LICENSE`. Third-party libraries and assets are covered by their own licenses.
