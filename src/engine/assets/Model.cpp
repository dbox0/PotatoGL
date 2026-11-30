#include "Model.h"

#include "engine/assets/FbxLoader.h"
#include "engine/assets/GltfLoader.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

std::optional<ModelData> loadModel(const std::string& path)
{
    const auto dot = path.find_last_of('.');
    std::string ext = dot == std::string::npos ? "" : path.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });

    if (ext == "gltf" || ext == "glb")
        return loadGltf(path);
    if (ext == "fbx" || ext == "obj")
        return loadFbx(path);

    std::fprintf(stderr, "Unsupported model format: %s\n", path.c_str());
    return std::nullopt;
}

// Rounding down and giving the remainder to the largest keeps them sorted
void quantizeInfluences(const std::uint32_t* joints, const float* weights, int count, glm::u8vec4& outJoints,
                        glm::u8vec4& outWeights)
{
    struct Influence
    {
        float weight;
        std::uint32_t joint;
    };
    Influence influences[8];
    int n = 0;
    for (int i = 0; i < std::min(count, 8); ++i) {
        if (weights[i] > 0.0f)
            influences[n++] = {weights[i], joints[i]};
    }
    std::sort(influences, influences + n, [](const Influence& a, const Influence& b) { return a.weight > b.weight; });
    n = std::min(n, 4);
    outJoints = glm::u8vec4(0);
    outWeights = glm::u8vec4(0);
    float sum = 0.0f;
    for (int i = 0; i < n; ++i)
        sum += influences[i].weight;
    if (n == 0 || sum <= 0.0f) {
        outWeights[0] = 255;
        return;
    }
    int total = 0;
    for (int i = 0; i < n; ++i) {
        const int q = static_cast<int>(influences[i].weight / sum * 255.0f);
        outJoints[i] = static_cast<std::uint8_t>(std::min<std::uint32_t>(influences[i].joint, 255u));
        outWeights[i] = static_cast<std::uint8_t>(std::clamp(q, 0, 255));
        total += outWeights[i];
    }
    outWeights[0] = static_cast<std::uint8_t>(outWeights[0] + (255 - total));
}
