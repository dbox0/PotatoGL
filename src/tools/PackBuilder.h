#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// Turns an engine folder and a project folder into a release folder:
//   <out>/<name>[.exe]   the player executable (built without the editor)
//   <out>/data.pak       shaders/ and assets/ of the engine, then of the project (which wins)
// On the way it leaves out editor-only files, strips EditorOnly objects from scenes and
// prefabs, minifies JSON assets, flattens shader #includes and can shrink material textures.
// Used by the PotatoPack tool (src/tools/PotatoPack.cpp); see docs/Building.md.
namespace packbuild
{

struct Options
{
    std::string engineDir;   // holds shaders/ and assets/
    std::string projectDir;  // holds assets/
    std::string outDir;
    std::string executable;  // copied into outDir; empty = pack only
    std::string name;        // the executable's name in outDir; empty = the source's
    // Material and model textures bigger than this (either side) are halved until they fit;
    // 0 keeps every texture as is. Sprites and UI images are never resized.
    int maxTextureSize = 0;
    std::function<void(const std::string&)> log;  // progress lines; null = quiet
};

struct Report
{
    std::size_t files = 0;
    std::size_t excluded = 0;          // editor-only files left out
    std::size_t strippedObjects = 0;   // EditorOnly objects removed from scenes and prefabs
    std::size_t resizedTextures = 0;
    std::uint64_t bytes = 0;           // data.pak's size
};

bool build(const Options& options, Report& report, std::string* error = nullptr);

// --- The steps, exposed for tests ---

// Why a file (pack key, e.g. "assets/Scripts/Bobber.cpp") is left out; empty = it's packed
std::string excludedReason(std::string_view key);
// A scene or prefab without its EditorOnly objects and their descendants, minified. Returns
// the text unchanged if it isn't a scene. removed (optional) counts the objects dropped.
std::string stripScene(std::string_view text, std::size_t* removed = nullptr);
// Any other JSON minified; the text unchanged if it isn't JSON
std::string minifyJson(std::string_view text);
// #include "file" replaced by the file (read through readKey, by pack key, relative to the
// including file's folder) and comments removed. False with error on a missing include.
bool flattenShader(std::string_view key, std::string& source,
                   const std::function<bool(const std::string& key, std::string& out)>& readKey,
                   std::string* error = nullptr);
// Pack keys of image files a material, model or other JSON asset names
std::vector<std::string> referencedImages(std::string_view key, std::string_view text,
                                          const std::map<std::string, std::string>& files);

}  // namespace packbuild
