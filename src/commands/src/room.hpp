#pragma once

// The room a scene is about, for the looks and the second look: its floor, walls and windows, found by casting rays.

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include "shapeword/core/scene.hpp"
#include "shapeword/ops/scene_query.hpp"

namespace shapeword::detail {

// A hole in one side of a room: along the side from `from` to `to`, `low` to `high` above z = 0.
struct Opening {
    int side = 0;  // 0 -x, 1 +x, 2 -y, 3 +y
    float from = 0.0f, to = 0.0f, low = 0.0f, high = 0.0f;
    float width() const { return to - from; }
    float area() const { return width() * (high - low); }
};

struct Room {
    Bounds floor;
    float top = 0.0f;  // of its walls
    bool ceiling = false;
    std::array<float, 4> walled{};     // how much of each side has a wall
    std::vector<Opening> windows;      // largest first
    std::optional<Opening> open_side;  // a wall left out, for the camera
};

glm::vec3 outward(int side);
// The place on a side of the room, `along` it and at height `z`.
glm::vec3 on_side(const Room& room, int side, float along, float z);
glm::vec3 middle_of(const Room& room, const Opening& o);

bool see_through(const Object& o);

// The smallest floor with walls round it; `shapes` are the scene's without what is see-through.
std::optional<Room> find_room(const Scene& scene, const ops::SceneGeometry& shapes);

// Toward a low sun that draws window `w` on a wall in the camera's view, or slanting in, away from the camera.
glm::vec3 sun_through(const Room& room, const Opening& w, const glm::vec3& eye, const std::optional<glm::vec3>& view, float rise, bool& on_wall);

// The low sun for the room's largest window, moved a little aside or higher where something outside or inside is in its
// way. `rise` is in radians.
struct WindowSun {
    glm::vec3 toward{0.0f, 0.0f, 1.0f};
    bool on_wall = false;   // it is meant for a wall the camera faces
    float seen = 0.0f;      // share of the window whose light lies on walls and furniture in the picture
    ObjectId blocker = 0;   // what stands outside in the way, when nothing helps
};
WindowSun window_sun(const Scene& scene, const Room& room, const ops::SceneGeometry& shapes, const Object& camera, float aspect, float rise);

// What the scene's sun does instead of lying where the camera sees it well ("falls on the floor"), and the direction that
// would do it, if there is one. Nothing without a window or a sun, or when it lies well.
struct SunMissed {
    std::string what;
    std::optional<glm::vec3> better;
};
std::optional<SunMissed> sun_missed(const Scene& scene, const Room& room, const ops::SceneGeometry& shapes, const Object& camera, float aspect);

// What makes a room look like a stage set through this camera: sky over its walls, a side left open in view, a window
// the frame crops, a seat apart from the rest, ground that ends in view, and a bare foreground, each with what to do.
// Nothing when the scene is no room. The modifiers must be up to date.
std::vector<std::string> room_faults(const Scene& scene, const Object& camera, float aspect);

}  // namespace shapeword::detail
