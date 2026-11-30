#include "ModelMeta.h"

#include <nlohmann/json.hpp>

#include <algorithm>

#include <filesystem>
#include <fstream>
#include <sstream>

using json = nlohmann::ordered_json;

static constexpr int ModelMetaVersion = 1;

const std::string& ModelMeta::materialFor(std::size_t index, const std::string& name) const
{
    static const std::string none;
    if (index < materials.size() && materials[index].name == name)
        return materials[index].material;
    const Remap* found = nullptr;
    for (const Remap& remap : materials) {
        if (remap.name != name)
            continue;
        if (found)
            return none;  // repeated name: only its own position counts
        found = &remap;
    }
    return found ? found->material : none;
}

void ModelMeta::setMaterial(std::size_t index, const std::string& name, const std::string& material)
{
    if (materials.size() <= index)
        materials.resize(index + 1);
    materials[index] = {name, material};
}

ModelMeta loadModelMeta(const std::string& file)
{
    ModelMeta meta;
    std::ifstream in(modelMetaPath(file));
    if (!in)
        return meta;
    std::stringstream ss;
    ss << in.rdbuf();
    const json root = json::parse(ss.str(), nullptr, false);
    if (!root.is_object())
        return meta;
    if (const auto version = root.find("version");
        version != root.end() && version->is_number_integer() && version->get<int>() > ModelMetaVersion)
        return meta;
    if (const auto list = root.find("materials"); list != root.end() && list->is_array()) {
        for (const json& item : *list) {
            ModelMeta::Remap remap;
            if (item.is_object()) {
                if (const auto name = item.find("name"); name != item.end() && name->is_string())
                    remap.name = name->get<std::string>();
                if (const auto material = item.find("material"); material != item.end() && material->is_string())
                    remap.material = material->get<std::string>();
            }
            meta.materials.push_back(std::move(remap));
        }
    }
    return meta;
}

bool saveModelMeta(const std::string& file, const ModelMeta& meta)
{
    const std::string path = modelMetaPath(file);
    const bool empty = std::all_of(meta.materials.begin(), meta.materials.end(),
                                   [](const ModelMeta::Remap& remap) { return remap.material.empty(); });
    if (empty) {
        std::error_code ec;
        std::filesystem::remove(path, ec);
        return true;
    }
    json root = json::object();
    root["version"] = ModelMetaVersion;
    json list = json::array();
    for (const ModelMeta::Remap& remap : meta.materials)
        list.push_back({{"name", remap.name}, {"material", remap.material}});
    root["materials"] = std::move(list);
    std::ofstream out(path);
    if (out)
        out << root.dump(2) << '\n';
    return static_cast<bool>(out);
}
