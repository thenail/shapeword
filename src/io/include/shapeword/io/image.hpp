#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "shapeword/core/scene.hpp"

namespace shapeword::io {

inline constexpr std::size_t kMaxImageFileBytes = 64u << 20;  // 64 MB
inline constexpr int kMaxImageSide = 8192;                     // pixels

// Decodes a PNG or JPEG file into RGBA, keeping the original bytes for export. The bytes are
// untrusted: only those two formats are accepted, recognized by their signatures, and the size is
// checked before any pixels are decoded. Throws std::invalid_argument describing the problem.
std::shared_ptr<const Image> decode_image(std::vector<std::uint8_t> file, std::string source);

// Inflates zlib-compressed data that must come out exactly `expected` bytes long (as FBX arrays do).
// Throws std::invalid_argument when it is damaged or comes out another size.
std::vector<std::uint8_t> inflate_zlib(const std::uint8_t* data, std::size_t size, std::size_t expected);
// The same for raw deflate data without the zlib header (as zip files store it).
std::vector<std::uint8_t> inflate_raw(const std::uint8_t* data, std::size_t size, std::size_t expected);

inline constexpr std::size_t kMaxSkyFileBytes = 256u << 20;  // 256 MB
inline constexpr int kMaxSkyWidth = 4096;                       // larger panoramas are shrunk to this

// Decodes a panorama for lighting: a Radiance .hdr file (recognized by its signature, colors
// brighter than white kept) or a PNG or JPEG (sRGB, made linear). Untrusted like decode_image:
// sizes are checked before decoding. Panoramas wider than 4096 pixels are shrunk. Throws
// std::invalid_argument describing the problem.
std::shared_ptr<const SkyImage> decode_sky_image(std::vector<std::uint8_t> file, std::string source);

}  // namespace shapeword::io
