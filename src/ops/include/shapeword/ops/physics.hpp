#pragma once

// Rigid bodies that fall and settle: things dropped onto a table, into a bowl or onto each other.
// Each falling body collides as the convex hulls of its pieces (Blender's default rigid body shape
// is one hull; a compound of several, like Blender's Compound Parent, lets a chair's legs stand
// apart); what stays put collides as its exact triangles, so a body can land inside a bowl or
// between the legs of a chair.

#include <array>
#include <cstdint>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include "shapeword/ops/bvh.hpp"

namespace shapeword::ops {

struct ConvexHull {
    std::vector<glm::vec3> points;                     // the corners
    std::vector<std::array<std::uint32_t, 3>> triangles;  // counterclockwise seen from outside
};

// The convex hull of the points, with at most about `max_points` corners: for more points than that
// it is the hull of the farthest points in evenly spread directions, which keeps the outline within
// a few percent. Empty when the points are flat or fewer than four.
ConvexHull convex_hull(const std::vector<glm::vec3>& points, std::size_t max_points = 64);

struct DropSettings {
    float friction = 0.5f;   // Coulomb friction, as Blender's default; also that of what stays put
    float bounce = 0.0f;     // restitution 0..1; also that of what stays put
    // Rolling resistance: the turning a contact resists, as a share of its push times the reach
    // from the body's middle to it (0.005 a ball that rolls far, 0.05 a wooden floor, 0.2 carpet or grass); also
    // that of what stays put.
    float rolling = 0.05f;
    float max_time = 10.0f;  // seconds simulated at most
    bool ground = true;      // the plane z = 0 holds things up
    float record_rate = 0.0f;  // frames per second to record (0: none)
};

struct DropResult {
    // Per body: the move from where it started to where it ended, in the world (a rotation about
    // its center of mass and a translation).
    std::vector<glm::mat4> motion;
    std::vector<bool> settled;    // came to rest before the time ran out
    std::vector<bool> fell_away;  // dropped far below everything, with nothing to land on
    float time = 0.0f;            // seconds simulated
    // Recorded moves, at times frame_times, per body.
    std::vector<float> frame_times;
    std::vector<std::vector<glm::mat4>> frames;
};

// One falling body: the world positions of each of its pieces (each collides as its own convex
// hull, and they move as one), and what it is made of. Where two bodies touch, friction is the
// geometric mean of theirs and bounce the larger.
struct DropBody {
    std::vector<std::vector<glm::vec3>> pieces;
    float friction = 0.5f;
    float bounce = 0.0f;
    float rolling = 0.05f;         // rolling resistance (see DropSettings); where two meet, the mean
    float density = 1.0f;          // relative: a heavier body pushes lighter ones aside
    glm::vec3 velocity{0.0f};      // m/s at the start (thrown)
    glm::vec3 spin{0.0f};          // rad/s about its center of mass at the start
};

// Drops the bodies onto `statics` (world triangles, may be null), what moves (may be null: a
// paddle, a conveyor, a character; it pushes and carries them but is not pushed back) and the
// ground. A flat piece (a
// sheet) is given a thin thickness. Things that touch come to rest together. Throws
// std::invalid_argument for a body with no volume at all (a line or a point), starting the message
// with "body N" for its index.
DropResult simulate_drop(const std::vector<DropBody>& bodies, const Bvh* statics, const DropSettings& settings,
                         const MovingSurface* moving = nullptr);
// The same with one piece per body, of the settings' friction and bounce.
DropResult simulate_drop(const std::vector<std::vector<glm::vec3>>& bodies, const Bvh* statics, const DropSettings& settings,
                         const MovingSurface* moving = nullptr);

}  // namespace shapeword::ops
