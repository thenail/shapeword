#pragma once

// A bounding volume hierarchy over triangles, for fast ray hits.

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

struct Ray {
    glm::vec3 origin;
    glm::vec3 direction;
    float t_max;
};

struct Hit {
    float t = 0.0f;
    float u = 0.0f;  // barycentric weight of the second vertex
    float v = 0.0f;  // barycentric weight of the third vertex
    std::uint32_t triangle = 0;
};

// Decides whether a triangle the ray meets counts (cut-out and see-through surfaces): `id` is the
// triangle's number as given to the Bvh, u and v where on it the ray meets it.
struct HitFilter {
    bool (*accept)(const void* context, std::uint32_t id, float u, float v);
    const void* context;
};

class Bvh {
public:
    // `positions` holds three corners per triangle.
    explicit Bvh(std::vector<glm::vec3> positions);

    // Closest hit, and any hit before t_max; with a filter, only triangles it accepts.
    bool intersect(const Ray& ray, Hit& hit, const HitFilter* filter = nullptr) const;
    bool occluded(const Ray& ray, const HitFilter* filter = nullptr) const;
    // The triangles whose box meets the box lo..hi, in increasing order.
    void overlapping(const glm::vec3& lo, const glm::vec3& hi, std::vector<std::uint32_t>& out) const;
    std::size_t triangle_count() const { return positions_.size() / 3; }
    const glm::vec3* corners(std::uint32_t triangle) const { return &positions_[3 * static_cast<std::size_t>(triangle)]; }
    // The box around all triangles (inverted when there are none).
    glm::vec3 min() const { return min_; }
    glm::vec3 max() const { return max_; }

private:
    // The binary tree, while building.
    struct Node {
        glm::vec3 min, max;
        std::uint32_t first;  // leaf: first triangle in order_; inner: index of the right child
        std::uint32_t count;  // triangles in a leaf; 0 for an inner node (left child follows it)
    };
    // The tree that is traced: up to four children per node, their boxes side by side so one set
    // of SSE instructions tests all four.
    struct alignas(16) Wide {
        float min_x[4], min_y[4], min_z[4], max_x[4], max_y[4], max_z[4];
        std::uint32_t child[4];  // a node in wide_, or for a leaf its first triangle in tris_
        std::uint32_t count[4];  // triangles in a leaf; 0 for a node; kEmpty for an unused slot
    };
    static constexpr std::uint32_t kEmpty = 0xffffffffu;
    std::uint32_t widen(std::uint32_t node);
    // A triangle ready for the hit test, stored in leaf order so a leaf reads one block of memory.
    struct Triangle {
        glm::vec3 a, e1, e2;  // first corner and the edges to the other two
        std::uint32_t id;     // its number in the positions given
    };

    std::uint32_t build(std::uint32_t begin, std::uint32_t end, int depth);
    template <bool AnyHit>
    bool traverse(const Ray& ray, Hit* hit, const HitFilter* filter) const;

    std::vector<glm::vec3> positions_;
    std::vector<std::uint32_t> order_;   // while building: triangle numbers, partitioned into leaves
    std::vector<glm::vec3> centers_;     // while building
    std::vector<Node> nodes_;            // while building
    std::vector<Triangle> tris_;
    std::vector<Wide> wide_;
    glm::vec3 min_{1.0f}, max_{-1.0f};
};

// A mesh's triangles in its own space, built once and shared while the mesh lives (meshes are
// immutable once shared). Triangle t is the one made by indices 3t, 3t+1 and 3t+2.
std::shared_ptr<const Bvh> mesh_bvh(const std::shared_ptr<const Mesh>& mesh);

// Every moment: an instance without a time slice, seen by every ray.
constexpr std::uint32_t kEverySlice = 0xffffffffu;

// A mesh placed in the world. With motion blur, a thing that moves while the shutter is open is
// placed once per slice of that time, and a ray of one slice sees only its own copy.
struct Instance {
    std::shared_ptr<const Mesh> mesh;
    glm::mat4 world{1.0f};
    std::uint32_t slice = kEverySlice;
};

struct InstanceHit {
    float t = 0.0f;
    float u = 0.0f;
    float v = 0.0f;
    std::uint32_t instance = 0;
    std::uint32_t triangle = 0;  // in the instance's mesh
};

// As HitFilter, for placed meshes: `instance` is the instance's number, `triangle` in its mesh.
struct InstanceFilter {
    bool (*accept)(const void* context, std::uint32_t instance, std::uint32_t triangle, float u, float v);
    const void* context;
};

// Ray hits against many placed meshes. Meshes placed once (most objects) are copied into the world
// and indexed together, which is fastest to trace. Meshes placed many times (scattered trees, rocks),
// and very large ones, are indexed once in their own space and a tree over the placed boxes finds
// which to test, so thousands of copies of one mesh cost little more than one. Ray distances are in
// world units.
class InstancedBvh {
public:
    explicit InstancedBvh(std::vector<Instance> instances);

    // Closest hit and any hit before t_max, among the instances without a slice and those of `slice`;
    // with a filter, only triangles it accepts.
    bool intersect(const Ray& ray, InstanceHit& hit, std::uint32_t slice = kEverySlice, const InstanceFilter* filter = nullptr) const;
    bool occluded(const Ray& ray, std::uint32_t slice = kEverySlice, const InstanceFilter* filter = nullptr) const;
    std::size_t triangle_count() const { return triangle_count_; }
    std::size_t instance_count() const { return entries_.size(); }
    // The instance as given, except that a flattened one (scaled to zero along an axis) has its
    // mesh baked into the world and an identity placement.
    const Instance& instance(std::uint32_t i) const { return entries_[i].instance; }
    std::array<glm::vec3, 3> corners(std::uint32_t instance, std::uint32_t triangle) const;
    // World box of one instance, and of everything.
    Bounds instance_bounds(std::uint32_t i) const;
    Bounds bounds() const;

private:
    struct Entry {
        Instance instance;
        std::shared_ptr<const Bvh> bvh;  // null when the mesh is copied into the world index
        glm::mat4 inverse{1.0f};
        glm::vec3 min{0.0f}, max{0.0f};  // world box
    };
    struct Node {
        glm::vec3 min, max;
        std::uint32_t first;  // leaf: first entry in order_; inner: index of the right child
        std::uint32_t count;  // entries in a leaf; 0 for an inner node (left child follows it)
    };

    std::uint32_t build(std::uint32_t begin, std::uint32_t end, int depth);
    template <bool AnyHit>
    bool traverse(const Ray& ray, InstanceHit* hit, std::uint32_t slice, const InstanceFilter* filter) const;

    std::vector<Entry> entries_;
    std::unique_ptr<Bvh> world_;                  // the meshes copied into the world
    std::vector<std::uint32_t> world_instance_;   // per triangle of world_: its entry
    std::vector<std::uint32_t> world_triangle_;   // and its triangle in that entry's mesh
    std::vector<std::uint32_t> order_;            // the entries traced by placement
    std::vector<Node> nodes_;
    glm::vec3 min_{1.0f}, max_{-1.0f};
    std::size_t triangle_count_ = 0;
};

// What moves during a simulation (a walking character, a swinging door, a turning paddle): its
// world triangles at any moment, `time` seconds into the simulation, three corners each, the same
// triangles in the same order every time.
struct MovingSurface {
    std::size_t triangle_count = 0;
    std::function<void(float time, std::vector<glm::vec3>& corners)> corners_at;
    float ends_at = std::numeric_limits<float>::max();  // from this time on it stays where it is then
};

}  // namespace shapeword::ops
