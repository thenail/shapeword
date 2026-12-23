#pragma once

// What a click in a picture of the scene is on.

#include <cstddef>
#include <optional>
#include <string>

#include <glm/vec3.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword {

struct PointedAt {
    ObjectId object = 0;          // 0: the ground
    std::string name;             // the object's; empty for the ground
    glm::vec3 point{0.0f};        // in the world, as shown
    glm::vec3 local{0.0f};        // on the object, in its own coordinates: it stays there when the object moves
    glm::vec3 normal{0, 0, 1};    // the surface's direction there, in the world, toward the viewer
    glm::vec3 eye{0.0f};          // where the user looked from
};
inline constexpr std::size_t kMaxPointed = 8;

// The first thing along a ray: a visible surface, else the ground plane, else nothing. `scene` as shown
// (posed, its modifiers evaluated).
std::optional<PointedAt> point_along(const Scene& scene, const glm::vec3& eye, const glm::vec3& direction);

}  // namespace shapeword
