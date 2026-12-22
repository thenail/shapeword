#pragma once

// Placement helpers shared by the layout tools and the relation solver.

#include <limits>
#include <optional>
#include <string>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <nlohmann/json.hpp>

#include "shapeword/core/scene.hpp"
#include "shapeword/ops/scene_query.hpp"

namespace shapeword::detail {

glm::vec3 world_location(const Scene& scene, const Object& object);
// World bounds of an object together with everything attached to it; a point at its location when
// none of them has a shape (a light, a camera, an empty group).
Bounds body_bounds(const Scene& scene, const Object& object);
// Moves an object (and so everything attached to it) by `offset` in world space.
void move_world(Scene& scene, Object& object, const glm::vec3& offset);
// Sets an object's world placement. Returns false if it could only be matched approximately.
bool set_world_matrix(Scene& scene, Object& object, const glm::mat4& world);
// Whether `object` is `target` or one of the parts it was generated with (a sofa's cushions).
bool is_part_of(const Scene& scene, const Object& object, ObjectId target);
double rounded(float value);  // to 0.1 mm

struct Contact {
    float move = std::numeric_limits<float>::infinity();  // along the direction; negative: it has to back out of something
    ObjectId on = 0;  // 0 with `ground`: the ground plane
    bool ground = false;
    bool was_inside = false;
};

// How far the object and everything attached to it can move along `direction` before touching
// another shape (`onto` and its parts only, if given) or the ground plane z = 0. `ready`, if given, is
// the geometry of those other shapes, for asking about many objects on the same one.
Contact find_contact(const Scene& scene, const Object& object, const glm::vec3& direction, std::optional<ObjectId> onto, bool ground,
                     const ops::SceneGeometry* ready = nullptr);

// Tilts the object so its current up (against the direction) follows the surface below its footprint.
// Returns the turn it made about the object's origin.
glm::mat4 tilt_to_surface(Scene& scene, Object& object, const glm::vec3& direction, std::optional<ObjectId> onto, bool ground,
                          nlohmann::json& warnings);

}  // namespace shapeword::detail
