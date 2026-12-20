#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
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

struct ImportedSkin {
    std::vector<std::size_t> bones;     // indices into ImportResult::objects; empty: not skinned
    std::vector<glm::mat4> bind_bones;  // as Skin::bind_bones, in the file's (Z-up) world
    glm::mat4 bind_mesh{1.0f};
    std::shared_ptr<const SkinWeights> weights;  // the file's own weights, for `mesh`
};

struct ImportedObject {
    std::string name;
    ObjectType type = ObjectType::Mesh;  // Mesh, Light, Camera or Bone
    std::shared_ptr<const Mesh> mesh;    // null for a bone, a light, a camera or a group
    bool group = false;                  // a node without a mesh that holds others together
    Bone bone;
    Light light;
    Camera camera;
    Transform transform;          // relative to the parent, or to the world when there is none
    std::size_t parent = SIZE_MAX;  // index into ImportResult::objects (always an earlier one), or none
    Material material;
    ImportedSkin skin;
    std::shared_ptr<const ShapeKeys> shapes;  // the morph targets, if it has any
    std::vector<float> shape_values;          // their weights at rest
    std::size_t rig_bone = SIZE_MAX;          // with a rig: the bone of it this is (index into the rig)
};

// One of the file's animations: keys for the objects it moves, relative to their parents like
// their transforms, timed as in the file.
struct ImportedClip {
    std::string name;
    float length = 0.0f;
    std::vector<std::pair<std::size_t, ClipTrack>> tracks;  // by index into ImportResult::objects
};

// The file's first directional light, which becomes the scene's sun.
struct ImportedSun {
    glm::vec3 direction{0.0f, 0.0f, 1.0f};  // toward the sun, Z-up
    glm::vec3 color{1.0f};
    float strength = 1.0f;
};

struct ImportResult {
    std::vector<ImportedObject> objects;
    std::optional<ImportedSun> sun;
    std::vector<std::string> warnings;  // things that were skipped, e.g. line primitives or textures
    std::vector<ImportedClip> clips;      // every animation of the file
    std::size_t play = SIZE_MAX;          // the clip chosen to play (index into clips), if any
    std::vector<std::string> animations;  // the names of all the file's animations
};

// A bone of a skeleton already in the scene, for loading only a file's animations onto it.
struct RigBone {
    std::string name;
    glm::mat4 rest{1.0f};            // its rest placement relative to its parent (the bone above, or the world)
    std::size_t parent = SIZE_MAX;   // index into the rig of the bone above it, or none
};

// Loads the bytes of an external buffer named by a relative URI in a .gltf file; throws if it may not.
using BufferLoader = std::function<std::vector<std::uint8_t>(const std::string& uri)>;

// Reads a glTF 2.0 file, binary (.glb) or JSON (.gltf, with embedded data: URIs or external
// buffers fetched through `load_buffer`). Every triangle primitive of every node in the default
// scene becomes an object, converted from glTF's Y-up to Shapeword's Z-up, parented as in the file
// (a node without a mesh that holds two or more parts becomes a group). Point and spot lights
// (KHR_lights_punctual) and perspective cameras come too, and the first directional light is
// returned as the sun. Base color, metallic
// and roughness factors and base color textures are kept. The joints of skins become bones
// (parented as in the file, turned so that each has no rotation of its own at rest), and skinned
// meshes are bound to them with the file's own weights. Every animation becomes a clip, keys for the
// objects it moves sampled at least 30 times a second where the file interpolates; `animation` (by
// name or "0", "1"...; empty for the first, "none" for none) picks the one to play. The file is untrusted: every offset, count and
// index is checked. Throws std::invalid_argument describing what is wrong with the file.
//
// With a `rig`, only the file's animations are read, for that skeleton: the file's nodes named like
// its bones (exactly, else without a "name:" or "name|" prefix, a ".001" suffix or case) become the
// only objects, each with its `rig_bone`, and every animation's keys for them are made relative to
// the file's rest pose and put onto the rig's own rest (`rest`), so a character of the same rig
// moved, turned or slightly differently proportioned plays them from where it stands.
ImportResult import_gltf(const std::vector<std::uint8_t>& file, const BufferLoader& load_buffer,
                         std::size_t max_vertices = 4'000'000, const std::string& animation = {},
                         const std::vector<RigBone>* rig = nullptr);

}  // namespace shapeword::io
