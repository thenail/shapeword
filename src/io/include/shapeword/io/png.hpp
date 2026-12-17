#pragma once

#include <cstdint>
#include <vector>

namespace shapeword::io {

// Encode 8-bit pixels (top row first) as a compressed PNG file in memory.
// Throw std::runtime_error on failure.
std::vector<std::uint8_t> encode_png_rgb(int width, int height, const std::uint8_t* rgb);
std::vector<std::uint8_t> encode_png_rgba(int width, int height, const std::uint8_t* rgba);

}  // namespace shapeword::io
