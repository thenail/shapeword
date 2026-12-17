#include "shapeword/ops/bevel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <manifold/polygon.h>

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

namespace shapeword::ops {
namespace {

using Index = std::uint32_t;

std::uint64_t key(Index a, Index b) {
    return (static_cast<std::uint64_t>(a) << 32) | b;
}

std::uint64_t undirected(Index a, Index b) {
    return a < b ? key(a, b) : key(b, a);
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

Topology analyse(const Mesh& mesh, float angle_degrees) {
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
            const bool is_sharp = d < sharp_cos;
            t.sharp[undirected(a, b)] = is_sharp;
            if (is_sharp) t.max_sharp_angle = std::max(t.max_sharp_angle, std::acos(std::clamp(d, -1.0f, 1.0f)));
        }
    }
    return t;
}

struct Builder {
    const Topology& t;
    float width;
    int segments;

    std::vector<glm::vec3> points;  // starts as the welded positions
    std::vector<Index> triangles;
    std::unordered_map<std::uint64_t, float> slide;                  // key(v, other) -> distance along edge v-other
    std::unordered_map<std::uint64_t, Index> slide_point;            // key(v, other) -> point index
    std::unordered_map<std::uint64_t, std::vector<Index>> polyline;  // key(region, v) -> points, in-edge side first
    std::unordered_map<std::uint64_t, std::vector<Index>> profile;   // key(v, other) of a sharp edge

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
                    for (Index p : {on_edge(v, u), v, on_edge(v, w)}) {
                        if (line.empty() || line.back() != p) line.push_back(p);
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
            const glm::vec3 ca = pa - control;
            const glm::vec3 cb = pb - control;
            const float la = glm::length(ca);
            const float lb = glm::length(cb);
            float weight = 1.0f;
            if (la > 0.0f && lb > 0.0f) {
                const float phi = std::acos(std::clamp(glm::dot(ca, cb) / (la * lb), -1.0f, 1.0f));
                weight = std::sin(0.5f * phi);
            }
            for (int k = 1; k < segments; ++k) {
                const float s = static_cast<float>(k) / static_cast<float>(segments);
                const float w0 = (1.0f - s) * (1.0f - s);
                const float w1 = 2.0f * s * (1.0f - s) * weight;
                const float w2 = s * s;
                result.push_back(add_point((w0 * pa + w1 * control + w2 * pb) / (w0 + w1 + w2)));
            }
        }
        result.push_back(b);
        return result;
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
            pa = make_profile(line(r, a).back(), line(s, a).front(), a, b);
            std::vector<Index>& pb = profile[key(b, a)];
            pb = make_profile(line(s, b).back(), line(r, b).front(), b, a);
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
            if (loop.size() < 3) continue;
            if (loop.size() == 3) {
                add_triangle(loop[0], loop[1], loop[2]);
                continue;
            }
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

std::optional<SharedVertexMesh> try_bevel(const Topology& t, float width, int segments) {
    Builder b{t, width, segments, t.positions, {}, {}, {}, {}, {}};
    if (!b.place_corners() || !b.build_faces()) return std::nullopt;
    b.build_strips();
    b.build_patches();
    SharedVertexMesh out{std::move(b.points), std::move(b.triangles)};
    return out;
}

}  // namespace

BevelResult bevel(const Mesh& mesh, float width, int segments, float angle_degrees) {
    if (!(width > 0.0f) || !std::isfinite(width)) throw std::invalid_argument("bevel width must be greater than 0");
    if (segments < 1 || segments > 32) throw std::invalid_argument("bevel segments must be between 1 and 32");
    if (!(angle_degrees > 0.0f && angle_degrees < 180.0f)) throw std::invalid_argument("bevel angle must be between 0 and 180 degrees");

    const Topology t = analyse(mesh, angle_degrees);
    if (t.max_sharp_angle == 0.0f) {
        return {mesh, 0.0f};  // nothing is sharp enough to bevel
    }
    // Smooth across the bevel's own steps, keep other hard edges crisp.
    const float step_degrees = glm::degrees(t.max_sharp_angle) / static_cast<float>(segments);
    const float smooth = segments > 1 ? std::min(89.0f, std::max(40.0f, step_degrees + 2.0f)) : 40.0f;

    float w = width;
    for (int attempt = 0; attempt < 24; ++attempt, w *= 0.75f) {
        std::optional<SharedVertexMesh> result = try_bevel(t, w, segments);
        if (!result) continue;
        // Safety net: never hand back a surface with holes. Checked before normals are built,
        // because that step drops zero-area triangles, which can legitimately occur here.
        Mesh raw;
        raw.positions = result->positions;
        raw.normals.assign(raw.positions.size(), glm::vec3(0.0f, 0.0f, 1.0f));
        raw.indices = result->indices;
        if (!is_closed(raw)) continue;
        return {with_auto_smooth_normals(*result, smooth), w};
    }
    throw std::invalid_argument("bevel: the edges are too short or too close together to bevel");
}

}  // namespace shapeword::ops
