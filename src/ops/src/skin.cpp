#include "shapeword/ops/skin.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>
#include <thread>

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

#include "shapeword/core/cores.hpp"
#include "shapeword/ops/bvh.hpp"

namespace shapeword::ops {
namespace {

glm::vec3 closest_on_segment(const glm::vec3& p, const BoneSegment& s) {
    const glm::vec3 d = s.tail - s.head;
    const float length2 = glm::dot(d, d);
    if (length2 <= 0.0f) return s.head;
    const float t = std::clamp(glm::dot(p - s.head, d) / length2, 0.0f, 1.0f);
    return s.head + t * d;
}

// Runs body(begin, end) over 0..count on all cores.
template <class Body>
void in_parallel(std::size_t count, const Body& body) {
    const unsigned cores = usable_cores();
    const std::size_t chunks = std::min<std::size_t>(cores, std::max<std::size_t>(1, count / 512));
    if (chunks <= 1) {
        body(std::size_t{0}, count);
        return;
    }
    std::vector<std::thread> pool;
    const std::size_t step = (count + chunks - 1) / chunks;
    for (std::size_t c = 1; c < chunks; ++c) {
        const std::size_t begin = c * step, end = std::min(count, begin + step);
        if (begin < end) pool.emplace_back([&body, begin, end] { body(begin, end); });
    }
    body(std::size_t{0}, std::min(count, step));
    for (std::thread& t : pool) t.join();
}

}  // namespace

SkinWeights automatic_weights(const std::shared_ptr<const Mesh>& mesh, const std::vector<BoneSegment>& bones,
                              const glm::mat4& to_world) {
    SkinWeights result;
    result.base = mesh;
    if (!mesh || bones.empty()) return result;
    const std::size_t n = mesh->positions.size();
    result.joints.assign(n, {0, 0, 0, 0});
    result.weights.assign(n, glm::vec4(0.0f));
    const std::shared_ptr<const Bvh> bvh = mesh->indices.size() >= 3 ? mesh_bvh(mesh) : nullptr;
    const glm::mat4 to_mesh = glm::inverse(to_world);
    Bounds bounds;
    for (const glm::vec3& p : mesh->positions) bounds.expand(glm::vec3(to_world * glm::vec4(p, 1.0f)));
    const float size = bounds.empty ? 1.0f : std::max(glm::length(bounds.size()), 1e-6f);
    const float eps = 1e-4f * size;
    const Bounds local = mesh->bounds();
    const float local_eps = 1e-4f * (local.empty ? 1.0f : std::max(glm::length(local.size()), 1e-6f));
    // A bone's pull falls off with how much farther it is than the nearest bone, relative to that
    // distance: exp(-7 (d - nearest) / nearest). At a joint of a limb of radius r the far bone pulls
    // half as much right at the joint, a fifth as much half a radius away and nothing past one
    // radius: about as narrow a blend as Blender's bone heat (a 90 degree bend moves the surface one
    // radius from the joint 1.5 cm in both). Bones more than this many times as far as the nearest
    // are left out.
    constexpr float kReach = 3.0f;
    constexpr float kFalloff = 7.0f;

    in_parallel(n, [&](std::size_t begin, std::size_t end) {
        struct Candidate {
            float distance;
            std::uint16_t bone;
            glm::vec3 closest;
        };
        std::vector<Candidate> candidates;
        candidates.reserve(bones.size());
        for (std::size_t i = begin; i < end; ++i) {
            const glm::vec3 local_p = mesh->positions[i];
            const glm::vec3 p(to_world * glm::vec4(local_p, 1.0f));
            candidates.clear();
            float nearest = 1e30f;
            for (std::size_t j = 0; j < bones.size(); ++j) {
                const glm::vec3 c = closest_on_segment(p, bones[j]);
                const float d = glm::length(c - p);
                candidates.push_back({d, static_cast<std::uint16_t>(j), c});
                nearest = std::min(nearest, d);
            }
            std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
                return a.distance < b.distance || (a.distance == b.distance && a.bone < b.bone);
            });
            std::array<std::uint16_t, 4> joint{0, 0, 0, 0};
            glm::vec4 weight(0.0f);
            int kept = 0;
            for (const Candidate& c : candidates) {
                if (kept == 4 || c.distance > kReach * nearest + eps) break;
                bool visible = true;
                if (bvh && c.distance > 4.0f * eps) {
                    // Crossing the surface is the same in the mesh's own space, where its triangles are.
                    const glm::vec3 to(to_mesh * glm::vec4(c.closest, 1.0f));
                    const float length = glm::length(to - local_p);
                    if (length > 4.0f * local_eps) {
                        const glm::vec3 direction = (to - local_p) / length;
                        visible = !bvh->occluded(Ray{local_p + direction * (2.0f * local_eps), direction, length - 4.0f * local_eps});
                    }
                }
                if (!visible) continue;
                // Relative to the nearest, so the numbers stay in range for tiny and huge meshes.
                const float d = (c.distance - nearest) / std::max(nearest, eps);  // 0 for the nearest
                joint[static_cast<std::size_t>(kept)] = c.bone;
                weight[kept] = std::exp(-kFalloff * d);
                ++kept;
            }
            if (kept == 0) {  // no bone in sight: the nearest one
                joint[0] = candidates.front().bone;
                weight[0] = 1.0f;
                kept = 1;
            }
            float total = weight.x + weight.y + weight.z + weight.w;
            // Drop the smallest shares, which only blur the bend.
            for (int k = 1; k < 4; ++k) {
                if (weight[k] < 0.02f * total) weight[k] = 0.0f;
            }
            total = weight.x + weight.y + weight.z + weight.w;
            result.joints[i] = joint;
            result.weights[i] = weight / total;
        }
    });
    return result;
}

