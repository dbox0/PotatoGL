#include "ModelImport.h"

#include "editor/AssetOps.h"

#include "engine/assets/AssetCache.h"
#include "engine/assets/Material.h"
#include "engine/assets/Model.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

namespace fs = std::filesystem;

namespace modelimport
{
static float linearToSrgb(float c)
{
    c = std::clamp(c, 0.0f, 1.0f);
    if (c >= 1.0f)
        return 1.0f;  // the formula gives 0.99999994
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

static glm::vec3 linearToSrgb(const glm::vec3& c)
{
    return {linearToSrgb(c.r), linearToSrgb(c.g), linearToSrgb(c.b)};
}

// A file name from an imported name: no path separators or characters some systems reject
static std::string fileNameFrom(std::string name, const char* fallback)
{
    for (char& c : name) {
        if (std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos || static_cast<unsigned char>(c) < 32)
            c = '_';
    }
    while (!name.empty() && (name.back() == ' ' || name.back() == '.'))
        name.pop_back();
    while (!name.empty() && (name.front() == ' ' || name.front() == '.'))
        name.erase(name.begin());
    return name.empty() ? std::string(fallback) : name;
}

// stem, or "stem 2", "stem 3" ... whichever isn't taken yet in this extraction
static std::string distinct(const std::string& stem, std::set<std::string>& taken)
{
    std::string name = stem;
    for (int i = 2; taken.contains(name); ++i)
        name = stem + " " + std::to_string(i);
    taken.insert(name);
    return name;
}

std::optional<int> extractMaterials(AssetCache& assets, const std::string& modelRef, const fs::path& source,
                                    std::string* error)
{
    const fs::path modelFile = assetops::fromRef(modelRef);
    const fs::path readFrom = source.empty() ? modelFile : source;
    const std::optional<ModelData> data = loadModel(readFrom.string());
    if (!data) {
        if (error)
            *error = "can't read " + readFrom.filename().string();
        return std::nullopt;
    }
    if (data->materials.empty())
        return 0;

    const fs::path folder = modelFile.parent_path() / (modelFile.stem().string() + " Materials");
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) {
        if (error)
            *error = "can't create " + assetops::displayPath(assetops::toRef(folder));
        return std::nullopt;
    }

    std::set<std::string> textureNames;
    std::vector<std::optional<std::string>> textureRefs(data->textures.size());
    const auto textureRef = [&](int index) -> std::string {
        if (index < 0 || static_cast<std::size_t>(index) >= data->textures.size())
            return {};
        std::optional<std::string>& ref = textureRefs[static_cast<std::size_t>(index)];
        if (ref)
            return *ref;
        ref = std::string();
        const TextureSource source = static_cast<std::size_t>(index) < data->textureSources.size()
                                         ? data->textureSources[static_cast<std::size_t>(index)]
                                         : TextureSource{};
        std::error_code fileError;
        const fs::path file = source.file.empty() ? fs::path() : fs::weakly_canonical(source.file, fileError);
        if (!file.empty() && fs::is_regular_file(file, fileError) && assetKindOf(file.generic_string()) == AssetKind::Texture) {
            if (assetops::isInsideRoot(file)) {
                *ref = assetops::toRef(file);
                return *ref;
            }
            const fs::path to = folder / distinct(fileNameFrom(file.filename().string(), "Texture"), textureNames);
            if (fs::exists(to, fileError) || fs::copy_file(file, to, fileError))
                *ref = assetops::toRef(to);
            return *ref;
        }
        const std::string stem = fileNameFrom(fs::path(source.name).stem().string(), "Texture");
        const fs::path to = folder / (distinct(stem, textureNames) + ".png");
        if (fs::exists(to, fileError) || savePng(to.string(), data->textures[static_cast<std::size_t>(index)]))
            *ref = assetops::toRef(to);
        return *ref;
    };

    ModelMeta meta = assets.modelMeta(modelRef);
    std::set<std::string> materialNames;
    int remapped = 0;
    for (std::size_t i = 0; i < data->materials.size(); ++i) {
        const MaterialData& imported = data->materials[i];
        const fs::path file = folder / (distinct(fileNameFrom(imported.name, "Material"), materialNames) + ".mat");
        if (!fs::exists(file, ec)) {
            MaterialAsset m;
            m.baseColor = glm::vec4(linearToSrgb(glm::vec3(imported.baseColor)), imported.baseColor.a);
            m.baseMap = textureRef(imported.texture);
            m.metallic = imported.metallic;
            m.smoothness = imported.smoothness;
            const float peak = std::max({imported.emission.r, imported.emission.g, imported.emission.b});
            m.emissionIntensity = std::max(peak, 1.0f);
            m.emission = linearToSrgb(imported.emission / m.emissionIntensity);
            m.surface = imported.transparent ? SurfaceType::Transparent : SurfaceType::Opaque;
            std::string writeError;
            if (!saveMaterialFile(file.string(), m, &writeError)) {
                if (error)
                    *error = writeError;
                return std::nullopt;
            }
        }
        meta.setMaterial(i, imported.name, assetops::toRef(file));
        ++remapped;
    }
    if (!assets.setModelMeta(modelRef, meta, true)) {
        if (error)
            *error = "can't write " + modelFile.filename().string() + ".meta";
        return std::nullopt;
    }
    return remapped;
}
}  // namespace modelimport
