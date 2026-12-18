#include "shapeword/core/animation.hpp"

#include <algorithm>
#include <cmath>

#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>

namespace shapeword {
namespace {

constexpr float kSameTime = 0.001f;

// Slope at key i for smooth interpolation: the average of its neighbours' slopes, flattened at the
// ends and wherever the value turns around, so curves ease in and out and never overshoot.
float auto_clamped_slope(const std::vector<Keyframe>& keys, std::size_t i, int axis) {
    if (i == 0 || i + 1 >= keys.size()) return 0.0f;
    const float before = keys[i - 1].value[axis], here = keys[i].value[axis], after = keys[i + 1].value[axis];
    if ((here - before) * (after - here) <= 0.0f) return 0.0f;  // a peak, a valley or a hold
    const float span = keys[i + 1].time - keys[i - 1].time;
    return span > 0.0f ? (after - before) / span : 0.0f;
}

}  // namespace

const char* to_string(Interpolation interpolation) {
    switch (interpolation) {
        case Interpolation::Smooth: return "smooth";
        case Interpolation::Linear: return "linear";
        case Interpolation::Step: return "step";
        case Interpolation::EaseIn: return "ease_in";
        case Interpolation::EaseOut: return "ease_out";
    }
    return "smooth";
}

float Animation::end_time() const {
    float end = 0.0f;
    for (const std::vector<Keyframe>* keys : {&location, &rotation, &scale}) {
        if (!keys->empty()) end = std::max(end, keys->back().time);
    }
    for (const auto& [name, keys] : shapes) {
        if (!keys.empty()) end = std::max(end, keys.back().time);
    }
    if (has_path()) end = std::max(end, path.end);
    for (const ClipPlay& p : plays) end = std::max(end, p.end());
    return end;
}

float path_distance(const PathMotion& path, float length, float time) {
    const float span = path.end - path.start;
    float t = span > 0.0f ? (time - path.start) / span : (time >= path.start ? 1.0f : 0.0f);
    t = std::clamp(t, 0.0f, 1.0f);
    if (path.ease) t = t * t * (3.0f - 2.0f * t);
    return t * length;
}

void set_keyframe(std::vector<Keyframe>& keys, const Keyframe& key) {
    for (Keyframe& k : keys) {
        if (std::abs(k.time - key.time) < kSameTime) {
            k = key;
            return;
        }
    }
    keys.insert(std::upper_bound(keys.begin(), keys.end(), key.time, [](float t, const Keyframe& k) { return t < k.time; }), key);
}

glm::vec3 sample(const std::vector<Keyframe>& keys, float time, const glm::vec3& rest) {
    if (keys.empty()) return rest;
    if (time <= keys.front().time) return keys.front().value;
    if (time >= keys.back().time) return keys.back().value;
    const auto next = std::upper_bound(keys.begin(), keys.end(), time, [](float t, const Keyframe& k) { return t < k.time; });
    const std::size_t i = static_cast<std::size_t>(next - keys.begin()) - 1;
    const Keyframe& a = keys[i];
    const Keyframe& b = keys[i + 1];
    const float span = b.time - a.time;
    if (span <= 0.0f || a.interpolation == Interpolation::Step) return a.value;
    const float t = (time - a.time) / span;
    if (a.interpolation == Interpolation::Linear) return a.value + (b.value - a.value) * t;
    if (a.interpolation == Interpolation::EaseIn) return a.value + (b.value - a.value) * (t * t);
    if (a.interpolation == Interpolation::EaseOut) return a.value + (b.value - a.value) * (t * (2.0f - t));
    // Cubic Hermite with auto-clamped slopes.
    const float t2 = t * t, t3 = t2 * t;
    const float h00 = 2 * t3 - 3 * t2 + 1, h10 = t3 - 2 * t2 + t, h01 = -2 * t3 + 3 * t2, h11 = t3 - t2;
    glm::vec3 result;
    for (int axis = 0; axis < 3; ++axis) {
        // Limit the slopes to three times the segment's own (Fritsch-Carlson), so the curve stays
        // between the two values.
        const float secant = (b.value[axis] - a.value[axis]) / span;
        const auto limit = [secant](float slope) {
            if (secant == 0.0f || slope * secant <= 0.0f) return 0.0f;
            return secant > 0.0f ? std::min(slope, 3.0f * secant) : std::max(slope, 3.0f * secant);
        };
        const float m0 = limit(auto_clamped_slope(keys, i, axis)), m1 = limit(auto_clamped_slope(keys, i + 1, axis));
        result[axis] = h00 * a.value[axis] + h10 * span * m0 + h01 * b.value[axis] + h11 * span * m1;
    }
    return result;
}

namespace {

// One play's pose at `time`, falling back to `under` for channels the clip does not move.
bool travels(const ClipPlay& p) {
    return p.track && p.track->location.size() > 1 && p.track->location.back().value != p.track->location.front().value;
}

// `offset` moves the play's locations: where a walk before it left off.
Transform play_pose(const ClipPlay& p, float time, const Transform& under, const glm::vec3& offset = glm::vec3(0.0f)) {
    const ClipTrack& track = *p.track;
    const float total = p.length * p.repeat;
    float u = std::clamp((time - p.start) * p.speed, 0.0f, total);
    float passes = 0.0f;  // whole passes done
    float local = u;
    if (p.length > 0.0f) {
        passes = std::floor(u / p.length);
        local = u - passes * p.length;
        if (u >= total - 1e-6f && passes > 0.0f && local < 1e-5f) {  // the very end of a whole number of passes
            passes -= 1.0f;
            local = p.length;
        }
    }
    Transform t = under;
    t.translation = sample(track.location, local, under.translation);
    if (passes > 0.0f && track.location.size() > 1) {
        t.translation += passes * (track.location.back().value - track.location.front().value);
    }
    if (!track.location.empty()) t.translation += offset;
    t.rotation = sample(track.rotation, local, under.rotation);
    t.scale = sample(track.scale, local, under.scale);
    return t;
}

Transform mix(const Transform& a, const Transform& b, float w) {
    if (w >= 1.0f) return b;
    if (w <= 0.0f) return a;
    Transform t = b;
    t.translation = glm::mix(a.translation, b.translation, w);
    t.scale = glm::mix(a.scale, b.scale, w);
    const glm::quat qa(glm::radians(a.rotation)), qb(glm::radians(b.rotation));
    t.rotation = glm::degrees(glm::eulerAngles(glm::slerp(qa, glm::dot(qa, qb) < 0.0f ? -qb : qb, w)));
    return t;
}

}  // namespace

Transform played_transform(const Transform& rest, const std::vector<ClipPlay>& plays, float time) {
    Transform result = rest;
    bool first = true;
    const ClipPlay* previous = nullptr;
    glm::vec3 previous_offset(0.0f);
    for (const ClipPlay& p : plays) {
        if (!p.track) continue;
        if (time < p.start) {
            if (first) result = play_pose(p, p.start, rest);  // hold the first pose
            break;
        }
        // After a play that travels (a walk), the next one carries on from where it got to instead of
        // going back to where its own keys start.
        glm::vec3 offset(0.0f);
        if (previous != nullptr && travels(*previous) && !p.track->location.empty()) {
            offset = play_pose(*previous, p.start, rest, previous_offset).translation - p.track->location.front().value;
        }
        const Transform pose = play_pose(p, time, result, offset);
        previous = &p;
        previous_offset = offset;
        const float w = p.blend > 0.0f ? std::clamp((time - p.start) / p.blend, 0.0f, 1.0f) : 1.0f;
        result = first && w < 1.0f ? mix(rest, pose, w) : mix(result, pose, w);
        first = false;
    }
    return result;
}

// Where in the clip a play is at `time`: seconds into its current pass.
float play_local_time(const ClipPlay& p, float time) {
    const float total = p.length * p.repeat;
    const float u = std::clamp((time - p.start) * p.speed, 0.0f, total);
    if (p.length <= 0.0f) return u;
    float passes = std::floor(u / p.length);
    float local = u - passes * p.length;
    if (u >= total - 1e-6f && passes > 0.0f && local < 1e-5f) local = p.length;  // the very end of the last pass
    return local;
}

float played_shape(const std::string& name, float rest, const std::vector<ClipPlay>& plays, float time) {
    float result = rest;
    bool first = true;
    for (const ClipPlay& p : plays) {
        if (!p.track) continue;
        const auto channel = p.track->shapes.find(name);
        if (channel == p.track->shapes.end() || channel->second.empty()) continue;
        if (time < p.start) {
            if (first) result = sample(channel->second, 0.0f, glm::vec3(rest)).x;  // hold the first pose
            break;
        }
        const float pose = sample(channel->second, play_local_time(p, time), glm::vec3(result)).x;
        const float w = p.blend > 0.0f ? std::clamp((time - p.start) / p.blend, 0.0f, 1.0f) : 1.0f;
        result = result + (pose - result) * w;
        first = false;
    }
    return result;
}

Transform animated_transform(const Transform& rest_pose, const Animation& animation, float time) {
    const Transform rest = animation.plays.empty() ? rest_pose : played_transform(rest_pose, animation.plays, time);
    Transform t = rest;
    t.translation = sample(animation.location, time, rest.translation);
    t.rotation = sample(animation.rotation, time, rest.rotation);
    t.scale = sample(animation.scale, time, rest.scale);
    return t;
}

}  // namespace shapeword
