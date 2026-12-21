#include "shapeword/ops/subdivide.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec4.hpp>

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

// Flat faces cut into triangles that together are one simple polygon (a cylinder's cap, an
// extrusion's L-shaped end) come back as that polygon, as Blender keeps them: Catmull-Clark then
// spreads evenly across the cap instead of following the cut. A polygon must have no vertices
// inside, one outline that passes each vertex once, and no straight-through corner (a vertex on
// a straight side means the triangles were quads, like a strip of two, which stay quads).
// Marks the triangles it uses in `used`.
void recover_ngons(const SharedVertexMesh& m, const std::unordered_map<std::uint64_t, std::size_t>& triangle_of, std::vector<bool>& used,
                   std::vector<Polygon>& faces, std::vector<std::uint32_t>* slots) {
    const std::size_t count = m.indices.size() / 3;
    std::vector<glm::vec3> normal(count, glm::vec3(0.0f));
    for (std::size_t t = 0; t < count; ++t) {
        const glm::vec3& a = m.positions[m.indices[3 * t]];
        const glm::vec3 n = glm::cross(m.positions[m.indices[3 * t + 1]] - a, m.positions[m.indices[3 * t + 2]] - a);
        const float l = glm::length(n);
        if (l > 0.0f) normal[t] = n / l;
    }
    const float flat = std::cos(glm::radians(0.5f));
    std::vector<int> region(count, -1);
    std::vector<std::size_t> members, stack;
    for (std::size_t seed = 0; seed < count; ++seed) {
        if (region[seed] >= 0 || used[seed] || normal[seed] == glm::vec3(0.0f)) continue;
        region[seed] = static_cast<int>(seed);
        members.assign(1, seed);
        stack.assign(1, seed);
        while (!stack.empty()) {
            const std::size_t t = stack.back();
            stack.pop_back();
            for (int k = 0; k < 3; ++k) {
                const auto twin = triangle_of.find(directed(m.indices[3 * t + static_cast<std::size_t>((k + 1) % 3)], m.indices[3 * t + static_cast<std::size_t>(k)]));
                if (twin == triangle_of.end()) continue;
                const std::size_t u = twin->second;
                if (region[u] >= 0 || used[u] || glm::dot(normal[u], normal[seed]) <= flat) continue;
                region[u] = static_cast<int>(seed);
                members.push_back(u);
                stack.push_back(u);
            }
        }
        if (members.size() < 3) continue;  // single triangles and pairs: the quad pairing decides
        // The outline: edges whose other side is not in the region, one leaving each vertex.
        std::unordered_map<Index, Index> next;
        std::unordered_map<Index, std::uint32_t> slot_of;
        bool simple = true;
        for (const std::size_t t : members) {
            for (int k = 0; k < 3; ++k) {
                const Index a = m.indices[3 * t + static_cast<std::size_t>(k)], b = m.indices[3 * t + static_cast<std::size_t>((k + 1) % 3)];
                slot_of.emplace(a, static_cast<std::uint32_t>(3 * t + static_cast<std::size_t>(k)));
                const auto twin = triangle_of.find(directed(b, a));
                if (twin != triangle_of.end() && region[twin->second] == static_cast<int>(seed)) continue;
                if (!next.emplace(a, b).second) simple = false;  // the outline touches itself here
            }
        }
        // A triangulated simple polygon of n corners has n - 2 triangles and every vertex on the
        // outline. A fan of n triangles around one vertex inside (how a cylinder's or a cone's cap
        // is made here) is that polygon too, with the centre left out.
        if (!simple) continue;
        const bool polygon = next.size() == members.size() + 2 && slot_of.size() == next.size();
        bool fan = false;
        if (!polygon && next.size() == members.size() && next.size() >= 5 && slot_of.size() == next.size() + 1) {
            Index centre = 0;
            for (const auto& [vertex, slot] : slot_of) {
                if (next.find(vertex) == next.end()) centre = vertex;
            }
            fan = true;
            for (const std::size_t t : members) {
                fan = fan && (m.indices[3 * t] == centre || m.indices[3 * t + 1] == centre || m.indices[3 * t + 2] == centre);
            }
        }
        if (!polygon && !fan) continue;
        Polygon loop;
        Index v = next.begin()->first;
        do {
            loop.push_back(v);
            const auto it = next.find(v);
            if (it == next.end() || loop.size() > next.size()) break;
            v = it->second;
        } while (v != loop.front());
        if (v != loop.front() || loop.size() != next.size()) continue;
        bool straight = false;
        for (std::size_t k = 0; k < loop.size() && !straight; ++k) {
            const glm::vec3 p = m.positions[loop[k]];
            const glm::vec3 e1 = p - m.positions[loop[(k + loop.size() - 1) % loop.size()]];
            const glm::vec3 e2 = m.positions[loop[(k + 1) % loop.size()]] - p;
            const float l1 = glm::length(e1), l2 = glm::length(e2);
            straight = l1 > 0.0f && l2 > 0.0f && glm::dot(e1, e2) > 0.9999f * l1 * l2;
        }
        if (straight) continue;
        for (const std::size_t t : members) used[t] = true;
        if (slots) {
            for (const Index corner : loop) slots->push_back(slot_of.at(corner));
        }
        faces.push_back(std::move(loop));
    }
}

