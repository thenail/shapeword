#include "shapeword/ops/bevel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>
#include <manifold/polygon.h>

#include "shapeword/core/cores.hpp"
#include "shapeword/ops/mesh_tools.hpp"

// How it works
// ------------
// 1. Weld the mesh and group triangles into flat faces ("regions"): neighbours whose normals are
//    within a small tolerance of the region's first triangle. An edge between two regions is
//    sharp if their normals differ by more than the bevel angle.
// 2. At every corner (vertex v of region r), move v inside r's plane away from r's sharp edges by
//    `width`. If only one of the corner's two edges is sharp, v slides along the other edge, and
//    the neighbouring region across that edge gets the same point.
// 3. Re-triangulate each region from its moved outline (holes included).
// 4. Along each sharp edge, build a strip whose cross-section is a rational Bezier curve from one
//    face's moved point to the other's, tangent to both faces (a circular arc when symmetric).
// 5. Around each vertex with sharp edges, the faces' points and the strips' end profiles leave a
//    hole; fill it with a fan around a centre pulled towards the original corner.
// If an outline edge would flip (the width does not fit), retry with a smaller width.
//
// Curved surfaces (a hole cut into a sphere or a cylinder) have no flat faces to slide along, and
// booleans leave thin slivers at the cut. For them a second method works on the surface itself:
// 1. Triangles join smooth patches across edges that are not sharp; the sharp edges must form
//    closed loops (rims) with a different patch on each side.
// 2. Each vertex near a rim gets its distance from it; the patch is cut where that distance equals
//    the width (between vertices, so the triangulation does not matter) and the part nearer the
//    rim is removed.
// 3. The two cut lines of a rim are joined by a strip of profiles, paired by where they lie along
//    the rim, each profile tangent to both patches as in step 4 above.

