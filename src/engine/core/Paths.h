#pragma once

#include <string>
#include <string_view>

// Two roots: the engine's (shaders/, built-in assets/) and the project's (its assets/).
// Both are next to the executable, except in Debug and editor builds, which read the
// source trees so shader and asset edits hot reload.

// Call before anything loads. Empty, or a folder that doesn't exist: next to the executable.
void setProjectDir(std::string dir);
const std::string& projectDir();
const std::string& engineDir();

// A file of the project, e.g. resourcePath("assets/Duck.glb"). Falls back to the engine's
// file of the same name when the project has none, so built-ins (fonts, UI prefabs) resolve
// and a project can override them.
std::string resourcePath(std::string_view relative);

// A file shipped with the engine, e.g. enginePath("shaders/mesh.vert")
std::string enginePath(std::string_view relative);

// "models/duck.gltf" -> "models/", "duck.gltf" -> ""
std::string directoryOf(const std::string& path);
