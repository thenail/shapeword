#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace shapeword::io {

// Encode 8-bit pixels (top row first) as a compressed PNG file in memory.
// Throw std::runtime_error on failure.
std::vector<std::uint8_t> encode_png_rgb(int width, int height, const std::uint8_t* rgb);
std::vector<std::uint8_t> encode_png_rgba(int width, int height, const std::uint8_t* rgba);

// Raw deflate (no zlib header or checksum), as zip files store it. Throws std::runtime_error on failure.
std::vector<std::uint8_t> deflate_raw(const std::uint8_t* data, std::size_t size);

}  // namespace shapeword::io