namespace shapeword::ops {
namespace {

using Index = std::uint32_t;

// The triangles at each vertex, in one array.
struct TrianglesOfVertex {
    std::vector<Index> first;  // per vertex, where its triangles start in `all`; one more at the end
    std::vector<Index> all;
    struct Range {
        const Index* from;
        const Index* to;
        const Index* begin() const { return from; }
        const Index* end() const { return to; }
    };
    void build(const std::vector<Index>& indices, std::size_t vertices) {
        first.assign(vertices + 1, 0);
        for (const Index v : indices) ++first[v + 1];
        for (std::size_t v = 0; v < vertices; ++v) first[v + 1] += first[v];
        all.resize(indices.size());
        std::vector<Index> fill(first.begin(), first.end() - 1);
        for (std::size_t i = 0; i < indices.size(); ++i) all[fill[indices[i]]++] = static_cast<Index>(i / 3);
    }
    Range operator[](std::size_t v) const { return {all.data() + first[v], all.data() + first[v + 1]}; }
};

// Runs body(begin, end) over 0..count, on several cores when each gets at least `grain` items.
template <class Body>
void in_parallel(std::size_t count, std::size_t grain, const Body& body) {
    const unsigned cores = usable_cores();
    const std::size_t chunks = std::min<std::size_t>(std::min(cores, 8u), std::max<std::size_t>(1, count / grain));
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

std::uint64_t key(Index a, Index b) {
    return (static_cast<std::uint64_t>(a) << 32) | b;
}

std::uint64_t undirected(Index a, Index b) {
    return a < b ? key(a, b) : key(b, a);
}

// Turns the edge a cap leans on (a triangle with a nearly straight corner facing its long edge)
// when the triangle across lies (nearly) in the same plane. A boolean can leave a hole's rim passing a fraction of a millimeter from a facet's
// edge, with a sliver between them; the cut at the bevel's width cannot follow the rim past it.
// "Nearly": the far corner off the other triangle's plane by no more than 0.002% of the object's
// size, so slivers go but a curved surface keeps its shape.
void flip_slivers(const std::vector<glm::vec3>& positions, std::vector<Index>& indices, float size) {
    const float flat = 2e-5f * size;
    const float cap_cos = std::cos(glm::radians(160.0f));
    const auto angle_at = [&](Index apex, Index a, Index b) {
        const glm::vec3 u = positions[a] - positions[apex], v = positions[b] - positions[apex];
        const float l = glm::length(u) * glm::length(v);
        return l > 0.0f ? std::acos(std::clamp(glm::dot(u, v) / l, -1.0f, 1.0f)) : 0.0f;
    };
    const std::size_t triangles = indices.size() / 3;
    TrianglesOfVertex around;
    std::vector<char> touched(triangles);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> caps;  // triangle, its nearly straight corner
    for (int pass = 0; pass < 16; ++pass) {
        caps.clear();
        for (std::uint32_t t = 0; t < triangles; ++t) {
            for (std::uint32_t k = 0; k < 3; ++k) {
                const glm::vec3& p = positions[indices[t * 3 + k]];
                const glm::vec3 u = positions[indices[t * 3 + (k + 1) % 3]] - p, v = positions[indices[t * 3 + (k + 2) % 3]] - p;
                const float l = glm::length(u) * glm::length(v);
                if (l > 0.0f && glm::dot(u, v) < cap_cos * l) caps.emplace_back(t, k);
            }
        }
        if (caps.empty()) break;
        around.build(indices, positions.size());
        std::fill(touched.begin(), touched.end(), 0);
        bool flipped = false;
        for (const auto& [t1, k1] : caps) {
            if (touched[t1]) continue;
            // The cap a -> b -> p, its straight corner p facing the edge a-b.
            const Index p = indices[t1 * 3 + k1], a = indices[t1 * 3 + (k1 + 1) % 3], b = indices[t1 * 3 + (k1 + 2) % 3];
            std::uint32_t t2 = UINT32_MAX;
            Index q = 0;  // the corner of the triangle across, facing a-b
            for (const Index t : around[b]) {
                for (std::uint32_t k = 0; k < 3; ++k) {
                    if (indices[t * 3 + k] == b && indices[t * 3 + (k + 1) % 3] == a) {
                        t2 = t;
                        q = indices[t * 3 + (k + 2) % 3];
                    }
                }
            }
            if (t2 == UINT32_MAX || t2 == t1 || touched[t2] || p == q) continue;
            bool joined = false;  // p and q already share an edge
            for (const Index t : around[p]) {
                for (std::uint32_t k = 0; k < 3; ++k) joined = joined || indices[t * 3 + k] == q;
            }
            if (joined) continue;
            const float at_p = angle_at(p, a, b), at_q = angle_at(q, b, a);
            if (at_p + at_q <= glm::pi<float>() + 1e-3f) continue;
            const glm::vec3 n1 = glm::cross(positions[b] - positions[a], positions[p] - positions[a]);
            const glm::vec3 n2 = glm::cross(positions[a] - positions[b], positions[q] - positions[b]);
            if (glm::dot(n1, n2) <= 0.0f) continue;
            const bool first_bigger = glm::length(n1) >= glm::length(n2);
            const glm::vec3 n = glm::normalize(first_bigger ? n1 : n2);
            const float off = std::abs(glm::dot(n, positions[first_bigger ? q : p] - positions[a]));
            if (!(off <= flat)) continue;
            // The new triangles must face the same way as the old ones.
            const glm::vec3 m1 = glm::cross(positions[q] - positions[a], positions[p] - positions[a]);
            const glm::vec3 m2 = glm::cross(positions[b] - positions[q], positions[p] - positions[q]);
            if (glm::dot(m1, n) <= 0.0f || glm::dot(m2, n) <= 0.0f) continue;
            // And be clearly better: no corner of theirs as straight (a regular polygon fanned from a
            // corner is all caps, and turning one only makes another).
            const float before = std::max(at_p, at_q);
            const float after = std::max({angle_at(a, q, p), angle_at(q, p, a), angle_at(p, a, q), angle_at(q, b, p), angle_at(b, p, q), angle_at(p, q, b)});
            if (after > before - glm::radians(5.0f)) continue;
            // a -> b -> p and b -> a -> q become a -> q -> p and q -> b -> p.
            indices[t1 * 3] = a, indices[t1 * 3 + 1] = q, indices[t1 * 3 + 2] = p;
            indices[t2 * 3] = q, indices[t2 * 3 + 1] = b, indices[t2 * 3 + 2] = p;
            touched[t1] = touched[t2] = 1;
            flipped = true;
        }
        if (!flipped) break;
    }
}

class Unsupported : public std::invalid_argument {
public:
    using std::invalid_argument::invalid_argument;
};

struct Topology {
    std::vector<glm::vec3> positions;
    std::vector<Index> indices;
    std::vector<int> region_of_triangle;
    std::vector<glm::vec3> region_normal;
    // Region outlines as directed edges a->b (region on the left, CCW seen from outside).
    std::unordered_map<std::uint64_t, Index> out_of;  // key(region, a) -> b
    std::unordered_map<std::uint64_t, Index> in_of;   // key(region, b) -> a
    std::unordered_map<std::uint64_t, int> region_of_edge;  // directed key(a, b) -> region owning it
    std::unordered_map<std::uint64_t, bool> sharp;           // undirected boundary edge -> sharp?
    std::vector<std::vector<int>> corners_of_vertex;          // vertex -> regions having it on their outline
    float max_sharp_angle = 0.0f;                             // radians
};

Topology analyse(const Mesh& mesh, float angle_degrees, const BevelEdges& edges) {
    const SharedVertexMesh welded = weld(mesh);
    Topology t;
    t.positions = welded.positions;
    t.indices = welded.indices;
    const std::size_t triangles = t.indices.size() / 3;

    std::unordered_map<std::uint64_t, std::size_t> triangle_of_edge;
    triangle_of_edge.reserve(t.indices.size());
    for (std::size_t tri = 0; tri < triangles; ++tri) {
        for (int k = 0; k < 3; ++k) {
            const Index a = t.indices[tri * 3 + k];
            const Index b = t.indices[tri * 3 + (k + 1) % 3];
            if (!triangle_of_edge.emplace(key(a, b), tri).second) {
                throw std::invalid_argument("bevel needs a closed solid; this mesh has edges shared by more than two faces");
            }
        }
    }
    for (const auto& [k, tri] : triangle_of_edge) {
        const Index a = static_cast<Index>(k >> 32);
        const Index b = static_cast<Index>(k & 0xffffffffu);
        if (triangle_of_edge.find(key(b, a)) == triangle_of_edge.end()) {
            throw std::invalid_argument("bevel needs a closed solid; this mesh has open edges (like a plane)");
        }
    }

    std::vector<glm::vec3> normal(triangles);
    std::vector<float> area(triangles);
    for (std::size_t tri = 0; tri < triangles; ++tri) {
        const glm::vec3& a = t.positions[t.indices[tri * 3]];
        const glm::vec3& b = t.positions[t.indices[tri * 3 + 1]];
        const glm::vec3& c = t.positions[t.indices[tri * 3 + 2]];
        const glm::vec3 n = glm::cross(b - a, c - a);
        area[tri] = glm::length(n);
        normal[tri] = area[tri] > 0.0f ? n / area[tri] : glm::vec3(0.0f);
    }

    // Flood fill flat regions, comparing with the seed normal so curved surfaces do not merge.
    const float flat = std::cos(glm::radians(0.5f));
    t.region_of_triangle.assign(triangles, -1);
    std::vector<std::size_t> stack;
    auto neighbour = [&](std::size_t tri, int k) {
        const Index a = t.indices[tri * 3 + k];
        const Index b = t.indices[tri * 3 + (k + 1) % 3];
        return triangle_of_edge.at(key(b, a));
    };
    for (std::size_t seed = 0; seed < triangles; ++seed) {
        if (t.region_of_triangle[seed] >= 0 || area[seed] == 0.0f) continue;
        const int region = static_cast<int>(t.region_normal.size());
        t.region_normal.push_back(normal[seed]);
        t.region_of_triangle[seed] = region;
        stack.assign(1, seed);
        while (!stack.empty()) {
            const std::size_t tri = stack.back();
            stack.pop_back();
            for (int k = 0; k < 3; ++k) {
                const std::size_t other = neighbour(tri, k);
                if (t.region_of_triangle[other] < 0 && area[other] > 0.0f && glm::dot(normal[other], normal[seed]) > flat) {
                    t.region_of_triangle[other] = region;
                    stack.push_back(other);
                }
            }
        }
    }
    // Zero-area triangles join any neighbouring region.
    for (bool changed = true; changed;) {
        changed = false;
        for (std::size_t tri = 0; tri < triangles; ++tri) {
            if (t.region_of_triangle[tri] >= 0) continue;
            for (int k = 0; k < 3; ++k) {
                const int r = t.region_of_triangle[neighbour(tri, k)];
                if (r >= 0) {
                    t.region_of_triangle[tri] = r;
                    changed = true;
                    break;
                }
            }
        }
    }
    if (t.region_normal.empty()) {
        throw std::invalid_argument("bevel: the mesh has no faces with area");
    }
    // Area-weighted region normals.
    std::vector<glm::vec3> sum(t.region_normal.size(), glm::vec3(0.0f));
    for (std::size_t tri = 0; tri < triangles; ++tri) {
        if (t.region_of_triangle[tri] >= 0) sum[static_cast<std::size_t>(t.region_of_triangle[tri])] += normal[tri] * area[tri];
    }
    for (std::size_t r = 0; r < sum.size(); ++r) {
        if (glm::length(sum[r]) > 0.0f) t.region_normal[r] = glm::normalize(sum[r]);
    }

    const float sharp_cos = std::cos(glm::radians(angle_degrees));
    t.corners_of_vertex.resize(t.positions.size());
    for (std::size_t tri = 0; tri < triangles; ++tri) {
        const int r = t.region_of_triangle[tri];
        for (int k = 0; k < 3; ++k) {
            const Index a = t.indices[tri * 3 + k];
            const Index b = t.indices[tri * 3 + (k + 1) % 3];
            const int other = t.region_of_triangle[triangle_of_edge.at(key(b, a))];
            if (other == r) continue;
            const auto rk = static_cast<std::uint64_t>(r);
            if (!t.out_of.emplace(key(static_cast<Index>(rk), a), b).second ||
                !t.in_of.emplace(key(static_cast<Index>(rk), b), a).second) {
                throw Unsupported("bevel: a face touches itself at a single vertex, which is not supported");
            }
            t.region_of_edge[key(a, b)] = r;
            t.corners_of_vertex[a].push_back(r);
            const float d = glm::dot(t.region_normal[static_cast<std::size_t>(r)], t.region_normal[static_cast<std::size_t>(other)]);
            const bool is_sharp = d < sharp_cos && edges.picks(t.positions[a], t.positions[b]);
            t.sharp[undirected(a, b)] = is_sharp;
            if (is_sharp) t.max_sharp_angle = std::max(t.max_sharp_angle, std::acos(std::clamp(d, -1.0f, 1.0f)));
        }
    }
    return t;
}

// Point `t` (0..1) along a bevel's profile from pa to pb around the corner `control`. Profile 0.5
// is round: a rational quadratic, an exact circle arc where pa and pb are as far from the corner
// (`weight` is the sine of half the angle at the corner). Other profiles follow a superellipse
// in the frame of the two legs: 0.25 a straight chamfer, toward 1 a square corner, below 0.25
// hollowed in (a cove).
glm::vec3 profile_point(const glm::vec3& pa, const glm::vec3& control, const glm::vec3& pb, float t, float weight, float profile) {
    if (std::abs(profile - 0.5f) < 1e-4f) {
        const float w0 = (1.0f - t) * (1.0f - t), w1 = 2.0f * t * (1.0f - t) * weight, w2 = t * t;
        return (w0 * pa + w1 * control + w2 * pb) / (w0 + w1 + w2);
    }
    const float p = std::clamp(profile, 0.05f, 0.99f);
    const float r = p <= 0.5f ? 4.0f * p : 1.0f / (1.0f - p);  // the superellipse's exponent
    const float theta = t * 0.5f * glm::pi<float>();
    const float u = std::pow(std::sin(theta), 2.0f / r), v = std::pow(std::cos(theta), 2.0f / r);
    return control + (pa - control) * (1.0f - u) + (pb - control) * (1.0f - v);
}

float profile_weight(const glm::vec3& pa, const glm::vec3& control, const glm::vec3& pb) {
    const glm::vec3 ca = pa - control, cb = pb - control;
    const float la = glm::length(ca), lb = glm::length(cb);
    if (!(la > 0.0f && lb > 0.0f)) return 1.0f;
    return std::sin(0.5f * std::acos(std::clamp(glm::dot(ca, cb) / (la * lb), -1.0f, 1.0f)));
}

struct Builder {
    const Topology& t;
    float width;
    int segments;
    float shape;  // the profile's: 0.5 round

    std::vector<glm::vec3> points;  // starts as the welded positions
    std::vector<Index> triangles;
    std::unordered_map<std::uint64_t, float> slide;                  // key(v, other) -> distance along edge v-other
    std::unordered_map<std::uint64_t, Index> slide_point;            // key(v, other) -> point index
    std::unordered_map<std::uint64_t, std::vector<Index>> polyline;  // key(region, v) -> points, in-edge side first
    std::unordered_map<std::uint64_t, std::vector<Index>> profile;   // key(v, other) of a sharp edge
    // End profiles made early, for a face that meets a sharp edge's end without a sharp edge of its
    // own there (a box's top where only its upright edges are rounded): its corner follows the profile.
    std::unordered_map<std::uint64_t, std::vector<Index>> end_profile;  // key(v, other) of a sharp edge

    bool is_sharp(Index a, Index b) const { return t.sharp.at(undirected(a, b)); }

    glm::vec3 inward(int region, Index from, Index to) const {
        return glm::normalize(glm::cross(t.region_normal[static_cast<std::size_t>(region)], t.positions[to] - t.positions[from]));
    }

    Index add_point(const glm::vec3& p) {
        points.push_back(p);
        return static_cast<Index>(points.size() - 1);
    }

    // Steps 2: slide distances, then each corner's polyline. Returns false if the width does not fit.
    bool place_corners() {
        for (Index v = 0; v < t.corners_of_vertex.size(); ++v) {
            for (int r : t.corners_of_vertex[v]) {
                const Index u = t.in_of.at(key(static_cast<Index>(r), v));
                const Index w = t.out_of.at(key(static_cast<Index>(r), v));
                const bool in_sharp = is_sharp(u, v);
                const bool out_sharp = is_sharp(v, w);
                if (in_sharp == out_sharp) continue;
                // Slide along the non-sharp edge until `width` away from the sharp one.
                const Index along = in_sharp ? w : u;
                const glm::vec3 n = in_sharp ? inward(r, u, v) : inward(r, v, w);
                const glm::vec3 dir = glm::normalize(t.positions[along] - t.positions[v]);
                const float c = glm::dot(dir, n);
                if (c < 0.1f) {
                    throw Unsupported("bevel: a sharp edge meets a smooth edge at too shallow an angle");
                }
                float& s = slide[key(v, along)];
                s = std::max(s, width / c);
            }
        }
        for (const auto& [k, s] : slide) {
            const Index v = static_cast<Index>(k >> 32);
            const Index other = static_cast<Index>(k & 0xffffffffu);
            const glm::vec3 edge = t.positions[other] - t.positions[v];
            if (s >= glm::length(edge)) return false;
            slide_point[k] = add_point(t.positions[v] + glm::normalize(edge) * s);
        }
        auto on_edge = [&](Index v, Index other) -> Index {
            const auto it = slide_point.find(key(v, other));
            return it == slide_point.end() ? v : it->second;
        };
        for (Index v = 0; v < t.corners_of_vertex.size(); ++v) {
            for (int r : t.corners_of_vertex[v]) {
                const Index u = t.in_of.at(key(static_cast<Index>(r), v));
                const Index w = t.out_of.at(key(static_cast<Index>(r), v));
                const bool in_sharp = is_sharp(u, v);
                const bool out_sharp = is_sharp(v, w);
                std::vector<Index> line;
                if (in_sharp && out_sharp) {
                    const glm::vec3 a = inward(r, u, v);
                    const glm::vec3 b = inward(r, v, w);
                    const float d = 1.0f + glm::dot(a, b);
                    if (d < 0.02f) throw Unsupported("bevel: a face has a corner that is too sharp");
                    line.push_back(add_point(t.positions[v] + width * (a + b) / d));
                } else if (in_sharp) {
                    line.push_back(on_edge(v, w));
                } else if (out_sharp) {
                    line.push_back(on_edge(v, u));
                } else {
                    const Index from = on_edge(v, u), to = on_edge(v, w);
                    // Both neighbours slid along this face's edges, away from a sharp edge that ends
                    // here: the face's corner is the rounding's end, not the old corner.
                    Index other = v;
                    int sharp_edges = 0;
                    for (int r2 : t.corners_of_vertex[v]) {
                        const Index o = t.out_of.at(key(static_cast<Index>(r2), v));
                        if (is_sharp(v, o)) {
                            other = o;
                            ++sharp_edges;
                        }
                    }
                    if (from != v && to != v && sharp_edges == 1) {
                        line = make_profile(from, to, v, other);
                        end_profile[key(v, other)] = line;
                    } else {
                        for (Index p : {from, v, to}) {
                            if (line.empty() || line.back() != p) line.push_back(p);
                        }
                    }
                }
                polyline[key(static_cast<Index>(r), v)] = std::move(line);
            }
        }
        return true;
    }

    const std::vector<Index>& line(int region, Index v) const { return polyline.at(key(static_cast<Index>(region), v)); }

    // Step 3. Returns false if an outline edge flips or the outline cannot be triangulated.
    bool build_faces() {
        std::vector<std::vector<std::vector<Index>>> loops(t.region_normal.size());
        std::unordered_map<std::uint64_t, bool> visited;
        for (const auto& [k, b0] : t.out_of) {
            if (visited[k]) continue;
            const Index r = static_cast<Index>(k >> 32);
            const Index start = static_cast<Index>(k & 0xffffffffu);
            std::vector<Index> loop;
            Index v = start;
            std::size_t guard = 0;
            do {
                visited[key(r, v)] = true;
                const Index next = t.out_of.at(key(r, v));
                const std::vector<Index>& here = line(static_cast<int>(r), v);
                const std::vector<Index>& there = line(static_cast<int>(r), next);
                // The moved edge must still point the same way as the original one.
                const glm::vec3 moved = points[there.front()] - points[here.back()];
                if (glm::dot(moved, t.positions[next] - t.positions[v]) <= 0.0f) return false;
                for (Index p : here) {
                    if (loop.empty() || loop.back() != p) loop.push_back(p);
                }
                v = next;
                if (++guard > t.out_of.size()) throw Unsupported("bevel: could not trace a face outline");
            } while (v != start);
            while (loop.size() > 1 && loop.front() == loop.back()) loop.pop_back();
            loops[r].push_back(std::move(loop));
        }

        for (std::size_t r = 0; r < loops.size(); ++r) {
            if (loops[r].empty()) continue;
            const glm::vec3 n = t.region_normal[r];
            const glm::vec3 helper = std::abs(n.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
            const glm::vec3 ax = glm::normalize(glm::cross(n, helper));
            const glm::vec3 ay = glm::cross(n, ax);
            manifold::PolygonsIdx polygons;
            std::size_t vertex_total = 0;
            for (const std::vector<Index>& loop : loops[r]) {
                if (loop.size() < 3) return false;
                manifold::SimplePolygonIdx polygon;
                for (Index p : loop) {
                    const glm::vec3 q = points[p];
                    polygon.push_back({manifold::vec2(glm::dot(q, ax), glm::dot(q, ay)), static_cast<int>(p)});
                }
                vertex_total += loop.size();
                polygons.push_back(std::move(polygon));
            }
            std::vector<manifold::ivec3> result;
            try {
                result = manifold::TriangulateIdx(polygons);
            } catch (const std::exception&) {
                return false;
            }
            // A flat region is connected: one outline plus holes. With n vertices and h holes
            // a correct triangulation has n + 2h - 2 triangles.
            if (result.size() != vertex_total + 2 * (polygons.size() - 1) - 2) return false;
            for (const manifold::ivec3& tri : result) {
                triangles.insert(triangles.end(), {static_cast<Index>(tri[0]), static_cast<Index>(tri[1]), static_cast<Index>(tri[2])});
            }
        }
        return true;
    }

    // Profile from point a (on one face) to point b (on the other) at end `v` of sharp edge v-other.
    std::vector<Index> make_profile(Index a, Index b, Index v, Index other) {
        std::vector<Index> result{a};
        const glm::vec3 pa = points[a];
        const glm::vec3 pb = points[b];
        if (segments > 1 && a != b) {
            const glm::vec3 origin = t.positions[v];
            const glm::vec3 dir = glm::normalize(t.positions[other] - origin);
            const glm::vec3 control =
                origin + dir * (0.5f * (glm::dot(pa - origin, dir) + glm::dot(pb - origin, dir)));
            const float weight = profile_weight(pa, control, pb);
            for (int k = 1; k < segments; ++k) {
                const float s = static_cast<float>(k) / static_cast<float>(segments);
                result.push_back(add_point(profile_point(pa, control, pb, s, weight, shape)));
            }
        }
        result.push_back(b);
        return result;
    }

    // The end profile made for a face's corner when it joins the same points, else a new one.
    std::vector<Index> end_or_new(Index from, Index to, Index v, Index other) {
        const auto it = end_profile.find(key(v, other));
        if (it != end_profile.end() && it->second.size() >= 2) {
            const std::vector<Index>& p = it->second;
            if (p.front() == from && p.back() == to) return p;
            if (p.front() == to && p.back() == from) return std::vector<Index>(p.rbegin(), p.rend());
        }
        return make_profile(from, to, v, other);
    }

    // Step 4.
    void build_strips() {
        for (const auto& [k, is_sharp_edge] : t.sharp) {
            if (!is_sharp_edge) continue;
            Index a = static_cast<Index>(k >> 32);
            Index b = static_cast<Index>(k & 0xffffffffu);
            int r = t.region_of_edge.at(key(a, b));  // owns a->b
            int s = t.region_of_edge.at(key(b, a));  // owns b->a
            std::vector<Index>& pa = profile[key(a, b)];
            pa = end_or_new(line(r, a).back(), line(s, a).front(), a, b);
            std::vector<Index>& pb = profile[key(b, a)];
            pb = end_or_new(line(s, b).back(), line(r, b).front(), b, a);
            std::vector<Index> pv = pa;
            std::vector<Index> pw(pb.rbegin(), pb.rend());
            for (std::size_t i = 0; i + 1 < pv.size(); ++i) {
                add_triangle(pw[i], pv[i], pv[i + 1]);
                add_triangle(pw[i], pv[i + 1], pw[i + 1]);
            }
        }
    }

    void add_triangle(Index a, Index b, Index c) {
        if (a == b || b == c || c == a) return;
        triangles.insert(triangles.end(), {a, b, c});
    }

    // A box-like corner (three sharp edges, each face meeting it in one point) gets a patch of
    // rows, like Blender's: points spread evenly over a sphere fitted through the outline, instead
    // of a fan to one centre point that pinches. Returns false where that does not apply.
    bool grid_patch(Index v, const std::vector<int>& corners, std::vector<Index>& loop) {
        const std::size_t n = static_cast<std::size_t>(segments);
        if (n < 2 || corners.size() != 3 || loop.size() != 3 * n) return false;
        std::vector<Index> face_points;
        for (int r : corners) {
            const std::vector<Index>& l = line(r, v);
            if (l.size() != 1 || !is_sharp(v, t.out_of.at(key(static_cast<Index>(r), v)))) return false;
            face_points.push_back(l.front());
        }
        // Turn the loop so that the face points sit at 0, n and 2n.
        const auto first = std::find(loop.begin(), loop.end(), face_points.front());
        if (first == loop.end()) return false;
        std::rotate(loop.begin(), first, loop.end());
        for (Index p : face_points) {
            const auto at = static_cast<std::size_t>(std::find(loop.begin(), loop.end(), p) - loop.begin());
            if (at % n != 0) return false;
        }
        auto edge = [&](std::size_t at) { return points[loop[at % (3 * n)]]; };

        // Sphere through the outline by least squares: |p|^2 = 2 c.p + d, around the centroid.
        glm::vec3 mean(0.0f);
        for (Index p : loop) mean += points[p];
        mean /= static_cast<float>(loop.size());
        double m[4][5] = {};
        for (Index p : loop) {
            const glm::dvec3 q = glm::dvec3(points[p] - mean);
            const double row[4] = {2.0 * q.x, 2.0 * q.y, 2.0 * q.z, 1.0};
            const double rhs = glm::dot(q, q);
            for (int a = 0; a < 4; ++a) {
                for (int b = 0; b < 4; ++b) m[a][b] += row[a] * row[b];
                m[a][4] += row[a] * rhs;
            }
        }
        for (int c = 0; c < 4; ++c) {  // Gauss-Jordan with partial pivoting
            int pivot = c;
            for (int r = c + 1; r < 4; ++r) {
                if (std::abs(m[r][c]) > std::abs(m[pivot][c])) pivot = r;
            }
            if (std::abs(m[pivot][c]) < 1e-18) return false;
            std::swap(m[c], m[pivot]);
            for (int r = 0; r < 4; ++r) {
                if (r == c) continue;
                const double f = m[r][c] / m[c][c];
                for (int k = c; k < 5; ++k) m[r][k] -= f * m[c][k];
            }
        }
        const glm::dvec3 c_local(m[0][4] / m[0][0], m[1][4] / m[1][1], m[2][4] / m[2][2]);
        const double d = m[3][4] / m[3][3];
        const double radius2 = d + glm::dot(c_local, c_local);
        bool on_sphere = radius2 > 0.0;
        const glm::vec3 centre = mean + glm::vec3(c_local);
        const float radius = on_sphere ? static_cast<float>(std::sqrt(radius2)) : 0.0f;
        for (Index p : loop) {
            if (!on_sphere) break;
            on_sphere = std::abs(glm::length(points[p] - centre) - radius) < 0.05f * radius;
        }
        // The corner itself must be outside: the patch bulges toward it. Only round profiles.
        on_sphere = on_sphere && glm::length(t.positions[v] - centre) > radius && std::abs(shape - 0.5f) < 1e-4f;

        // Point (i, j, k), i + j + k = n: A = loop[0] is (n,0,0), B = loop[n] is (0,n,0), C = loop[2n] is (0,0,n).
        std::vector<Index> grid((n + 1) * (n + 1), 0);
        auto at = [&](std::size_t i, std::size_t j) -> Index& { return grid[i * (n + 1) + j]; };
        for (std::size_t s = 0; s < n; ++s) {
            at(n - s, s) = loop[s];               // A to B
            at(0, n - s) = loop[n + s];           // B to C
            at(s, 0) = loop[2 * n + s];           // C to A
        }
        for (std::size_t i = 1; i < n; ++i) {
            for (std::size_t j = 1; i + j < n; ++j) {
                const std::size_t k = n - i - j;
                const auto f = [](std::size_t a, std::size_t b) { return static_cast<float>(a) / static_cast<float>(b); };
                const glm::vec3 by_i = glm::mix(edge(n - i), edge(2 * n + i), f(k, n - i));
                const glm::vec3 by_j = glm::mix(edge(j), edge(2 * n - j), f(k, n - j));
                const glm::vec3 by_k = glm::mix(edge(n + k), edge(3 * n - k), f(i, n - k));
                glm::vec3 p = (by_i + by_j + by_k) / 3.0f;
                if (on_sphere) p = centre + glm::normalize(p - centre) * radius;
                at(i, j) = add_point(p);
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = 0; i + j < n; ++j) {
                const std::size_t k = n - 1 - i - j;
                add_triangle(at(i + 1, j), at(i, j + 1), at(i, j));  // (i+1,j,k), (i,j+1,k), (i,j,k+1)
                if (k >= 1) add_triangle(at(i + 1, j + 1), at(i, j + 1), at(i + 1, j));  // the row's other half
            }
        }
        return true;
    }

    // Step 5.
    void build_patches() {
        const float pull = segments > 1 ? 0.27f : 0.0f;  // puts the centre on the sphere for a round box corner
        for (Index v = 0; v < t.corners_of_vertex.size(); ++v) {
            const std::vector<int>& corners = t.corners_of_vertex[v];
            if (corners.empty()) continue;
            bool any_sharp = false;
            for (int r : corners) any_sharp = any_sharp || is_sharp(v, t.out_of.at(key(static_cast<Index>(r), v)));
            if (!any_sharp) continue;

            std::vector<Index> chain;
            int r = corners.front();
            std::size_t steps = 0;
            do {
                for (Index p : line(r, v)) chain.push_back(p);
                const Index w = t.out_of.at(key(static_cast<Index>(r), v));
                if (is_sharp(v, w)) {
                    const std::vector<Index>& p = profile.at(key(v, w));
                    chain.insert(chain.end(), p.begin() + 1, p.end() - 1);
                }
                r = t.region_of_edge.at(key(w, v));
                if (++steps > corners.size()) throw Unsupported("bevel: a vertex joins separate parts of the mesh");
            } while (r != corners.front());
            if (steps != corners.size()) throw Unsupported("bevel: a vertex joins separate parts of the mesh");

            std::vector<Index> loop;
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
                if (loop.empty() || loop.back() != *it) loop.push_back(*it);
            }
            while (loop.size() > 1 && loop.front() == loop.back()) loop.pop_back();
            // Where a face follows a profile, the loop goes out along it and back: nothing to fill.
            for (bool folded = true; folded && loop.size() >= 3;) {
                folded = false;
                for (std::size_t i = 0; i < loop.size() && loop.size() >= 3; ++i) {
                    const std::size_t before = (i + loop.size() - 1) % loop.size(), after = (i + 1) % loop.size();
                    if (loop[before] != loop[after]) continue;
                    // ... x, y, x ... becomes ... x ...
                    const std::size_t first = std::min(i, after), second = std::max(i, after);
                    loop.erase(loop.begin() + static_cast<std::ptrdiff_t>(second));
                    loop.erase(loop.begin() + static_cast<std::ptrdiff_t>(first));
                    folded = true;
                    break;
                }
            }
            if (loop.size() < 3) continue;
            if (loop.size() == 3) {
                add_triangle(loop[0], loop[1], loop[2]);
                continue;
            }
            if (grid_patch(v, corners, loop)) continue;
            glm::vec3 centroid(0.0f);
            for (Index p : loop) centroid += points[p];
            centroid /= static_cast<float>(loop.size());
            const Index centre = add_point(centroid + (t.positions[v] - centroid) * pull);
            for (std::size_t i = 0; i < loop.size(); ++i) {
                add_triangle(centre, loop[i], loop[(i + 1) % loop.size()]);
            }
        }
    }
};

// Safety net: never hand back a surface with holes. Checked before normals are built, because that
// step drops zero-area triangles, which can legitimately occur here.
bool closed(const SharedVertexMesh& geometry) {
    // Points in the same place count as one (a fold where two meet is not closed), as is_closed does.
    Mesh raw;
    raw.positions = geometry.positions;
    raw.indices = geometry.indices;
    const SharedVertexMesh welded = weld(raw);
    // Then every edge must be used once each way, checked through each vertex's outgoing edges.
    const std::vector<Index>& idx = welded.indices;
    if (idx.empty()) return false;
    const std::size_t n = welded.positions.size();
    std::vector<Index> first(n + 1, 0);
    for (const Index v : idx) ++first[v + 1];
    for (std::size_t v = 0; v < n; ++v) first[v + 1] += first[v];
    std::vector<Index> to(idx.size());
    {
        std::vector<Index> fill(first.begin(), first.end() - 1);
        for (std::size_t t = 0; t + 2 < idx.size(); t += 3) {
            for (int k = 0; k < 3; ++k) to[fill[idx[t + static_cast<std::size_t>(k)]]++] = idx[t + static_cast<std::size_t>((k + 1) % 3)];
        }
    }
    // Sorted runs, so a vertex with thousands of edges (the middle of a big fan) is counted by
    // binary search instead of by scanning its run for every edge.
    for (std::size_t v = 0; v < n; ++v) std::sort(to.begin() + first[v], to.begin() + first[v + 1]);
    const auto count = [&](std::size_t from, Index target) {
        const auto [lo, hi] = std::equal_range(to.begin() + first[from], to.begin() + first[from + 1], target);
        return hi - lo;
    };
    for (std::size_t a = 0; a < n; ++a) {
        for (Index i = first[a]; i < first[a + 1]; ++i) {
            const Index b = to[i];
            if (count(a, b) != 1 || count(b, static_cast<Index>(a)) != 1) return false;
        }
    }
    return true;
}

std::optional<SharedVertexMesh> try_bevel(const Topology& t, float width, int segments, float profile) {
    Builder b{t, width, segments, profile, t.positions, {}, {}, {}, {}, {}};
    if (!b.place_corners() || !b.build_faces()) return std::nullopt;
    b.build_strips();
    b.build_patches();
    SharedVertexMesh out{std::move(b.points), std::move(b.triangles)};
    return out;
}


// ---------------------------------------------------------------- bevel on curved surfaces

struct Rim {
    std::vector<Index> loop;  // vertices in order; the loop's edges a->b have `left` on their left
    int left = -1;
    int right = -1;
    std::vector<float> length;  // arc length from loop[0] to each vertex
    float total = 0.0f;
    // Segments by grid cell, for finding the nearest ones fast; empty: look at every segment.
    glm::vec3 low{0.0f}, high{0.0f};  // bounds
    float cell = 0.0f;
    std::unordered_map<std::uint64_t, std::vector<Index>> cells;
};

struct Surface {
    std::vector<glm::vec3> positions;
    std::vector<Index> indices;
    std::vector<int> patch_of_triangle;
    TrianglesOfVertex triangles_of_vertex;
    std::vector<int> rim_of_vertex;  // -1 off every rim
    std::vector<Rim> rims;
    float max_sharp_angle = 0.0f;
    glm::vec3 bounds_size{0.0f};
    // Rims by coarse grid cell (their bounds grown by the width), to find the rims near an edge.
    float rim_cell = 0.0f;
    std::unordered_map<std::uint64_t, std::vector<int>> rims_in_cell;
};

Surface analyse_surface(const Mesh& mesh, float angle_degrees, const BevelEdges& edges) {
    const SharedVertexMesh welded = weld(mesh);
    Surface s;
    s.positions = welded.positions;
    s.indices = welded.indices;
    flip_slivers(s.positions, s.indices, glm::length(mesh.bounds().size()));
    s.bounds_size = mesh.bounds().size();
    const std::size_t triangles = s.indices.size() / 3;
    // Each triangle edge (corner c runs from indices[c] to the next corner's vertex) and the one
    // running back along it in the triangle across: found through each vertex's outgoing edges.
    const std::vector<Index>& idx = s.indices;
    const auto head = [&](std::size_t c) { return idx[c - c % 3 + (c % 3 + 1) % 3]; };
    std::vector<Index> first(s.positions.size() + 1, 0);
    for (const Index v : idx) ++first[v + 1];
    for (std::size_t v = 0; v < s.positions.size(); ++v) first[v + 1] += first[v];
    std::vector<Index> outgoing(idx.size());
    {
        std::vector<Index> fill(first.begin(), first.end() - 1);
        for (std::size_t c = 0; c < idx.size(); ++c) outgoing[fill[idx[c]]++] = static_cast<Index>(c);
    }
    const auto edge_from = [&](Index a, Index b) {  // the corner of the edge a -> b, or UINT32_MAX
        for (Index i = first[a]; i < first[a + 1]; ++i) {
            if (head(outgoing[i]) == b) return outgoing[i];
        }
        return UINT32_MAX;
    };
    std::vector<Index> opposite(idx.size(), UINT32_MAX);
    for (std::size_t c = 0; c < idx.size(); ++c) {
        const Index a = idx[c], b = head(c);
        for (Index i = first[a]; i < first[a + 1]; ++i) {
            if (outgoing[i] != c && head(outgoing[i]) == b) {
                throw std::invalid_argument("bevel needs a closed solid; this mesh has edges shared by more than two faces");
            }
        }
        opposite[c] = edge_from(b, a);
    }
    const auto across = [&](std::size_t c) {
        if (opposite[c] == UINT32_MAX) throw std::invalid_argument("bevel needs a closed solid; this mesh has open edges (like a plane)");
        return static_cast<std::size_t>(opposite[c] / 3);
    };
    std::vector<glm::vec3> normal(triangles, glm::vec3(0.0f));
    for (std::size_t tri = 0; tri < triangles; ++tri) {
        const glm::vec3& a = s.positions[s.indices[tri * 3]];
        const glm::vec3 n = glm::cross(s.positions[s.indices[tri * 3 + 1]] - a, s.positions[s.indices[tri * 3 + 2]] - a);
        const float l = glm::length(n);
        if (l > 0.0f) normal[tri] = n / l;
    }
    // Sharp edges between two triangles with area; a triangle without area takes no side.
    const float sharp_cos = std::cos(glm::radians(angle_degrees));
    std::unordered_map<std::uint64_t, int> rim_of_edge;  // undirected sharp edge -> rim (-1 until traced)
    std::vector<char> sharp(idx.size(), 0);                // per corner: its edge is sharp
    std::vector<int> sharp_count(s.positions.size(), 0);
    for (std::size_t tri = 0; tri < triangles; ++tri) {
        for (int k = 0; k < 3; ++k) {
            const Index a = s.indices[tri * 3 + k], b = s.indices[tri * 3 + (k + 1) % 3];
            if (a > b) continue;  // each edge once
            const std::size_t other = across(tri * 3 + static_cast<std::size_t>(k));
            if (normal[tri] == glm::vec3(0.0f) || normal[other] == glm::vec3(0.0f)) continue;
            const float d = glm::dot(normal[tri], normal[other]);
            if (d >= sharp_cos || !edges.picks(s.positions[a], s.positions[b])) continue;
            rim_of_edge[undirected(a, b)] = -1;
            sharp[tri * 3 + static_cast<std::size_t>(k)] = sharp[opposite[tri * 3 + static_cast<std::size_t>(k)]] = 1;
            ++sharp_count[a];
            ++sharp_count[b];
            s.max_sharp_angle = std::max(s.max_sharp_angle, std::acos(std::clamp(d, -1.0f, 1.0f)));
        }
    }
    if (rim_of_edge.empty()) return s;
    for (const int c : sharp_count) {
        if (c != 0 && c != 2) throw Unsupported("bevel: on a curved surface, three or more sharp edges meet at one point");
    }
    // Smooth patches.
    s.patch_of_triangle.assign(triangles, -1);
    int patches = 0;
    std::vector<std::size_t> stack;
    for (std::size_t seed = 0; seed < triangles; ++seed) {
        if (s.patch_of_triangle[seed] >= 0) continue;
        s.patch_of_triangle[seed] = patches;
        stack.assign(1, seed);
        while (!stack.empty()) {
            const std::size_t tri = stack.back();
            stack.pop_back();
            for (std::size_t k = 0; k < 3; ++k) {
                if (sharp[tri * 3 + k]) continue;
                const std::size_t other = across(tri * 3 + k);
                if (s.patch_of_triangle[other] < 0) {
                    s.patch_of_triangle[other] = patches;
                    stack.push_back(other);
                }
            }
        }
        ++patches;
    }
    // Rims: follow the sharp edges around.
    std::vector<std::vector<Index>> sharp_neighbors(s.positions.size());
    for (const auto& [k, rim] : rim_of_edge) {
        const Index a = static_cast<Index>(k >> 32), b = static_cast<Index>(k & 0xffffffffu);
        sharp_neighbors[a].push_back(b);
        sharp_neighbors[b].push_back(a);
    }
    s.rim_of_vertex.assign(s.positions.size(), -1);
    for (Index start = 0; start < s.positions.size(); ++start) {
        if (sharp_neighbors[start].empty() || s.rim_of_vertex[start] >= 0) continue;
        Rim rim;
        const int id = static_cast<int>(s.rims.size());
        Index previous = start, v = sharp_neighbors[start][0];
        rim.loop.push_back(start);
        s.rim_of_vertex[start] = id;
        while (v != start) {
            if (s.rim_of_vertex[v] >= 0) throw Unsupported("bevel: sharp edges on a curved surface that do not form simple loops");
            s.rim_of_vertex[v] = id;
            rim.loop.push_back(v);
            const Index next = sharp_neighbors[v][0] == previous ? sharp_neighbors[v][1] : sharp_neighbors[v][0];
            previous = v;
            v = next;
        }
        // Sides: the patch left of each loop edge, the same all the way round.
        for (std::size_t i = 0; i < rim.loop.size(); ++i) {
            const Index a = rim.loop[i], b = rim.loop[(i + 1) % rim.loop.size()];
            const int left = s.patch_of_triangle[edge_from(a, b) / 3];
            const int right = s.patch_of_triangle[edge_from(b, a) / 3];
            if (i == 0) {
                rim.left = left;
                rim.right = right;
            } else if (left != rim.left || right != rim.right) {
                throw Unsupported("bevel: a sharp loop on a curved surface changes sides");
            }
        }
        if (rim.left == rim.right) throw Unsupported("bevel: a sharp loop on a curved surface has the same surface on both sides");
        rim.length.assign(rim.loop.size(), 0.0f);
        for (std::size_t i = 1; i < rim.loop.size(); ++i) {
            rim.length[i] = rim.length[i - 1] + glm::length(s.positions[rim.loop[i]] - s.positions[rim.loop[i - 1]]);
        }
        rim.total = rim.length.back() + glm::length(s.positions[rim.loop.front()] - s.positions[rim.loop.back()]);
        s.rims.push_back(std::move(rim));
    }
    s.triangles_of_vertex.build(s.indices, s.positions.size());
    return s;
}

// Rims with up to this many segments are searched segment by segment instead of through their grid.
constexpr std::size_t kSmallRim = 128;

std::uint64_t cell_key(std::int64_t x, std::int64_t y, std::int64_t z) {
    const auto part = [](std::int64_t v) { return static_cast<std::uint64_t>(v) & 0x1fffffu; };
    return part(x) | (part(y) << 21) | (part(z) << 42);
}

// Files each rim segment under the grid cells its box touches. Cells are twice the width across,
// so a search for what lies within twice the width looks at no more than 27 of them.
void index_rims(Surface& s, float width) {
    s.rims_in_cell.clear();
    s.rim_cell = std::max(4.0f * width, glm::length(s.bounds_size) / 64.0f);
    const float cell = 2.0f * width;
    for (Rim& rim : s.rims) {
        rim.cells.clear();
        rim.cell = cell;
        const std::size_t n = rim.loop.size();
        rim.low = rim.high = s.positions[rim.loop[0]];
        for (const Index v : rim.loop) {
            rim.low = glm::min(rim.low, s.positions[v]);
            rim.high = glm::max(rim.high, s.positions[v]);
        }
        for (std::size_t i = 0; i < n; ++i) {
            const glm::vec3& a = s.positions[rim.loop[i]];
            const glm::vec3& b = s.positions[rim.loop[(i + 1) % n]];
            const glm::vec3 lo = glm::floor(glm::min(a, b) / cell), hi = glm::floor(glm::max(a, b) / cell);
            const glm::vec3 span = hi - lo + 1.0f;
            if (!(span.x * span.y * span.z <= 4096.0f) || glm::any(glm::greaterThan(glm::abs(hi), glm::vec3(1.0e6f)))) {
                rim.cells.clear();  // segments too long for this grid: search them all
                rim.cell = 0.0f;
                break;
            }
            for (auto x = static_cast<std::int64_t>(lo.x); x <= static_cast<std::int64_t>(hi.x); ++x) {
                for (auto y = static_cast<std::int64_t>(lo.y); y <= static_cast<std::int64_t>(hi.y); ++y) {
                    for (auto z = static_cast<std::int64_t>(lo.z); z <= static_cast<std::int64_t>(hi.z); ++z) {
                        rim.cells[cell_key(x, y, z)].push_back(static_cast<Index>(i));
                    }
                }
            }
        }
        const glm::vec3 lo = glm::floor((rim.low - width) / s.rim_cell), hi = glm::floor((rim.high + width) / s.rim_cell);
        const glm::vec3 span = hi - lo + 1.0f;
        if (!(span.x * span.y * span.z <= 4096.0f) || glm::any(glm::greaterThan(glm::max(glm::abs(lo), glm::abs(hi)), glm::vec3(1.0e6f)))) {
            s.rim_cell = 0.0f;  // a rim too big for the grid: every edge looks at every rim
        }
        if (!(s.rim_cell > 0.0f)) continue;
        for (auto x = static_cast<std::int64_t>(lo.x); x <= static_cast<std::int64_t>(hi.x); ++x) {
            for (auto y = static_cast<std::int64_t>(lo.y); y <= static_cast<std::int64_t>(hi.y); ++y) {
                for (auto z = static_cast<std::int64_t>(lo.z); z <= static_cast<std::int64_t>(hi.z); ++z) {
                    s.rims_in_cell[cell_key(x, y, z)].push_back(static_cast<int>(&rim - s.rims.data()));
                }
            }
        }
    }
    if (!(s.rim_cell > 0.0f)) s.rims_in_cell.clear();
}

// The rims that may come within `reach` of the segment a..b.
void rims_near(const Surface& s, const glm::vec3& a, const glm::vec3& b, float reach, std::vector<int>& out) {
    out.clear();
    const auto everything = [&] {
        out.clear();
        for (int r = 0; r < static_cast<int>(s.rims.size()); ++r) out.push_back(r);
    };
    if (!(s.rim_cell > 0.0f)) return everything();
    const glm::vec3 lo = glm::floor((glm::min(a, b) - reach) / s.rim_cell), hi = glm::floor((glm::max(a, b) + reach) / s.rim_cell);
    const glm::vec3 span = hi - lo + 1.0f;
    if (!(span.x * span.y * span.z <= 64.0f) || glm::any(glm::greaterThan(glm::max(glm::abs(lo), glm::abs(hi)), glm::vec3(1.0e6f)))) {
        return everything();
    }
    for (auto x = static_cast<std::int64_t>(lo.x); x <= static_cast<std::int64_t>(hi.x); ++x) {
        for (auto y = static_cast<std::int64_t>(lo.y); y <= static_cast<std::int64_t>(hi.y); ++y) {
            for (auto z = static_cast<std::int64_t>(lo.z); z <= static_cast<std::int64_t>(hi.z); ++z) {
                const auto it = s.rims_in_cell.find(cell_key(x, y, z));
                if (it != s.rims_in_cell.end()) out.insert(out.end(), it->second.begin(), it->second.end());
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
}

// The nearest point of a rim to p: distance, and arc length along the rim where it is. With the
// rim indexed, points further than a grid cell (twice the width) get kFar.
std::pair<float, float> nearest_on_rim(const Surface& s, const Rim& rim, const glm::vec3& p, bool exact = false) {
    float best = std::numeric_limits<float>::max(), at = 0.0f;
    const std::size_t n = rim.loop.size();
    const auto look = [&](std::size_t i) {
        const glm::vec3& a = s.positions[rim.loop[i]];
        const glm::vec3& b = s.positions[rim.loop[(i + 1) % n]];
        const glm::vec3 ab = b - a;
        const float l2 = glm::dot(ab, ab);
        const float t = l2 > 0.0f ? std::clamp(glm::dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
        const float d = glm::length(a + ab * t - p);
        if (d < best) {
            best = d;
            at = rim.length[i] + t * std::sqrt(l2);
        }
    };
    if (rim.cell > 0.0f) {
        const glm::vec3 lo = glm::floor((p - rim.cell) / rim.cell), hi = glm::floor((p + rim.cell) / rim.cell);
        if (glm::all(glm::lessThan(glm::abs(hi), glm::vec3(1.0e6f)))) {
            for (auto x = static_cast<std::int64_t>(lo.x); x <= static_cast<std::int64_t>(hi.x); ++x) {
                for (auto y = static_cast<std::int64_t>(lo.y); y <= static_cast<std::int64_t>(hi.y); ++y) {
                    for (auto z = static_cast<std::int64_t>(lo.z); z <= static_cast<std::int64_t>(hi.z); ++z) {
                        const auto it = rim.cells.find(cell_key(x, y, z));
                        if (it == rim.cells.end()) continue;
                        for (const Index i : it->second) look(i);
                    }
                }
            }
            if (best <= rim.cell) return {best, at};
            if (!exact) return {std::numeric_limits<float>::max(), 0.0f};
            best = std::numeric_limits<float>::max();
        }
    }
    for (std::size_t i = 0; i < n; ++i) look(i);
    return {best, at};
}

// Positions along a closed rim, made to grow steadily: past the rim's start they continue beyond its
// length, and a small step back (a cut line wavering over tiny triangles) is held level.
void unwrap(std::vector<float>& at, float total) {
    float turns = 0.0f;
    for (std::size_t i = 1; i < at.size(); ++i) {
        const float raw = at[i] + turns;
        if (raw < at[i - 1] - 0.5f * total) {
            turns += total;
            at[i] = std::max(at[i] + turns, at[i - 1]);
        } else {
            at[i] = std::max(raw, at[i - 1]);
        }
    }
}

glm::vec3 point_on_rim(const Surface& s, const Rim& rim, float at) {
    at = std::fmod(at, rim.total);
    if (at < 0.0f) at += rim.total;
    const std::size_t n = rim.loop.size();
    const std::size_t i = static_cast<std::size_t>(std::upper_bound(rim.length.begin(), rim.length.end(), at) - rim.length.begin()) - 1;
    const glm::vec3& a = s.positions[rim.loop[i]];
    const glm::vec3& b = s.positions[rim.loop[(i + 1) % n]];
    const float l = (i + 1 < n ? rim.length[i + 1] : rim.total) - rim.length[i];
    return l > 0.0f ? a + (b - a) * ((at - rim.length[i]) / l) : a;
}

constexpr float kFar = std::numeric_limits<float>::max();

// The rim segments that may come within `reach` of the segment a..b: all of them for a rim without
// a grid, or one long enough to need too many cells.
void rim_segments_near(const Surface& s, const Rim& rim, const glm::vec3& a, const glm::vec3& b, float reach, std::vector<Index>& out) {
    out.clear();
    const auto everything = [&] {
        out.clear();
        for (Index i = 0; i < rim.loop.size(); ++i) out.push_back(i);
    };
    if (!(rim.cell > 0.0f)) return everything();
    if (rim.loop.size() <= kSmallRim) {
        // A short rim: test each segment's bounds, cheaper than the grid.
        const glm::vec3 lo = glm::min(a, b) - reach, hi = glm::max(a, b) + reach;
        const std::size_t n = rim.loop.size();
        for (Index i = 0; i < n; ++i) {
            const glm::vec3& p = s.positions[rim.loop[i]];
            const glm::vec3& q = s.positions[rim.loop[(i + 1) % n]];
            if (glm::any(glm::lessThan(glm::max(p, q), lo)) || glm::any(glm::greaterThan(glm::min(p, q), hi))) continue;
            out.push_back(i);
        }
        return;
    }
    const glm::vec3 lo = glm::floor((glm::min(a, b) - reach) / rim.cell), hi = glm::floor((glm::max(a, b) + reach) / rim.cell);
    const glm::vec3 span = hi - lo + 1.0f;
    if (!(span.x * span.y * span.z <= 512.0f) || glm::any(glm::greaterThan(glm::max(glm::abs(lo), glm::abs(hi)), glm::vec3(1.0e6f)))) {
        return everything();
    }
    for (auto x = static_cast<std::int64_t>(lo.x); x <= static_cast<std::int64_t>(hi.x); ++x) {
        for (auto y = static_cast<std::int64_t>(lo.y); y <= static_cast<std::int64_t>(hi.y); ++y) {
            for (auto z = static_cast<std::int64_t>(lo.z); z <= static_cast<std::int64_t>(hi.z); ++z) {
                const auto it = rim.cells.find(cell_key(x, y, z));
                if (it != rim.cells.end()) out.insert(out.end(), it->second.begin(), it->second.end());
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
}

float distance_among(const Surface& s, const Rim& rim, const std::vector<Index>& segments, const glm::vec3& p) {
    float best = std::numeric_limits<float>::max();
    const std::size_t n = rim.loop.size();
    for (const Index i : segments) {
        const glm::vec3& a = s.positions[rim.loop[i]];
        const glm::vec3 ab = s.positions[rim.loop[(i + 1) % n]] - a;
        const float l2 = glm::dot(ab, ab);
        const float t = l2 > 0.0f ? std::clamp(glm::dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
        best = std::min(best, glm::length(a + ab * t - p));
    }
    return best;
}

// Where along a..b (a within the width of the rim, b not) the distance from the rim reaches the
// width, as a fraction of the way.
float to_width(const Surface& s, const Rim& rim, const glm::vec3& a, const glm::vec3& b, float width, std::vector<Index>& scratch) {
    rim_segments_near(s, rim, a, b, width, scratch);
    // Regula falsi, Illinois style (the end that stays put has its value halved), which settles in a
    // few steps where the distance is smooth along the edge; plain halving where it is not.
    const float tolerance = 1e-3f * width / std::max(glm::length(b - a), 1e-30f);
    float lo = 0.0f, hi = 1.0f;
    float f_lo = distance_among(s, rim, scratch, a) - width, f_hi = distance_among(s, rim, scratch, b) - width;
    if (!(f_lo < 0.0f) || !(f_hi >= 0.0f)) {
        f_lo = -1.0f;
        f_hi = 1.0f;
    }
    int side = 0;
    for (int step = 0; step < 40 && hi - lo > tolerance; ++step) {
        float mid = lo + (hi - lo) * (f_lo / (f_lo - f_hi));
        if (!(mid > lo && mid < hi) || step % 8 == 7) mid = 0.5f * (lo + hi);
        const float f = distance_among(s, rim, scratch, a + (b - a) * mid) - width;
        if (std::abs(f) < 1e-5f * width) return mid;
        if (f < 0.0f) {
            lo = mid;
            f_lo = f;
            if (side == -1) f_hi *= 0.5f;
            side = -1;
        } else {
            hi = mid;
            f_hi = f;
            if (side == 1) f_lo *= 0.5f;
            side = 1;
        }
    }
    return 0.5f * (lo + hi);
}

// Distances from the rims, spreading out from them while under the width; vertices further away
// keep kFar.
void rim_distances(const Surface& s, float width, std::vector<float>& distance, std::vector<int>& nearest) {
    const std::size_t vertices = s.positions.size();
    distance.assign(vertices, kFar);
    nearest.assign(vertices, -1);
    std::vector<Index> queue;
    for (Index v = 0; v < vertices; ++v) {
        if (s.rim_of_vertex[v] < 0) continue;
        distance[v] = 0.0f;
        nearest[v] = s.rim_of_vertex[v];
        queue.push_back(v);
    }
    std::vector<char> expanded(vertices, 0);
    std::vector<int> measured(vertices, -1);  // the rim each vertex was last measured from: its neighbours ask again
    for (std::size_t q = 0; q < queue.size(); ++q) {
        const Index v = queue[q];
        if (expanded[v]) continue;
        expanded[v] = 1;
        const Rim& rim = s.rims[static_cast<std::size_t>(nearest[v])];
        for (const Index tri : s.triangles_of_vertex[v]) {
            for (int k = 0; k < 3; ++k) {
                const Index u = s.indices[tri * 3 + k];
                if (s.rim_of_vertex[u] >= 0 || expanded[u] || measured[u] == nearest[v]) continue;
                measured[u] = nearest[v];
                const float d = nearest_on_rim(s, rim, s.positions[u]).first;
                if (d < distance[u]) {
                    distance[u] = d;
                    nearest[u] = nearest[v];
                }
                if (distance[u] < width) queue.push_back(u);
            }
        }
    }
}

// The closest points of segments p0..p1 and q0..q1: the fraction along the first, and the distance.
std::pair<float, float> closest_between(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& q0, const glm::vec3& q1) {
    const glm::vec3 d1 = p1 - p0, d2 = q1 - q0, r = p0 - q0;
    const float a = glm::dot(d1, d1), e = glm::dot(d2, d2), f = glm::dot(d2, r);
    float s = 0.0f, t = 0.0f;
    if (a <= 1e-30f && e <= 1e-30f) return {0.0f, glm::length(r)};
    if (a <= 1e-30f) {
        t = std::clamp(f / e, 0.0f, 1.0f);
    } else {
        const float c = glm::dot(d1, r);
        if (e <= 1e-30f) {
            s = std::clamp(-c / a, 0.0f, 1.0f);
        } else {
            const float b = glm::dot(d1, d2), denominator = a * e - b * b;
            s = denominator > 1e-30f ? std::clamp((b * f - c * e) / denominator, 0.0f, 1.0f) : 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f) {
                t = 0.0f;
                s = std::clamp(-c / a, 0.0f, 1.0f);
            } else if (t > 1.0f) {
                t = 1.0f;
                s = std::clamp((b - c) / a, 0.0f, 1.0f);
            }
        }
    }
    return {s, glm::length(p0 + d1 * s - (q0 + d2 * t))};
}

// Splits the edges whose two ends are within the width of a rim but whose middle is not (a
// cylinder's wall between its two rims, a disc whose every corner is on its rim), so the cut at the
// width has vertices on both sides of it. Returns false when nothing needed splitting.
// `fresh` marks the triangles to look at (all at first; after a round, the ones it made) and is
// updated for the next round.
bool refine(Surface& s, float width, std::vector<float>& distance, std::vector<int>& nearest, std::vector<char>& fresh) {
    rim_distances(s, width, distance, nearest);
    const std::size_t triangles = s.indices.size() / 3;
    // The edges to look at: both ends within the width (split when the middle is not), or both
    // beyond it (split when the edge passes within it on the way, as the long edge of a big facet
    // going past a hole does, where it comes nearest the rim). Each is a search of its own, so
    // they run in parallel, then the splits are made in a fixed order.
    struct Edge {
        std::uint64_t key;
        Index a, b;
        bool split = false;
        glm::vec3 point{0.0f};
    };
    std::vector<Edge> edges;
    for (std::size_t tri = 0; tri < triangles; ++tri) {
        if (!fresh[tri]) continue;
        for (int k = 0; k < 3; ++k) {
            const Index a = s.indices[tri * 3 + k], b = s.indices[tri * 3 + (k + 1) % 3];
            if ((distance[a] < width) != (distance[b] < width)) continue;
            edges.push_back({undirected(a, b), a, b});
        }
    }
    std::sort(edges.begin(), edges.end(), [](const Edge& x, const Edge& y) { return x.key < y.key; });
    edges.erase(std::unique(edges.begin(), edges.end(), [](const Edge& x, const Edge& y) { return x.key == y.key; }), edges.end());
    in_parallel(edges.size(), 4096, [&](std::size_t begin, std::size_t end) {
        std::vector<Index> scratch;
        std::vector<int> candidates;
        for (std::size_t i = begin; i < end; ++i) {
            Edge& edge = edges[i];
            const Index a = edge.a, b = edge.b;
            if (distance[a] < width) {
                const glm::vec3 m = 0.5f * (s.positions[a] + s.positions[b]);
                float d = nearest_on_rim(s, s.rims[static_cast<std::size_t>(nearest[a])], m).first;
                if (nearest[b] != nearest[a]) d = std::min(d, nearest_on_rim(s, s.rims[static_cast<std::size_t>(nearest[b])], m).first);
                edge.split = d >= width;
                edge.point = m;
                continue;
            }
            const glm::vec3 pa = s.positions[a], pb = s.positions[b];
            const glm::vec3 lo = glm::min(pa, pb) - width, hi = glm::max(pa, pb) + width;
            float best = width, at = 0.0f;
            rims_near(s, pa, pb, width, candidates);
            for (const int r : candidates) {
                const Rim& rim = s.rims[static_cast<std::size_t>(r)];
                if (glm::any(glm::lessThan(hi, rim.low)) || glm::any(glm::greaterThan(lo, rim.high))) continue;
                rim_segments_near(s, rim, pa, pb, width, scratch);
                const std::size_t n = rim.loop.size();
                for (const Index j : scratch) {
                    const auto [t, d] = closest_between(pa, pb, s.positions[rim.loop[j]], s.positions[rim.loop[(j + 1) % n]]);
                    if (d < best) {
                        best = d;
                        at = t;
                    }
                }
            }
            edge.split = best < width;
            edge.point = pa + (pb - pa) * std::clamp(at, 0.1f, 0.9f);
        }
    });
    std::unordered_map<std::uint64_t, Index> middle;
    for (const Edge& edge : edges) {
        if (!edge.split) continue;
        middle.emplace(edge.key, static_cast<Index>(s.positions.size()));
        s.positions.push_back(edge.point);
        s.rim_of_vertex.push_back(-1);
    }
    if (middle.empty()) return false;
    std::vector<Index> indices;
    std::vector<int> patches;
    std::vector<char> made;
    indices.reserve(s.indices.size() * 2);
    bool split_here = false;
    const auto add = [&](Index a, Index b, Index c, int patch) {
        indices.insert(indices.end(), {a, b, c});
        patches.push_back(patch);
        made.push_back(split_here ? 1 : 0);
    };
    for (std::size_t tri = 0; tri < triangles; ++tri) {
        const Index c[3] = {s.indices[tri * 3], s.indices[tri * 3 + 1], s.indices[tri * 3 + 2]};
        Index m[3];  // middle of edge k -> k+1, or UINT32_MAX
        int splits = 0;
        for (int k = 0; k < 3; ++k) {
            const auto it = middle.find(undirected(c[k], c[(k + 1) % 3]));
            m[k] = it == middle.end() ? UINT32_MAX : it->second;
            splits += it == middle.end() ? 0 : 1;
        }
        const int patch = s.patch_of_triangle[tri];
        split_here = splits > 0;
        if (splits == 0) {
            add(c[0], c[1], c[2], patch);
        } else if (splits == 3) {
            add(c[0], m[0], m[2], patch);
            add(m[0], c[1], m[1], patch);
            add(m[2], m[1], c[2], patch);
            add(m[0], m[1], m[2], patch);
        } else {
            // Turn the triangle so that edge 0 is split and, with two splits, edge 1 too.
            int r = 0;
            if (splits == 1) {
                while (m[r] == UINT32_MAX) ++r;
            } else {
                while (m[r] == UINT32_MAX || m[(r + 1) % 3] == UINT32_MAX) ++r;
            }
            const Index a = c[r], b = c[(r + 1) % 3], d = c[(r + 2) % 3];
            const Index ab = m[r], bd = m[(r + 1) % 3];
            if (splits == 1) {
                add(a, ab, d, patch);
                add(ab, b, d, patch);
            } else {
                add(ab, b, bd, patch);
                add(a, ab, bd, patch);
                add(a, bd, d, patch);
            }
        }
    }
    s.indices = std::move(indices);
    s.patch_of_triangle = std::move(patches);
    fresh = std::move(made);
    s.triangles_of_vertex.build(s.indices, s.positions.size());
    return true;
}

struct CurvedBevel {
    SharedVertexMesh geometry;
    std::size_t surface_triangles = 0;  // the triangles before this are the cut surface, then the strips
    std::vector<char> on_cut;           // per vertex: on a line where a strip meets the surface
};

std::optional<CurvedBevel> try_curved_bevel(Surface s, float width, int segments, float shape) {
    index_rims(s, width);
    // A width the surface has no room for makes every round split everything: give up early.
    const std::size_t limit = std::max<std::size_t>(16 * s.indices.size(), 300'000);
    std::vector<float> distance;
    std::vector<int> nearest;
    bool settled = false;
    std::vector<char> fresh(s.indices.size() / 3, 1);
    for (int round = 0; round < 6; ++round) {
        if (!refine(s, width, distance, nearest, fresh)) {
            settled = true;  // nothing split: the distances still hold
            break;
        }
        if (s.indices.size() > limit) return std::nullopt;
    }
    std::vector<glm::vec3> points = s.positions;
    std::vector<Index> out;
    const auto add_point = [&](const glm::vec3& p) {
        points.push_back(p);
        return static_cast<Index>(points.size() - 1);
    };
   
    if (!settled) rim_distances(s, width, distance, nearest);
   

    // Cut every triangle at the width; keep the part away from the rims.
    std::unordered_map<std::uint64_t, Index> crossing;  // undirected edge -> cut point
    std::unordered_map<Index, int> rim_of_point;
    std::unordered_map<Index, Index> boundary_next;  // cut line, in the kept triangles' winding
    std::unordered_map<Index, int> patch_of_point;
    const std::size_t expected = 64 + s.rims.size() * 64;
    crossing.reserve(expected * 2);
    rim_of_point.reserve(expected * 2);
    boundary_next.reserve(expected);
    patch_of_point.reserve(expected);
    // Where along each edge that crosses the width the distance from the rim reaches it: found
    // exactly, since on thin triangles running beside the rim it is far from linear along the edge.
    // Each is a search of its own, so they run in parallel first.
    struct Crossing {
        std::uint64_t key;
        Index inside, outside;
        float t;
    };
    std::vector<Crossing> crossings;
    for (std::size_t tri = 0; tri * 3 < s.indices.size(); ++tri) {
        for (int k = 0; k < 3; ++k) {
            const Index a = s.indices[tri * 3 + static_cast<std::size_t>(k)], b = s.indices[tri * 3 + static_cast<std::size_t>((k + 1) % 3)];
            const bool in_a = distance[a] < width, in_b = distance[b] < width;
            if (in_a == in_b) continue;
            const Index inside = in_a ? a : b, outside = in_a ? b : a;
            crossings.push_back({undirected(inside, outside), inside, outside, 0.0f});
        }
    }
    std::sort(crossings.begin(), crossings.end(), [](const Crossing& x, const Crossing& y) { return x.key < y.key; });
    crossings.erase(std::unique(crossings.begin(), crossings.end(), [](const Crossing& x, const Crossing& y) { return x.key == y.key; }),
                    crossings.end());
    in_parallel(crossings.size(), 1024, [&](std::size_t begin, std::size_t end) {
        std::vector<Index> segments;
        for (std::size_t i = begin; i < end; ++i) {
            Crossing& c = crossings[i];
            const Rim& rim = s.rims[static_cast<std::size_t>(nearest[c.inside])];
            const glm::vec3 from = s.positions[c.inside], to = s.positions[c.outside];
            if (nearest_on_rim(s, rim, to).first >= width) {
                c.t = to_width(s, rim, from, to, width, segments);
            } else {
                c.t = (width - distance[c.inside]) / (distance[c.outside] - distance[c.inside]);  // nearer another rim
            }
        }
    });
    std::vector<Index> scratch;
    const auto cut = [&](Index inside, Index outside) -> Index {
        const std::uint64_t k = undirected(inside, outside);
        if (const auto it = crossing.find(k); it != crossing.end()) return it->second;
        const auto found = std::lower_bound(crossings.begin(), crossings.end(), k, [](const Crossing& x, std::uint64_t v) { return x.key < v; });
        float t = found->t;
        Index p;
        if (t > 0.99f) {
            p = outside;  // nearly on the outer vertex: cut through it
        } else {
            t = std::max(t, 0.01f);
            p = add_point(s.positions[inside] + (s.positions[outside] - s.positions[inside]) * t);
        }
        crossing.emplace(k, p);
        return p;
    };
    for (std::size_t tri = 0; tri * 3 < s.indices.size(); ++tri) {
        const Index c[3] = {s.indices[tri * 3], s.indices[tri * 3 + 1], s.indices[tri * 3 + 2]};
        bool in[3];
        int count = 0;
        for (int k = 0; k < 3; ++k) count += (in[k] = distance[c[k]] < width) ? 1 : 0;
        if (count == 0) {
            out.insert(out.end(), {c[0], c[1], c[2]});
            continue;
        }
        if (count == 3) continue;
        // At most four corners: two kept vertices and two cut points.
        Index polygon[4];
        bool is_cut[4];
        std::size_t n = 0;
        for (int k = 0; k < 3; ++k) {
            const int next = (k + 1) % 3;
            if (!in[k]) {
                polygon[n] = c[k];
                is_cut[n++] = false;
            }
            if (in[k] != in[next]) {
                const Index inner = in[k] ? c[k] : c[next];
                const Index p = cut(inner, in[k] ? c[next] : c[k]);
                polygon[n] = p;
                is_cut[n++] = true;
                rim_of_point[p] = nearest[inner];
            }
        }
        // The cut line runs between the two cut points, which follow each other round the polygon.
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t j = (i + 1) % n;
            if (!is_cut[i] || !is_cut[j]) continue;
            if (polygon[i] == polygon[j]) break;
            if (!boundary_next.emplace(polygon[i], polygon[j]).second) return std::nullopt;  // cut lines touch
            const int patch = s.patch_of_triangle[tri];
            if (!patch_of_point.emplace(polygon[i], patch).second && patch_of_point[polygon[i]] != patch) return std::nullopt;
            break;
        }
        for (std::size_t i = 1; i + 1 < n; ++i) {
            if (polygon[0] == polygon[i] || polygon[i] == polygon[i + 1] || polygon[0] == polygon[i + 1]) continue;
            out.insert(out.end(), {polygon[0], polygon[i], polygon[i + 1]});
        }
    }

    // Cut points almost on top of each other (cuts of the tiny edges booleans leave) become one, so
    // nothing later welds them into a fold: along each cut line, a point closer than a small
    // fraction of the width to the next joins it, unless that would turn a triangle over.
    {
        const float close = std::max(0.3f * width, 1e-5f * glm::length(s.bounds_size));
        std::vector<char> on_line(points.size(), 0);
        for (const auto& [p, q] : boundary_next) on_line[p] = 1;
        std::vector<std::vector<std::size_t>> triangles_at(points.size());  // cut point -> triangles using it
        for (std::size_t t = 0; t * 3 < out.size(); ++t) {
            for (int k = 0; k < 3; ++k) {
                if (on_line[out[t * 3 + k]]) triangles_at[out[t * 3 + k]].push_back(t);
            }
        }
        const auto normal_of = [&](Index a, Index b, Index c) { return glm::cross(points[b] - points[a], points[c] - points[a]); };
        std::unordered_map<Index, Index> join;
        const auto find = [&](Index p) {
            for (auto it = join.find(p); it != join.end(); it = join.find(p)) p = it->second;
            return p;
        };
        for (const auto& [p0, q0] : boundary_next) {
            const Index p = find(p0), q = find(q0);
            if (p == q || glm::length(points[p] - points[q]) >= close) continue;
            bool turns_over = false;
            for (const std::size_t t : triangles_at[q]) {
                Index c[3] = {out[t * 3], out[t * 3 + 1], out[t * 3 + 2]};
                if (c[0] == p || c[1] == p || c[2] == p || c[0] == c[1] || c[1] == c[2] || c[0] == c[2]) continue;
                const glm::vec3 before = normal_of(c[0], c[1], c[2]);
                for (Index& v : c) v = v == q ? p : v;
                if (glm::dot(before, normal_of(c[0], c[1], c[2])) <= 0.0f) turns_over = true;
            }
            if (turns_over) continue;
            for (const std::size_t t : triangles_at[q]) {
                for (int k = 0; k < 3; ++k) {
                    if (out[t * 3 + k] == q) out[t * 3 + k] = p;
                }
            }
            std::vector<std::size_t>& to = triangles_at[p];
            to.insert(to.end(), triangles_at[q].begin(), triangles_at[q].end());
            triangles_at[q].clear();
            join[q] = p;
        }
        if (!join.empty()) {
            std::vector<Index> kept;
            kept.reserve(out.size());
            for (std::size_t q = 0; q + 2 < out.size(); q += 3) {
                if (out[q] == out[q + 1] || out[q + 1] == out[q + 2] || out[q] == out[q + 2]) continue;
                kept.insert(kept.end(), {out[q], out[q + 1], out[q + 2]});
            }
            out = std::move(kept);
            std::unordered_map<Index, Index> next;
            for (const auto& [p, q] : boundary_next) {
                const Index a = find(p), b = find(q);
                if (a == b) continue;
                if (!next.emplace(a, b).second) return std::nullopt;
                rim_of_point[a] = rim_of_point.at(p);
                patch_of_point[a] = patch_of_point.at(p);
            }
            boundary_next = std::move(next);
        }
    }

   
    // The cut lines: one closed line per side of each rim.
    std::vector<std::vector<Index>> line_of(s.rims.size() * 2);
    std::unordered_map<Index, char> used;
    for (const auto& [start, next0] : boundary_next) {
        if (used[start]) continue;
        std::vector<Index> line;
        Index p = start;
        const int rim = rim_of_point.at(start);
        const int patch = patch_of_point.at(start);
        do {
            if (used[p] || rim_of_point.at(p) != rim) return std::nullopt;  // the cuts of two rims meet
            used[p] = 1;
            line.push_back(p);
            const auto it = boundary_next.find(p);
            if (it == boundary_next.end()) return std::nullopt;
            p = it->second;
        } while (p != start);
        const Rim& r = s.rims[static_cast<std::size_t>(rim)];
        const int side = patch == r.left ? 0 : patch == r.right ? 1 : -1;
        if (side < 0 || !line_of[static_cast<std::size_t>(rim) * 2 + static_cast<std::size_t>(side)].empty() || line.size() < 3) return std::nullopt;
        line_of[static_cast<std::size_t>(rim) * 2 + static_cast<std::size_t>(side)] = std::move(line);
    }

    // Each rim's two cut lines, run the rim's way from about the same place, with their positions
    // along the rim.
    struct Lines {
        std::vector<Index> line[2];
        std::vector<float> at[2];
        bool reversed[2] = {false, false};
        float near = 0.0f;  // see below
    };
    std::vector<Lines> prepared(s.rims.size());
    for (std::size_t r = 0; r < s.rims.size(); ++r) {
        const Rim& rim = s.rims[r];
        Lines& L = prepared[r];
        for (int side = 0; side < 2; ++side) {
            std::vector<Index>& line = L.line[side];
            std::vector<float>& at = L.at[side];
            line = line_of[r * 2 + static_cast<std::size_t>(side)];
            if (line.empty()) return std::nullopt;
            for (const Index p : line) at.push_back(nearest_on_rim(s, rim, points[p], true).second);
            float turn = 0.0f;
            for (std::size_t i = 0; i < at.size(); ++i) {
                float step = at[(i + 1) % at.size()] - at[i];
                if (step > 0.5f * rim.total) step -= rim.total;
                if (step < -0.5f * rim.total) step += rim.total;
                turn += step;
            }
            if (std::abs(std::abs(turn) - rim.total) > 0.25f * rim.total) return std::nullopt;  // does not go once round
            L.reversed[side] = turn < 0.0f;
            if (L.reversed[side]) {
                std::reverse(line.begin(), line.end());
                std::reverse(at.begin(), at.end());
            }
        }
        // The kept surface runs each cut line one way; the strip must run it the other way.
        if (L.reversed[0] == L.reversed[1]) return std::nullopt;
        // The first line from its lowest position; the second from its point nearest that.
        for (int side = 0; side < 2; ++side) {
            std::vector<Index>& line = L.line[side];
            std::vector<float>& at = L.at[side];
            std::size_t first = 0;
            if (side == 0) {
                first = static_cast<std::size_t>(std::min_element(at.begin(), at.end()) - at.begin());
            } else {
                float best = std::numeric_limits<float>::max();
                for (std::size_t j = 0; j < at.size(); ++j) {
                    float d = std::fmod(at[j] - L.at[0][0], rim.total);
                    if (d > 0.5f * rim.total) d -= rim.total;
                    if (d < -0.5f * rim.total) d += rim.total;
                    if (std::abs(d) < best) {
                        best = std::abs(d);
                        first = j;
                    }
                }
            }
            std::rotate(line.begin(), line.begin() + static_cast<std::ptrdiff_t>(first), line.end());
            std::rotate(at.begin(), at.begin() + static_cast<std::ptrdiff_t>(first), at.end());
            unwrap(at, rim.total);
        }
        const float shift = std::round((L.at[0][0] - L.at[1][0]) / rim.total) * rim.total;
        for (float& t : L.at[1]) t += shift;
    }

       // Matching points: each cut line gets a point across from every point of the other one, and
    // long stretches get points in between, so the strip joins them one to one instead of fanning
    // one point out to many (fans twist the strip). A new point lies on the curve at the width,
    // inside the kept triangle along that stretch, which is split to take it in.
    {
        std::unordered_map<std::uint64_t, std::size_t> triangle_of_cut;  // directed cut edge -> kept triangle
        for (std::size_t t = 0; t * 3 < out.size(); ++t) {
            for (int k = 0; k < 3; ++k) {
                const Index a = out[t * 3 + k], b = out[t * 3 + (k + 1) % 3];
                if (const auto it = boundary_next.find(a); it != boundary_next.end() && it->second == b) triangle_of_cut[key(a, b)] = t;
            }
        }
        struct Split {
            Index from = 0, to = 0;                     // the cut edge in the triangle's winding
            std::vector<std::pair<float, Index>> added;  // fraction from `from`, point
        };
        std::unordered_map<std::size_t, Split> splits;
        const float step = std::max(width, 1e-6f);
        for (std::size_t r = 0; r < s.rims.size(); ++r) {
            const Rim& rim = s.rims[r];
            Lines& L = prepared[r];
            const float start = L.at[0][0];
            std::vector<float> targets;
            for (int side = 0; side < 2; ++side) {
                for (float t : L.at[side]) {
                    while (t < start) t += rim.total;
                    while (t >= start + rim.total) t -= rim.total;
                    targets.push_back(t);
                }
            }
            std::sort(targets.begin(), targets.end());
            // Points this close along the rim count as across from each other already.
            L.near = 0.5f * rim.total / static_cast<float>(std::max(L.at[0].size(), L.at[1].size()));
            std::vector<float> filled;
            for (std::size_t i = 0; i < targets.size(); ++i) {
                filled.push_back(targets[i]);
                const float next = i + 1 < targets.size() ? targets[i + 1] : targets[0] + rim.total;
                const int extra = static_cast<int>((next - targets[i]) / step);
                for (int k = 1; k <= extra; ++k) filled.push_back(targets[i] + (next - targets[i]) * static_cast<float>(k) / static_cast<float>(extra + 1));
            }
            for (int side = 0; side < 2; ++side) {
                std::vector<Index>& line = L.line[side];
                std::vector<float>& at = L.at[side];
                const std::size_t n = line.size();
                std::vector<std::vector<std::pair<float, Index>>> inserted(n);
                const float base = at[0];
                for (float t : filled) {
                    while (t < base) t += rim.total;
                    while (t >= base + rim.total) t -= rim.total;
                    const auto after = std::upper_bound(at.begin(), at.end(), t);
                    if (after == at.begin()) continue;  // rounding left it just before the start
                    const std::size_t i = static_cast<std::size_t>(after - at.begin()) - 1;
                    const float from = at[i], to = i + 1 < n ? at[i + 1] : at[0] + rim.total;
                    const float gap = std::max(0.15f * std::min(width, to - from), L.near);
                    if (t - from < gap || to - t < gap) continue;
                    const Index p = line[i], q = line[(i + 1) % n];
                    const std::uint64_t edge = L.reversed[side] ? key(q, p) : key(p, q);
                    const auto found = triangle_of_cut.find(edge);
                    if (found == triangle_of_cut.end()) continue;
                    const std::size_t tri = found->second;
                    Split& split = splits[tri];
                    const Index u = static_cast<Index>(edge >> 32), v = static_cast<Index>(edge & 0xffffffffu);
                    if (!split.added.empty() && (split.from != u || split.to != v)) continue;  // already split along another edge
                    split.from = u;
                    split.to = v;
                    Index x = out[tri * 3];
                    for (int k = 0; k < 3; ++k) {
                        if (out[tri * 3 + k] != u && out[tri * 3 + k] != v) x = out[tri * 3 + k];
                    }
                    const float f = (t - from) / (to - from);
                    const glm::vec3 chord = points[p] + (points[q] - points[p]) * f;
                    // Out from the chord towards the triangle's far corner, to the width.
                    glm::vec3 m = chord;
                    if (nearest_on_rim(s, rim, chord).first < width) {
                        float lo = 0.0f, hi = 0.5f;
                        const glm::vec3 toward = points[x] - chord;
                        if (nearest_on_rim(s, rim, chord + toward * hi).first >= width) {
                            lo = hi = 0.5f * to_width(s, rim, chord, chord + toward * 0.5f, width, scratch);
                        } else {
                            lo = hi;  // as far as is safe inside the triangle
                        }
                        m = chord + toward * (0.5f * (lo + hi));
                    }
                    const Index added = add_point(m);
                    split.added.emplace_back(L.reversed[side] ? 1.0f - f : f, added);
                    inserted[i].emplace_back(t, added);
                }
                std::vector<Index> new_line;
                std::vector<float> new_at;
                for (std::size_t i = 0; i < n; ++i) {
                    new_line.push_back(line[i]);
                    new_at.push_back(at[i]);
                    std::sort(inserted[i].begin(), inserted[i].end());
                    for (const auto& [t, point] : inserted[i]) {
                        new_line.push_back(point);
                        new_at.push_back(t);
                    }
                }
                line = std::move(new_line);
                at = std::move(new_at);
            }
        }
        for (auto& [tri, split] : splits) {
            Index x = 0;
            for (int k = 0; k < 3; ++k) {
                if (out[tri * 3 + k] != split.from && out[tri * 3 + k] != split.to) x = out[tri * 3 + k];
            }
            std::sort(split.added.begin(), split.added.end());
            std::vector<Index> chain{split.from};
            for (const auto& [f, point] : split.added) chain.push_back(point);
            chain.push_back(split.to);
            out[tri * 3] = chain[0];
            out[tri * 3 + 1] = chain[1];
            out[tri * 3 + 2] = x;
            for (std::size_t k = 1; k + 1 < chain.size(); ++k) out.insert(out.end(), {chain[k], chain[k + 1], x});
        }
    }

    const std::size_t surface_triangles = out.size() / 3;
    // Strips joining the two cut lines of each rim.
    for (std::size_t r = 0; r < s.rims.size(); ++r) {
        const Rim& rim = s.rims[r];
        Lines& L = prepared[r];
        std::vector<Index>* lines = L.line;
        const bool flip = L.reversed[0];

        const auto profile = [&](std::size_t i, std::size_t j) {
            const Index a = lines[0][i % lines[0].size()];
            const Index b = lines[1][j % lines[1].size()];
            std::vector<Index> row{a};
            const glm::vec3 pa = points[a], pb = points[b];
            if (segments > 1 && a != b) {
                // The corner: the rim's point nearest both ends (the positions along the rim are
                // held level where a cut line wavers, so they can lag the points themselves).
                const glm::vec3 control = point_on_rim(s, rim, nearest_on_rim(s, rim, 0.5f * (pa + pb), true).second);
                const float weight = profile_weight(pa, control, pb);
                for (int k = 1; k < segments; ++k) {
                    const float t = static_cast<float>(k) / static_cast<float>(segments);
                    row.push_back(add_point(profile_point(pa, control, pb, t, weight, shape)));
                }
            }
            row.push_back(b);
            return row;
        };
        const auto triangle = [&](Index a, Index b, Index c) {
            if (a == b || b == c || c == a) return;
            if (flip) out.insert(out.end(), {a, c, b});
            else out.insert(out.end(), {a, b, c});
        };
        const std::size_t na = lines[0].size(), nb = lines[1].size();
        const std::vector<float>& at0 = L.at[0];
        const std::vector<float>& bt = L.at[1];
        const auto a_at = [&](std::size_t i) { return i < na ? at0[i] : at0[i - na] + rim.total; };
        const auto b_at = [&](std::size_t j) { return j < nb ? bt[j] : bt[j - nb] + rim.total; };

        std::size_t i = 0, j = 0;
        const std::vector<Index> first_row = profile(0, 0);
        std::vector<Index> previous = first_row;
        while (i < na || j < nb) {
            // Points across from each other step together: one row per pair, not a zigzag of two.
            const float da = i < na ? a_at(i + 1) - a_at(i) : 0.0f, db = j < nb ? b_at(j + 1) - b_at(j) : 0.0f;
            const bool both = i < na && j < nb && std::abs(a_at(i + 1) - b_at(j + 1)) <= std::max(0.25f * std::min(da, db), L.near);
            const bool step_a = both || j >= nb || (i < na && a_at(i + 1) <= b_at(j + 1));
            const bool step_b = both || !step_a;
            if (step_a) ++i;
            if (step_b) ++j;
            // Back at the start, the first row closes the strip.
            std::vector<Index> row = (i == na && j == nb) ? first_row : profile(i, j);
            for (std::size_t k = 0; k + 1 < previous.size(); ++k) {
                triangle(previous[k], previous[k + 1], row[k + 1]);
                triangle(previous[k], row[k + 1], row[k]);
            }
            previous = std::move(row);
        }
    }

    // Keep only the points in use.
    std::vector<Index> remap(points.size(), UINT32_MAX);
    CurvedBevel result;
    SharedVertexMesh& g = result.geometry;
    for (Index& v : out) {
        if (remap[v] == UINT32_MAX) {
            remap[v] = static_cast<Index>(g.positions.size());
            g.positions.push_back(points[v]);
        }
        v = remap[v];
    }
    g.indices = std::move(out);
    result.surface_triangles = surface_triangles;
    result.on_cut.assign(g.positions.size(), 0);
    for (const Lines& L : prepared) {
        for (const std::vector<Index>& line : L.line) {
            for (const Index p : line) {
                if (remap[p] != UINT32_MAX) result.on_cut[remap[p]] = 1;
            }
        }
    }
    return result;
}


// True when a patch beside a rim is curved (not all one plane), where the flat method cannot work.
bool curved_beside_rim(const Surface& s) {
    std::vector<char> by_patch;
    for (const Rim& rim : s.rims) {
        for (const int patch : {rim.left, rim.right}) {
            if (patch >= static_cast<int>(by_patch.size())) by_patch.resize(static_cast<std::size_t>(patch) + 1, 0);
            by_patch[static_cast<std::size_t>(patch)] = 1;
        }
    }
    std::vector<glm::vec3> first(by_patch.size(), glm::vec3(0.0f));
    const float cos_limit = std::cos(glm::radians(0.5f));
    for (std::size_t tri = 0; tri * 3 < s.indices.size(); ++tri) {
        const int patch = s.patch_of_triangle[tri];
        if (patch < 0 || patch >= static_cast<int>(by_patch.size()) || !by_patch[static_cast<std::size_t>(patch)]) continue;
        const glm::vec3& a = s.positions[s.indices[tri * 3]];
        const glm::vec3 n = glm::cross(s.positions[s.indices[tri * 3 + 1]] - a, s.positions[s.indices[tri * 3 + 2]] - a);
        const float l = glm::length(n);
        if (!(l > 0.0f)) continue;
        glm::vec3& f = first[static_cast<std::size_t>(patch)];
        if (f == glm::vec3(0.0f)) {
            f = n / l;
        } else if (glm::dot(f, n / l) < cos_limit) {
            return true;
        }
    }
    return false;
}

std::optional<BevelResult> flat_bevel(const Mesh& mesh, float width, int segments, float angle_degrees, float profile, const BevelEdges& edges,
                                      std::string& trouble) {
    try {
        const Topology t = analyse(mesh, angle_degrees, edges);
        if (t.max_sharp_angle == 0.0f) return BevelResult{mesh, 0.0f};  // nothing is sharp enough to bevel
        // Smooth across the bevel's own steps, keep other hard edges crisp.
        const float step_degrees = glm::degrees(t.max_sharp_angle) / static_cast<float>(segments);
        const float smooth = segments > 1 ? std::min(89.0f, std::max(40.0f, step_degrees + 2.0f)) : 40.0f;
        const auto attempt_at = [&](float w) -> std::optional<SharedVertexMesh> {
            std::optional<SharedVertexMesh> result = try_bevel(t, w, segments, profile);
            if (result && closed(*result)) return result;
            return std::nullopt;
        };
        float w = width;
        for (int attempt = 0; attempt < 24; ++attempt, w *= 0.75f) {
            std::optional<SharedVertexMesh> result = attempt_at(w);
            if (!result) continue;
            // Narrowed: find the widest that fits between this width and the last that did not.
            float too_wide = w / 0.75f;
            for (int step = 0; attempt > 0 && step < 5; ++step) {
                const float middle = 0.5f * (w + too_wide);
                if (std::optional<SharedVertexMesh> wider = attempt_at(middle)) {
                    result = std::move(wider);
                    w = middle;
                } else {
                    too_wide = middle;
                }
            }
            return BevelResult{with_auto_smooth_normals(*result, smooth), w};
        }
    } catch (const Unsupported& e) {
        trouble = e.what();
    }
    return std::nullopt;
}

// The most triangles a curved bevel may make: its points follow the rims about a width apart, so a
// width tiny for the object's size (1 cm on a 500 m stretched box) means millions of thin triangles
// that take minutes to smooth, cut or draw.
std::size_t curved_limit(const Surface& s) {
    return std::max<std::size_t>(64 * (s.indices.size() / 3), 250'000);
}

std::optional<BevelResult> curved_bevel(const Surface& s, float width, int segments, float profile, bool& too_many) {
    if (s.rims.empty()) return std::nullopt;
    const float step_degrees = glm::degrees(s.max_sharp_angle) / static_cast<float>(segments);
    const float smooth = segments > 1 ? std::min(89.0f, std::max(40.0f, step_degrees + 2.0f)) : 40.0f;
    // No wider than the smallest rim's radius (as if it were a circle): no wider bevel fits it.
    float w = width;
    for (const Rim& rim : s.rims) w = std::min(w, rim.total / (2.0f * glm::pi<float>()));
    for (int attempt = 0; attempt < 16; ++attempt, w *= 0.75f) {
        std::optional<CurvedBevel> result = try_curved_bevel(s, w, segments, profile);
        if (result && result->geometry.indices.size() / 3 > curved_limit(s)) {
            too_many = true;  // a smaller width only makes more
            return std::nullopt;
        }
        if (!result || !closed(result->geometry)) continue;
       
        // Where a strip meets the surface, the surface's own normal: the surface stays smooth
        // right up to the strip, and the strip turns away from it (hardened normals).
        const auto strip_at_cut = [&](std::uint32_t face, std::uint32_t vertex) {
            return face >= result->surface_triangles && result->on_cut[vertex];
        };
        return BevelResult{with_auto_smooth_normals(result->geometry, smooth, true, strip_at_cut), w};
    }
    return std::nullopt;
}

}  // namespace

BevelResult bevel(const Mesh& mesh, float width, int segments, float angle_degrees, float profile, const BevelEdges& edges) {
    if (!(profile >= 0.0f && profile <= 1.0f)) throw std::invalid_argument("bevel profile must be between 0 and 1");
    if (!(width > 0.0f) || !std::isfinite(width)) throw std::invalid_argument("bevel width must be greater than 0");
    if (segments < 1 || segments > 32) throw std::invalid_argument("bevel segments must be between 1 and 32");
    if (!(angle_degrees > 0.0f && angle_degrees < 180.0f)) throw std::invalid_argument("bevel angle must be between 0 and 180 degrees");

    // Two methods: the exact one for flat faces (boxes, extrusions, cuts in them), whose corners may
    // join any number of edges, and one for curved surfaces, whose sharp edges form loops (holes
    // drilled in a ball, a cylinder's ends). Each tries smaller widths when the full one does not fit.
    std::optional<Surface> surface;
    try {
        surface = analyse_surface(mesh, angle_degrees, edges);
    } catch (const std::invalid_argument&) {
        // Corners where three or more sharp edges meet, or an open surface: the flat method decides.
    }
    if (surface && surface->max_sharp_angle == 0.0f) return {mesh, 0.0f};  // nothing is sharp enough to bevel

    std::string flat_trouble;
    bool too_many = false;
    std::optional<BevelResult> flat, curved;
    // With a filter, a patch beside a rim can take in hard edges left sharp (a box's sides and bottom
    // when only its top is rounded): it is curved only if it bends elsewhere too.
    bool curved_rim = surface && curved_beside_rim(*surface);
    if (curved_rim && (edges.along >= 0 || edges.boxed)) {
        try {
            curved_rim = curved_beside_rim(analyse_surface(mesh, angle_degrees, {}));
        } catch (const std::invalid_argument&) {
            curved_rim = false;  // corners where three sharp edges meet: made of flat faces
        }
    }
    if (curved_rim) {
        curved = curved_bevel(*surface, width, segments, profile, too_many);
        if (curved && curved->used_width >= width * 0.999f) return *curved;
        flat = flat_bevel(mesh, width, segments, angle_degrees, profile, edges, flat_trouble);
    } else {
        flat = flat_bevel(mesh, width, segments, angle_degrees, profile, edges, flat_trouble);
        if (flat && flat->used_width >= width * 0.999f) return *flat;
        if (surface) curved = curved_bevel(*surface, width, segments, profile, too_many);
    }
    if (flat && (!curved || flat->used_width >= curved->used_width)) return *flat;
    if (curved) return *curved;
    if (too_many) {
        throw std::invalid_argument("bevel: the width is too small for an object this size (the rounded edges would need "
                                    "millions of triangles); use a wider bevel");
    }
    if (!flat_trouble.empty()) throw std::invalid_argument(flat_trouble);
    throw std::invalid_argument("bevel: the edges are too short or too close together to bevel");
}

}  // namespace shapeword::ops
