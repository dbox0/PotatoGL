# Building a game

A packaged game is a folder with two files:

```
package/Sandbox/
  Sandbox            the player (Sandbox.exe on Windows), built without the editor
  data.pak           every shader and asset the game reads
```

Copy the folder anywhere and run the executable. At startup it mounts `data.pak` from its
own folder. All shaders and assets are then read from the pack.

## From the editor

Use **File > Build Game...**. It runs the game's `<game>_package` CMake target in the
background and shows the output. When it's done, **Open Folder** shows the package.

The package uses the files on disk. Save the open scene first: the window warns about
unsaved changes.

## From the command line

```sh
cmake --build build --target Sandbox_package
```

The output goes to `build/package/Sandbox/`. With the editor on (`POTATO_BUILD_EDITOR`,
the default), `potato_add_game()` adds a second executable, `SandboxPlayer`, built without
the editor. The package target builds it. With the editor off, the game executable is
already the player.

The package is built in the build folder's configuration. To ship, use a Release build:

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DPOTATO_BUILD_EDITOR=OFF
cmake --build build-release --target Sandbox_package
```

If SDL3 came from the system rather than being downloaded, the player links it
dynamically. The target machine then needs SDL3 installed. A downloaded SDL3 links
statically.

## What packaging does

`PotatoPack` (`src/tools/PotatoPack.cpp`) does the work. In order:

1. It collects `shaders/` and `assets/` from the engine, then `assets/` from the project.
   Where both have a file with the same path, the project's file wins, as at runtime.
2. It leaves out editor-only files:
   - script sources (`.cpp`, `.h`, ...), which are compiled into the executable
   - hidden files and folders (names starting with `.`)
   - any folder named exactly `Editor`
   - work files: `.blend`, `.psd`, `.kra`, `.xcf`, `.tmp`, `.bak`
   - `imgui.ini`
3. It removes **EditorOnly** objects, and all their children, from scenes and prefabs.
   `EditorOnly` is a built-in tag next to `Untagged`. Use it for level-design helpers,
   test spawners and notes. In the editor they still exist, also in Play mode.
4. It minifies JSON assets: scenes, prefabs, materials, clips, controllers, input actions
   and metas.
5. It flattens shaders: each `#include` is replaced by the included file, and comments
   are removed. Line numbers in shader errors stay correct.
6. If a maximum texture size is set, it halves material textures until they fit. Use
   this to make a smaller build for low-memory GPUs (Intel HD 4600 shares system memory):

   ```cmake
   potato_add_game(Sandbox SOURCES ... MAX_TEXTURE_SIZE 1024)
   ```

   A material texture is an image that a `.mat` names, or that a `.gltf` references by
   uri. Images with a sprite `.meta` are never resized, so sprite and UI sizes don't
   change. Textures embedded in `.glb` and `.fbx` files stay as they are.
7. It writes `data.pak` and copies the executable next to it.

The tool deletes the output folder before each build. It only deletes a folder it made,
which is marked by a `.potato-package` file, or an empty one. It refuses any other folder.

The tool can also run on its own:

```sh
PotatoPack --engine <engine dir> --project <project dir> --out <folder> \
           --exe <player> --name MyGame --max-texture-size 2048 --verbose
```

## The pack format

```
"PPAK"  u32 version  u32 count  u64 tableOffset      header, 20 bytes
file data, back to back, stored as is
table: count x { u32 pathLength, path, u64 offset, u64 size }
```

The format is little-endian. Paths are relative, with `/` separators, like
`assets/Models/Duck.glb`. Engine code reads files through `readFile()` and
`fileExists()` in `engine/core/Paths.h`. These check the mounted pack first, then the
disk. Every engine loader uses them, so new loaders should too.

Hot reload is off in a packaged game: packed files have no modification times.
