#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

struct ImageData
{
    int width = 0;
    int height = 0;
    std::vector<unsigned char> rgba;
};

// Linear float RGB, rows top to bottom. Radiance .hdr as stored; 8-bit images are linearized.
struct HdrImageData
{
    int width = 0;
    int height = 0;
    std::vector<float> rgb;
};

std::optional<ImageData> loadImage(const std::string& path);
std::optional<HdrImageData> loadImageHdr(const std::string& path);
std::optional<ImageData> loadImageFromMemory(const unsigned char* data, std::size_t size);
bool savePng(const std::string& path, const ImageData& image);
// Radiance .hdr (RLE), rows top to bottom
bool saveHdr(const std::string& path, const HdrImageData& image);
