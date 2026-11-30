#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// Opaque surfaces are drawn first and write depth. Transparent ones are blended over them
// afterwards, sorted back to front per object; they don't cast shadows.
enum class SurfaceType : std::uint8_t
{
    Opaque,
    Transparent,
};

// A .mat file: the Lit shader's inputs (metallic workflow, GGX specular). Colors are stored
// as picked (sRGB); AssetCache converts them to linear for the GPU.
//   { "version": 1, "shader": "Lit", "surface": "Transparent", "baseColor": [1, 1, 1, 0.5], ... }
struct MaterialAsset
{
    SurfaceType surface = SurfaceType::Opaque;
    bool preserveSpecular = true;  // Transparent: alpha fades only the diffuse part (glass)
    glm::vec4 baseColor{1.0f};     // alpha (times the base map's): Transparent's opacity
    std::string baseMap;        // resource-relative texture path, empty = none
    glm::vec2 tiling{1.0f};
    glm::vec2 offset{0.0f};
    float metallic = 0.0f;
    float smoothness = 0.5f;
    glm::vec3 emission{0.0f};
    float emissionIntensity = 1.0f;

    bool operator==(const MaterialAsset&) const = default;
};

std::string saveMaterial(const MaterialAsset& material);
// Missing fields keep their defaults
std::optional<MaterialAsset> loadMaterial(std::string_view text, std::string* error = nullptr);

bool saveMaterialFile(const std::string& path, const MaterialAsset& material, std::string* error = nullptr);
std::optional<MaterialAsset> loadMaterialFile(const std::string& path, std::string* error = nullptr);
