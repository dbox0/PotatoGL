#pragma once

#include <filesystem>
#include <optional>
#include <string>

class AssetCache;

namespace modelimport
{
// Turns a model's imported materials into .mat assets in "<model's folder>/<model name> Materials/"
// and remaps the model to them (its .meta). Base color textures that aren't project files yet
// go into the same folder: a copy of the image file when the model points at one, else a PNG
// of the embedded image. A .mat or texture that already exists there is reused, not
// overwritten, so extracting again keeps edits.
// source: the file to read the model and its textures from, e.g. the original of a file just
// imported, whose textures sit next to it; empty: the model's own file.
// Returns how many materials it remapped.
std::optional<int> extractMaterials(AssetCache& assets, const std::string& modelRef,
                                    const std::filesystem::path& source, std::string* error);
}  // namespace modelimport
