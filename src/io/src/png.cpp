#include "shapeword/io/png.hpp"

#include <cstdint>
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

std::vector<std::uint8_t> deflate_raw(const std::uint8_t* data, std::size_t size) {
    if (size > static_cast<std::size_t>(INT32_MAX) / 2) throw std::runtime_error("too much data to compress");
    int length = 0;
    // Quality 5, stb's lowest: short hash chains, about as small for the text 3MF holds and faster.
    unsigned char* zlib = stbi_zlib_compress(const_cast<unsigned char*>(data), static_cast<int>(size), &length, 5);
    if (!zlib || length < 6) {
        STBIW_FREE(zlib);
        throw std::runtime_error("compression failed");
    }
    // stb writes a zlib stream: two header bytes, the deflate data, a four-byte Adler-32.
    std::vector<std::uint8_t> out(zlib + 2, zlib + length - 4);
    STBIW_FREE(zlib);
    return out;
}

}  // namespace shapeword::io