// Merges coplanar triangle pairs back into quads across their longest (diagonal) edge.
// `slots`, if given, receives for each polygon corner its place in m.indices (3 t + k).
std::vector<Polygon> recover_quads(const SharedVertexMesh& m, std::vector<std::uint32_t>* slots = nullptr) {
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
    recover_ngons(m, triangle_of, used, faces, slots);
    for (std::size_t t = 0; t < count; ++t) {
        if (used[t]) continue;
        used[t] = true;
        const int k = longest(t);
        const Index a = corner(t, k), b = corner(t, k + 1), c = corner(t, k + 2);
        const auto twin = triangle_of.find(directed(b, a));
        if (twin != triangle_of.end() && !used[twin->second]) {
            const std::size_t u = twin->second;
            const int ku = longest(u);
            // Nearly flat pairs too (within about 8 degrees), so triangulated imports and gently
            // curved shapes come back as quads; the convexity test below keeps the quad sound.
            if (corner(u, ku) == b && corner(u, ku + 1) == a && glm::dot(normal(t), normal(u)) > 0.99f) {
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
                    if (slots) {
                        const auto slot = [](std::size_t tri, int j) { return static_cast<std::uint32_t>(3 * tri + static_cast<std::size_t>((j % 3 + 3) % 3)); };
                        slots->insert(slots->end(), {slot(t, k), slot(u, ku + 2), slot(t, k + 1), slot(t, k + 2)});
                    }
                    continue;
                }
            }
        }
        faces.push_back({a, b, c});
        if (slots) {
            for (int j = 0; j < 3; ++j) slots->push_back(static_cast<std::uint32_t>(3 * t + static_cast<std::size_t>((k + j) % 3)));
        }
    }
    return faces;
}

