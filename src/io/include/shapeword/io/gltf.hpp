#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "shapeword/core/scene.hpp"

namespace shapeword::io {

// Builds a binary glTF 2.0 file (.glb) containing the given objects, or all visible objects if
// `objects` is empty. Objects are exported as shown, with their modifiers applied. Each object
// becomes a node with its transform, mesh and metallic-roughness material; a patterned material
// gets its pattern baked into an embedded PNG and the mesh gets the matching box-projection UVs;
// objects sharing a mesh share its data. A root node turns Shapeword's Z-up into glTF's Y-up.
// Cameras are written for pictures of `camera_aspect` (width / height): glTF keeps a vertical field
// of view, so other programs frame the camera as Shapeword does only at that shape.
// Throws std::invalid_argument if there is nothing to export.
std::vector<std::uint8_t> export_glb(const Scene& scene, const std::vector<ObjectId>& objects = {}, float camera_aspect = 16.0f / 9.0f);

struct ImportedObject {
    std::string name;
    std::shared_ptr<const Mesh> mesh;
    Transform transform;
    Material material;
};

struct ImportResult {
    std::vector<ImportedObject> objects;
    std::vector<std::string> warnings;  // things that were skipped, e.g. line primitives or textures
};

// Loads the bytes of an external buffer named by a relative URI in a .gltf file; throws if it may not.
using BufferLoader = std::function<std::vector<std::uint8_t>(const std::string& uri)>;

// Reads a glTF 2.0 file, binary (.glb) or JSON (.gltf, with embedded data: URIs or external
// buffers fetched through `load_buffer`). Every triangle primitive of every node in the default
// scene becomes an object, converted from glTF's Y-up to Shapeword's Z-up. Base color, metallic
// and roughness factors are kept; textures are not. The file is untrusted: every offset, count
// and index is checked. Throws std::invalid_argument describing what is wrong with the file.
ImportResult import_gltf(const std::vector<std::uint8_t>& file, const BufferLoader& load_buffer,
                         std::size_t max_vertices = 4'000'000);

}  // namespace shapeword::io
