#include "shapeword/ops/explode.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>

#include "shapeword/ops/scene_query.hpp"

namespace shapeword::ops {
namespace {

bool is_part(const Object& o) { return o.type == ObjectType::Mesh && o.visible && o.shown_mesh() && !o.skin.bound(); }

}  // namespace

std::vector<ObjectId> model_parts(const Scene& scene, ObjectId id) {
    const Object* top = scene.find(id);
    if (top == nullptr) return {};
    for (std::size_t i = 0; top->parent != 0 && i < scene.objects().size(); ++i) {
        const Object* up = scene.find(top->parent);
        if (up == nullptr) break;
        top = up;
    }
    std::vector<ObjectId> parts;
    for (const ObjectId member : with_descendants(scene, top->id)) {
        if (const Object* o = scene.find(member); o != nullptr && is_part(*o)) parts.push_back(member);
    }
    if (parts.size() < 2 && !top->collection.empty()) {
        parts.clear();
        for (const Object& o : scene.objects()) {
            if (o.collection == top->collection && is_part(o)) parts.push_back(o.id);
        }
    }
    return parts;
}

std::vector<PartOffset> explode(const Scene& scene, const std::vector<ObjectId>& parts, float distance) {
    struct Part {
        ObjectId id = 0;
        glm::vec3 middle{0.0f};
        float bottom = 0.0f;
        float height = 0.0f;
        float size = 0.0f;
        glm::vec3 offset{0.0f};
    };
    std::vector<Part> list;
    Bounds all;
    for (const ObjectId id : parts) {
        const Object* o = scene.find(id);
        if (o == nullptr) continue;
        const Bounds b = scene.world_bounds(*o);
        if (b.empty) continue;
        all.expand(b.min);
        all.expand(b.max);
        const glm::vec3 s = b.size();
        list.push_back({id, b.center(), b.min.z, s.z, glm::length(s), {}});
    }
    if (list.empty()) return {};
    const float close = 0.02f * std::max(glm::length(all.size()), 1e-6f);
    for (Part& p : list) p.offset = (p.middle - all.center()) * distance;

    // Those around one middle would stay inside each other: the largest stays, the next go above it.
    std::stable_sort(list.begin(), list.end(), [](const Part& a, const Part& b) { return a.size > b.size; });
    struct Stack {
        glm::vec3 middle;
        float top;  // how far above `middle` the stack reaches
    };
    std::vector<Stack> stacks;
    for (Part& p : list) {
        const auto same = std::find_if(stacks.begin(), stacks.end(), [&](const Stack& s) { return glm::length(s.middle - p.middle) < close; });
        if (same == stacks.end()) {
            if (stacks.size() < 2000) stacks.push_back({p.middle, 0.5f * p.height});
            continue;
        }
        const float gap = 0.15f * p.height + close;
        const float lift = same->top + gap + 0.5f * p.height;
        p.offset.z += lift * distance;
        same->top = lift + 0.5f * p.height;
    }
    // All of it up or down until the lowest part is as low as the model was: on the ground, not in it.
    float lowest = 1e30f;
    for (const Part& p : list) lowest = std::min(lowest, p.bottom + p.offset.z);
    for (Part& p : list) p.offset.z += all.min.z - lowest;
    std::vector<PartOffset> out;
    for (const Part& p : list) out.push_back({p.id, p.offset});
    return out;
}

void move_parts(Scene& scene, const std::vector<PartOffset>& offsets, float amount) {
    std::unordered_map<ObjectId, glm::vec3> by;
    for (const PartOffset& p : offsets) by[p.object] = p.offset * amount;
    // The parts only shift, so the way from the world into each parent's space stays what it is now.
    std::vector<std::pair<ObjectId, glm::vec3>> moves;
    for (const PartOffset& p : offsets) {
        const Object* o = scene.find(p.object);
        if (o == nullptr) continue;
        glm::vec3 shift = by[p.object];
        std::size_t steps = 0;
        for (const Object* up = o->parent != 0 ? scene.find(o->parent) : nullptr; up != nullptr && steps < scene.objects().size(); ++steps) {
            if (const auto carried = by.find(up->id); carried != by.end()) {
                shift -= carried->second;
                break;
            }
            up = up->parent != 0 ? scene.find(up->parent) : nullptr;
        }
        const glm::mat3 parent(scene.parent_matrix(*o));
        if (!(std::abs(glm::determinant(parent)) > 1e-18f)) continue;  // flattened: it has no way to go
        moves.emplace_back(p.object, glm::inverse(parent) * shift);
    }
    for (const auto& [id, shift] : moves) scene.find(id)->transform.translation += shift;
}

}  // namespace shapeword::ops
