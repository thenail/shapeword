#pragma once

#include <memory>
#include <string>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword::ops {

// A bone as a line from its head to its tail.
struct BoneSegment {
    glm::vec3 head{0.0f};
    glm::vec3 tail{0.0f};
};

// Weights for each vertex of `mesh` from the bones (in the world, where `to_world` places the mesh:
// distances are measured there, so a scaled mesh is weighted as it looks), like Blender's
// "with automatic weights": a vertex follows the bones nearest to it that it can reach without
// crossing the surface (so the inside of one leg does not follow the other leg), more the nearer
// they are, with up to four bones blended. Vertices at one place get the same weights.
SkinWeights automatic_weights(const std::shared_ptr<const Mesh>& mesh, const std::vector<BoneSegment>& bones,
                              const glm::mat4& to_world = glm::mat4(1.0f));

// The object's bones as they were when it was bound, in the world.
std::vector<BoneSegment> bound_segments(const Scene& scene, const Object& object);

// What the weights of a bound object depend on besides its shape: its bones as bound.
std::string skin_key(const Scene& scene, const Object& object);

// Makes the weights of every skinned object whose shape or binding changed, and sets each skin's
// error (a missing bone, no shape). Called by evaluate_modifiers before the skins are bent.
void update_skin_weights(Scene& scene);

}  // namespace shapeword::ops