// Polygons stored flat: face f has the corners first[f] .. first[f + 1] - 1.
struct PolyMesh {
    std::vector<glm::vec3> positions;
    std::vector<Index> corners;
    std::vector<Index> first{0};
    // Creased edges by edge_key, with their sharpness: whole levels they stay sharp for (a part
    // level blends sharp and smooth), as in OpenSubdiv's semi-sharp creases.
    std::unordered_map<std::uint64_t, float> sharpness;
    // Texture coordinates per corner (parallel to `corners`), or empty: the first set in x, y and
    // the second (or zeros) in z, w.
    std::vector<glm::vec4> uv;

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

// One level of Catmull-Clark; `simple` only splits the faces (Blender's Simple), keeping the shape.
PolyMesh catmull_clark(const PolyMesh& in, bool simple) {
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
    std::vector<glm::vec3> crease_sum(vertex_count, glm::vec3(0.0f));  // the far ends of creased edges
    std::vector<int> crease_count(vertex_count, 0);
    std::vector<float> crease_sharpness(vertex_count, 0.0f);
    for (std::size_t e = 0; e < edge_count; ++e) {
        const Index a = edge_a[e], b = edge_b[e];
        const glm::vec3 pa = in.positions[a], pb = in.positions[b];
        const bool inner = edge_faces[e] == 2;
        float sharp = 0.0f;
        if (inner && !in.sharpness.empty()) {
            const auto found = in.sharpness.find(edge_key(a, b));
            if (found != in.sharpness.end()) sharp = found->second;
        }
        const glm::vec3 smooth_point = inner && !simple ? (pa + pb + edge_face_sum[e]) * 0.25f : (pa + pb) * 0.5f;
        out.positions[edge_base + e] = glm::mix(smooth_point, (pa + pb) * 0.5f, std::min(sharp, 1.0f));
        if (sharp > 0.0f) {
            crease_sum[a] += pb;
            crease_sum[b] += pa;
            crease_count[a] += 1;
            crease_count[b] += 1;
            crease_sharpness[a] += sharp;
            crease_sharpness[b] += sharp;
            // Its two halves stay creased one level less.
            const Index middle = edge_base + static_cast<Index>(e);
            if (sharp > 1.0f) {
                out.sharpness[edge_key(a, middle)] = sharp - 1.0f;
                out.sharpness[edge_key(middle, b)] = sharp - 1.0f;
            }
        }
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
        if (simple) {
            out.positions[v] = p;
        } else if (boundary_count[v] == 2 && valence[v] > 2) {
            out.positions[v] = (6.0f * p + boundary_sum[v]) / 8.0f;  // smooth boundary curve
            // (a boundary vertex with only two edges is a corner and stays, like Blender's "keep corners")
        } else if (boundary_count[v] > 0 || valence[v] < 3 || face_count[v] == 0) {
            out.positions[v] = p;  // boundary corner, or unused: keep
        } else {
            const auto n = static_cast<float>(valence[v]);
            const glm::vec3 q = face_sum[v] / static_cast<float>(face_count[v]);
            const glm::vec3 r = mid_sum[v] / n;
            out.positions[v] = (q + 2.0f * r + (n - 3.0f) * p) / n;
            // On a crease: two creased edges make it slide along them, three or more pin it as a
            // corner; a part-sharp crease blends with the smooth point.
            if (crease_count[v] >= 2) {
                const glm::vec3 sharp_point = crease_count[v] == 2 ? (6.0f * p + crease_sum[v]) / 8.0f : p;
                const float weight = std::min(crease_sharpness[v] / static_cast<float>(crease_count[v]), 1.0f);
                out.positions[v] = glm::mix(out.positions[v], sharp_point, weight);
            }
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
    // Texture coordinates follow linearly, per face, so seams stay where they were.
    if (in.uv.size() == in.corners.size()) {
        out.uv.resize(out.corners.size());
        std::size_t to = 0;
        for (std::size_t f = 0; f < faces; ++f) {
            const Index begin = in.first[f], end = in.first[f + 1];
            glm::vec4 centre(0.0f);
            for (Index k = begin; k < end; ++k) centre += in.uv[k];
            centre /= static_cast<float>(end - begin);
            for (Index k = begin; k < end; ++k) {
                const Index prev = k > begin ? k - 1 : end - 1;
                const Index next = k + 1 < end ? k + 1 : begin;
                out.uv[to++] = in.uv[k];
                out.uv[to++] = 0.5f * (in.uv[k] + in.uv[next]);
                out.uv[to++] = centre;
                out.uv[to++] = 0.5f * (in.uv[prev] + in.uv[k]);
            }
        }
    }
    return out;
}

// Moves every vertex of a subdivided (all-quad) surface onto the limit surface it approaches with
// endless subdivision, as Blender does by default ("use limit surface"): the shape no longer
// shrinks with fewer levels. Inside: (n^2 v + 4 sum of neighbours + sum of diagonals) / (n (n + 5));
// along a border or a sharp crease, the cubic B-spline limit (a + 4 v + b) / 6; corners stay.
void move_to_limit(PolyMesh& mesh) {
    const std::size_t vertex_count = mesh.positions.size();
    std::vector<glm::vec3> neighbours(vertex_count, glm::vec3(0.0f)), diagonals(vertex_count, glm::vec3(0.0f));
    std::vector<int> valence(vertex_count, 0), quads(vertex_count, 0);
    std::vector<glm::vec3> border_sum(vertex_count, glm::vec3(0.0f)), crease_sum(vertex_count, glm::vec3(0.0f));
    std::vector<int> border_count(vertex_count, 0), crease_count(vertex_count, 0);
    std::vector<float> crease_sharpness(vertex_count, 0.0f);
    std::unordered_map<std::uint64_t, int> faces_of_edge;
    faces_of_edge.reserve(mesh.corners.size());
    for (std::size_t f = 0; f < mesh.face_count(); ++f) {
        const Index begin = mesh.first[f], end = mesh.first[f + 1];
        if (end - begin != 4) return;  // only after a level of Catmull-Clark
        for (Index k = begin; k < end; ++k) {
            const Index v = mesh.corners[k];
            diagonals[v] += mesh.positions[mesh.corners[begin + (k - begin + 2) % 4]];
            quads[v] += 1;
            ++faces_of_edge[edge_key(v, mesh.corners[begin + (k - begin + 1) % 4])];
        }
    }
    for (const auto& [e, faces] : faces_of_edge) {
        const Index a = static_cast<Index>(e >> 32), b = static_cast<Index>(e & 0xffffffffu);
        neighbours[a] += mesh.positions[b];
        neighbours[b] += mesh.positions[a];
        valence[a] += 1;
        valence[b] += 1;
        if (faces == 1) {
            border_sum[a] += mesh.positions[b];
            border_sum[b] += mesh.positions[a];
            border_count[a] += 1;
            border_count[b] += 1;
            continue;
        }
        const auto sharp = mesh.sharpness.find(e);
        if (sharp == mesh.sharpness.end() || !(sharp->second > 0.0f)) continue;
        crease_sum[a] += mesh.positions[b];
        crease_sum[b] += mesh.positions[a];
        crease_count[a] += 1;
        crease_count[b] += 1;
        crease_sharpness[a] += sharp->second;
        crease_sharpness[b] += sharp->second;
    }
    std::vector<glm::vec3> limit(mesh.positions);
    for (std::size_t v = 0; v < vertex_count; ++v) {
        const glm::vec3 p = mesh.positions[v];
        if (border_count[v] > 0) {
            // Along a border: its curve's limit; a border corner (two edges) stays.
            if (border_count[v] == 2 && valence[v] > 2) limit[v] = (border_sum[v] + 4.0f * p) / 6.0f;
            continue;
        }
        const int n = valence[v];
        if (n < 3 || quads[v] != n) continue;
        const auto nf = static_cast<float>(n);
        limit[v] = (nf * nf * p + 4.0f * neighbours[v] + diagonals[v]) / (nf * (nf + 5.0f));
        if (crease_count[v] >= 2) {
            const glm::vec3 sharp_point = crease_count[v] == 2 ? (crease_sum[v] + 4.0f * p) / 6.0f : p;
            const float weight = std::min(crease_sharpness[v] / static_cast<float>(crease_count[v]), 1.0f);
            limit[v] = glm::mix(limit[v], sharp_point, weight);
        }
    }
    mesh.positions = std::move(limit);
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

Mesh subdivide(const Mesh& mesh, int levels, const SubdivisionOptions& options) {
    if (levels < 1 || levels > 5) throw std::invalid_argument("subdivision levels must be between 1 and 5");
    std::vector<std::uint32_t> kept;
    const SharedVertexMesh welded = weld(mesh, &kept);
    PolyMesh current;
    current.positions = welded.positions;
    const bool uvs = !mesh.uvs.empty() && mesh.uvs.size() == mesh.positions.size();
    const bool uvs2 = uvs && mesh.uvs2.size() == mesh.positions.size();
    std::vector<std::uint32_t> slots;
    const std::vector<Polygon> polygons = recover_quads(welded, uvs ? &slots : nullptr);
    for (const Polygon& p : polygons) {
        current.corners.insert(current.corners.end(), p.begin(), p.end());
        current.first.push_back(static_cast<Index>(current.corners.size()));
    }
    if (uvs) {
        current.uv.reserve(slots.size());
        for (std::uint32_t s : slots) {
            const std::uint32_t corner = mesh.indices[3 * kept[s / 3] + s % 3];
            current.uv.emplace_back(mesh.uvs[corner], uvs2 ? mesh.uvs2[corner] : glm::vec2(0.0f));
        }
    }
    // Creases: edges whose faces meet at more than crease_angle, sharp for crease x levels levels.
    const bool creased = !options.simple && options.crease > 0.0f;
    if (creased) {
        std::unordered_map<std::uint64_t, glm::vec3> first_normal;
        const float limit = std::cos(glm::radians(std::clamp(options.crease_angle, 0.0f, 180.0f)));
        const float sharpness = options.crease >= 1.0f ? 1e9f : options.crease * static_cast<float>(levels);
        for (const Polygon& p : polygons) {
            glm::vec3 normal(0.0f);  // Newell's
            for (std::size_t k = 0; k < p.size(); ++k) {
                const glm::vec3 &u = welded.positions[p[k]], &w = welded.positions[p[(k + 1) % p.size()]];
                normal += glm::vec3((u.y - w.y) * (u.z + w.z), (u.z - w.z) * (u.x + w.x), (u.x - w.x) * (u.y + w.y));
            }
            const float length = glm::length(normal);
            normal = length > 0.0f ? normal / length : glm::vec3(0.0f);
            for (std::size_t k = 0; k < p.size(); ++k) {
                const std::uint64_t e = edge_key(p[k], p[(k + 1) % p.size()]);
                const auto [it, added] = first_normal.emplace(e, normal);
                if (!added && glm::dot(it->second, normal) < limit) current.sharpness[e] = sharpness;
            }
        }
    }

    std::size_t estimate = current.corners.size();
    for (int i = 1; i < levels; ++i) estimate *= 4;
    if (estimate * 2 > 8'000'000) {
        throw std::invalid_argument("subdivision at level " + std::to_string(levels) +
                                    " would make more than 8 million triangles; use a lower level");
    }
    for (int i = 0; i < levels; ++i) current = catmull_clark(current, options.simple);
    if (!options.simple) move_to_limit(current);

    SharedVertexMesh out;
    out.positions = std::move(current.positions);
    out.indices.reserve(current.face_count() * 6);
    std::vector<glm::vec4> corner_uv;  // per triangle corner, when there are texture coordinates
    if (uvs) corner_uv.reserve(current.face_count() * 6);
    for (std::size_t f = 0; f < current.face_count(); ++f) {
        const std::size_t first = current.first[f];
        const Index* q = current.corners.data() + first;  // every face is a quad after one level
        // Split along the shorter diagonal for a nicer surface.
        const float d02 = glm::length(out.positions[q[0]] - out.positions[q[2]]);
        const float d13 = glm::length(out.positions[q[1]] - out.positions[q[3]]);
        const int order[2][6] = {{0, 1, 2, 0, 2, 3}, {1, 2, 3, 1, 3, 0}};
        const int* o = order[d02 <= d13 ? 0 : 1];
        for (int k = 0; k < 6; ++k) {
            out.indices.push_back(q[o[k]]);
            if (uvs) corner_uv.push_back(current.uv[first + static_cast<std::size_t>(o[k])]);
        }
    }
    // Vertices no face uses any more (the centre of a fan cap that became one polygon) go.
    {
        std::vector<Index> remap(out.positions.size(), UINT32_MAX);
        for (const Index i : out.indices) remap[i] = 0;
        Index next = 0;
        for (std::size_t i = 0; i < remap.size(); ++i) {
            if (remap[i] == UINT32_MAX) continue;
            remap[i] = next;
            out.positions[next++] = out.positions[i];
        }
        if (next != out.positions.size()) {
            out.positions.resize(next);
            for (Index& i : out.indices) i = remap[i];
        }
    }
    const bool sharp = options.simple || (creased && options.crease >= 1.0f);
    if (uvs) {
        // Vertices split where texture coordinates differ; normals ignore the split.
        Mesh normals_from = with_smooth_normals(SharedVertexMesh{out});
        Mesh textured;
        std::vector<std::vector<std::pair<glm::vec4, Index>>> copies(out.positions.size());
        for (std::size_t c = 0; c < out.indices.size(); ++c) {
            const Index v = out.indices[c];
            Index index = UINT32_MAX;
            for (const auto& [uv, i] : copies[v]) {
                if (uv == corner_uv[c]) index = i;
            }
            if (index == UINT32_MAX) {
                index = static_cast<Index>(textured.positions.size());
                textured.positions.push_back(out.positions[v]);
                textured.normals.push_back(normals_from.normals[v]);
                textured.uvs.emplace_back(corner_uv[c].x, corner_uv[c].y);
                if (uvs2) textured.uvs2.emplace_back(corner_uv[c].z, corner_uv[c].w);
                copies[v].push_back({corner_uv[c], index});
            }
            textured.indices.push_back(index);
        }
        if (sharp) return smooth_shaded(textured, std::max(options.crease_angle, 1.0f));
        return textured;
    }
    // Flat faces kept, or creases: shading follows the sharp edges; otherwise smooth everywhere.
    if (sharp) return with_auto_smooth_normals(out, std::max(options.crease_angle, 1.0f));
    return with_smooth_normals(std::move(out));
}

}  // namespace shapeword::ops
