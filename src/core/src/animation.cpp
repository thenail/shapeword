#include "shapeword/core/animation.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>

namespace shapeword {
namespace {

constexpr float kSameTime = 0.001f;

// A channel of a clip that plays over and over: its last key leads into its first again, one pass
// `length` later and `travel` further on (a walk's step forward, a wheel's whole turn).
struct Cycle {
    float length;
    glm::vec3 travel;
};

// Slope at key i for smooth interpolation: the average of its neighbours' slopes, flattened at the
// ends and wherever the value turns around, so curves ease in and out and never overshoot. In a
// cycle the ends take their neighbours from across the seam, so a looping motion keeps its pace
// there instead of stopping at every repeat.
float auto_clamped_slope(const std::vector<Keyframe>& keys, std::size_t i, int axis, const Cycle* cycle = nullptr) {
    const std::size_t n = keys.size();
    float before_time = 0.0f, before = 0.0f, after_time = 0.0f, after = 0.0f;
    if (i > 0) {
        before_time = keys[i - 1].time;
        before = keys[i - 1].value[axis];
    } else if (cycle != nullptr && n >= 2) {
        before_time = keys[n - 2].time - cycle->length;
        before = keys[n - 2].value[axis] - cycle->travel[axis];
    } else {
        return 0.0f;
    }
    if (i + 1 < n) {
        after_time = keys[i + 1].time;
        after = keys[i + 1].value[axis];
    } else if (cycle != nullptr && n >= 2) {
        after_time = keys[1].time + cycle->length;
        after = keys[1].value[axis] + cycle->travel[axis];
    } else {
        return 0.0f;
    }
    const float here = keys[i].value[axis], here_time = keys[i].time;
    if ((here - before) * (after - here) <= 0.0f) return 0.0f;  // a peak, a valley or a hold
    if (!(here_time > before_time && after_time > here_time)) return 0.0f;
    // The mean of the slopes on either side, as Blender's automatic handles, limited to three times
    // the gentler one (Fritsch-Carlson) so the curve overshoots neither neighbor. One slope for
    // both sides: the motion keeps its speed through the key.
    const float slope_before = (here - before) / (here_time - before_time), slope_after = (after - here) / (after_time - here_time);
    const float slope = 0.5f * (slope_before + slope_after);
    const float most = 3.0f * std::min(std::abs(slope_before), std::abs(slope_after));
    return std::clamp(slope, -most, most);
}

glm::vec3 sample_keys(const std::vector<Keyframe>& keys, float time, const glm::vec3& rest, const Cycle* cycle);

// The slopes at keys i and i + 1 for the smooth segment between them, as Blender's default
// "continuous acceleration" smoothing: along a stretch of smooth keys the slopes are solved
// together so the acceleration does not jump at any key. Keys whose slope is set by themselves
// bound the stretch: the ends (flat), peaks, valleys and holds (flat), and keys next to a segment
// that is not smooth (the mean slope). A slope that would overshoot a neighbor is held at three
// times that segment's slope and the rest solved again, as Blender's automatic clamped handles.
std::pair<float, float> smooth_slopes(const std::vector<Keyframe>& keys, std::size_t i, int axis, const Cycle* cycle) {
    constexpr std::size_t kReach = 256;  // keys solved together at most on each side
    const std::size_t n = keys.size();
    const auto value = [&](std::size_t k) { return keys[k].value[axis]; };
    const auto secant = [&](std::size_t k) { return (value(k + 1) - value(k)) / (keys[k + 1].time - keys[k].time); };
    // The slope a key sets by itself, if it does.
    const auto fixed = [&](std::size_t k) -> std::optional<float> {
        if (k == 0 || k + 1 >= n) return auto_clamped_slope(keys, k, axis, cycle);
        if ((value(k) - value(k - 1)) * (value(k + 1) - value(k)) <= 0.0f) return 0.0f;
        if (keys[k - 1].interpolation != Interpolation::Smooth || keys[k].interpolation != Interpolation::Smooth) {
            return auto_clamped_slope(keys, k, axis, cycle);
        }
        if (!(keys[k].time > keys[k - 1].time && keys[k + 1].time > keys[k].time)) return 0.0f;
        return std::nullopt;
    };
    std::size_t first = i, last = i + 1;
    while (!fixed(first) && i - first < kReach) --first;
    while (!fixed(last) && last - (i + 1) < kReach) ++last;
    const std::size_t count = last - first + 1;
    std::vector<float> slope(count, 0.0f);
    std::vector<char> held(count, 0);
    for (std::size_t j = 0; j < count; ++j) {
        if (const std::optional<float> f = (j == 0 || j + 1 == count) ? std::optional<float>(fixed(first + j).value_or(auto_clamped_slope(keys, first + j, axis, cycle))) : fixed(first + j)) {
            slope[j] = *f;
            held[j] = 1;
        }
    }
    // For a free key k between segments of lengths h0, h1 and slopes d0, d1:
    //   m[k-1] / h0 + 2 m[k] (1/h0 + 1/h1) + m[k+1] / h1 = 3 (d0 / h0 + d1 / h1).
    std::vector<double> lower(count), diagonal(count), upper(count), right(count);
    for (std::size_t round = 0; round <= count; ++round) {
        for (std::size_t j = 0; j < count; ++j) {
            if (held[j]) {
                lower[j] = upper[j] = 0.0;
                diagonal[j] = 1.0;
                right[j] = slope[j];
                continue;
            }
            const std::size_t k = first + j;
            const double h0 = keys[k].time - keys[k - 1].time, h1 = keys[k + 1].time - keys[k].time;
            lower[j] = 1.0 / h0;
            upper[j] = 1.0 / h1;
            diagonal[j] = 2.0 * (1.0 / h0 + 1.0 / h1);
            right[j] = 3.0 * (secant(k - 1) / h0 + secant(k) / h1);
        }
        // Thomas' algorithm (the system is diagonally dominant).
        for (std::size_t j = 1; j < count; ++j) {
            const double w = lower[j] / diagonal[j - 1];
            diagonal[j] -= w * upper[j - 1];
            right[j] -= w * right[j - 1];
        }
        std::vector<double> m(count);
        m[count - 1] = right[count - 1] / diagonal[count - 1];
        for (std::size_t j = count - 1; j-- > 0;) m[j] = (right[j] - upper[j] * m[j + 1]) / diagonal[j];
        bool clamped = false;
        for (std::size_t j = 0; j < count; ++j) {
            if (held[j]) continue;
            const std::size_t k = first + j;
            const float d0 = secant(k - 1), d1 = secant(k);
            const float most = 3.0f * std::min(std::abs(d0), std::abs(d1));
            float s = static_cast<float>(m[j]);
            if (s * d0 < 0.0f) {
                s = 0.0f;
            } else if (std::abs(s) > most) {
                s = std::copysign(most, d0);
            } else {
                slope[j] = s;
                continue;
            }
            slope[j] = s;
            held[j] = 1;
            clamped = true;
        }
        if (!clamped) break;
    }
    return {slope[i - first], slope[i + 1 - first]};
}

// The cycle of a channel in a play that repeats, if its ends meet: keys from the start to the end
// of the clip whose last value is the first plus the travel (whole turns for rotations; the same
// for sizes; anything for locations, which a repeat carries on from where they got to).
std::optional<Cycle> cycle_of(const std::vector<Keyframe>& keys, const ClipPlay& p, int channel) {
    if (p.repeat <= 1.0f + 1e-4f || keys.size() < 2 || p.length <= 0.0f) return std::nullopt;
    if (std::abs(keys.front().time) > kSameTime || std::abs(keys.back().time - p.length) > kSameTime) return std::nullopt;
    const glm::vec3 travel = keys.back().value - keys.front().value;
    if (channel == 1) {
        for (int axis = 0; axis < 3; ++axis) {
            if (std::abs(travel[axis] - 360.0f * std::round(travel[axis] / 360.0f)) > 1e-3f) return std::nullopt;
        }
    } else if (channel == 2 && glm::length(travel) > 1e-5f) {
        return std::nullopt;
    }
    return Cycle{p.length, travel};
}

}  // namespace

const char* to_string(Interpolation interpolation) {
    switch (interpolation) {
        case Interpolation::Smooth: return "smooth";
        case Interpolation::Linear: return "linear";
        case Interpolation::Step: return "step";
        case Interpolation::EaseIn: return "ease_in";
        case Interpolation::EaseOut: return "ease_out";
        case Interpolation::EaseInOut: return "ease_in_out";
        case Interpolation::Back: return "back";
        case Interpolation::Bounce: return "bounce";
        case Interpolation::Elastic: return "elastic";
    }
    return "smooth";
}

const std::vector<Interpolation>& all_interpolations() {
    static const std::vector<Interpolation> all = {Interpolation::Smooth, Interpolation::Linear, Interpolation::Step,
                                                   Interpolation::EaseIn, Interpolation::EaseOut, Interpolation::EaseInOut,
                                                   Interpolation::Back, Interpolation::Bounce, Interpolation::Elastic};
    return all;
}

Interpolation interpolation_named(const std::string& name) {
    std::string names;
    for (const Interpolation i : all_interpolations()) {
        if (name == to_string(i)) return i;
        names += std::string(names.empty() ? "" : ", ") + to_string(i);
    }
    throw std::invalid_argument("'interpolation' must be one of " + names);
}

float eased(Interpolation interpolation, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    switch (interpolation) {
        case Interpolation::Step: return t < 1.0f ? 0.0f : 1.0f;
        case Interpolation::EaseIn: return t * t;
        case Interpolation::EaseOut: return t * (2.0f - t);
        case Interpolation::EaseInOut: return t * t * (3.0f - 2.0f * t);
        case Interpolation::Back: {
            // Penner's ease-out-back: about 10% past the key at two thirds of the way, then back.
            constexpr float c1 = 1.70158f, c3 = c1 + 1.0f;
            const float u = t - 1.0f;
            return 1.0f + c3 * u * u * u + c1 * u * u;
        }
        case Interpolation::Bounce: {
            // Penner's ease-out-bounce: falls onto the key, then bounces 3/4, 1/16 and 1/64 as high
            // (a ball losing most of its energy at each landing).
            constexpr float n = 7.5625f, d = 2.75f;
            if (t < 1.0f / d) return n * t * t;
            if (t < 2.0f / d) {
                t -= 1.5f / d;
                return n * t * t + 0.75f;
            }
            if (t < 2.5f / d) {
                t -= 2.25f / d;
                return n * t * t + 0.9375f;
            }
            t -= 2.625f / d;
            return n * t * t + 0.984375f;
        }
        case Interpolation::Elastic: {
            if (t <= 0.0f) return 0.0f;
            if (t >= 1.0f) return 1.0f;
            // Ease-out-elastic, with the tiny miss at the end taken out so it lands on the key.
            constexpr float c4 = 2.0f * 3.14159265f / 3.0f;
            const auto f = [](float x) { return std::pow(2.0f, -10.0f * x) * std::sin((x * 10.0f - 0.75f) * c4) + 1.0f; };
            return f(t) - t * (f(1.0f) - 1.0f);
        }
        case Interpolation::Linear:
        case Interpolation::Smooth: break;
    }
    return t;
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
    return sample_keys(keys, time, rest, nullptr);
}

namespace {

glm::vec3 sample_keys(const std::vector<Keyframe>& keys, float time, const glm::vec3& rest, const Cycle* cycle) {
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
    if (a.interpolation != Interpolation::Smooth) return a.value + (b.value - a.value) * eased(a.interpolation, t);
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
        const auto [s0, s1] = smooth_slopes(keys, i, axis, cycle);
        const float m0 = limit(s0), m1 = limit(s1);
        result[axis] = h00 * a.value[axis] + h10 * span * m0 + h01 * b.value[axis] + h11 * span * m1;
    }
    return result;
}

// XYZ Euler degrees from a quaternion, on the branch nearest `near` ((a, b, c) and
// (a + 180, 180 - b, c + 180) are one turn, and whole turns can be added to each angle).
glm::vec3 angles_near(const glm::quat& q, const glm::vec3& near) {
    const glm::vec3 a = glm::degrees(glm::eulerAngles(q));
    glm::vec3 best(0.0f);
    float best_distance = -1.0f;
    for (glm::vec3 c : {a, glm::vec3(a.x + 180.0f, 180.0f - a.y, a.z + 180.0f)}) {
        for (int axis = 0; axis < 3; ++axis) c[axis] += 360.0f * std::round((near[axis] - c[axis]) / 360.0f);
        const float d = glm::length(c - near);
        if (best_distance < 0.0f || d < best_distance) {
            best = c;
            best_distance = d;
        }
    }
    return best;
}

// Rotation keys sampled as Blender samples a bone's quaternion channels. Smooth keys depend on their
// neighbours, so the keys around `time` are turned (a cycle needs them all); far ones no longer
// change the curve.
glm::vec3 sample_turn(const std::vector<Keyframe>& keys, float time, const glm::vec3& rest, const Cycle* cycle, bool quaternion) {
    if (!quaternion || keys.size() < 2 || time <= keys.front().time || time >= keys.back().time) return sample_keys(keys, time, rest, cycle);
    const auto next = std::upper_bound(keys.begin(), keys.end(), time, [](float t, const Keyframe& k) { return t < k.time; });
    const std::size_t i = static_cast<std::size_t>(next - keys.begin()) - 1;
    if (keys[i].interpolation == Interpolation::Step) return keys[i].value;
    constexpr std::size_t kReach = 32;
    const std::size_t first = cycle ? 0 : (i > kReach ? i - kReach : 0), last = cycle ? keys.size() - 1 : std::min(keys.size() - 1, i + 1 + kReach);
    std::vector<Keyframe> wxy(last - first + 1), z(last - first + 1);
    glm::quat previous(1.0f, 0.0f, 0.0f, 0.0f);
    for (std::size_t k = first; k <= last; ++k) {
        glm::quat q(glm::radians(keys[k].value));
        if (k > first && glm::dot(q, previous) < 0.0f) q = -q;  // the short way from the key before
        previous = q;
        wxy[k - first] = {keys[k].time, glm::vec3(q.w, q.x, q.y), keys[k].interpolation};
        z[k - first] = {keys[k].time, glm::vec3(q.z, 0.0f, 0.0f), keys[k].interpolation};
    }
    std::optional<Cycle> parts_wxy, parts_z;
    if (cycle) {  // the quaternion parts come back to where they started (else no cycle)
        const glm::vec3 a = wxy.back().value - wxy.front().value, b = z.back().value - z.front().value;
        if (glm::length(a) + std::abs(b.x) < 1e-4f) {
            parts_wxy = Cycle{cycle->length, a};
            parts_z = Cycle{cycle->length, b};
        }
    }
    const glm::vec3 p = sample_keys(wxy, time, glm::vec3(0.0f), parts_wxy ? &*parts_wxy : nullptr);
    const float pz = sample_keys(z, time, glm::vec3(0.0f), parts_z ? &*parts_z : nullptr).x;
    glm::quat q(p.x, p.y, p.z, pz);
    const float length = glm::length(q);
    if (!(length > 1e-6f)) return sample_keys(keys, time, rest, cycle);
    return angles_near(q / length, sample_keys(keys, time, rest, cycle));
}

// One play's pose at `time`, falling back to `under` for channels the clip does not move.
bool travels(const ClipPlay& p) {
    return p.track && p.track->location.size() > 1 && p.track->location.back().value != p.track->location.front().value;
}

// `offset` moves the play's locations: where a walk before it left off.
// `overrun`: a looping play goes on past its end (while the next one fades in over it).
Transform play_pose(const ClipPlay& p, float time, const Transform& under, const glm::vec3& offset = glm::vec3(0.0f), bool overrun = false,
                    bool quaternion = false) {
    const ClipTrack& track = *p.track;
    const float total = p.length * p.repeat;
    float u = std::max((time - p.start) * p.speed, 0.0f);
    if (!(overrun && p.repeat > 1.0f + 1e-4f)) u = std::min(u, total);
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
    const std::optional<Cycle> moves = cycle_of(track.location, p, 0), turns = cycle_of(track.rotation, p, 1), sizes = cycle_of(track.scale, p, 2);
    t.translation = sample_keys(track.location, local, under.translation, moves ? &*moves : nullptr);
    if (passes > 0.0f && track.location.size() > 1) {
        t.translation += passes * (track.location.back().value - track.location.front().value);
    }
    if (!track.location.empty()) t.translation += offset;
    t.rotation = sample_turn(track.rotation, local, under.rotation, turns ? &*turns : nullptr, quaternion);
    t.scale = sample_keys(track.scale, local, under.scale, sizes ? &*sizes : nullptr);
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

Transform played_transform(const Transform& rest, const std::vector<ClipPlay>& plays, float time, bool quaternion) {
    Transform result = rest;
    bool first = true;
    const ClipPlay* previous = nullptr;
    glm::vec3 previous_offset(0.0f);
    for (std::size_t k = 0; k < plays.size(); ++k) {
        const ClipPlay& p = plays[k];
        if (!p.track) continue;
        if (time < p.start) {
            if (first) result = play_pose(p, p.start, rest, glm::vec3(0.0f), false, quaternion);  // hold the first pose
            break;
        }
        // A looping play keeps going while the next one fades in over it, instead of freezing on
        // its last frame (a walk keeps walking into a run).
        bool overrun = false;
        for (std::size_t j = k + 1; j < plays.size(); ++j) {
            if (!plays[j].track) continue;
            overrun = time >= plays[j].start && time < plays[j].start + plays[j].blend;
            break;
        }
        // After a play that travels (a walk), the next one carries on from where it got to instead of
        // going back to where its own keys start.
        glm::vec3 offset(0.0f);
        if (previous != nullptr && travels(*previous) && !p.track->location.empty()) {
            offset = play_pose(*previous, p.start, rest, previous_offset, false, quaternion).translation - p.track->location.front().value;
        }
        const Transform pose = play_pose(p, time, result, offset, overrun, quaternion);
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
        const std::optional<Cycle> cycle = cycle_of(channel->second, p, 2);
        const float pose = sample_keys(channel->second, play_local_time(p, time), glm::vec3(result), cycle ? &*cycle : nullptr).x;
        const float w = p.blend > 0.0f ? std::clamp((time - p.start) / p.blend, 0.0f, 1.0f) : 1.0f;
        result = result + (pose - result) * w;
        first = false;
    }
    return result;
}

glm::vec3 sample_rotation(const std::vector<Keyframe>& keys, float time, const glm::vec3& rest, bool quaternion) {
    return sample_turn(keys, time, rest, nullptr, quaternion);
}

Transform animated_transform(const Transform& rest_pose, const Animation& animation, float time, bool quaternion) {
    const Transform rest = animation.plays.empty() ? rest_pose : played_transform(rest_pose, animation.plays, time, quaternion);
    Transform t = rest;
    t.translation = sample(animation.location, time, rest.translation);
    t.rotation = sample_turn(animation.rotation, time, rest.rotation, nullptr, quaternion);
    t.scale = sample(animation.scale, time, rest.scale);
    return t;
}

}  // namespace shapeword
