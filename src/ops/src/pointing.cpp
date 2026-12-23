#include "shapeword/ops/pointing.hpp"

#include <cmath>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>

#include "shapeword/ops/scene_query.hpp"

namespace shapeword {

std::optional<PointedAt> point_along(const Scene& scene, const glm::vec3& eye, const glm::vec3& along) {
    if (!(glm::length(along) > 0.0f)) return std::nullopt;
    const glm::vec3 direction = glm::normalize(along);
    constexpr float kFarthest = 1e6f;
    PointedAt out;
    out.eye = eye;
    if (const auto hit = ops::SceneGeometry(scene).cast(eye, direction, kFarthest)) {
        if (const Object* o = scene.find(hit->object)) {
            out.object = o->id;
            out.name = o->name;
            out.point = hit->point;
            out.normal = hit->front ? hit->normal : -hit->normal;
            const glm::mat4 world = scene.world_matrix(*o);
            // Flattened to nothing along an axis, it has no way back: its origin must do.
            if (std::abs(glm::determinant(world)) > 1e-18f) out.local = glm::vec3(glm::inverse(world) * glm::vec4(hit->point, 1.0f));
            return out;
        }
    }
    if (std::abs(direction.z) < 1e-6f) return std::nullopt;
    const float t = -eye.z / direction.z;
    if (!(t > 0.0f) || t > 1e4f) return std::nullopt;  // the sky
    out.point = eye + direction * t;
    out.point.z = 0.0f;
    out.local = out.point;
    out.normal = {0.0f, 0.0f, eye.z >= 0.0f ? 1.0f : -1.0f};
    return out;
}

}  // namespace shapeword
