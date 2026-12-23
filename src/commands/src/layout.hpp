#pragma once

// Placement helpers shared by the layout tools and the relation solver.

#include <array>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <nlohmann/json.hpp>

#include "shapeword/commands/command_processor.hpp"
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

// The drop_objects tool: also lets what is to stay settled fall again.
CommandResult drop_objects(Scene& scene, const nlohmann::json& args);

// Scatters the copies in a group again with these arguments (scatter_objects', without 'group').
CommandResult scatter_again(Scene& scene, ObjectId group, const nlohmann::json& arguments);
// scatter_objects' arguments of the group's copies; null if it holds none, or what they were made of is gone.
nlohmann::json scatter_arguments(const Scene& scene, const Object& group);
// The group of a scatter that can be made again which this object belongs to, as one of its copies or a part of one; else 0.
ObjectId scatter_group_of(const Scene& scene, const Object& object);
// Gives the copies in a group what their sources have become since `before`, leaving what was changed on a copy
// itself. Returns false if they have other parts now, so the copies must be scattered again.
bool refresh_copies(Scene& scene, const Scene& before, ObjectId group);

// The turn that takes unit vector `from` onto unit vector `to`.
glm::mat4 rotation_between(const glm::vec3& from, const glm::vec3& to);

// The shapes of an object and what is attached to it, in the object's own frame.
struct BodyShape {
    Bounds box;
    std::vector<glm::vec3> points;  // some of the vertices, to find its bottom once turned
};
BodyShape body_shape(const Scene& scene, const std::vector<ObjectId>& body);

// How a scattered copy stands at a point of a surface.
struct Footing {
    glm::vec3 up;
    float bottom = 0.0f;  // from its origin along `up`
    glm::vec3 extent{0.0f};
    float reach = 0.0f;                   // how far above and below the point the surface under it is looked for
    std::array<glm::vec3, 4> corners{};  // of its footprint, from the point
    std::array<glm::vec3, 4> contact{};  // of what touches the surface: a tree's trunk, not its crown
};
Footing footing_of(const BodyShape& shape, const glm::mat4& turned, const glm::vec3& up, bool leans);
// Whether there is a surface under every corner of its footprint.
bool held_up(const ops::SceneGeometry& surface, const Footing& footing, const glm::vec3& point);
// How far one standing upright on a slope sinks in, so that the low side of what touches the surface does not float.
float sink_under(const ops::SceneGeometry& surface, const Footing& footing, const glm::vec3& point);

}  // namespace shapeword::detail
