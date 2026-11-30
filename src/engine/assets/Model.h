#pragma once

#include "engine/anim/Clip.h"
#include "engine/anim/Skeleton.h"
#include "engine/assets/Image.h"
#include "engine/gfx/Vertex.h"

#include <glm/glm.hpp>
#include <glm/ext/vector_uint4_sized.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Imported material, linear values; becomes the model's default for the meshes using it
struct MaterialData
{
    std::string name;
    glm::vec4 baseColor{1.0f};  // alpha: opacity of transparent ones
    glm::vec3 emission{0.0f};
    float metallic = 0.0f;
    float smoothness = 0.5f;
    int texture = -1;  // index into ModelData::textures, -1 = untextured
    bool transparent = false;  // glTF alphaMode BLEND, FBX opacity below 1
};

// Where one of ModelData::textures came from
struct TextureSource
{
    std::string name;  // image name, or the file name
    std::string file;  // the image file it was read from; empty if embedded in the model
};

// One mesh per primitive / material part, node transforms baked in. Skinned meshes have
// joints and weights (one per vertex) and keep their own space: the skin places them.
struct MeshData
{
    std::string name;  // node / mesh name, plus the material's when a mesh is split by material
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    int material = -1;  // index into ModelData::materials, -1 = the renderer's default
    std::vector<glm::u8vec4> joints;   // skeleton joint indices
    std::vector<glm::u8vec4> weights;  // unorm8, sorted descending, sum to exactly 255

    bool skinned() const { return !joints.empty(); }
};

struct ModelData
{
    std::vector<MeshData> meshes;
    std::vector<MaterialData> materials;
    std::vector<ImageData> textures;
    std::vector<TextureSource> textureSources;  // parallel to textures
    std::optional<SkeletonData> skeleton;  // every skinned mesh of the model shares it
    std::vector<ClipData> clips;           // bound to skeleton by joint name
};

// Top four influences, normalized and quantized to unorm8 summing to exactly 255, sorted by
// weight. Takes up to 8; joints are skeleton indices.
void quantizeInfluences(const std::uint32_t* joints, const float* weights, int count, glm::u8vec4& outJoints,
                        glm::u8vec4& outWeights);

// Picks the loader from the extension: .gltf/.glb, .fbx/.obj
std::optional<ModelData> loadModel(const std::string& path);
