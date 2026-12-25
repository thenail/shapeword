#include "follow.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vector_relational.hpp>

namespace shapeword::detail {
namespace {

constexpr float kAround = 0.12f;       // room left on each side of what was built, a share of its size
constexpr float kOfScene = 0.25f;      // the view goes no closer than to this share of the whole scene, or, where that
constexpr float kOfSupport = 0.6f;     // is less, this share of what the thing stands on
constexpr float kOfItself = 4.0f;      // and this many times the thing's own size
constexpr float kTooFar = 1.7f;        // farther away than this many times the best distance is not seen well
constexpr float kPullsBack = 1.5f;     // a change to old things is not followed when that takes the view this much farther away
constexpr float kHidden = 0.5f;        // less of it seen than this: look for a better side
constexpr float kWorthTurning = 0.3f;  // and turn if that shows this much more

float length_of(const Bounds& b) {
    return b.empty ? 0.0f : glm::length(b.size());
}

std::array<glm::vec3, 8> corners_of(const Bounds& b) {
    std::array<glm::vec3, 8> out;
    for (int i = 0; i < 8; ++i) {
        out[static_cast<std::size_t>(i)] = {(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z};
    }
    return out;
}

Bounds grown(const Bounds& b, float by) {
    Bounds out = b;
    out.min -= glm::vec3(by);
    out.max += glm::vec3(by);
    return out;
}

// More than a nudge, next to the object's own size.
bool moved(const Bounds& a, const Bounds& b) {
    const glm::vec3 d = glm::max(glm::abs(a.min - b.min), glm::abs(a.max - b.max));
    return std::max({d.x, d.y, d.z}) > 1e-4f + 0.02f * std::max(length_of(a), length_of(b));
}

// An object measured once: that goes through all of its points.
struct Thing {
    const std::string* name;
    Bounds bounds;       // in the world
    Bounds local;        // its box, turned as it is
    glm::mat4 to_local;
    bool flattened;      // to nothing along an axis: no way back into its box
};

std::vector<Thing> measure(const Scene& scene) {
    std::vector<Thing> out;
    for (const Object& o : scene.objects()) {
        if (!o.visible || !o.shown_mesh()) continue;
        Thing t{&o.name, {}, o.shown_mesh()->bounds(), glm::mat4(1.0f), false};
        if (t.local.empty) continue;
        const glm::mat4 world = scene.world_matrix(o);
        for (const glm::vec3& corner : corners_of(t.local)) t.bounds.expand(glm::vec3(world * glm::vec4(corner, 1.0f)));
        t.flattened = std::abs(glm::determinant(glm::mat3(world))) < 1e-18f;
        if (!t.flattened) t.to_local = glm::inverse(world);
        out.push_back(t);
    }
    return out;
}

// Leaves out what the rest only stands on or in: a wide flat ground, a sky dome. Smallest first after this.
void drop_stage(std::vector<Thing>& things) {
    std::sort(things.begin(), things.end(), [](const Thing& a, const Thing& b) { return length_of(a.bounds) < length_of(b.bounds); });
    std::vector<Bounds> up_to(things.size());  // what each and all smaller ones take up together
    Bounds all;
    for (std::size_t i = 0; i < things.size(); ++i) {
        all.expand(things[i].bounds.min);
        all.expand(things[i].bounds.max);
        up_to[i] = all;
    }
    while (things.size() > 1) {
        const Bounds& last = things.back().bounds;
        const float size = length_of(last), rest = length_of(up_to[things.size() - 2]);
        const bool flat = last.size().z < 0.05f * size;
        if (!(rest > 0.0f) || size < rest * (flat ? 8.0f : 30.0f)) break;
        things.pop_back();
    }
}

// `slack`: how far past the edge still counts, 1 being the edge.
bool is_seen_well(const Bounds& region, const OrbitCamera& camera, float aspect, float slack = 1.0f) {
    const glm::mat4 to_view = camera.projection(aspect) * camera.view();
    for (const glm::vec3& corner : corners_of(region)) {
        const glm::vec4 p = to_view * glm::vec4(corner, 1.0f);
        if (p.w <= 0.0f || std::abs(p.x) > slack * p.w || std::abs(p.y) > slack * p.w) return false;
    }
    return true;
}

// What may stand between the camera and `region`: large next to it. Boxes stand for the objects, which is quick
// for any mesh and right for walls, roofs and screens.
std::vector<Thing> in_the_way(const std::vector<Thing>& things, const Bounds& region) {
    std::vector<Thing> out;
    for (const Thing& t : things) {
        if (t.flattened || length_of(t.bounds) < 0.4f * length_of(region)) continue;
        // What holds the middle of it (a room in one piece, or the thing itself) hides it from every side or none.
        const glm::vec3 middle(t.to_local * glm::vec4(region.center(), 1.0f));
        if (glm::all(glm::greaterThanEqual(middle, t.local.min)) && glm::all(glm::lessThanEqual(middle, t.local.max))) continue;
        out.push_back(t);
    }
    return out;
}

// How much the view shows at least around `region`. A share of the whole scene alone would keep
// it far from a cup on a table when there is a garden outside the window.
float smallest_view(const std::vector<Thing>& things, const Bounds& region, float scene_size) {
    const float size = length_of(region);
    const Bounds around = grown(region, 0.05f * size);
    float support = 0.0f;  // the smallest of what it touches that is clearly larger
    for (const Thing& t : things) {
        const float other = length_of(t.bounds);
        if (other < 2.0f * size || (support > 0.0f && other >= support)) continue;
        if (glm::any(glm::lessThan(t.bounds.max, around.min)) || glm::any(glm::greaterThan(t.bounds.min, around.max))) continue;
        support = other;
    }
    return std::min(kOfScene * scene_size, std::max(kOfItself * size, kOfSupport * support));
}

// Whether the way from `from` to just before `to` goes through the box.
bool passes(const Bounds& box, const glm::vec3& from, const glm::vec3& to) {
    const glm::vec3 along = to - from;
    float enter = 0.0f, leave = 0.98f;
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(along[axis]) < 1e-12f) {
            if (from[axis] < box.min[axis] || from[axis] > box.max[axis]) return false;
            continue;
        }
        const float a = (box.min[axis] - from[axis]) / along[axis];
        const float b = (box.max[axis] - from[axis]) / along[axis];
        enter = std::max(enter, std::min(a, b));
        leave = std::min(leave, std::max(a, b));
    }
    return enter < leave;
}

float seen_past(const std::vector<Thing>& walls, const Bounds& region, const glm::vec3& eye) {
    const glm::vec3 middle = region.center();
    std::vector<glm::vec3> points{middle};
    for (const glm::vec3& corner : corners_of(region)) points.push_back(middle + (corner - middle) * 0.7f);
    int seen = 0;
    for (const glm::vec3& point : points) {
        const bool hidden = std::any_of(walls.begin(), walls.end(), [&](const Thing& t) {
            return passes(t.local, glm::vec3(t.to_local * glm::vec4(eye, 1.0f)), glm::vec3(t.to_local * glm::vec4(point, 1.0f)));
        });
        if (!hidden) ++seen;
    }
    return static_cast<float>(seen) / static_cast<float>(points.size());
}

}  // namespace

