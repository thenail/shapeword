#pragma once

#include <cstdint>
#include <vector>

#include <glm/vec3.hpp>

#include "shapeword/core/transform.hpp"

namespace shapeword {

// How a value moves from one keyframe to the next.
enum class Interpolation {
    Smooth,  // eases in and out, like Blender's default (auto-clamped Bezier): no overshoot
    Linear,  // constant speed
    Step,    // holds the value, then jumps at the next key
    EaseIn,  // starts slow and speeds up into the next key, like something falling (t^2)
    EaseOut, // starts fast and slows down into the next key, like something thrown up
};

const char* to_string(Interpolation interpolation);

struct Keyframe {
    float time = 0.0f;  // seconds
    glm::vec3 value{0.0f};
    Interpolation interpolation = Interpolation::Smooth;  // toward the next key
};

using ObjectId = std::uint64_t;

// Travel along a path: from `start` to `end` seconds the object goes once along it (in its parent's
// space, like its location), standing at the first point before and at the last point after.
struct PathMotion {
    std::vector<glm::vec3> points;  // none: no path
    bool smooth = true;             // a curve through the points; false: straight from point to point
    bool closed = false;            // back to the first point at the end (a lap)
    float start = 0.0f;
    float end = 5.0f;
    bool ease = true;  // start and stop gently; false: the same speed all the way
    bool orient = true;  // face the way it travels (along `Animation::facing`)
};

// Keyframed transform channels of one object, each sorted by time. A channel without keys leaves
// that part of the object's transform as it is. A path replaces the location keys, and facing along
// it the rotation keys; tracking an object replaces both kinds of rotation.
struct Animation {
    std::vector<Keyframe> location;
    std::vector<Keyframe> rotation;  // XYZ Euler degrees, interpolated per angle as in Blender
    std::vector<Keyframe> scale;
    PathMotion path;
    ObjectId track = 0;  // keep facing this object (0: none)
    // The object's front, for following a path and tracking: -Z for cameras and lights (the way
    // they look), -Y for anything else (Blender's front view sees that side) unless set.
    bool facing_set = false;
    Facing facing = Facing::NegY;

    bool has_path() const { return !path.points.empty(); }
    bool keyed() const { return !location.empty() || !rotation.empty() || !scale.empty(); }
    bool empty() const { return !keyed() && !has_path() && track == 0; }
    float end_time() const;  // time of the last key or the path's end, 0 if there are none
};

// Where the object is along its path at `time`, as a distance from the path's start.
float path_distance(const PathMotion& path, float length, float time);

// Inserts a key, replacing one at the same time (within a millisecond).
void set_keyframe(std::vector<Keyframe>& keys, const Keyframe& key);

// The channel's value at `time`; holds the first and last values outside the keyed range.
// Returns `rest` when there are no keys.
glm::vec3 sample(const std::vector<Keyframe>& keys, float time, const glm::vec3& rest);

// The transform at `time`: animated channels replace the rest values.
Transform animated_transform(const Transform& rest, const Animation& animation, float time);

}  // namespace shapeword