std::vector<BoneSegment> bound_segments(const Scene& scene, const Object& object) {
    std::vector<BoneSegment> segments;
    for (std::size_t j = 0; j < object.skin.bones.size(); ++j) {
        const Object* bone = scene.find(object.skin.bones[j]);
        const glm::vec3 tail = bone ? bone->bone.tail : glm::vec3(0.0f);
        const glm::mat4 m = j < object.skin.bind_bones.size() ? object.skin.bind_bones[j] : glm::mat4(1.0f);
        segments.push_back({glm::vec3(m * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)), glm::vec3(m * glm::vec4(tail, 1.0f))});
    }
    return segments;
}

std::string skin_key(const Scene& scene, const Object& object) {
    std::ostringstream key;
    key.precision(9);
    const glm::mat4& m = object.skin.bind_mesh;
    for (int c = 0; c < 4; ++c) key << m[c][0] << ',' << m[c][1] << ',' << m[c][2] << ',' << m[c][3] << ';';
    for (const BoneSegment& s : bound_segments(scene, object)) {
        key << s.head.x << ',' << s.head.y << ',' << s.head.z << ';' << s.tail.x << ',' << s.tail.y << ',' << s.tail.z << '|';
    }
    return key.str();
}

void update_skin_weights(Scene& scene) {
    for (Object& o : scene.objects_for_update()) {
        if (!o.skin.bound()) continue;
        o.skin.error.clear();
        const std::shared_ptr<const Mesh>& base = o.unskinned_mesh();
        if (!base) {
            o.skin.error = "the object has no geometry";
            o.skin.weights.reset();
            continue;
        }
        for (const ObjectId id : o.skin.bones) {
            const Object* bone = scene.find(id);
            if (bone == nullptr || bone->type != ObjectType::Bone) {
                o.skin.error = "one of its bones no longer exists";
                break;
            }
        }
        if (!o.skin.error.empty()) {
            o.skin.weights.reset();
            continue;
        }
        const int smooth = std::clamp(o.skin.smooth, 0, 20);
        const bool given = o.skin.given && o.skin.given->base == base;
        if (given && smooth == 0) {
            o.skin.weights = o.skin.given;
            continue;
        }
        const std::string key = (given ? std::string("given") : skin_key(scene, o)) + "|smooth " + std::to_string(smooth);
        if (o.skin.weights && o.skin.weights->base == base && o.skin.weights->key == key) continue;
        SkinWeights weights = given ? *o.skin.given : automatic_weights(base, bound_segments(scene, o), o.skin.bind_mesh);
        if (smooth > 0) weights = smoothed_weights(weights, *base, smooth);
        weights.base = base;
        weights.key = key;
        o.skin.weights = std::make_shared<const SkinWeights>(std::move(weights));
    }
}

}  // namespace shapeword::ops
