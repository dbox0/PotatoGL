#include "Environment.h"

#include <algorithm>
#include <bit>
#include <cmath>

glm::vec3 cubemapDirection(int face, int x, int y, int size)
{
    // Inverse of the GL cube map face selection: s, t in [-1, 1] across the face
    const float s = (static_cast<float>(x) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
    const float t = (static_cast<float>(y) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
    switch (face) {
    case 0: return {1.0f, -t, -s};
    case 1: return {-1.0f, -t, s};
    case 2: return {s, 1.0f, t};
    case 3: return {s, -1.0f, -t};
    case 4: return {s, -t, 1.0f};
    default: return {-s, -t, -1.0f};
    }
}

static glm::vec3 samplePanorama(const HdrImageData& image, const glm::vec3& dir)
{
    constexpr float pi = 3.14159265358979f;
    const float u = std::atan2(dir.z, dir.x) / (2.0f * pi) + 0.5f;
    const float v = std::acos(std::clamp(dir.y, -1.0f, 1.0f)) / pi;
    const float fx = u * static_cast<float>(image.width) - 0.5f;
    const float fy = std::clamp(v * static_cast<float>(image.height) - 0.5f, 0.0f, static_cast<float>(image.height - 1));
    const int x0 = static_cast<int>(std::floor(fx));
    const int y0 = static_cast<int>(fy);
    const float ax = fx - static_cast<float>(x0), ay = fy - static_cast<float>(y0);
    const int y1 = std::min(y0 + 1, image.height - 1);
    auto texel = [&](int x, int y) {
        x = ((x % image.width) + image.width) % image.width;  // wraps around horizontally
        const float* p = &image.rgb[(static_cast<std::size_t>(y) * image.width + x) * 3];
        return glm::vec3(p[0], p[1], p[2]);
    };
    const glm::vec3 top = glm::mix(texel(x0, y0), texel(x0 + 1, y0), ax);
    const glm::vec3 bottom = glm::mix(texel(x0, y1), texel(x0 + 1, y1), ax);
    return glm::mix(top, bottom, ay);
}

CubemapData cubemapFromPanorama(const HdrImageData& panorama, int size)
{
    CubemapData cube;
    if (panorama.width <= 0 || panorama.height <= 0 ||
        panorama.rgb.size() < static_cast<std::size_t>(panorama.width) * panorama.height * 3)
        return cube;
    if (size <= 0)
        size = static_cast<int>(std::min(std::bit_ceil(static_cast<unsigned>(std::max(panorama.width / 4, 1))), 1024u));
    cube.size = size;

    for (int face = 0; face < 6; ++face) {
        std::vector<float>& out = cube.faces[static_cast<std::size_t>(face)];
        out.resize(static_cast<std::size_t>(size) * size * 3);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const glm::vec3 radiance = samplePanorama(panorama, glm::normalize(cubemapDirection(face, x, y, size)));
                float* p = &out[(static_cast<std::size_t>(y) * size + x) * 3];
                p[0] = radiance.r;
                p[1] = radiance.g;
                p[2] = radiance.b;
            }
        }
    }
    computeHemisphereAverages(cube);
    return cube;
}

void computeHemisphereAverages(CubemapData& cube)
{
    constexpr float AverageClamp = 16.0f;
    const int size = cube.size;
    glm::vec3 sky(0.0f), ground(0.0f);
    float skyWeight = 0.0f, groundWeight = 0.0f;
    for (int face = 0; face < 6; ++face) {
        const std::vector<float>& pixels = cube.faces[static_cast<std::size_t>(face)];
        if (pixels.size() < static_cast<std::size_t>(size) * size * 3)
            continue;
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const glm::vec3 d = cubemapDirection(face, x, y, size);
                const float length2 = glm::dot(d, d);
                const glm::vec3 dir = d / std::sqrt(length2);
                const float* p = &pixels[(static_cast<std::size_t>(y) * size + x) * 3];
                // Texel solid angle ~ 1 / |d|^3 on a unit face
                const float solidAngle = 1.0f / (length2 * std::sqrt(length2));
                const glm::vec3 clamped = glm::min(glm::vec3(p[0], p[1], p[2]), glm::vec3(AverageClamp));
                const float w = std::abs(dir.y) * solidAngle;
                if (dir.y >= 0.0f) {
                    sky += clamped * w;
                    skyWeight += w;
                } else {
                    ground += clamped * w;
                    groundWeight += w;
                }
            }
        }
    }
    cube.skyAverage = skyWeight > 0.0f ? sky / skyWeight : glm::vec3(0.0f);
    cube.groundAverage = groundWeight > 0.0f ? ground / groundWeight : glm::vec3(0.0f);
}

bool isCubemapStrip(int width, int height)
{
    return height > 0 && width == height * 6;
}

CubemapData cubemapFromStrip(const HdrImageData& strip)
{
    CubemapData cube;
    if (!isCubemapStrip(strip.width, strip.height) ||
        strip.rgb.size() < static_cast<std::size_t>(strip.width) * strip.height * 3)
        return cube;
    const int size = strip.height;
    cube.size = size;
    const std::size_t row = static_cast<std::size_t>(size) * 3;
    for (int face = 0; face < 6; ++face) {
        std::vector<float>& out = cube.faces[static_cast<std::size_t>(face)];
        out.resize(row * size);
        for (int y = 0; y < size; ++y) {
            const float* src = &strip.rgb[(static_cast<std::size_t>(y) * strip.width + static_cast<std::size_t>(face) * size) * 3];
            std::copy(src, src + row, out.begin() + static_cast<std::ptrdiff_t>(y * row));
        }
    }
    computeHemisphereAverages(cube);
    return cube;
}

HdrImageData stripFromCubemap(const CubemapData& cube)
{
    HdrImageData strip;
    const int size = cube.size;
    if (size <= 0)
        return strip;
    strip.width = size * 6;
    strip.height = size;
    strip.rgb.assign(static_cast<std::size_t>(strip.width) * size * 3, 0.0f);
    const std::size_t row = static_cast<std::size_t>(size) * 3;
    for (int face = 0; face < 6; ++face) {
        const std::vector<float>& in = cube.faces[static_cast<std::size_t>(face)];
        if (in.size() < row * size)
            continue;
        for (int y = 0; y < size; ++y)
            std::copy(in.begin() + static_cast<std::ptrdiff_t>(y * row), in.begin() + static_cast<std::ptrdiff_t>((y + 1) * row),
                      strip.rgb.begin() + static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * strip.width + static_cast<std::size_t>(face) * size) * 3));
    }
    return strip;
}