float seen_share(const Scene& scene, const Bounds& region, const OrbitCamera& camera) {
    return region.empty ? 1.0f : seen_past(in_the_way(measure(scene), region), region, camera.eye());
}

std::optional<glm::vec3> middle_in_view(const Scene& scene, const OrbitCamera& camera, float aspect) {
    std::vector<Thing> things = measure(scene);
    drop_stage(things);
    Bounds all;
    for (const Thing& t : things) {
        all.expand(t.bounds.min);
        all.expand(t.bounds.max);
    }
    if (all.empty || !is_seen_well(all, camera, aspect, 1.25f)) return std::nullopt;
    return all.center();
}

OrbitCamera between(const OrbitCamera& from, const OrbitCamera& to, float share) {
    OrbitCamera out = to;
    out.target = glm::mix(from.target, to.target, share);
    out.distance = from.distance * std::pow(to.distance / from.distance, share);
    out.yaw = glm::mix(from.yaw, to.yaw, share);
    out.pitch = glm::mix(from.pitch, to.pitch, share);
    return out;
}

void BuildFollower::reset() {
    started_ = false;
    seen_.clear();
}

std::optional<OrbitCamera> BuildFollower::next(const Scene& scene, const OrbitCamera& now, float aspect) {
    const bool first = !std::exchange(started_, true);
    std::vector<Thing> things = measure(scene);
    const std::vector<Thing> everything = things;
    std::unordered_map<std::string, Bounds> before;
    before.swap(seen_);
    for (const Thing& t : things) seen_.emplace(*t.name, t.bounds);

    drop_stage(things);
    Bounds all, added, changed;
    for (const Thing& t : things) {
        all.expand(t.bounds.min);
        all.expand(t.bounds.max);
        const auto it = before.find(*t.name);
        const bool is_new = first || it == before.end();
        if (!is_new && !moved(it->second, t.bounds)) continue;
        Bounds& part = is_new ? added : changed;
        part.expand(t.bounds.min);
        part.expand(t.bounds.max);
    }
    // What is new comes first: a wall shifted in the same step is no reason to stand back from it.
    const Bounds built = added.empty ? changed : added;
    if (built.empty) {
        if (!first) return std::nullopt;
        OrbitCamera empty = now;
        empty.frame(built, aspect);
        return empty;
    }

    Bounds region = built;
    if (!first) {
        const float size = length_of(built);
        region = grown(built, std::max(kAround * size, (smallest_view(things, built, length_of(all)) - size) / (2.0f * std::sqrt(3.0f))));
    }
    OrbitCamera best = now;
    best.frame(region, aspect);
    const std::vector<Thing> walls = in_the_way(everything, built);
    const float straight_seen = seen_past(walls, built, best.eye());
    if (!first && is_seen_well(built, now, aspect) && now.distance < kTooFar * best.distance && seen_past(walls, built, now.eye()) >= kHidden) {
        return std::nullopt;
    }
    // Tidying up the garden while the table is being laid: the view stays at the table.
    if (added.empty && best.distance > kPullsBack * now.distance) return std::nullopt;
    if (straight_seen < kHidden) {
        // Another side, the nearest first: a farther one must show clearly more.
        const OrbitCamera straight = best;
        float needed = straight_seen + kWorthTurning;
        for (const float pitch : {straight.pitch, 0.6f, 1.0f}) {
            for (const float turn : {0.0f, 30.0f, -30.0f, 60.0f, -60.0f, 90.0f, -90.0f, 120.0f, -120.0f, 150.0f, -150.0f, 180.0f}) {
                OrbitCamera side = straight;
                side.pitch = pitch;
                side.yaw += glm::radians(turn);
                side.frame(region, aspect);
                const float seen = seen_past(walls, built, side.eye());
                if (seen < needed) continue;
                best = side;
                needed = seen + 0.25f;
            }
        }
    }
    return best;
}

}  // namespace shapeword::detail
