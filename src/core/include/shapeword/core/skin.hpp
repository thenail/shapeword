#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include "shapeword/core/mesh.hpp"

namespace shapeword {

using ObjectId = std::uint64_t;

// A bone of a skeleton (an object of type Bone). It starts at the object's origin, its head, and
// reaches to `tail`, given in the bone's own space. Bones are made with no rotation of their own, so
// turning one by [0, 0, 45] means "45 degrees from where it was made", and parenting chains them:
// a forearm whose parent is the upper arm turns with it.
struct Bone {
    glm::vec3 tail{0.0f, 0.0f, 0.5f};
    bool operator==(const Bone&) const = default;
};

// How much each bone pulls on each vertex of a skinned mesh: up to four bones per vertex, their
// weights adding up to 1. `joints` index into Skin::bones.
struct SkinWeights {
    std::vector<std::array<std::uint16_t, 4>> joints;
    std::vector<glm::vec4> weights;
    std::shared_ptr<const Mesh> base;  // the shape they were made for
    std::string key;                   // what else they depend on (the bones where they were bound)
};

// A mesh bound to bones: when the bones move, it bends with them (linear blend skinning, as glTF
// and Blender's armature modifier do, or with `preserve_volume` dual quaternion skinning, Blender's
// "Preserve Volume", which keeps a twisted or sharply bent joint from collapsing). Everything is remembered as it was when it was bound, so the
// bones' poses since then decide the shape. The skin follows the bones alone: to move a skinned
// character, move its root bone or what carries it (an imported character's mesh carries its
// skeleton).
struct Skin {
    std::vector<ObjectId> bones;
    std::vector<glm::mat4> bind_bones;  // each bone's world matrix when bound
    glm::mat4 bind_mesh{1.0f};          // the mesh's world matrix when bound
    bool preserve_volume = false;       // dual quaternion skinning
    int smooth = 0;                     // rounds of weight smoothing over the surface (0-20)

    // Weights that came with the mesh (an imported file), used while the mesh is the one they were
    // made for (their `base`); otherwise weights are made automatically.
    std::shared_ptr<const SkinWeights> given;

    // Made by modifier evaluation: the weights and the problem, if the skin could not be applied.
    std::shared_ptr<const SkinWeights> weights;
    std::string error;

    bool bound() const { return !bones.empty(); }
};

// The matrix for each bone that takes a point of the mesh, as it was when bound in its own space,
// to where it is now, again in the mesh's own space (given the mesh's and the bones' world
// matrices now).
std::vector<glm::mat4> skin_matrices(const Skin& skin, const glm::mat4& mesh_world, const std::vector<glm::mat4>& bone_worlds);

// The base mesh bent by the bones. Normals are turned with the vertices and renormalized. With
// `dual_quaternion` each vertex is turned by the blend of its bones' turns, as a rigid motion (any
// stretch of the bones is blended linearly first), instead of by the blend of their matrices.
Mesh skinned(const Mesh& base, const SkinWeights& weights, const std::vector<glm::mat4>& matrices, bool dual_quaternion = false);

// The weights averaged `rounds` times with those of each vertex's neighbours over the surface
// (vertices at one place count as one, so seams stay closed), keeping the four strongest bones.
SkinWeights smoothed_weights(const SkinWeights& weights, const Mesh& mesh, int rounds);

}  // namespace shapeword
