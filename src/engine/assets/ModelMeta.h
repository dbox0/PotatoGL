#pragma once

#include <string>
#include <vector>

// Stored next to a model as "<model>.meta" (JSON); a missing file means the defaults.
// materials replaces the model's imported materials with .mat assets, matched by the imported
// material's name (by position for unnamed or repeated names). An empty path keeps the
// imported material.
//   { "version": 1, "materials": [ { "name": "Grey", "material": "assets/Robot Materials/Grey.mat" } ] }
struct ModelMeta
{
    struct Remap
    {
        std::string name;      // the imported material's
        std::string material;  // .mat ref; empty = imported
    };
    std::vector<Remap> materials;

    // The .mat for imported material slot index named name; empty = keep the imported one
    const std::string& materialFor(std::size_t index, const std::string& name) const;
    void setMaterial(std::size_t index, const std::string& name, const std::string& material);
    bool operator==(const ModelMeta&) const = default;
};

inline std::string modelMetaPath(const std::string& modelPath) { return modelPath + ".meta"; }

// file: a filesystem path to the model itself, not to its .meta
ModelMeta loadModelMeta(const std::string& file);
bool saveModelMeta(const std::string& file, const ModelMeta& meta);
