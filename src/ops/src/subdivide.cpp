#include "shapeword/ops/subdivide.hpp"

#include <cstdint>
#include <stdexcept>
#include <unordered_map>
#include <vector>

#include <glm/geometric.hpp>

#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::ops {
namespace {

using Index = std::uint32_t;
using Polygon = std::vector<Index>;

std::uint64_t edge_key(Index a, Index b) {
    return a < b ? (static_cast<std::uint64_t>(a) << 32) | b : (static_cast<std::uint64_t>(b) << 32) | a;
}

std::uint64_t directed(Index a, Index b) {
    return (static_cast<std::uint64_t>(a) << 32) | b;
}

// Merges coplanar triangle pairs back into quads across their longest (diagonal) edge.
std::vector<Polygon> recover_quads(const SharedVertexMesh& m) {
    const std::size_t count = m.indices.size() / 3;
    std::unordered_map<std::uint64_t, std::size_t> triangle_of;
    for (std::size_t t = 0; t < count; ++t) {
        for (int k = 0; k < 3; ++k) {
            triangle_of[directed(m.indices[3 * t + k], m.indices[3 * t + (k + 1) % 3])] = t;
        }
    }
    auto corner = [&](std::size_t t, int k) { return m.indices[3 * t + static_cast<std::size_t>((k % 3 + 3) % 3)]; };
    auto pos = [&](Index i) { return m.positions[i]; };
    auto normal = [&](std::size_t t) {
        const glm::vec3 n = glm::cross(pos(corner(t, 1)) - pos(corner(t, 0)), pos(corner(t, 2)) - pos(corner(t, 0)));
        const float l = glm::length(n);
        return l > 0.0f ? n / l : glm::vec3(0.0f);
    };
    auto longest = [&](std::size_t t) {
        int best = 0;
        float best_length = -1.0f;
        for (int k = 0; k < 3; ++k) {
            const float l = glm::length(pos(corner(t, k + 1)) - pos(corner(t, k)));
            if (l > best_length) {
                best_length = l;
                best = k;
            }
        }
        return best;  // edge from corner k to k + 1
    };

    std::vector<bool> used(count, false);
    std::vector<Polygon> faces;
    for (std::size_t t = 0; t < count; ++t) {
        if (used[t]) continue;
        used[t] = true;
        const int k = longest(t);
        const Index a = corner(t, k), b = corner(t, k + 1), c = corner(t, k + 2);
        const auto twin = triangle_of.find(directed(b, a));
        if (twin != triangle_of.end() && !used[twin->second]) {
            const std::size_t u = twin->second;
            const int ku = longest(u);
            if (corner(u, ku) == b && corner(u, ku + 1) == a && glm::dot(normal(t), normal(u)) > 0.999f) {
                const Index d = corner(u, ku + 2);
                // Convex: both diagonal ends see the quad turn the same way.
                const glm::vec3 n = normal(t);
                const glm::vec3 q[4] = {pos(a), pos(d), pos(b), pos(c)};
                bool convex = true;
                for (int i = 0; i < 4; ++i) {
                    const glm::vec3 e1 = q[(i + 1) % 4] - q[i];
                    const glm::vec3 e2 = q[(i + 2) % 4] - q[(i + 1) % 4];
                    convex = convex && glm::dot(glm::cross(e1, e2), n) > 0.0f;
                }
                if (convex) {
                    used[u] = true;
                    faces.push_back({a, d, b, c});
                    continue;
                }
            }
        }
        faces.push_back({a, b, c});
    }
    return faces;
}

struct PolyMesh {
    std::vector<glm::vec3> positions;
    std::vector<Polygon> faces;
};

PolyMesh catmull_clark(const PolyMesh& in) {
    struct Edge {
        Index a, b;
        int faces = 0;
        glm::vec3 face_sum{0.0f};
        Index point = 0;
    };
    const std::size_t vertex_count = in.positions.size();
    PolyMesh out;
    out.positions = in.positions;  // vertex points are written over these below

    // Face points.
    std::vector<Index> face_point(in.faces.size());
    std::vector<glm::vec3> face_center(in.faces.size());
    for (std::size_t f = 0; f < in.faces.size(); ++f) {
        glm::vec3 c(0.0f);
        for (Index v : in.faces[f]) c += in.positions[v];
        c /= static_cast<float>(in.faces[f].size());
        face_center[f] = c;
        face_point[f] = static_cast<Index>(out.positions.size());
        out.positions.push_back(c);
    }

    // Edges and their faces.
    std::unordered_map<std::uint64_t, Edge> edges;
    edges.reserve(in.faces.size() * 4);
    for (std::size_t f = 0; f < in.faces.size(); ++f) {
        const Polygon& p = in.faces[f];
        for (std::size_t i = 0; i < p.size(); ++i) {
            const Index a = p[i], b = p[(i + 1) % p.size()];
            Edge& e = edges.try_emplace(edge_key(a, b), Edge{a, b}).first->second;
            e.faces += 1;
            e.face_sum += face_center[f];
            if (e.faces > 2) throw std::invalid_argument("subdivision needs a mesh where each edge joins at most two faces");
        }
    }

    // Edge points, and per-vertex sums for the vertex rule.
    std::vector<glm::vec3> face_sum(vertex_count, glm::vec3(0.0f));
    std::vector<int> face_count(vertex_count, 0);
    std::vector<glm::vec3> mid_sum(vertex_count, glm::vec3(0.0f));
    std::vector<int> valence(vertex_count, 0);
    std::vector<glm::vec3> boundary_sum(vertex_count, glm::vec3(0.0f));
    std::vector<int> boundary_count(vertex_count, 0);
    for (auto& [key, e] : edges) {
        const glm::vec3 pa = in.positions[e.a], pb = in.positions[e.b];
        const glm::vec3 point = e.faces == 2 ? (pa + pb + e.face_sum) * 0.25f : (pa + pb) * 0.5f;
        e.point = static_cast<Index>(out.positions.size());
        out.positions.push_back(point);
        for (Index v : {e.a, e.b}) {
            mid_sum[v] += (pa + pb) * 0.5f;
            valence[v] += 1;
        }
        if (e.faces == 1) {
            boundary_sum[e.a] += pb;
            boundary_sum[e.b] += pa;
            boundary_count[e.a] += 1;
            boundary_count[e.b] += 1;
        }
    }
    for (std::size_t f = 0; f < in.faces.size(); ++f) {
        for (Index v : in.faces[f]) {
            face_sum[v] += face_center[f];
            face_count[v] += 1;
        }
    }

    // Vertex points.
    for (Index v = 0; v < vertex_count; ++v) {
        const glm::vec3 p = in.positions[v];
        if (boundary_count[v] == 2 && valence[v] > 2) {
            out.positions[v] = (6.0f * p + boundary_sum[v]) / 8.0f;  // smooth boundary curve
            // (a boundary vertex with only two edges is a corner and stays, like Blender's "keep corners")
        } else if (boundary_count[v] > 0 || valence[v] < 3 || face_count[v] == 0) {
            out.positions[v] = p;  // boundary corner, or unused: keep
        } else {
            const auto n = static_cast<float>(valence[v]);
            const glm::vec3 q = face_sum[v] / static_cast<float>(face_count[v]);
            const glm::vec3 r = mid_sum[v] / n;
            out.positions[v] = (q + 2.0f * r + (n - 3.0f) * p) / n;
        }
    }

    // New quads: corner, next edge, face centre, previous edge.
    out.faces.reserve(in.faces.size() * 4);
    for (std::size_t f = 0; f < in.faces.size(); ++f) {
        const Polygon& p = in.faces[f];
        const std::size_t n = p.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Index v = p[i];
            const Index next = edges.at(edge_key(v, p[(i + 1) % n])).point;
            const Index prev = edges.at(edge_key(p[(i + n - 1) % n], v)).point;
            out.faces.push_back({v, next, face_point[f], prev});
        }
    }
    return out;
}

}  // namespace

