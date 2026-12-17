#include "shapeword/ops/subdivide.hpp"

#include <cstdint>
#include <stdexcept>
#include <unordered_map>
#include <utility>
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

// Polygons stored flat: face f has the corners first[f] .. first[f + 1] - 1.
struct PolyMesh {
    std::vector<glm::vec3> positions;
    std::vector<Index> corners;
    std::vector<Index> first{0};

    std::size_t face_count() const { return first.size() - 1; }
};

// Undirected edges numbered in the order they are first met, with each corner's edge to the next
// corner of its face. An open-addressing table: far fewer allocations than std::unordered_map.
struct EdgeTable {
    std::vector<std::uint64_t> keys;
    std::vector<Index> ids;
    std::size_t mask = 0;

    explicit EdgeTable(std::size_t expected) {
        std::size_t size = 16;
        while (size < expected * 2) size <<= 1;
        keys.assign(size, ~std::uint64_t{0});
        ids.resize(size);
        mask = size - 1;
    }
    // The edge's id, and whether it is new.
    std::pair<Index, bool> find_or_add(std::uint64_t key, Index next_id) {
        std::size_t slot = static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> 20) & mask;
        for (;;) {
            if (keys[slot] == key) return {ids[slot], false};
            if (keys[slot] == ~std::uint64_t{0}) {
                keys[slot] = key;
                ids[slot] = next_id;
                return {next_id, true};
            }
            slot = (slot + 1) & mask;
        }
    }
};

PolyMesh catmull_clark(const PolyMesh& in) {
    const std::size_t vertex_count = in.positions.size();
    const std::size_t faces = in.face_count();
    const std::size_t corner_count = in.corners.size();

    // Each corner's edge (to the next corner of its face), the edges' ends and their faces.
    std::vector<Index> corner_edge(corner_count);
    std::vector<Index> edge_a, edge_b;
    std::vector<std::uint8_t> edge_faces;
    edge_a.reserve(corner_count);
    edge_b.reserve(corner_count);
    edge_faces.reserve(corner_count);
    {
        EdgeTable table(corner_count);
        for (std::size_t f = 0; f < faces; ++f) {
            const Index begin = in.first[f], end = in.first[f + 1];
            for (Index c = begin; c < end; ++c) {
                const Index a = in.corners[c], b = in.corners[c + 1 < end ? c + 1 : begin];
                const auto [id, added] = table.find_or_add(edge_key(a, b), static_cast<Index>(edge_a.size()));
                if (added) {
                    edge_a.push_back(a);
                    edge_b.push_back(b);
                    edge_faces.push_back(0);
                }
                if (++edge_faces[id] > 2) throw std::invalid_argument("subdivision needs a mesh where each edge joins at most two faces");
                corner_edge[c] = id;
            }
        }
    }
    const std::size_t edge_count = edge_a.size();

    PolyMesh out;
    out.positions.resize(vertex_count + faces + edge_count);
    const Index face_base = static_cast<Index>(vertex_count);
    const Index edge_base = static_cast<Index>(vertex_count + faces);

    // Face points, and the sums the edge and vertex rules need.
    std::vector<glm::vec3> edge_face_sum(edge_count, glm::vec3(0.0f));
    std::vector<glm::vec3> face_sum(vertex_count, glm::vec3(0.0f));
    std::vector<int> face_count(vertex_count, 0);
    for (std::size_t f = 0; f < faces; ++f) {
        const Index begin = in.first[f], end = in.first[f + 1];
        glm::vec3 c(0.0f);
        for (Index k = begin; k < end; ++k) c += in.positions[in.corners[k]];
        c /= static_cast<float>(end - begin);
        out.positions[face_base + f] = c;
        for (Index k = begin; k < end; ++k) {
            edge_face_sum[corner_edge[k]] += c;
            face_sum[in.corners[k]] += c;
            face_count[in.corners[k]] += 1;
        }
    }

    // Edge points, and per-vertex sums for the vertex rule.
    std::vector<glm::vec3> mid_sum(vertex_count, glm::vec3(0.0f));
    std::vector<int> valence(vertex_count, 0);
    std::vector<glm::vec3> boundary_sum(vertex_count, glm::vec3(0.0f));
    std::vector<int> boundary_count(vertex_count, 0);
    for (std::size_t e = 0; e < edge_count; ++e) {
        const Index a = edge_a[e], b = edge_b[e];
        const glm::vec3 pa = in.positions[a], pb = in.positions[b];
        const bool inner = edge_faces[e] == 2;
        out.positions[edge_base + e] = inner ? (pa + pb + edge_face_sum[e]) * 0.25f : (pa + pb) * 0.5f;
        const glm::vec3 mid = (pa + pb) * 0.5f;
        mid_sum[a] += mid;
        mid_sum[b] += mid;
        valence[a] += 1;
        valence[b] += 1;
        if (!inner) {
            boundary_sum[a] += pb;
            boundary_sum[b] += pa;
            boundary_count[a] += 1;
            boundary_count[b] += 1;
        }
    }

    // Vertex points.
    for (std::size_t v = 0; v < vertex_count; ++v) {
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
    out.corners.resize(corner_count * 4);
    out.first.resize(corner_count + 1);
    std::size_t at = 0;
    for (std::size_t f = 0; f < faces; ++f) {
        const Index begin = in.first[f], end = in.first[f + 1];
        for (Index k = begin; k < end; ++k) {
            const Index prev = k > begin ? k - 1 : end - 1;
            out.first[k] = static_cast<Index>(at);
            out.corners[at++] = in.corners[k];
            out.corners[at++] = edge_base + corner_edge[k];
            out.corners[at++] = face_base + static_cast<Index>(f);
            out.corners[at++] = edge_base + corner_edge[prev];
        }
    }
    out.first[corner_count] = static_cast<Index>(at);
    return out;
}

// Smooth normals for a subdivided surface: area-weighted face normals summed at shared vertices.
// (The surface has no sharp edges left to keep apart.)
Mesh with_smooth_normals(SharedVertexMesh&& m) {
    Mesh out;
    out.positions = std::move(m.positions);
    out.indices = std::move(m.indices);
    out.normals.assign(out.positions.size(), glm::vec3(0.0f));
    for (std::size_t i = 0; i + 2 < out.indices.size(); i += 3) {
        const Index a = out.indices[i], b = out.indices[i + 1], c = out.indices[i + 2];
        const glm::vec3 n = glm::cross(out.positions[b] - out.positions[a], out.positions[c] - out.positions[a]);
        out.normals[a] += n;
        out.normals[b] += n;
        out.normals[c] += n;
    }
    for (glm::vec3& n : out.normals) {
        const float l = glm::length(n);
        n = l > 0.0f ? n / l : glm::vec3(0.0f, 0.0f, 1.0f);
    }
    return out;
}

}  // namespace

