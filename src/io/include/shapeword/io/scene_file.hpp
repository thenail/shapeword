#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "shapeword/core/scene.hpp"

namespace shapeword::io {

inline constexpr std::uint32_t kSceneFormatVersion = 1;
inline constexpr std::size_t kMaxSceneFileBytes = 1024ull * 1024 * 1024;  // 1 GB

// Writes everything needed to continue working on a scene: every object with its own mesh,
// modifiers, material (images embedded as their original files), light, camera and animation, plus
// the environment, the active camera and the current time. Modifier results are not stored; they are
// evaluated again after loading. Meshes and images shared by several objects are stored once.
//
// Layout: "SWSC", format version (u32), JSON length (u64), JSON, binary length (u64), binary.
// All numbers are little-endian; the JSON refers to byte ranges of the binary part.
std::vector<std::uint8_t> save_scene(const Scene& scene, const std::string& generator);

struct LoadedScene {
    Scene scene;
    std::vector<std::string> warnings;  // e.g. an image that could not be decoded
};

// Reads a file written by save_scene. The file is untrusted: sizes, ranges, indices and values are
// all checked, and meshes are validated. Throws std::invalid_argument describing the problem.
LoadedScene load_scene(const std::vector<std::uint8_t>& file);

}  // namespace shapeword::io
