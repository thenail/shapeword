#pragma once

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

namespace shapeword {

// Location, rotation and scale, applied as scale -> rotate -> translate.
struct Transform {
    glm::vec3 translation{0.0f};
    // XYZ Euler angles in degrees: X is applied first, then Y, then Z
    // (Blender's default rotation mode). Stored as given, so it reads back unchanged.
    glm::vec3 rotation{0.0f};
    glm::vec3 scale{1.0f};

    glm::mat4 matrix() const;
};

// XYZ Euler angles in degrees that turn an object at `from` so its local -Z axis points at `target`
// with its local +Y axis as close to world +Z as possible: how cameras and lamps are aimed.
// Returns zeros if the points coincide.
glm::vec3 look_at_rotation(const glm::vec3& from, const glm::vec3& target);

// Splits a matrix into location, XYZ Euler rotation and scale. A matrix with shear (a non-uniformly
// scaled parent turned relative to its child) has no exact split: the closest one is returned and
// `exact`, if given, is set to false.
Transform transform_from_matrix(const glm::mat4& matrix, bool* exact = nullptr);

}  // namespace shapeword