Mesh subdivide(const Mesh& mesh, int levels) {
    if (levels < 1 || levels > 5) throw std::invalid_argument("subdivision levels must be between 1 and 5");
    const SharedVertexMesh welded = weld(mesh);
    PolyMesh current;
    current.positions = welded.positions;
    for (const Polygon& p : recover_quads(welded)) {
        current.corners.insert(current.corners.end(), p.begin(), p.end());
        current.first.push_back(static_cast<Index>(current.corners.size()));
    }

    std::size_t estimate = current.corners.size();
    for (int i = 1; i < levels; ++i) estimate *= 4;
    if (estimate * 2 > 8'000'000) {
        throw std::invalid_argument("subdivision at level " + std::to_string(levels) +
                                    " would make more than 8 million triangles; use a lower level");
    }
    for (int i = 0; i < levels; ++i) current = catmull_clark(current);

    SharedVertexMesh out;
    out.positions = std::move(current.positions);
    out.indices.reserve(current.face_count() * 6);
    for (std::size_t f = 0; f < current.face_count(); ++f) {
        const Index* q = current.corners.data() + current.first[f];  // every face is a quad after one level
        // Split along the shorter diagonal for a nicer surface.
        const float d02 = glm::length(out.positions[q[0]] - out.positions[q[2]]);
        const float d13 = glm::length(out.positions[q[1]] - out.positions[q[3]]);
        if (d02 <= d13) {
            out.indices.insert(out.indices.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
        } else {
            out.indices.insert(out.indices.end(), {q[1], q[2], q[3], q[1], q[3], q[0]});
        }
    }
    return with_smooth_normals(std::move(out));
}

}  // namespace shapeword::ops
