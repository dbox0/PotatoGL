#pragma once

#include <string>
#include <string_view>

// Two roots: the engine's (shaders/, built-in assets/) and the project's (its assets/).
// Both are next to the executable, except in Debug and editor builds, which read the
// source trees so shader and asset edits hot reload.

// Call before anything loads. Empty, or a folder that doesn't exist: next to the executable.
// Ignored while a pack is mounted: both roots are then the executable's folder.
void setProjectDir(std::string dir);
const std::string& projectDir();
const std::string& engineDir();

// A packaged game keeps its files in data.pak next to the executable (see docs/Building.md).
// Mount it before anything loads; files in it shadow the disk for readFile and fileExists.
// Returns false if there's no data.pak or it can't be read.
bool mountPackNextToExecutable(std::string* error = nullptr);
bool mountPack(const std::string& path, std::string* error = nullptr);
bool packMounted();

// A file of the project, e.g. resourcePath("assets/Duck.glb"). Falls back to the engine's
// file of the same name when the project has none, so built-ins (fonts, UI prefabs) resolve
// and a project can override them.
std::string resourcePath(std::string_view relative);

// A file shipped with the engine, e.g. enginePath("shaders/mesh.vert")
std::string enginePath(std::string_view relative);

// Where the game writes what outlives it (Prefs, save slots), with a trailing slash. App
// sets it to SDL_GetPrefPath("Potato", <project name>): ~/.local/share/Potato/<name>/ on
// Linux, %APPDATA%\Potato\<name>\ on Windows. Unset: the same for "Potato". Created on demand.
void setUserDataDir(std::string dir);
const std::string& userDataDir();

// Writes to path + ".tmp", then renames over path, so a crash mid-write leaves the old file.
// Creates missing parent folders.
bool writeFileAtomic(const std::string& path, std::string_view text, std::string* error = nullptr);
// The whole file; false if it can't be opened. Files under projectDir() or engineDir() come
// from the mounted pack when it has them.
bool readFile(const std::string& path, std::string& out);
bool fileExists(const std::string& path);

// "models/duck.gltf" -> "models/", "duck.gltf" -> ""
std::string directoryOf(const std::string& path);
