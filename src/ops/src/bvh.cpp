#include "shapeword/ops/bvh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>

#include "shapeword/core/sse.hpp"  // SSE2, part of every x64 processor (NEON on ARM)
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

namespace shapeword::ops {
namespace {

constexpr int kBins = 16;
constexpr std::uint32_t kLeafSize = 4;
constexpr int kMaxDepth = 64;
// Meshes up to this size that are placed once are copied into the world index.
constexpr std::size_t kCopyIntoWorldTriangles = 20000;

struct Box {
    glm::vec3 min{std::numeric_limits<float>::max()};
    glm::vec3 max{-std::numeric_limits<float>::max()};
    void expand(const glm::vec3& p) {
        min = glm::min(min, p);
        max = glm::max(max, p);
    }
    void expand(const Box& b) {
        min = glm::min(min, b.min);
        max = glm::max(max, b.max);
    }
    float area() const {
        const glm::vec3 d = max - min;
        return d.x < 0.0f ? 0.0f : 2.0f * (d.x * d.y + d.y * d.z + d.z * d.x);
    }
};

// A ray prepared for box tests.
struct BoxRay {
    glm::vec3 origin, inverse;
    explicit BoxRay(const Ray& ray)
        : origin(ray.origin), inverse(1.0f / ray.direction.x, 1.0f / ray.direction.y, 1.0f / ray.direction.z) {}
    // Whether the ray meets the box before `t_max`, and where it enters.
    bool hits(const glm::vec3& min, const glm::vec3& max, float t_max, float& enter) const {
        const glm::vec3 t0 = (min - origin) * inverse;
        const glm::vec3 t1 = (max - origin) * inverse;
        const glm::vec3 near = glm::min(t0, t1), far = glm::max(t0, t1);
        enter = std::max(std::max(near.x, near.y), std::max(near.z, 0.0f));
        const float leave = std::min(std::min(far.x, far.y), std::min(far.z, t_max));
        return enter <= leave;  // false for NaN from 0 * inf too
    }
};

// Depth-first walk of a tree whose inner nodes store the left child right after themselves and the
// index of the right one in `first`: the nearer child first, and a waiting child is skipped once
// something closer has been hit. `leaf(node, t_max)` tests a leaf; it returns true to stop at once
// (any-hit queries) and lowers t_max when it finds a closer hit.
template <typename Node, typename Leaf>
void walk(const std::vector<Node>& nodes, const BoxRay& ray, float& t_max, Leaf&& leaf) {
    if (nodes.empty()) return;
    float enter = 0.0f;
    if (!ray.hits(nodes[0].min, nodes[0].max, t_max, enter)) return;
    struct Waiting {
        std::uint32_t node;
        float enter;
    };
    Waiting stack[kMaxDepth + 8];
    int top = 0;
    std::uint32_t current = 0;
    for (;;) {
        const Node& node = nodes[current];
        if (node.count > 0) {
            if (leaf(node, t_max)) return;
        } else {
            const std::uint32_t left = current + 1, right = node.first;
            float enter_left = 0.0f, enter_right = 0.0f;
            const bool hit_left = ray.hits(nodes[left].min, nodes[left].max, t_max, enter_left);
            const bool hit_right = ray.hits(nodes[right].min, nodes[right].max, t_max, enter_right);
            if (hit_left && hit_right) {
                const bool left_first = enter_left <= enter_right;
                if (top < kMaxDepth + 8) {
                    stack[top++] = left_first ? Waiting{right, enter_right} : Waiting{left, enter_left};
                }
                current = left_first ? left : right;
                continue;
            }
            if (hit_left || hit_right) {
                current = hit_left ? left : right;
                continue;
            }
        }
        // Next waiting node that is still nearer than the closest hit.
        bool found = false;
        while (top > 0) {
            const Waiting w = stack[--top];
            if (w.enter <= t_max) {
                current = w.node;
                found = true;
                break;
            }
        }
        if (!found) return;
    }
}

}  // namespace

Bvh::Bvh(std::vector<glm::vec3> positions) : positions_(std::move(positions)) {
    const auto count = static_cast<std::uint32_t>(positions_.size() / 3);
    order_.resize(count);
    centers_.resize(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        order_[i] = i;
        centers_[i] = (positions_[3 * i] + positions_[3 * i + 1] + positions_[3 * i + 2]) / 3.0f;
    }
    nodes_.reserve(count > 0 ? 2 * count / kLeafSize + 1 : 1);
    build(0, count, 0);
    centers_.clear();
    centers_.shrink_to_fit();
    tris_.reserve(count);
    for (const std::uint32_t t : order_) {
        const glm::vec3& a = positions_[3 * static_cast<std::size_t>(t)];
        tris_.push_back({a, positions_[3 * static_cast<std::size_t>(t) + 1] - a, positions_[3 * static_cast<std::size_t>(t) + 2] - a, t});
    }
    if (count > 0) {
        min_ = nodes_[0].min;
        max_ = nodes_[0].max;
        wide_.reserve(nodes_.size() / 2 + 1);
        widen(0);
    }
    order_.clear();
    order_.shrink_to_fit();
    nodes_.clear();
    nodes_.shrink_to_fit();
}

// Turns the binary subtree at `node` into a wide node: its children are the up to four subtrees
// left after opening the largest inner nodes below it.
std::uint32_t Bvh::widen(std::uint32_t node) {
    const auto index = static_cast<std::uint32_t>(wide_.size());
    wide_.push_back({});
    std::uint32_t parts[4];
    int n = 0;
    if (nodes_[node].count > 0) {
        parts[n++] = node;  // a single leaf (a tree of at most a few triangles)
    } else {
        parts[n++] = node + 1;
        parts[n++] = nodes_[node].first;
    }
    while (n < 4) {
        int open = -1;
        float largest = -1.0f;
        for (int i = 0; i < n; ++i) {
            const Node& c = nodes_[parts[i]];
            if (c.count > 0) continue;
            Box b;
            b.min = c.min;
            b.max = c.max;
            if (b.area() > largest) {
                largest = b.area();
                open = i;
            }
        }
        if (open < 0) break;
        const std::uint32_t inner = parts[open];
        parts[open] = inner + 1;
        parts[n++] = nodes_[inner].first;
    }
    Wide w{};
    for (int i = 0; i < 4; ++i) {
        if (i >= n) {
            w.min_x[i] = w.min_y[i] = w.min_z[i] = 1.0f;
            w.max_x[i] = w.max_y[i] = w.max_z[i] = -1.0f;
            w.count[i] = kEmpty;
            continue;
        }
        const Node& c = nodes_[parts[i]];
        w.min_x[i] = c.min.x;
        w.min_y[i] = c.min.y;
        w.min_z[i] = c.min.z;
        w.max_x[i] = c.max.x;
        w.max_y[i] = c.max.y;
        w.max_z[i] = c.max.z;
        if (c.count > 0) {
            w.child[i] = c.first;
            w.count[i] = c.count;
        } else {
            w.child[i] = widen(parts[i]);  // may grow wide_: w is a copy, stored below
            w.count[i] = 0;
        }
    }
    wide_[index] = w;
    return index;
}

// Builds the subtree over order_[begin, end) and returns its node index. The left child is
// stored right after its parent; the parent keeps the index of the right child.
std::uint32_t Bvh::build(std::uint32_t begin, std::uint32_t end, int depth) {
    const auto index = static_cast<std::uint32_t>(nodes_.size());
    nodes_.push_back({});
    Box bounds, centroid_bounds;
    for (std::uint32_t i = begin; i < end; ++i) {
        const std::uint32_t t = order_[i];
        for (int k = 0; k < 3; ++k) bounds.expand(positions_[3 * t + k]);
        centroid_bounds.expand(centers_[t]);
    }
    const std::uint32_t count = end - begin;
    const auto make_leaf = [&] {
        nodes_[index] = {bounds.min, bounds.max, begin, count};
        return index;
    };
    if (count == 0) {
        // Empty: an inverted box no ray enters. Only the root of an empty scene can be empty.
        nodes_[index] = {glm::vec3(1.0f), glm::vec3(-1.0f), 0, 0};
        return index;
    }
    if (count <= kLeafSize || depth >= kMaxDepth) return make_leaf();

    // Binned surface area heuristic: pick the axis and split that minimizes the expected cost.
    const glm::vec3 extent = centroid_bounds.max - centroid_bounds.min;
    int best_axis = -1;
    int best_split = 0;
    float best_cost = std::numeric_limits<float>::max();
    for (int axis = 0; axis < 3; ++axis) {
        if (extent[axis] <= 1e-12f) continue;
        std::array<Box, kBins> bin_box;
        std::array<std::uint32_t, kBins> bin_count{};
        const float scale = kBins / extent[axis];
        for (std::uint32_t i = begin; i < end; ++i) {
            const std::uint32_t t = order_[i];
            const int b = std::min(kBins - 1, static_cast<int>((centers_[t][axis] - centroid_bounds.min[axis]) * scale));
            ++bin_count[b];
            for (int k = 0; k < 3; ++k) bin_box[b].expand(positions_[3 * t + k]);
        }
        std::array<float, kBins> left_cost{};
        Box left;
        std::uint32_t left_count = 0;
        for (int b = 0; b < kBins - 1; ++b) {
            left.expand(bin_box[b]);
            left_count += bin_count[b];
            left_cost[b] = left_count == 0 ? 0.0f : left.area() * static_cast<float>(left_count);
        }
        Box right;
        std::uint32_t right_count = 0;
        for (int b = kBins - 1; b > 0; --b) {
            right.expand(bin_box[b]);
            right_count += bin_count[b];
            const float cost = left_cost[b - 1] + (right_count == 0 ? 0.0f : right.area() * static_cast<float>(right_count));
            if (cost < best_cost && right_count > 0 && right_count < count) {
                best_cost = cost;
                best_axis = axis;
                best_split = b;
            }
        }
    }
    if (count <= 16 && (best_axis < 0 || best_cost >= bounds.area() * static_cast<float>(count))) return make_leaf();
    std::uint32_t mid = begin;
    if (best_axis >= 0) {
        const float scale = kBins / extent[best_axis];
        const auto it = std::partition(order_.begin() + begin, order_.begin() + end, [&](std::uint32_t t) {
            return std::min(kBins - 1, static_cast<int>((centers_[t][best_axis] - centroid_bounds.min[best_axis]) * scale)) <
                   best_split;
        });
        mid = static_cast<std::uint32_t>(it - order_.begin());
    }
    if (mid == begin || mid == end) {
        // Everything landed on one side (identical centers): split in the middle instead.
        mid = begin + count / 2;
    }
    build(begin, mid, depth + 1);
    const std::uint32_t right = build(mid, end, depth + 1);
    nodes_[index] = {bounds.min, bounds.max, right, 0};
    return index;
}

template <bool AnyHit>
bool Bvh::traverse(const Ray& ray, Hit* hit, const HitFilter* filter) const {
    if (tris_.empty()) return false;
    // Directions along an axis get a huge, finite inverse instead of infinity, so no box test
    // makes 0 * inf.
    const auto inverse = [](float d) { return 1.0f / (std::abs(d) > 1e-30f ? d : (d < 0.0f ? -1e-30f : 1e-30f)); };
    const __m128 ox = _mm_set1_ps(ray.origin.x), oy = _mm_set1_ps(ray.origin.y), oz = _mm_set1_ps(ray.origin.z);
    const __m128 ix = _mm_set1_ps(inverse(ray.direction.x)), iy = _mm_set1_ps(inverse(ray.direction.y)),
                 iz = _mm_set1_ps(inverse(ray.direction.z));
    const __m128 zero = _mm_setzero_ps();
    float t_max = ray.t_max;
    bool found = false;

    // Waiting children, nearest on top: nodes, or leaves (count > 0).
    struct Waiting {
        std::uint32_t child;
        std::uint32_t count;
        float enter;
    };
    Waiting stack[4 * kMaxDepth + 8];
    int top = 0;
    stack[top++] = {0, 0, 0.0f};
    while (top > 0) {
        const Waiting w = stack[--top];
        if (w.enter > t_max) continue;
        if (w.count > 0) {
            for (std::uint32_t i = w.child; i < w.child + w.count; ++i) {
                const Triangle& tri = tris_[i];
                const glm::vec3 p = glm::cross(ray.direction, tri.e2);
                const float det = glm::dot(tri.e1, p);
                if (std::abs(det) < 1e-20f) continue;
                const float inv_det = 1.0f / det;
                const glm::vec3 s = ray.origin - tri.a;
                const float u = glm::dot(s, p) * inv_det;
                if (u < 0.0f || u > 1.0f) continue;
                const glm::vec3 q = glm::cross(s, tri.e1);
                const float v = glm::dot(ray.direction, q) * inv_det;
                if (v < 0.0f || u + v > 1.0f) continue;
                const float distance = glm::dot(tri.e2, q) * inv_det;
                if (distance <= 0.0f || distance >= t_max) continue;
                if (filter != nullptr && !filter->accept(filter->context, tri.id, u, v)) continue;
                found = true;
                if constexpr (AnyHit) {
                    return true;
                } else {
                    t_max = distance;
                    *hit = {distance, u, v, tri.id};
                }
            }
            continue;
        }
        // All four child boxes at once.
        const Wide& node = wide_[w.child];
        const __m128 x0 = _mm_mul_ps(_mm_sub_ps(_mm_load_ps(node.min_x), ox), ix);
        const __m128 x1 = _mm_mul_ps(_mm_sub_ps(_mm_load_ps(node.max_x), ox), ix);
        const __m128 y0 = _mm_mul_ps(_mm_sub_ps(_mm_load_ps(node.min_y), oy), iy);
        const __m128 y1 = _mm_mul_ps(_mm_sub_ps(_mm_load_ps(node.max_y), oy), iy);
        const __m128 z0 = _mm_mul_ps(_mm_sub_ps(_mm_load_ps(node.min_z), oz), iz);
        const __m128 z1 = _mm_mul_ps(_mm_sub_ps(_mm_load_ps(node.max_z), oz), iz);
        const __m128 enter = _mm_max_ps(_mm_max_ps(_mm_min_ps(x0, x1), _mm_min_ps(y0, y1)), _mm_max_ps(_mm_min_ps(z0, z1), zero));
        const __m128 leave = _mm_min_ps(_mm_min_ps(_mm_max_ps(x0, x1), _mm_max_ps(y0, y1)), _mm_min_ps(_mm_max_ps(z0, z1), _mm_set1_ps(t_max)));
        const int mask = _mm_movemask_ps(_mm_cmple_ps(enter, leave));
        if (mask == 0) continue;
        alignas(16) float enters[4];
        _mm_store_ps(enters, enter);
        // The children hit, farthest first, so the nearest is popped next.
        int hits[4];
        int n = 0;
        for (int i = 0; i < 4; ++i) {
            if (!(mask & (1 << i)) || node.count[i] == kEmpty) continue;
            int at = n++;
            while (at > 0 && enters[hits[at - 1]] < enters[i]) {
                hits[at] = hits[at - 1];
                --at;
            }
            hits[at] = i;
        }
        for (int k = 0; k < n && top < 4 * kMaxDepth + 8; ++k) {
            const int i = hits[k];
            stack[top++] = {node.child[i], node.count[i], enters[i]};
        }
    }
    return found;
}

bool Bvh::intersect(const Ray& ray, Hit& hit, const HitFilter* filter) const {
    return traverse<false>(ray, &hit, filter);
}

bool Bvh::occluded(const Ray& ray, const HitFilter* filter) const {
    return traverse<true>(ray, nullptr, filter);
}

void Bvh::overlapping(const glm::vec3& lo, const glm::vec3& hi, std::vector<std::uint32_t>& out) const {
    out.clear();
    if (tris_.empty()) return;
    std::uint32_t stack[4 * kMaxDepth + 8];
    int top = 0;
    stack[top++] = 0;
    while (top > 0) {
        const Wide& node = wide_[stack[--top]];
        for (int k = 0; k < 4; ++k) {
            if (node.count[k] == kEmpty) continue;
            if (node.max_x[k] < lo.x || node.min_x[k] > hi.x || node.max_y[k] < lo.y || node.min_y[k] > hi.y ||
                node.max_z[k] < lo.z || node.min_z[k] > hi.z) {
                continue;
            }
            if (node.count[k] == 0) {
                stack[top++] = node.child[k];
                continue;
            }
            for (std::uint32_t i = node.child[k]; i < node.child[k] + node.count[k]; ++i) {
                const std::uint32_t id = tris_[i].id;
                const glm::vec3* c = &positions_[3 * static_cast<std::size_t>(id)];
                const glm::vec3 tmin = glm::min(glm::min(c[0], c[1]), c[2]);
                const glm::vec3 tmax = glm::max(glm::max(c[0], c[1]), c[2]);
                if (tmax.x < lo.x || tmin.x > hi.x || tmax.y < lo.y || tmin.y > hi.y || tmax.z < lo.z || tmin.z > hi.z) continue;
                out.push_back(id);
            }
        }
    }
    std::sort(out.begin(), out.end());
}

// ---- meshes indexed once, placed many times ----

std::shared_ptr<const Bvh> mesh_bvh(const std::shared_ptr<const Mesh>& mesh) {
    struct Cached {
        std::weak_ptr<const Mesh> mesh;  // expired: the address may belong to another mesh now
        std::shared_ptr<const Bvh> bvh;
    };
    static std::mutex lock;
    static std::map<const Mesh*, Cached> cache;
    {
        const std::lock_guard<std::mutex> guard(lock);
        const auto it = cache.find(mesh.get());
        if (it != cache.end() && !it->second.mesh.expired()) return it->second.bvh;
    }
    std::vector<glm::vec3> corners;
    corners.reserve(mesh->indices.size());
    for (std::size_t t = 0; t + 2 < mesh->indices.size(); t += 3) {
        for (std::size_t k = 0; k < 3; ++k) corners.push_back(mesh->positions[mesh->indices[t + k]]);
    }
    auto bvh = std::make_shared<const Bvh>(std::move(corners));
    const std::lock_guard<std::mutex> guard(lock);
    for (auto it = cache.begin(); it != cache.end();) it = it->second.mesh.expired() ? cache.erase(it) : std::next(it);
    cache[mesh.get()] = {mesh, bvh};
    return bvh;
}

InstancedBvh::InstancedBvh(std::vector<Instance> instances) {
    entries_.reserve(instances.size());
    std::unordered_map<const Mesh*, std::size_t> uses;
    for (const Instance& instance : instances) {
        if (instance.mesh && instance.mesh->indices.size() >= 3) ++uses[instance.mesh.get()];
    }
    std::vector<glm::vec3> world_corners;
    for (Instance& instance : instances) {
        if (!instance.mesh || instance.mesh->indices.size() < 3) continue;
        const auto index = static_cast<std::uint32_t>(entries_.size());
        const std::size_t triangles = instance.mesh->indices.size() / 3;
        const bool placed_once = uses[instance.mesh.get()] <= 1;
        Entry e;
        const glm::mat3 linear(instance.world);
        const float det = glm::determinant(linear);
        const float size = glm::length(linear[0]) * glm::length(linear[1]) * glm::length(linear[2]);
        const bool flat = !(std::abs(det) > 1e-9f * size) || !(size > 0.0f);
        if (flat) {
            // Flattened to zero thickness: no inverse, so bake the shape into the world instead.
            auto baked = std::make_shared<Mesh>();
            baked->positions.reserve(instance.mesh->positions.size());
            for (const glm::vec3& p : instance.mesh->positions) baked->positions.emplace_back(instance.world * glm::vec4(p, 1.0f));
            baked->indices = instance.mesh->indices;
            instance.mesh = std::move(baked);
            instance.world = glm::mat4(1.0f);
        }
        const Mesh& mesh = *instance.mesh;
        e.instance = std::move(instance);
        e.min = glm::vec3(std::numeric_limits<float>::max());
        e.max = glm::vec3(-std::numeric_limits<float>::max());
        // Instances of one time slice stay out of the world index: rays of other slices skip them whole.
        if (instance.slice == kEverySlice && (flat || (placed_once && triangles <= kCopyIntoWorldTriangles))) {
            // Into the world index: exact world corners.
            for (std::size_t t = 0; t < triangles; ++t) {
                for (std::size_t k = 0; k < 3; ++k) {
                    const glm::vec3 w(e.instance.world * glm::vec4(mesh.positions[mesh.indices[3 * t + k]], 1.0f));
                    world_corners.push_back(w);
                    e.min = glm::min(e.min, w);
                    e.max = glm::max(e.max, w);
                }
                world_instance_.push_back(index);
                world_triangle_.push_back(static_cast<std::uint32_t>(t));
            }
        } else {
            e.bvh = mesh_bvh(e.instance.mesh);
            e.inverse = glm::inverse(e.instance.world);
            const glm::vec3 lo = e.bvh->min(), hi = e.bvh->max();
            for (int k = 0; k < 8; ++k) {
                const glm::vec3 corner((k & 1) ? hi.x : lo.x, (k & 2) ? hi.y : lo.y, (k & 4) ? hi.z : lo.z);
                const glm::vec3 w(e.instance.world * glm::vec4(corner, 1.0f));
                e.min = glm::min(e.min, w);
                e.max = glm::max(e.max, w);
            }
            order_.push_back(index);
        }
        triangle_count_ += triangles;
        if (entries_.empty()) {
            min_ = e.min;
            max_ = e.max;
        } else {
            min_ = glm::min(min_, e.min);
            max_ = glm::max(max_, e.max);
        }
        entries_.push_back(std::move(e));
    }
    if (!world_corners.empty()) world_ = std::make_unique<Bvh>(std::move(world_corners));
    nodes_.reserve(2 * order_.size() + 1);
    if (!order_.empty()) build(0, static_cast<std::uint32_t>(order_.size()), 0);
}

std::uint32_t InstancedBvh::build(std::uint32_t begin, std::uint32_t end, int depth) {
    const auto index = static_cast<std::uint32_t>(nodes_.size());
    nodes_.push_back({});
    Box bounds, centers;
    for (std::uint32_t i = begin; i < end; ++i) {
        const Entry& e = entries_[order_[i]];
        bounds.expand(e.min);
        bounds.expand(e.max);
        centers.expand((e.min + e.max) * 0.5f);
    }
    const std::uint32_t count = end - begin;
    if (count <= 2 || depth >= kMaxDepth) {
        nodes_[index] = {bounds.min, bounds.max, begin, count};
        return index;
    }
    // Halve along the widest spread of centers.
    const glm::vec3 extent = centers.max - centers.min;
    const int axis = extent.x >= extent.y && extent.x >= extent.z ? 0 : (extent.y >= extent.z ? 1 : 2);
    const std::uint32_t mid = begin + count / 2;
    std::nth_element(order_.begin() + begin, order_.begin() + mid, order_.begin() + end, [&](std::uint32_t a, std::uint32_t b) {
        return entries_[a].min[axis] + entries_[a].max[axis] < entries_[b].min[axis] + entries_[b].max[axis];
    });
    build(begin, mid, depth + 1);
    const std::uint32_t right = build(mid, end, depth + 1);
    nodes_[index] = {bounds.min, bounds.max, right, 0};
    return index;
}

template <bool AnyHit>
bool InstancedBvh::traverse(const Ray& ray, InstanceHit* hit, std::uint32_t slice, const InstanceFilter* filter) const {
    bool found = false;
    float t_max = ray.t_max;
    // The filter, asked in terms of instances: for the world index and for one instance's own.
    struct WorldContext {
        const InstancedBvh* self;
        const InstanceFilter* filter;
    } world_context{this, filter};
    const HitFilter world_filter{[](const void* context, std::uint32_t id, float u, float v) {
                                     const auto& c = *static_cast<const WorldContext*>(context);
                                     return c.filter->accept(c.filter->context, c.self->world_instance_[id], c.self->world_triangle_[id], u, v);
                                 },
                                 &world_context};
    struct EntryContext {
        const InstanceFilter* filter;
        std::uint32_t instance;
    } entry_context{filter, 0};
    const HitFilter entry_filter{[](const void* context, std::uint32_t id, float u, float v) {
                                     const auto& c = *static_cast<const EntryContext*>(context);
                                     return c.filter->accept(c.filter->context, c.instance, id, u, v);
                                 },
                                 &entry_context};
    const HitFilter* in_world = filter != nullptr ? &world_filter : nullptr;
    const HitFilter* in_entry = filter != nullptr ? &entry_filter : nullptr;
    if (world_) {
        if constexpr (AnyHit) {
            if (world_->occluded(ray, in_world)) return true;
        } else {
            Hit h;
            if (world_->intersect(ray, h, in_world)) {
                t_max = h.t;
                *hit = {h.t, h.u, h.v, world_instance_[h.triangle], world_triangle_[h.triangle]};
                found = true;
            }
        }
    }
    walk(nodes_, BoxRay(ray), t_max, [&](const Node& node, float& limit) {
        for (std::uint32_t i = node.first; i < node.first + node.count; ++i) {
            const Entry& e = entries_[order_[i]];
            if (e.instance.slice != kEverySlice && e.instance.slice != slice) continue;
            // The ray in the mesh's own space; its direction keeps its length, so distances match.
            const Ray local{glm::vec3(e.inverse * glm::vec4(ray.origin, 1.0f)), glm::mat3(e.inverse) * ray.direction, limit};
            entry_context.instance = order_[i];
            if constexpr (AnyHit) {
                if (e.bvh->occluded(local, in_entry)) {
                    found = true;
                    return true;
                }
            } else {
                Hit h;
                if (e.bvh->intersect(local, h, in_entry) && h.t < limit) {
                    limit = h.t;
                    *hit = {h.t, h.u, h.v, order_[i], h.triangle};
                    found = true;
                }
            }
        }
        return false;
    });
    return found;
}

bool InstancedBvh::intersect(const Ray& ray, InstanceHit& hit, std::uint32_t slice, const InstanceFilter* filter) const {
    return traverse<false>(ray, &hit, slice, filter);
}

bool InstancedBvh::occluded(const Ray& ray, std::uint32_t slice, const InstanceFilter* filter) const {
    return traverse<true>(ray, nullptr, slice, filter);
}

std::array<glm::vec3, 3> InstancedBvh::corners(std::uint32_t instance, std::uint32_t triangle) const {
    const Instance& in = entries_[instance].instance;
    const Mesh& mesh = *in.mesh;
    const std::size_t first = 3 * static_cast<std::size_t>(triangle);
    std::array<glm::vec3, 3> c;
    for (std::size_t k = 0; k < 3; ++k) c[k] = glm::vec3(in.world * glm::vec4(mesh.positions[mesh.indices[first + k]], 1.0f));
    return c;
}

Bounds InstancedBvh::instance_bounds(std::uint32_t i) const {
    Bounds b;
    b.expand(entries_[i].min);
    b.expand(entries_[i].max);
    return b;
}

Bounds InstancedBvh::bounds() const {
    Bounds b;
    if (!entries_.empty()) {
        b.expand(min_);
        b.expand(max_);
    }
    return b;
}

}  // namespace shapeword::ops
