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

}  // namespace shapeword
