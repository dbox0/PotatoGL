#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The project's names for Layer indices and Tag values, edited in the editor's Tags & Layers
// window and saved to assets/ProjectSettings/TagsAndLayers.json. Objects store the layer
// index and the tag text, so renaming a layer keeps its objects on it, while renaming or
// deleting a tag leaves objects with the old text.
//   { "version": 1, "layers": { "8": "Player", "9": "Enemies" }, "tags": ["Player", "Respawn"] }
struct TagsAndLayers
{
    static constexpr const char* File = "assets/ProjectSettings/TagsAndLayers.json";
    static constexpr int LayerCount = 32;
    static constexpr const char* DefaultLayer = "Default";  // layer 0, can't be renamed
    static constexpr const char* Untagged = "Untagged";     // always a tag, never stored
    // Always a tag, never stored: packaging a game leaves these objects (and their children) out
    static constexpr const char* EditorOnly = "EditorOnly";

    std::array<std::string, LayerCount> layers{DefaultLayer};  // "" = unnamed
    std::vector<std::string> tags{"Player", "Respawn", "Finish"};  // after Untagged

    // -1 if no layer has that name
    int layerIndex(std::string_view name) const;
    // Untagged, EditorOnly or one of tags
    bool hasTag(std::string_view tag) const;
    // "Layer 9" for an unnamed one
    std::string layerLabel(int index) const;
};

std::string saveTagsAndLayers(const TagsAndLayers& settings);
// Missing entries keep their defaults
std::optional<TagsAndLayers> loadTagsAndLayers(std::string_view text, std::string* error = nullptr);

// The project's, read from its File on first use (defaults if it has none)
TagsAndLayers& projectTagsAndLayers();
// Writes projectTagsAndLayers() to the project's File
bool saveProjectTagsAndLayers(std::string* error = nullptr);
