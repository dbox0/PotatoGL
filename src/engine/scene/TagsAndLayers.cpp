#include "TagsAndLayers.h"

#include "engine/core/Paths.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

using json = nlohmann::ordered_json;

static constexpr int TagsAndLayersVersion = 1;

int TagsAndLayers::layerIndex(std::string_view name) const
{
    if (name.empty())
        return -1;
    for (int i = 0; i < LayerCount; ++i) {
        if (layers[static_cast<std::size_t>(i)] == name)
            return i;
    }
    return -1;
}

bool TagsAndLayers::hasTag(std::string_view tag) const
{
    return tag == Untagged || std::find(tags.begin(), tags.end(), tag) != tags.end();
}

std::string TagsAndLayers::layerLabel(int index) const
{
    if (index < 0 || index >= LayerCount)
        return "Layer " + std::to_string(index);
    const std::string& name = layers[static_cast<std::size_t>(index)];
    return name.empty() ? "Layer " + std::to_string(index) : name;
}

std::string saveTagsAndLayers(const TagsAndLayers& settings)
{
    json root = json::object();
    root["version"] = TagsAndLayersVersion;
    json layers = json::object();
    for (int i = 1; i < TagsAndLayers::LayerCount; ++i) {
        if (!settings.layers[static_cast<std::size_t>(i)].empty())
            layers[std::to_string(i)] = settings.layers[static_cast<std::size_t>(i)];
    }
    root["layers"] = std::move(layers);
    root["tags"] = settings.tags;
    return root.dump(2);
}

std::optional<TagsAndLayers> loadTagsAndLayers(std::string_view text, std::string* error)
{
    const json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        if (error)
            *error = "not a JSON object";
        return std::nullopt;
    }
    if (const auto version = root.find("version");
        version != root.end() && version->is_number_integer() && version->get<int>() > TagsAndLayersVersion) {
        if (error)
            *error = "saved by a newer version";
        return std::nullopt;
    }

    TagsAndLayers settings;
    if (const auto layers = root.find("layers"); layers != root.end() && layers->is_object()) {
        for (const auto& [key, value] : layers->items()) {
            int index = -1;
            if (std::sscanf(key.c_str(), "%d", &index) != 1 || index < 1 || index >= TagsAndLayers::LayerCount ||
                !value.is_string())
                continue;
            settings.layers[static_cast<std::size_t>(index)] = value.get<std::string>();
        }
    }
    if (const auto tags = root.find("tags"); tags != root.end() && tags->is_array()) {
        settings.tags.clear();
        for (const json& tag : *tags) {
            if (!tag.is_string())
                continue;
            const std::string name = tag.get<std::string>();
            if (!name.empty() && !settings.hasTag(name))
                settings.tags.push_back(name);
        }
    }
    return settings;
}

TagsAndLayers& projectTagsAndLayers()
{
    static TagsAndLayers settings = [] {
        std::ifstream file(resourcePath(TagsAndLayers::File));
        if (!file)
            return TagsAndLayers{};
        std::stringstream ss;
        ss << file.rdbuf();
        std::string error;
        if (std::optional<TagsAndLayers> loaded = loadTagsAndLayers(ss.str(), &error))
            return std::move(*loaded);
        std::fprintf(stderr, "Can't read %s: %s\n", TagsAndLayers::File, error.c_str());
        return TagsAndLayers{};
    }();
    return settings;
}

bool saveProjectTagsAndLayers(std::string* error)
{
    const std::filesystem::path path = std::filesystem::path(projectDir()) / TagsAndLayers::File;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path);
    if (file)
        file << saveTagsAndLayers(projectTagsAndLayers()) << '\n';
    if (!file) {
        if (error)
            *error = "can't write " + path.string();
        return false;
    }
    return true;
}
