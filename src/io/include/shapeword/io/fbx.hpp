#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "shapeword/io/gltf.hpp"

namespace shapeword::io {

// Reads a binary FBX file (versions 7.0 to 7.7, as Blender, Maya, 3ds Max, Unity and Mixamo write
// them) by translating it into glTF in memory and importing that, so it comes in as import_gltf
// brings a glTF file: meshes with their normals, texture coordinates and materials (diffuse color
// and picture, opacity, emission, shininess as roughness, normal maps), split where the material
// changes; the hierarchy of models, with FBX's pre and post rotations, pivots and geometric offsets
// worked in; skins (clusters) bound to their bones, blend shapes as shape keys, and every animation
// stack as a clip. The file's axes and units become Z-up meters. Pictures embedded in the file are
// used; others are read through `load_file` by the name the file gives (falling back to the bare file
// name). Lights and cameras are skipped. The file is untrusted: every offset, count and index is
// checked and compressed arrays are size-limited. Throws std::invalid_argument describing what is
// wrong with the file (an ASCII FBX file is refused with a hint). `rig` loads only the animations,
// for a skeleton in the scene (retargeted as `rig_options` say), as with import_gltf.
ImportResult import_fbx(const std::vector<std::uint8_t>& file, const BufferLoader& load_file,
                        std::size_t max_vertices = 4'000'000, const std::string& animation = {},
                        const std::vector<RigBone>* rig = nullptr, const RigOptions* rig_options = nullptr);

}  // namespace shapeword::io
