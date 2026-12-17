#include "shapeword/io/png.hpp"

#include <stdexcept>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO  // memory only; no file access
#include <stb_image_write.h>

namespace shapeword::io {

namespace {

std::vector<std::uint8_t> encode(int width, int height, int channels, const std::uint8_t* pixels) {
    std::vector<std::uint8_t> out;
    const auto append = [](void* context, void* data, int size) {
        auto* buffer = static_cast<std::vector<std::uint8_t>*>(context);
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        buffer->insert(buffer->end(), bytes, bytes + size);
    };
    if (stbi_write_png_to_func(append, &out, width, height, channels, pixels, width * channels) == 0) {
        throw std::runtime_error("PNG encoding failed");
    }
    return out;
}

}  // namespace

std::vector<std::uint8_t> encode_png_rgb(int width, int height, const std::uint8_t* rgb) {
    return encode(width, height, 3, rgb);
}

std::vector<std::uint8_t> encode_png_rgba(int width, int height, const std::uint8_t* rgba) {
    return encode(width, height, 4, rgba);
}

}  // namespace shapeword::io
