#include "shapeword/core/transform.hpp"

#include <cmath>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/trigonometric.hpp>

namespace shapeword {

glm::mat4 Transform::matrix() const {
    const glm::mat4 identity(1.0f);
    // glm's Euler constructor builds Rz * Ry * Rx, i.e. XYZ order.
    const glm::quat q(glm::radians(rotation));
    return glm::translate(identity, translation) * glm::mat4_cast(q) * glm::scale(identity, scale);
}

glm::vec3 look_at_rotation(const glm::vec3& from, const glm::vec3& target) {
    const glm::vec3 delta = target - from;
    if (glm::length(delta) < 1e-6f) return glm::vec3(0.0f);
    const glm::vec3 forward = glm::normalize(delta);
    // Looking straight up or down: keep the image's top toward +Y instead.
    const glm::vec3 up = std::abs(forward.z) > 0.9999f ? glm::vec3(0, forward.z > 0 ? -1 : 1, 0) : glm::vec3(0, 0, 1);
    const glm::vec3 x = glm::normalize(glm::cross(forward, up));
    const glm::vec3 y = glm::cross(x, forward);
    const glm::mat3 basis(x, y, -forward);  // columns: local X, Y and Z in world space
    return glm::degrees(glm::eulerAngles(glm::quat_cast(basis)));
}

const char* to_string(Facing facing) {
    switch (facing) {
        case Facing::PosX: return "x";
        case Facing::NegX: return "-x";
        case Facing::PosY: return "y";
        case Facing::NegY: return "-y";
        case Facing::PosZ: return "z";
        case Facing::NegZ: return "-z";
    }
    return "-y";
}

glm::vec3 axis_of(Facing facing) {
    switch (facing) {
        case Facing::PosX: return {1, 0, 0};
        case Facing::NegX: return {-1, 0, 0};
        case Facing::PosY: return {0, 1, 0};
        case Facing::NegY: return {0, -1, 0};
        case Facing::PosZ: return {0, 0, 1};
        case Facing::NegZ: return {0, 0, -1};
    }
    return {0, -1, 0};
}

glm::mat3 aim_basis(const glm::vec3& direction, Facing facing) {
    return aim_basis(direction, facing, glm::vec3(0, 0, 1));
}

glm::mat3 aim_basis(const glm::vec3& direction, Facing facing, const glm::vec3& wanted_up) {
    const float length = glm::length(direction);
    if (!(length > 1e-9f)) return glm::mat3(1.0f);
    const glm::vec3 f = direction / length;
    const float ul = glm::length(wanted_up);
    const glm::vec3 w = ul > 1e-9f ? wanted_up / ul : glm::vec3(0, 0, 1);
    glm::vec3 up = w;
    if (std::abs(glm::dot(f, w)) > 0.9999f) {
        // Straight along the up: the world Z rule (or Y) decides the roll.
        up = std::abs(f.z) > 0.9999f ? glm::vec3(0, f.z > 0 ? -1 : 1, 0) : glm::vec3(0, 0, 1);
        if (std::abs(glm::dot(f, up)) > 0.9999f) up = glm::vec3(0, 1, 0);
    }
    const glm::vec3 side = glm::normalize(glm::cross(f, up));
    const glm::vec3 u = glm::cross(side, f);
    // The local axes that go to f and u, and the third one, which goes to f x u.
    const glm::vec3 local_f = axis_of(facing);
    const glm::vec3 local_u = (facing == Facing::PosZ || facing == Facing::NegZ) ? glm::vec3(0, 1, 0) : glm::vec3(0, 0, 1);
    const glm::mat3 world(f, u, glm::cross(f, u));
    const glm::mat3 local(local_f, local_u, glm::cross(local_f, local_u));
    return world * glm::transpose(local);
}

glm::vec3 aim_rotation(const glm::vec3& direction, Facing facing) {
    return transform_from_matrix(glm::mat4(aim_basis(direction, facing))).rotation;
}

Transform transform_from_matrix(const glm::mat4& matrix, bool* exact) {
    Transform t;
    t.translation = glm::vec3(matrix[3]);
    glm::vec3 axes[3] = {glm::vec3(matrix[0]), glm::vec3(matrix[1]), glm::vec3(matrix[2])};
    for (int i = 0; i < 3; ++i) t.scale[i] = glm::length(axes[i]);
    // A mirrored matrix gets a negative X scale, as Blender does.
    if (glm::dot(glm::cross(axes[0], axes[1]), axes[2]) < 0.0f) t.scale.x = -t.scale.x;
    bool ok = true;
    for (int i = 0; i < 3; ++i) {
        if (std::abs(t.scale[i]) < 1e-12f) {
            ok = false;  // a flattened axis: no rotation can be read from it
            axes[i] = glm::vec3(0.0f);
        } else {
            axes[i] /= t.scale[i];
        }
    }
    if (ok) {
        const float tolerance = 1e-4f;
        ok = std::abs(glm::dot(axes[0], axes[1])) < tolerance && std::abs(glm::dot(axes[1], axes[2])) < tolerance &&
             std::abs(glm::dot(axes[0], axes[2])) < tolerance;
        // Gram-Schmidt so the rotation is a real rotation even when there is shear.
        axes[0] = glm::normalize(axes[0]);
        axes[1] = glm::normalize(axes[1] - axes[0] * glm::dot(axes[0], axes[1]));
        axes[2] = glm::cross(axes[0], axes[1]);
        t.rotation = glm::degrees(glm::eulerAngles(glm::quat_cast(glm::mat3(axes[0], axes[1], axes[2]))));
    }
    if (exact) *exact = ok;
    return t;
}

glm::vec3 nearest_angles(const glm::vec3& euler, const glm::vec3& previous) {
    const auto wrap = [&](glm::vec3 v) {
        for (int c = 0; c < 3; ++c) v[c] += 360.0f * std::round((previous[c] - v[c]) / 360.0f);
        return v;
    };
    const glm::vec3 a = wrap(euler);
    const glm::vec3 b = wrap(glm::vec3(euler.x + 180.0f, 180.0f - euler.y, euler.z + 180.0f));  // the same rotation
    return glm::dot(a - previous, a - previous) <= glm::dot(b - previous, b - previous) ? a : b;
}

}  // namespace shapeword
