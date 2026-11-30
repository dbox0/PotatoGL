#include "Image.h"

#include "engine/core/Paths.h"

#include <stb_image.h>
#include <stb_image_write.h>

#include <cstdio>

static std::optional<ImageData> takePixels(unsigned char* pixels, int width, int height)
{
    if (!pixels) {
        std::fprintf(stderr, "Failed to decode image: %s\n", stbi_failure_reason());
        return std::nullopt;
    }
    ImageData image;
    image.width = width;
    image.height = height;
    image.rgba.assign(pixels, pixels + static_cast<std::size_t>(width) * height * 4);
    stbi_image_free(pixels);
    return image;
}

std::optional<ImageData> loadImage(const std::string& path)
{
    int w = 0, h = 0, channels = 0;
    std::string bytes;
    unsigned char* pixels = nullptr;
    if (readFile(path, bytes))
        pixels = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(bytes.data()),
                                       static_cast<int>(bytes.size()), &w, &h, &channels, 4);
    if (!pixels)
        std::fprintf(stderr, "Failed to load %s\n", path.c_str());
    return takePixels(pixels, w, h);
}

std::optional<HdrImageData> loadImageHdr(const std::string& path)
{
    int w = 0, h = 0, channels = 0;
    std::string bytes;
    float* pixels = nullptr;
    if (readFile(path, bytes))
        pixels = stbi_loadf_from_memory(reinterpret_cast<const unsigned char*>(bytes.data()),
                                        static_cast<int>(bytes.size()), &w, &h, &channels, 3);
    if (!pixels) {
        std::fprintf(stderr, "Failed to load %s: %s\n", path.c_str(), stbi_failure_reason());
        return std::nullopt;
    }
    HdrImageData image;
    image.width = w;
    image.height = h;
    image.rgb.assign(pixels, pixels + static_cast<std::size_t>(w) * h * 3);
    stbi_image_free(pixels);
    return image;
}

std::optional<ImageData> loadImageFromMemory(const unsigned char* data, std::size_t size)
{
    int w, h, channels;
    unsigned char* pixels = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &channels, 4);
    return takePixels(pixels, w, h);
}

bool savePng(const std::string& path, const ImageData& image)
{
    if (image.width <= 0 || image.height <= 0 ||
        image.rgba.size() < static_cast<std::size_t>(image.width) * image.height * 4)
        return false;
    return stbi_write_png(path.c_str(), image.width, image.height, 4, image.rgba.data(), image.width * 4) != 0;
}

bool saveHdr(const std::string& path, const HdrImageData& image)
{
    if (image.width <= 0 || image.height <= 0 ||
        image.rgb.size() < static_cast<std::size_t>(image.width) * image.height * 3)
        return false;
    return stbi_write_hdr(path.c_str(), image.width, image.height, 3, image.rgb.data()) != 0;
}