Mesh subdivide(const Mesh& mesh, int levels) {
    if (levels < 1 || levels > 5) throw std::invalid_argument("subdivision levels must be between 1 and 5");
    const SharedVertexMesh welded = weld(mesh);
    PolyMesh current{welded.positions, recover_quads(welded)};

    std::size_t estimate = 0;
    for (const Polygon& p : current.faces) estimate += p.size();
    for (int i = 1; i < levels; ++i) estimate *= 4;
    if (estimate * 2 > 8'000'000) {
        throw std::invalid_argument("subdivision at level " + std::to_string(levels) +
                                    " would make more than 8 million triangles; use a lower level");
    }
    for (int i = 0; i < levels; ++i) current = catmull_clark(current);

    SharedVertexMesh out;
    out.positions = std::move(current.positions);
    out.indices.reserve(current.faces.size() * 6);
    for (const Polygon& q : current.faces) {
        // Split along the shorter diagonal for a nicer surface.
        const float d02 = glm::length(out.positions[q[0]] - out.positions[q[2]]);
        const float d13 = glm::length(out.positions[q[1]] - out.positions[q[3]]);
        if (d02 <= d13) {
            out.indices.insert(out.indices.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
        } else {
            out.indices.insert(out.indices.end(), {q[1], q[2], q[3], q[1], q[3], q[0]});
        }
    }
    return with_auto_smooth_normals(out, 89.0f);
}

}  // namespace shapeword::ops
