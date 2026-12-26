#include "shapeword/ops/scene_query.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>

#include <glm/geometric.hpp>
#include <glm/vector_relational.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

namespace shapeword::ops {

namespace {

struct Collected {
    std::vector<Instance> instances;
    std::vector<ObjectId> owners;
};

Collected collect(const Scene& scene, const std::function<bool(const Object&)>& include) {
    Collected c;
    std::vector<std::size_t> chosen;
    for (std::size_t i = 0; i < scene.objects().size(); ++i) {
        const Object& o = scene.objects()[i];
        const std::shared_ptr<const Mesh>& mesh = o.shown_mesh();
        if (o.type != ObjectType::Mesh || !o.visible || !mesh || mesh->indices.size() < 3) continue;
        if (include && !include(o)) continue;
        chosen.push_back(i);
    }
    // Often only one support of many objects is asked for: then the others' placements are not needed.
    const bool few = chosen.size() <= 8;
    const std::vector<glm::mat4> world = few ? std::vector<glm::mat4>{} : scene.world_matrices();
    for (const std::size_t i : chosen) {
        const Object& o = scene.objects()[i];
        c.instances.push_back({o.shown_mesh(), few ? scene.world_matrix(o) : world[i]});
        c.owners.push_back(o.id);
    }
    return c;
}

}  // namespace

SceneGeometry::SceneGeometry(const Scene& scene, const std::function<bool(const Object&)>& include) : bvh_({}) {
    Collected c = collect(scene, include);
    bvh_ = InstancedBvh(std::move(c.instances));
    owners_ = std::move(c.owners);
    std::size_t total = 0;
    for (std::uint32_t i = 0; i < bvh_.instance_count(); ++i) {
        first_triangle_.push_back(total);
        total += bvh_.instance(i).mesh->indices.size() / 3;
    }
}

std::pair<std::uint32_t, std::uint32_t> SceneGeometry::locate(std::size_t t) const {
    const auto it = std::upper_bound(first_triangle_.begin(), first_triangle_.end(), t);
    const auto instance = static_cast<std::uint32_t>(it - first_triangle_.begin() - 1);
    return {instance, static_cast<std::uint32_t>(t - first_triangle_[instance])};
}

std::array<glm::vec3, 3> SceneGeometry::corners(std::size_t t) const {
    const auto [instance, triangle] = locate(t);
    return bvh_.corners(instance, triangle);
}

ObjectId SceneGeometry::object_of(std::size_t t) const {
    return owners_[locate(t).first];
}

std::vector<glm::vec3> SceneGeometry::points() const {
    std::vector<glm::vec3> result;
    for (std::uint32_t i = 0; i < bvh_.instance_count(); ++i) {
        const Instance& instance = bvh_.instance(i);
        for (const glm::vec3& p : instance.mesh->positions) result.emplace_back(instance.world * glm::vec4(p, 1.0f));
    }
    return result;
}

std::vector<glm::vec3> SceneGeometry::points_in(const Bounds& box, std::vector<ObjectId>* owners) const {
    std::vector<glm::vec3> result;
    if (owners != nullptr) owners->clear();
    if (box.empty) return result;
    for (std::uint32_t i = 0; i < bvh_.instance_count(); ++i) {
        const Bounds b = bvh_.instance_bounds(i);
        if (glm::any(glm::lessThan(b.max, box.min)) || glm::any(glm::greaterThan(b.min, box.max))) continue;
        const Instance& instance = bvh_.instance(i);
        for (const glm::vec3& p : instance.mesh->positions) {
            const glm::vec3 w(instance.world * glm::vec4(p, 1.0f));
            if (glm::all(glm::greaterThanEqual(w, box.min)) && glm::all(glm::lessThanEqual(w, box.max))) {
                result.push_back(w);
                if (owners != nullptr) owners->push_back(owners_[i]);
            }
        }
    }
    return result;
}

std::optional<SceneHit> SceneGeometry::cast(const glm::vec3& origin, const glm::vec3& direction, float max_distance,
                                            bool front_only) const {
    const glm::vec3 d = glm::normalize(direction);
    float travelled = 0.0f;
    glm::vec3 from = origin;
    for (int pass = 0; pass < 256; ++pass) {
        InstanceHit hit;
        if (!bvh_.intersect({from, d, max_distance - travelled}, hit)) return std::nullopt;
        const std::array<glm::vec3, 3> c = bvh_.corners(hit.instance, hit.triangle);
        glm::vec3 n = glm::cross(c[1] - c[0], c[2] - c[0]);
        n = glm::length(n) > 0.0f ? glm::normalize(n) : -d;
        const bool front = glm::dot(n, d) < 0.0f;
        if (front || !front_only) {
            SceneHit result;
            result.object = owners_[hit.instance];
            result.point = from + d * hit.t;
            result.normal = n;
            result.distance = travelled + hit.t;
            result.front = front;
            return result;
        }
        // Met from behind: step through it.
        const float step = hit.t + 1e-5f * (1.0f + std::abs(hit.t) + glm::length(from));
        from += d * step;
        travelled += step;
        if (travelled >= max_distance) return std::nullopt;
    }
    return std::nullopt;
}

ObjectId family_of(const Scene& scene, const Object& object) {
    const Object* o = &object;
    if (!object.skin.bones.empty()) {  // the skeleton it is bent by
        if (const Object* bone = scene.find(object.skin.bones.front())) o = bone;
    }
    for (int depth = 0; depth < 64 && o->parent != 0; ++depth) {
        const Object* up = scene.find(o->parent);
        if (up == nullptr || (up->type != ObjectType::Bone && (up->type != ObjectType::Mesh || !up->mesh))) break;  // stop at a group
        o = up;
    }
    return o->id;
}

std::vector<ObjectId> with_descendants(const Scene& scene, ObjectId id) {
    std::vector<ObjectId> result{id};
    for (std::size_t i = 0; i < result.size(); ++i) {
        for (const ObjectId child : scene.children(result[i])) result.push_back(child);
    }
    return result;
}

std::vector<ObjectId> moving_objects(const Scene& scene, float start, float duration, const std::function<bool(const Object&)>& include) {
    std::set<ObjectId> moving;
    const SceneGeometry first(posed(scene, start), include);
    for (int k = 1; k <= 8; ++k) {
        const SceneGeometry then(posed(scene, start + duration * static_cast<float>(k) / 8.0f), include);
        if (then.triangle_count() != first.triangle_count()) continue;  // something shown or hidden on the way
        for (std::size_t t = 0; t < first.triangle_count(); ++t) {
            if (moving.count(first.object_of(t)) != 0) continue;
            const std::array<glm::vec3, 3> a = first.corners(t), b = then.corners(t);
            for (std::size_t c = 0; c < 3; ++c) {
                if (glm::length(a[c] - b[c]) > 1e-5f) {
                    moving.insert(first.object_of(t));
                    break;
                }
            }
        }
    }
    return {moving.begin(), moving.end()};
}

MovingSurface moving_surface(const Scene& scene, float start, const std::vector<ObjectId>& objects) {
    const std::set<ObjectId> ids(objects.begin(), objects.end());
    const auto include = [ids](const Object& o) { return ids.count(o.id) != 0; };
    // It is posed many times over: shapes nobody asks for are not bent each time. One that is looked at
    // keeps its shape, as trackers look at its middle.
    auto stage = std::make_shared<Scene>(scene);
    std::set<ObjectId> watched;
    for (const Object& o : scene.objects()) watched.insert(o.animation.track);
    for (Object& o : stage->objects_for_update()) {
        if (ids.count(o.id) != 0 || watched.count(o.id) != 0) continue;
        o.shapes.reset();
        o.shape_values.clear();
        o.skin = Skin{};
    }
    // Every corner at a time; nothing is searched in it, so no search tree is made.
    const auto corners = [stage, start, include](float time, std::vector<glm::vec3>& out) {
        out.clear();
        for (const Instance& in : collect(posed(*stage, start + time), include).instances) {
            std::vector<glm::vec3> points;
            points.reserve(in.mesh->positions.size());
            for (const glm::vec3& p : in.mesh->positions) points.emplace_back(in.world * glm::vec4(p, 1.0f));
            const std::size_t count = in.mesh->indices.size() / 3 * 3;
            out.reserve(out.size() + count);
            for (std::size_t i = 0; i < count; ++i) out.push_back(points[in.mesh->indices[i]]);
        }
    };
    auto at_start = std::make_shared<std::vector<glm::vec3>>();
    corners(0.0f, *at_start);
    MovingSurface surface;
    surface.triangle_count = at_start->size() / 3;
    surface.corners_at = [corners, at_start](float time, std::vector<glm::vec3>& out) {
        corners(time, out);
        if (out.size() != at_start->size()) out = *at_start;
    };
    surface.ends_at = std::max(scene.animation_end() - start, 0.0f);
    return surface;
}

}  // namespace shapeword::ops
