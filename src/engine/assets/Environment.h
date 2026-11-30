#pragma once

#include "engine/assets/Image.h"

#include <glm/glm.hpp>

#include <array>
#include <vector>

// A sky cubemap on the CPU: six square faces in GL order (+X, -X, +Y, -Y, +Z, -Z), linear
// float RGB, rows in GL upload order
struct CubemapData
{
    int size = 0;
    std::array<std::vector<float>, 6> faces;
    // Cosine-weighted average radiance over the upper and lower hemisphere, each texel clamped
    // so a bright sun doesn't dominate: hemisphere ambient that matches the sky
    glm::vec3 skyAverage{0.0f};
    glm::vec3 groundAverage{0.0f};
};

// World direction through the centre of a face texel, as GL samples cubemaps; not normalized
glm::vec3 cubemapDirection(int face, int x, int y, int size);

// An equirectangular (2:1 latitude-longitude) panorama resampled bilinearly. The image's
// centre column faces +X, its top row +Y. size = 0 picks width / 4 rounded up to a power of
// two, at most 1024.
CubemapData cubemapFromPanorama(const HdrImageData& panorama, int size = 0);
