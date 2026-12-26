#pragma once

// Ray and contact queries against the visible shapes of a scene, in world space: what is below a
// point, how far an object can move before it touches something, where to scatter copies.

#include <array>
#include <cstdint>
#include <functional>
#include <utility>
#include <optional>
#include <vector>

#include <glm/vec3.hpp>

#include "shapeword/core/scene.hpp"
#include "shapeword/ops/bvh.hpp"

namespace shapeword::ops {

struct SceneHit {
    ObjectId object = 0;
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 0.0f, 1.0f};  // the surface's outward normal (by its winding), unit length
    float distance = 0.0f;
    bool front = true;                   // the ray met the outside of the surface
};

// The triangles of visible mesh objects at their rest placement, with their shown (modified) meshes,
// which must be up to date (evaluate_modifiers).
class SceneGeometry {
public:
    // Every visible mesh object for which `include` returns true (all of them without a filter).
    explicit SceneGeometry(const Scene& scene, const std::function<bool(const Object&)>& include = {});

    bool empty() const { return bvh_.triangle_count() == 0; }
    std::size_t triangle_count() const { return bvh_.triangle_count(); }
    // World corners of triangle `t` (counted over all objects in order), and the object it belongs to.
    std::array<glm::vec3, 3> corners(std::size_t t) const;
    ObjectId object_of(std::size_t t) const;
    // World positions of all vertices (each mesh vertex once), and of those inside a box (with the
    // object each belongs to in `owners`, when given).
    std::vector<glm::vec3> points() const;
    std::vector<glm::vec3> points_in(const Bounds& box, std::vector<ObjectId>* owners = nullptr) const;
    Bounds bounds() const { return bvh_.bounds(); }

    // Closest surface along the ray within `max_distance`; with `front_only`, surfaces met from
    // behind are passed through.
    std::optional<SceneHit> cast(const glm::vec3& origin, const glm::vec3& direction, float max_distance,
                                 bool front_only = false) const;

private:
    // Which instance holds triangle `t`, and its index there.
    std::pair<std::uint32_t, std::uint32_t> locate(std::size_t t) const;

    InstancedBvh bvh_;
    std::vector<ObjectId> owners_;            // per instance
    std::vector<std::size_t> first_triangle_;  // per instance, counted over all instances
};

// Objects passing `include` whose triangles are not where they are at `start` at one of nine
// moments over the `duration` after it (animated, on a path, playing clips or bent by bones).
std::vector<ObjectId> moving_objects(const Scene& scene, float start, float duration, const std::function<bool(const Object&)>& include);

// The triangles of `objects`, posed `time` seconds after `start`, for a simulation. `scene` must
// outlive the result. At a moment some of them are hidden, they stay where they were at `start`.
MovingSurface moving_surface(const Scene& scene, float start, const std::vector<ObjectId>& objects);

// The thing an object is part of: its topmost parent with a shape or a bone. The parts of one
// generated thing (a tree's trunk and crown, a sofa's frame and cushions) share it, and so do the
// parts of a character (a body, arms and a helmet bent by one skeleton, a sword hung on a hand);
// copies gathered under an empty group (a scatter) stay apart.
ObjectId family_of(const Scene& scene, const Object& object);

// The object and all its descendants, the object first.
std::vector<ObjectId> with_descendants(const Scene& scene, ObjectId id);

}  // namespace shapeword::ops
