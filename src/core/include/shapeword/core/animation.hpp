#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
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
    EaseInOut,  // starts and stops gently at both keys, whatever the keys around do
    Back,       // overshoots the next key by about a tenth and settles back (a snappy pop)
    Bounce,     // reaches the next key and bounces on it three times, ever lower (a dropped ball)
    Elastic,    // springs past the next key and wobbles into it (a spring, jelly)
};

const char* to_string(Interpolation interpolation);

// The interpolation named `name` ("smooth", "linear", "step", "ease_in", "ease_out", "ease_in_out",
// "back", "bounce", "elastic"); throws std::invalid_argument naming them otherwise.
Interpolation interpolation_named(const std::string& name);

// All of them, in the order of the enum.
const std::vector<Interpolation>& all_interpolations();

// How far along from one key to the next (0 to 1, past 1 for an overshoot) a key with this
// interpolation is at fraction `t` of the time between them. Not for Smooth, which depends on the
// keys around.
float eased(Interpolation interpolation, float t);

struct Keyframe {
    float time = 0.0f;  // seconds
    glm::vec3 value{0.0f};
    Interpolation interpolation = Interpolation::Smooth;  // toward the next key
    bool operator==(const Keyframe&) const = default;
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
    // Leaning into turns: the most it leans, in degrees, reached at the path's sharpest turn (the
    // lean follows how sharply it turns there). 0: stays upright.
    float bank = 0.0f;
    // Keeps its up the way the path carries it (parallel transport), so it goes upside down through
    // a loop, as a roller coaster does; false: stays upright, turning only about the vertical.
    bool follow_up = false;
    bool operator==(const PathMotion&) const = default;
};

// A live reach (inverse kinematics) on a bone: at every moment the chain of bones ending at it
// turns so its tail reaches the target object, wherever that is then (a foot planted on a moving
// marker, a hand on a door handle, a head on a neck following a ball).
struct IkConstraint {
    ObjectId target = 0;  // 0: none
    int chain = 2;        // bones that turn, from this one up
    ObjectId pole = 0;    // the middle joints point toward this object (a knee toward a marker in front)
    // Without a pole: which way the middle joints point, in the space of the chain's top bone's
    // parent (so it turns with the body); none: the way they bend in the pose below.
    bool bend_set = false;
    glm::vec3 bend{0.0f, 1.0f, 0.0f};
    float influence = 1.0f;  // 0: the keyed pose, 1: fully reaching
    // The bones hanging from this one (a foot below the shin) keep the way they face in the world in
    // the keyed pose, as the chain bends: a foot stays flat on the ground (Blender: the IK's rotation,
    // or a Copy Rotation on the foot).
    bool keep_rotation = false;
    bool operator==(const IkConstraint&) const = default;
};

// Keyed weights of an object's shape keys, by the key's name (the weight is the value's x).
using ShapeChannels = std::map<std::string, std::vector<Keyframe>>;

// The keys of one object in a clip, timed from the clip's start (0).
struct ClipTrack {
    std::vector<Keyframe> location;
    std::vector<Keyframe> rotation;  // XYZ Euler degrees
    std::vector<Keyframe> scale;
    ShapeChannels shapes;
};

// A named piece of animation for a set of objects (a walk, a jump, a wave), kept in the scene's clip
// library and played on the timeline any number of times.
struct Clip {
    std::string name;
    float length = 0.0f;  // seconds
    std::map<ObjectId, std::shared_ptr<const ClipTrack>> tracks;
};

// One play of a clip, as seen by one of the objects it moves: from `start`, `repeat` times through
// (a fraction stops partway) at `speed`, fading in over `blend` seconds from whatever moved the
// object before. Each pass carries on from where the one before ended, so a walk that moves forward
// keeps going, and so does a play after one that travels (walk, then run). Before its first play an
// object holds that play's first pose, and after its last play the last pose.
struct ClipPlay {
    std::string clip;
    std::shared_ptr<const ClipTrack> track;
    float length = 0.0f;  // the clip's
    float start = 0.0f;
    float speed = 1.0f;
    float repeat = 1.0f;
    float blend = 0.0f;

    float end() const { return start + (speed > 0.0f ? length * repeat / speed : 0.0f); }
    bool operator==(const ClipPlay&) const = default;
};

// Keyframed transform channels of one object, each sorted by time. A channel without keys leaves
// that part of the object's transform as it is. A path replaces the location keys, and facing along
// it the rotation keys; tracking an object replaces both kinds of rotation.
struct Animation {
    std::vector<Keyframe> location;
    std::vector<Keyframe> rotation;  // XYZ Euler degrees, interpolated per angle as in Blender
    std::vector<Keyframe> scale;
    ShapeChannels shapes;  // shape key weights
    PathMotion path;
    ObjectId track = 0;  // keep facing this object (0: none)
    IkConstraint ik;     // reach for an object (ik.target 0: none)
    // Clips played on the object, sorted by start. Its own keys, where it has any, override them.
    std::vector<ClipPlay> plays;
    // The object's front, for following a path and tracking: -Z for cameras and lights (the way
    // they look), -Y for anything else (Blender's front view sees that side) unless set.
    bool facing_set = false;
    Facing facing = Facing::NegY;

    bool has_path() const { return !path.points.empty(); }
    bool keyed() const { return !location.empty() || !rotation.empty() || !scale.empty() || !shapes.empty() || !plays.empty(); }
    bool empty() const { return !keyed() && !has_path() && track == 0 && ik.target == 0; }
    float end_time() const;  // time of the last key or the path's end, 0 if there are none
    bool operator==(const Animation&) const = default;
};

// Where the object is along its path at `time`, as a distance from the path's start.
float path_distance(const PathMotion& path, float length, float time);

// Inserts a key, replacing one at the same time (within a millisecond).
void set_keyframe(std::vector<Keyframe>& keys, const Keyframe& key);

// The channel's value at `time`; holds the first and last values outside the keyed range.
// Returns `rest` when there are no keys.
glm::vec3 sample(const std::vector<Keyframe>& keys, float time, const glm::vec3& rest);

// A rotation channel's value at `time`; with `quaternion` (bones) along the shortest arc between
// keys, as played_transform describes.
glm::vec3 sample_rotation(const std::vector<Keyframe>& keys, float time, const glm::vec3& rest, bool quaternion);

// The transform the clips put the object in at `time` (`rest` where they have no say). With
// `quaternion` (bones), rotations go between keys along the shortest arc, as Blender's bones do: each
// key turned into a quaternion, its four parts eased like any channel, the result normalized.
Transform played_transform(const Transform& rest, const std::vector<ClipPlay>& plays, float time, bool quaternion = false);

// The weight the clips give the shape key `name` at `time` (`rest` where they have no say).
float played_shape(const std::string& name, float rest, const std::vector<ClipPlay>& plays, float time);

// The transform at `time`: the clips played, then the object's own keyed channels on top.
Transform animated_transform(const Transform& rest, const Animation& animation, float time, bool quaternion = false);

}  // namespace shapeword
