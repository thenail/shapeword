#include "shapeword/core/ik.hpp"

#include <algorithm>
#include <cmath>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

namespace shapeword {

glm::mat3 turn_of(const glm::mat4& m) {
    glm::mat3 r(m);
    for (int i = 0; i < 3; ++i) {
        const float length = glm::length(r[i]);
        r[i] = length > 1e-12f ? r[i] / length : glm::vec3(0.0f);
    }
    return r;
}

glm::quat turn_between(const glm::vec3& from, const glm::vec3& to) {
    const glm::vec3 a = glm::normalize(from), b = glm::normalize(to);
    const float c = glm::dot(a, b);
    if (c > 0.999999f) return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    if (c < -0.999999f) {
        glm::vec3 axis = glm::cross(a, glm::vec3(1.0f, 0.0f, 0.0f));
        if (glm::length(axis) < 1e-3f) axis = glm::cross(a, glm::vec3(0.0f, 1.0f, 0.0f));
        return glm::angleAxis(glm::pi<float>(), glm::normalize(axis));
    }
    return glm::angleAxis(std::acos(std::clamp(c, -1.0f, 1.0f)), glm::normalize(glm::cross(a, b)));
}

glm::vec3 bone_head(const Scene& scene, const Object& bone) {
    return glm::vec3(scene.world_matrix(bone)[3]);
}

glm::vec3 bone_tail(const Scene& scene, const Object& bone) {
    return glm::vec3(scene.world_matrix(bone) * glm::vec4(bone.bone.tail, 1.0f));
}

void turn_bone(Scene& scene, Object& bone, const glm::quat& turn) {
    const glm::mat3 world = turn_of(scene.world_matrix(bone));
    const glm::mat3 parent = turn_of(scene.parent_matrix(bone));
    const glm::mat3 local = glm::transpose(parent) * glm::mat3_cast(turn) * world;
    bone.transform.rotation = transform_from_matrix(glm::mat4(local)).rotation;
}

void aim_bone(Scene& scene, Object& bone, const glm::vec3& target) {
    const glm::vec3 head = bone_head(scene, bone);
    const glm::vec3 now = bone_tail(scene, bone) - head;
    const glm::vec3 wanted = target - head;
    if (glm::length(now) < 1e-6f || glm::length(wanted) < 1e-6f) return;
    turn_bone(scene, bone, turn_between(now, wanted));
}

std::vector<Object*> bone_chain(Scene& scene, Object& tip, int length) {
    std::vector<Object*> chain;
    for (Object* b = &tip; b != nullptr && static_cast<int>(chain.size()) < length; b = scene.find(b->parent)) {
        if (b->type != ObjectType::Bone) break;
        chain.push_back(b);
    }
    return chain;
}

float reach_with_chain(Scene& work, Object& tip, int length, const glm::vec3& target, const std::optional<glm::vec3>& bend,
                       std::vector<ObjectId>* touched) {
    const std::vector<Object*> chain = bone_chain(work, tip, length);  // tip first
    if (chain.empty()) return glm::length(bone_tail(work, tip) - target);
    if (touched != nullptr) {
        for (const Object* b : chain) touched->push_back(b->id);
    }

    if (chain.size() == 1) {
        aim_bone(work, *chain[0], target);
    } else if (chain.size() == 2) {
        // Two bones (an arm, a leg): the middle joint goes where both lengths fit, bending toward
        // `bend`, or the way it already bends.
        Object& upper = *chain[1];
        Object& lower = *chain[0];
        const glm::vec3 root = bone_head(work, upper);
        const glm::vec3 joint = bone_head(work, lower);
        const float a = glm::length(joint - root);
        const float b = glm::length(bone_tail(work, lower) - joint);
        const glm::vec3 to_target = target - root;
        float d = glm::length(to_target);
        if (d < 1e-6f || a < 1e-6f || b < 1e-6f) {
            aim_bone(work, upper, target);
        } else {
            const glm::vec3 u = to_target / d;
            d = std::clamp(d, std::abs(a - b) + 1e-4f, a + b - 1e-4f);
            glm::vec3 pole = bend ? *bend : glm::vec3(0.0f);
            if (!bend) {
                // The way it bends now: the joint's offset from the root-to-tip line.
                const glm::vec3 tip_now = bone_tail(work, lower);
                const glm::vec3 line = tip_now - root;
                const float l = glm::length(line);
                if (l > 1e-6f) {
                    const glm::vec3 along = line / l;
                    pole = (joint - root) - glm::dot(joint - root, along) * along;
                }
                if (glm::length(pole) < 1e-4f * a) pole = glm::vec3(0.0f, 1.0f, 0.0f);  // straight: bend back
            }
            glm::vec3 side = pole - glm::dot(pole, u) * u;
            if (glm::length(side) < 1e-6f) {
                side = glm::cross(u, glm::vec3(1.0f, 0.0f, 0.0f));
                if (glm::length(side) < 1e-3f) side = glm::cross(u, glm::vec3(0.0f, 1.0f, 0.0f));
            }
            side = glm::normalize(side);
            const float cos_a = std::clamp((a * a + d * d - b * b) / (2.0f * a * d), -1.0f, 1.0f);
            const glm::vec3 elbow = root + a * (cos_a * u + std::sqrt(std::max(0.0f, 1.0f - cos_a * cos_a)) * side);
            // Aim the upper bone at the elbow (its tail is the lower bone's head when they join).
            const glm::vec3 upper_now = joint - root;
            turn_bone(work, upper, turn_between(upper_now, elbow - root));
            aim_bone(work, lower, target);
        }
    } else {
        // Longer chains (a spine, a tail, a tentacle): FABRIK on the joint points, which spreads the
        // bend along the chain, then each bone is aimed at its next joint from the root out.
        const std::size_t n = chain.size();
        std::vector<glm::vec3> p(n + 1);
        std::vector<float> lengths(n);
        for (std::size_t k = 0; k < n; ++k) {
            const Object& b = *chain[n - 1 - k];  // root first
            p[k] = bone_head(work, b);
            lengths[k] = glm::length(bone_tail(work, b) - p[k]);
        }
        p[n] = bone_tail(work, tip);
        const glm::vec3 root = p[0];
        float total = 0.0f;
        for (const float l : lengths) total += l;
        if (glm::length(target - root) >= total) {
            const glm::vec3 u = glm::normalize(target - root);
            for (std::size_t k = 0; k < n; ++k) p[k + 1] = p[k] + u * lengths[k];
        } else {
            if (bend && glm::length(*bend) > 1e-9f) {
                // Start bowed toward 'bend', so the chain curls that way.
                const glm::vec3 side = *bend;
                for (std::size_t k = 1; k < n; ++k) {
                    const float t = static_cast<float>(k) / static_cast<float>(n);
                    p[k] += side * (0.25f * total * std::sin(t * glm::pi<float>()) / glm::length(side));
                }
            }
            for (int pass = 0; pass < 64; ++pass) {
                p[n] = target;
                for (std::size_t k = n; k-- > 0;) {
                    const glm::vec3 d = p[k] - p[k + 1];
                    const float l = glm::length(d);
                    p[k] = p[k + 1] + (l > 1e-9f ? d / l : glm::vec3(0.0f, 0.0f, -1.0f)) * lengths[k];
                }
                p[0] = root;
                for (std::size_t k = 0; k < n; ++k) {
                    const glm::vec3 d = p[k + 1] - p[k];
                    const float l = glm::length(d);
                    p[k + 1] = p[k] + (l > 1e-9f ? d / l : glm::vec3(0.0f, 0.0f, 1.0f)) * lengths[k];
                }
                if (glm::length(p[n] - target) < 1e-5f) break;
            }
        }
        for (std::size_t k = 0; k < n; ++k) {
            Object& b = *chain[n - 1 - k];
            const glm::vec3 head = bone_head(work, b);
            const glm::vec3 now = bone_tail(work, b) - head;
            const glm::vec3 wanted = p[k + 1] - head;
            if (glm::length(now) > 1e-6f && glm::length(wanted) > 1e-6f) turn_bone(work, b, turn_between(now, wanted));
        }
    }
    return glm::length(bone_tail(work, tip) - target);
}

namespace {

int depth_of(const Scene& scene, const Object& o) {
    int depth = 0;
    for (const Object* p = scene.find(o.parent); p != nullptr && depth < 1000; p = scene.find(p->parent)) ++depth;
    return depth;
}

}  // namespace

void solve_live_ik(Scene& scene) {
    std::vector<std::pair<int, ObjectId>> goals;
    for (const Object& o : scene.objects()) {
        if (o.type == ObjectType::Bone && o.animation.ik.target != 0 && o.animation.ik.target != o.id) {
            goals.emplace_back(depth_of(scene, o) - o.animation.ik.chain, o.id);
        }
    }
    if (goals.empty()) return;
    // A chain nearer the root first (a spine before the arm that hangs from it).
    std::sort(goals.begin(), goals.end());
    for (const auto& [depth, id] : goals) {
        Object* tip = scene.find(id);
        const IkConstraint ik = tip->animation.ik;
        const Object* target = scene.find(ik.target);
        if (target == nullptr || ik.influence <= 0.0f) continue;
        const std::vector<Object*> chain = bone_chain(scene, *tip, std::clamp(ik.chain, 1, 10));
        if (chain.empty()) continue;
        const Object& top = *chain.back();
        std::optional<glm::vec3> bend;
        if (const Object* pole = scene.find(ik.pole); pole != nullptr && ik.pole != tip->id) {
            bend = glm::vec3(scene.world_matrix(*pole)[3]) - bone_head(scene, top);
        } else if (ik.bend_set) {
            bend = turn_of(scene.parent_matrix(top)) * ik.bend;
        }
        std::vector<glm::vec3> before;
        for (const Object* b : chain) before.push_back(b->transform.rotation);
        std::vector<std::pair<Object*, glm::mat3>> kept;  // with keep_rotation: the tip's child bones' world turn
        if (ik.keep_rotation) {
            for (const Object& o : scene.objects()) {
                if (o.type == ObjectType::Bone && o.parent == tip->id) kept.emplace_back(scene.find(o.id), turn_of(scene.world_matrix(o)));
            }
        }
        reach_with_chain(scene, *tip, static_cast<int>(chain.size()), glm::vec3(scene.world_matrix(*target)[3]), bend);
        if (ik.influence < 1.0f) {
            // Part way from the keyed pose to the reach, each joint turning the short way.
            for (std::size_t k = 0; k < chain.size(); ++k) {
                const glm::quat a(glm::radians(before[k])), b(glm::radians(chain[k]->transform.rotation));
                const glm::quat q = glm::slerp(a, glm::dot(a, b) < 0.0f ? -b : b, ik.influence);
                chain[k]->transform.rotation = transform_from_matrix(glm::mat4(glm::mat3_cast(q))).rotation;
            }
        }
        for (const auto& [child, world] : kept) {
            const glm::mat3 local = glm::transpose(turn_of(scene.parent_matrix(*child))) * world;
            const glm::quat a(glm::radians(child->transform.rotation)), b = glm::quat_cast(local);
            const glm::quat q = glm::slerp(a, glm::dot(a, b) < 0.0f ? -b : b, ik.influence);
            child->transform.rotation = transform_from_matrix(glm::mat4(glm::mat3_cast(q))).rotation;
        }
    }
}

std::unordered_set<ObjectId> ik_driven(const Scene& scene) {
    std::unordered_set<ObjectId> driven;
    for (const Object& o : scene.objects()) {
        if (o.type != ObjectType::Bone || o.animation.ik.target == 0) continue;
        int k = 0;
        for (const Object* b = &o; b != nullptr && b->type == ObjectType::Bone && k < std::clamp(o.animation.ik.chain, 1, 10); b = scene.find(b->parent), ++k) {
            driven.insert(b->id);
        }
    }
    return driven;
}

}  // namespace shapeword
