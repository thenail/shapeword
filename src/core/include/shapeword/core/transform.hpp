#pragma once

#include <glm/mat3x3.hpp>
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
    bool operator==(const Transform&) const = default;
};

// XYZ Euler angles in degrees that turn an object at `from` so its local -Z axis points at `target`
// with its local +Y axis as close to world +Z as possible: how cameras and lamps are aimed.
// Returns zeros if the points coincide.
glm::vec3 look_at_rotation(const glm::vec3& from, const glm::vec3& target);

// One of an object's own axes, for which way it faces: +X, -X, +Y, -Y, +Z, -Z.
enum class Facing { PosX, NegX, PosY, NegY, PosZ, NegZ };

const char* to_string(Facing facing);
glm::vec3 axis_of(Facing facing);

// The rotation that turns an object's `facing` axis along `direction` and keeps it upright: its
// local +Z (local +Y when it faces along Z, as cameras do) as close to world +Z as possible. Facing
// straight up or down, its top turns toward world +Y instead. Identity for a zero direction.
glm::mat3 aim_basis(const glm::vec3& direction, Facing facing);
// The same with the object's up (local +Z, or +Y when it faces along Z) along `up` instead of world +Z.
glm::mat3 aim_basis(const glm::vec3& direction, Facing facing, const glm::vec3& up);
glm::vec3 aim_rotation(const glm::vec3& direction, Facing facing);  // the same as XYZ Euler degrees

// Splits a matrix into location, XYZ Euler rotation and scale. A matrix with shear (a non-uniformly
// scaled parent turned relative to its child) has no exact split: the closest one is returned and
// `exact`, if given, is set to false.
Transform transform_from_matrix(const glm::mat4& matrix, bool* exact = nullptr);

// Of the XYZ Euler angles (degrees) that give the same rotation as `euler`, those closest to
// `previous`: no 360-degree jumps and no flip through the other solution, so a key made from a
// direction turns the short way from the key before it.
glm::vec3 nearest_angles(const glm::vec3& euler, const glm::vec3& previous);

}  // namespace shapeword
