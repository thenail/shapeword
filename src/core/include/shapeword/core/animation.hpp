#pragma once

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

// Keyframed transform channels of one object, each sorted by time. A channel without keys leaves
// that part of the object's transform as it is.
struct Animation {
    std::vector<Keyframe> location;
    std::vector<Keyframe> rotation;  // XYZ Euler degrees, interpolated per angle as in Blender
    std::vector<Keyframe> scale;

    bool empty() const { return location.empty() && rotation.empty() && scale.empty(); }
    float end_time() const;  // time of the last key, 0 if there are none
};

// Inserts a key, replacing one at the same time (within a millisecond).
void set_keyframe(std::vector<Keyframe>& keys, const Keyframe& key);

// The channel's value at `time`; holds the first and last values outside the keyed range.
// Returns `rest` when there are no keys.
glm::vec3 sample(const std::vector<Keyframe>& keys, float time, const glm::vec3& rest);

// The transform at `time`: animated channels replace the rest values.
Transform animated_transform(const Transform& rest, const Animation& animation, float time);

}  // namespace shapeword
