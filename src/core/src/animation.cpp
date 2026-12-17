#include "shapeword/core/animation.hpp"

#include <algorithm>
#include <cmath>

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
    if (has_path()) end = std::max(end, path.end);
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

Transform animated_transform(const Transform& rest, const Animation& animation, float time) {
    Transform t = rest;
    t.translation = sample(animation.location, time, rest.translation);
    t.rotation = sample(animation.rotation, time, rest.rotation);
    t.scale = sample(animation.scale, time, rest.scale);
    return t;
}

}  // namespace shapeword
