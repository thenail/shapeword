#include "shapeword/ops/cloth.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vector_relational.hpp>

#include "shapeword/core/job.hpp"
#include "shapeword/ops/deform.hpp"

namespace shapeword::ops {
namespace {

constexpr float kFrameRate = 60.0f;   // collision candidates and the settle check, per second
constexpr int kSubsteps = 15;         // small steps per frame: the solver converges by stepping
constexpr float kGravity = 9.81f;
constexpr float kSettleMove = 0.003f;  // meters in a fifth of a second: less counts as still
constexpr std::size_t kMaxParticles = 60000;
constexpr int kStretchSweeps = 3;
// Blender's bending stiffness in newton meters: its leather (150) holds a 25 cm overhang out stiffly,
// its cotton (0.5) falls in soft folds.
constexpr float kBendScale = 1e-4f;
constexpr float kSolverDamping = 2.0f;  // per second, on top of the fabric's air damping (Blender's implicit solver damps too)

std::uint64_t edge_key(std::uint32_t a, std::uint32_t b) {
    if (a > b) std::swap(a, b);
    return (static_cast<std::uint64_t>(a) << 32) | b;
}

// The point of triangle abc closest to p, and whether it lies inside the triangle (not on an edge).
glm::vec3 closest_on_triangle(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, bool& inside) {
    inside = false;
    const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return a;
    const glm::vec3 bp = p - b;
    const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return b;
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return a + ab * (d1 / (d1 - d3));
    const glm::vec3 cp = p - c;
    const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return c;
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return a + ac * (d2 / (d2 - d6));
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const float denom = 1.0f / (va + vb + vc);
    inside = true;
    return a + ab * (vb * denom) + ac * (vc * denom);
}

// The closest points of segments p1-q1 and p2-q2: at s along the first and t along the second.
void closest_between_segments(const glm::vec3& p1, const glm::vec3& q1, const glm::vec3& p2, const glm::vec3& q2, float& s, float& t) {
    const glm::vec3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
    const float a = glm::dot(d1, d1), e = glm::dot(d2, d2), f = glm::dot(d2, r);
    if (a <= 1e-20f && e <= 1e-20f) {
        s = t = 0.0f;
        return;
    }
    if (a <= 1e-20f) {
        s = 0.0f;
        t = std::clamp(f / e, 0.0f, 1.0f);
        return;
    }
    const float c = glm::dot(d1, r);
    if (e <= 1e-20f) {
        t = 0.0f;
        s = std::clamp(-c / a, 0.0f, 1.0f);
        return;
    }
    const float b = glm::dot(d1, d2), denom = a * e - b * b;
    s = denom > 1e-20f ? std::clamp((b * f - c * e) / denom, 0.0f, 1.0f) : 0.0f;
    t = (b * s + f) / e;
    if (t < 0.0f) {
        t = 0.0f;
        s = std::clamp(-c / a, 0.0f, 1.0f);
    } else if (t > 1.0f) {
        t = 1.0f;
        s = std::clamp((b - c) / a, 0.0f, 1.0f);
    }
}

struct Constraint {
    std::uint32_t i, j;
    float rest;
    float softness;  // alpha / dt^2 as a share of the two particles' inverse masses
};

// Bending across the edge two triangles share: the curvature there, the sum of the four corners
// weighted by the cotangents of the angles at the edge, kept at its rest length (zero for flat
// cloth). The weights and the compliance come from the triangles' shape and area, so a fabric
// bends the same at any resolution, and unlike a distance between the far corners it resists
// the first small bend out of flat.
struct Hinge {
    std::uint32_t v[4];  // the edge's two ends, then the two far corners
    float k[4];
    float move[4];   // each corner's share of the correction: its inverse mass and weight over the sum
    float rest;
};

float cotangent(const glm::vec3& a, const glm::vec3& b) {
    return glm::dot(a, b) / std::max(glm::length(glm::cross(a, b)), 1e-12f);
}

// Cells of a uniform grid, for finding particles near each other.
// Points hashed into the cells of a uniform grid (a fixed table, filled by counting), for finding
// the points near each other.
struct Grid {
    float cell = 1.0f;
    std::uint32_t mask = 0;
    std::vector<std::uint32_t> first, entries, bucket_of;
    std::uint32_t bucket(int x, int y, int z) const {
        const std::uint32_t h = (static_cast<std::uint32_t>(x) * 92837111u) ^ (static_cast<std::uint32_t>(y) * 689287499u) ^
                                (static_cast<std::uint32_t>(z) * 283923481u);
        return h & mask;
    }
    glm::ivec3 cell_of(const glm::vec3& p) const { return glm::ivec3(glm::floor(p / cell)); }
    void build(const std::vector<glm::vec3>& points, float size) {
        cell = size;
        std::uint32_t table = 1;
        while (table < 2 * points.size()) table <<= 1;
        mask = table - 1;
        first.assign(table + 1, 0);
        bucket_of.resize(points.size());
        for (std::size_t i = 0; i < points.size(); ++i) {
            const glm::ivec3 c = cell_of(points[i]);
            bucket_of[i] = bucket(c.x, c.y, c.z);
            ++first[bucket_of[i] + 1];
        }
        for (std::uint32_t b = 0; b < table; ++b) first[b + 1] += first[b];
        entries.resize(points.size());
        std::vector<std::uint32_t> fill(first.begin(), first.end() - 1);
        for (std::uint32_t i = 0; i < points.size(); ++i) entries[fill[bucket_of[i]]++] = i;
    }
    // The buckets of the 27 cells around p, each once.
    void around(const glm::vec3& p, std::vector<std::uint32_t>& out) const {
        out.clear();
        const glm::ivec3 c = cell_of(p);
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) out.push_back(bucket(c.x + dx, c.y + dy, c.z + dz));
            }
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }
};

}  // namespace

bool fabric_preset(const std::string& name, Fabric& fabric) {
    // Blender's presets (Physics > Cloth): mass, bending and tension, with its air damping of 1.
    if (name == "cotton") fabric = {0.15f, 0.5f, 15.0f, 1.0f};
    else if (name == "silk") fabric = {0.075f, 0.05f, 5.0f, 1.0f};
    else if (name == "denim") fabric = {0.5f, 10.0f, 40.0f, 1.0f};
    else if (name == "leather") fabric = {0.4f, 150.0f, 80.0f, 1.0f};
    else if (name == "rubber") fabric = {1.5f, 25.0f, 15.0f, 1.0f};
    else return false;
    return true;
}

Welded weld(const std::vector<glm::vec3>& positions, float tolerance) {
    Welded out;
    out.particle.resize(positions.size());
    std::map<std::array<long long, 3>, std::uint32_t> seen;
    const float inv = 1.0f / std::max(tolerance, 1e-9f);
    for (std::size_t v = 0; v < positions.size(); ++v) {
        const glm::vec3& p = positions[v];
        const std::array<long long, 3> key{std::llround(p.x * inv), std::llround(p.y * inv), std::llround(p.z * inv)};
        const auto [it, added] = seen.emplace(key, out.count);
        if (added) ++out.count;
        out.particle[v] = it->second;
    }
    return out;
}

Mesh refine(const Mesh& mesh, float max_edge, std::size_t max_vertices) {
    Mesh out = mesh;
    for (int round = 0; round < 12; ++round) {
        float longest = 0.0f;
        std::unordered_map<std::uint64_t, std::uint32_t> mid;
        for (std::size_t t = 0; t + 2 < out.indices.size(); t += 3) {
            for (int e = 0; e < 3; ++e) {
                const std::uint32_t a = out.indices[t + e], b = out.indices[t + (e + 1) % 3];
                longest = std::max(longest, glm::length(out.positions[a] - out.positions[b]));
                mid.emplace(edge_key(a, b), 0u);
            }
        }
        if (longest <= max_edge || out.positions.size() + mid.size() > max_vertices) break;
        const bool normals = out.normals.size() == out.positions.size(), uvs = out.uvs.size() == out.positions.size();
        const bool uvs2 = out.uvs2.size() == out.positions.size();
        for (auto& [key, index] : mid) {
            const auto a = static_cast<std::uint32_t>(key >> 32), b = static_cast<std::uint32_t>(key & 0xffffffffu);
            index = static_cast<std::uint32_t>(out.positions.size());
            out.positions.push_back(0.5f * (out.positions[a] + out.positions[b]));
            if (normals) {
                const glm::vec3 n = out.normals[a] + out.normals[b];
                out.normals.push_back(glm::length(n) > 1e-12f ? glm::normalize(n) : out.normals[a]);
            }
            if (uvs) out.uvs.push_back(0.5f * (out.uvs[a] + out.uvs[b]));
            if (uvs2) out.uvs2.push_back(0.5f * (out.uvs2[a] + out.uvs2[b]));
        }
        std::vector<std::uint32_t> indices;
        indices.reserve(out.indices.size() * 4);
        for (std::size_t t = 0; t + 2 < out.indices.size(); t += 3) {
            const std::uint32_t a = out.indices[t], b = out.indices[t + 1], c = out.indices[t + 2];
            const std::uint32_t ab = mid[edge_key(a, b)], bc = mid[edge_key(b, c)], ca = mid[edge_key(c, a)];
            indices.insert(indices.end(), {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca});
        }
        out.indices = std::move(indices);
        if (!normals) out.normals.clear();
        if (!uvs) out.uvs.clear();
        if (!uvs2) out.uvs2.clear();
    }
    return out;
}

glm::mat3 anchor_frame(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    const glm::vec3 edge = b - a, normal = glm::cross(b - a, c - a);
    const float el = glm::length(edge), nl = glm::length(normal);
    if (el <= 1e-20f || nl <= 1e-20f) return glm::mat3(1.0f);
    const glm::vec3 along = edge / el, up = normal / nl;
    return glm::mat3(along, glm::cross(up, along), up);
}

ClothResult simulate_cloth(const std::vector<glm::vec3>& positions, const std::vector<std::uint32_t>& triangles,
                           const std::vector<bool>& pinned, const Bvh* statics, const ClothSettings& settings,
                           const MovingSurface* moving, const std::vector<ClothAnchor>& anchors) {
    const std::size_t n = positions.size();
    if (n == 0 || triangles.size() < 3) throw std::invalid_argument("the cloth has no triangles");
    if (n > kMaxParticles) throw std::invalid_argument("the cloth has too many vertices (" + std::to_string(n) + ")");
    for (const std::uint32_t i : triangles) {
        if (i >= n) throw std::invalid_argument("a cloth triangle refers to a missing vertex");
    }
    const Fabric& fabric = settings.fabric;
    const float frame_dt = 1.0f / kFrameRate, dt = frame_dt / static_cast<float>(kSubsteps);
    const float thickness = std::max(settings.thickness, 1e-4f);

    // Masses from the area around each particle; pinned ones do not move (no inverse mass).
    std::vector<float> mass(n, 0.0f);
    std::vector<std::array<std::uint32_t, 3>> tris;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> edge_tris;  // the far corner of each triangle on the edge
    for (std::size_t t = 0; t + 2 < triangles.size(); t += 3) {
        const std::uint32_t a = triangles[t], b = triangles[t + 1], c = triangles[t + 2];
        if (a == b || b == c || c == a) continue;
        const float area = 0.5f * glm::length(glm::cross(positions[b] - positions[a], positions[c] - positions[a]));
        tris.push_back({a, b, c});
        for (const std::uint32_t v : {a, b, c}) mass[v] += fabric.mass * area / 3.0f;
        edge_tris[edge_key(a, b)].push_back(c);
        edge_tris[edge_key(b, c)].push_back(a);
        edge_tris[edge_key(c, a)].push_back(b);
    }
    if (tris.empty()) throw std::invalid_argument("the cloth has no area");
    std::vector<float> w(n, 0.0f);
    bool any_free = false;
    float mean_mass = 0.0f;
    std::size_t massive = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (mass[i] > 0.0f) {
            mean_mass += mass[i];
            ++massive;
        }
    }
    mean_mass = massive > 0 ? mean_mass / static_cast<float>(massive) : 1e-3f;
    // What moves: its corners at the start of each frame and step, and at their ends.
    const bool has_moving = moving != nullptr && moving->triangle_count > 0 && moving->corners_at;
    std::vector<glm::vec3> frame_from, frame_to, step_from, step_to;
    const auto moving_corners = [&](float t, std::vector<glm::vec3>& out) {
        moving->corners_at(t, out);
        if (out.size() != 3 * moving->triangle_count) throw std::invalid_argument("the moving surface changed its number of triangles");
    };
    std::vector<bool> anchored(n, false);
    for (const ClothAnchor& a : anchors) {
        if (!has_moving || a.particle >= n || a.triangle >= moving->triangle_count) throw std::invalid_argument("a cloth anchor refers to a missing particle or triangle");
        anchored[a.particle] = true;
    }
    for (std::size_t i = 0; i < n; ++i) {
        const bool held = (i < pinned.size() && pinned[i]) || anchored[i];
        w[i] = held ? 0.0f : 1.0f / std::max(mass[i], 0.05f * mean_mass);  // a loose vertex still weighs something
        any_free = any_free || !held;
    }

    // Stretch along each edge; bending across each pair of triangles, between their far corners.
    std::vector<Constraint> stretch;
    std::vector<Hinge> bend;
    float edge_sum = 0.0f;
    const float stretch_soft = 0.3f / std::max(fabric.stretch, 0.1f);
    const float bend_stiffness = std::max(fabric.bending, 1e-3f) * kBendScale;
    for (const auto& [key, far] : edge_tris) {
        const auto a = static_cast<std::uint32_t>(key >> 32), b = static_cast<std::uint32_t>(key & 0xffffffffu);
        const float rest = glm::length(positions[a] - positions[b]);
        stretch.push_back({a, b, rest, stretch_soft});
        edge_sum += rest;
        if (far.size() == 2 && far[0] != far[1]) {
            const glm::vec3 &x0 = positions[a], &x1 = positions[b], &x2 = positions[far[0]], &x3 = positions[far[1]];
            const glm::vec3 e0 = x1 - x0, e1 = x2 - x0, e2 = x3 - x0, e3 = x2 - x1, e4 = x3 - x1;
            const float area = 0.5f * (glm::length(glm::cross(e0, e1)) + glm::length(glm::cross(e0, e2)));
            if (area <= 1e-14f) continue;
            const float c01 = cotangent(e0, e1), c02 = cotangent(e0, e2), c03 = cotangent(-e0, e3), c04 = cotangent(-e0, e4);
            Hinge hinge{{a, b, far[0], far[1]}, {c03 + c04, c01 + c02, -c01 - c03, -c02 - c04}, {}, 0.0f};
            const glm::vec3 curve = hinge.k[0] * x0 + hinge.k[1] * x1 + hinge.k[2] * x2 + hinge.k[3] * x3;
            hinge.rest = glm::length(curve);
            float sum = area / (3.0f * bend_stiffness) / (dt * dt);  // the compliance, alpha / dt^2
            for (int c = 0; c < 4; ++c) sum += w[hinge.v[c]] * hinge.k[c] * hinge.k[c];
            if (sum <= 1e-20f) continue;
            for (int c = 0; c < 4; ++c) hinge.move[c] = w[hinge.v[c]] * hinge.k[c] / sum;
            bend.push_back(hinge);
        }
    }
    // A fixed order that mixes neighbors less: sort by the first particle.
    const auto by_first = [](const Constraint& x, const Constraint& y) { return x.i != y.i ? x.i < y.i : x.j < y.j; };
    std::sort(stretch.begin(), stretch.end(), by_first);
    std::sort(bend.begin(), bend.end(), [](const Hinge& p, const Hinge& q) { return p.v[0] != q.v[0] ? p.v[0] < q.v[0] : p.v[1] < q.v[1]; });
    const float mean_edge = stretch.empty() ? 0.01f : edge_sum / static_cast<float>(stretch.size());

    // Each free particle tied to its nearest pinned one (long range attachments).
    struct Tether {
        std::uint32_t particle, pin;
        float rest;
    };
    std::vector<Tether> tethers;
    {
        std::vector<std::uint32_t> pins;
        for (std::uint32_t i = 0; i < n; ++i) {
            if (w[i] == 0.0f && mass[i] > 0.0f) pins.push_back(i);
        }
        // Pins are a side of the cloth (a few hundred at most), so every pin is checked.
        if (!pins.empty() && pins.size() < n) {
            for (std::uint32_t i = 0; i < n; ++i) {
                if (w[i] == 0.0f) continue;
                float best = std::numeric_limits<float>::max();
                std::uint32_t nearest = pins[0];
                for (const std::uint32_t p : pins) {
                    const float d = glm::length(positions[i] - positions[p]);
                    if (d < best) {
                        best = d;
                        nearest = p;
                    }
                }
                tethers.push_back({i, nearest, best * 1.01f});
            }
        }
    }

    ClothResult result;
    std::vector<glm::vec3> x = positions, v(n, glm::vec3(0.0f)), start(n);
    if (!any_free) {
        result.positions = x;
        result.settled = true;
        return result;
    }

    // Static triangles near each particle, gathered once a frame for every step in it.
    std::vector<std::uint32_t> near_first(n + 1, 0), near_list, overlap;
    std::vector<glm::vec3> tri_normal;
    // And near each edge, so an edge cannot cut through a sharp corner between its two particles.
    struct EdgeContact {
        std::uint32_t edge;  // the stretch constraint
        glm::vec3 p, q;      // the scene's edge
    };
    std::vector<EdgeContact> contacts;
    // And the scene's sharp corners (a table's) near each cloth triangle, so a corner cannot poke
    // through the middle of a triangle without touching any of its edges or particles.
    struct CornerContact {
        std::uint32_t tri;  // the cloth's
        glm::vec3 point;
    };
    std::vector<CornerContact> corner_contacts;
    std::vector<glm::vec3> corner_points;
    Grid corner_grid;
    std::vector<std::uint32_t> corner_buckets;
    // Which of a static triangle's edges are sharp (open, or with a fold between its two triangles):
    // only those can catch a cloth edge. Found when first needed: bit k for edge k, 8 once known.
    std::vector<std::uint8_t> sharp;
    if (statics != nullptr) sharp.assign(statics->triangle_count(), 0);
    std::vector<std::uint32_t> around;
    const auto sharp_edges = [&](std::uint32_t tri) {
        if (sharp[tri] & 8u) return static_cast<std::uint8_t>(sharp[tri] & 7u);
        const glm::vec3* c = statics->corners(tri);
        std::uint8_t mask = 0;
        const glm::vec3 lo = glm::min(glm::min(c[0], c[1]), c[2]) - glm::vec3(1e-5f), hi = glm::max(glm::max(c[0], c[1]), c[2]) + glm::vec3(1e-5f);
        statics->overlapping(lo, hi, around);
        for (int e = 0; e < 3; ++e) {
            const glm::vec3 &p = c[e], &q = c[(e + 1) % 3];
            const float tolerance = 1e-5f * (1.0f + glm::length(q - p));
            bool smooth = false;
            for (const std::uint32_t other : around) {
                if (other == tri || smooth) continue;
                const glm::vec3* d = statics->corners(other);
                int shared = 0;
                for (int k = 0; k < 3; ++k) shared += glm::length(d[k] - p) < tolerance || glm::length(d[k] - q) < tolerance;
                if (shared == 2 && glm::dot(tri_normal[tri], tri_normal[other]) > 0.985f) smooth = true;  // under 10 degrees
            }
            if (!smooth) mask = static_cast<std::uint8_t>(mask | (1u << e));
        }
        sharp[tri] = static_cast<std::uint8_t>(mask | 8u);
        return mask;
    };
    if (statics != nullptr) {
        tri_normal.resize(statics->triangle_count());
        for (std::uint32_t t = 0; t < statics->triangle_count(); ++t) {
            const glm::vec3* c = statics->corners(t);
            const glm::vec3 nrm = glm::cross(c[1] - c[0], c[2] - c[0]);
            const float length = glm::length(nrm);
            tri_normal[t] = length > 1e-20f ? nrm / length : glm::vec3(0.0f);
        }
    }
    // Moving triangles near each particle, gathered once a frame (from where they start it, reaching
    // as far as they travel in it), and what each particle touched this step: the surface's speed.
    std::optional<Bvh> moving_bvh;
    std::vector<std::uint32_t> moving_first(n + 1, 0), moving_list;
    std::vector<glm::vec3> surface_v(n, glm::vec3(0.0f));
    if (has_moving) {
        moving_corners(0.0f, frame_from);
        step_from = step_to = frame_from;
    }
    const auto anchor_point = [&](const ClothAnchor& a, const std::vector<glm::vec3>& corners) {
        const glm::vec3* c = &corners[3 * static_cast<std::size_t>(a.triangle)];
        return c[0] * (1.0f - a.u - a.v) + c[1] * a.u + c[2] * a.v + anchor_frame(c[0], c[1], c[2]) * a.offset;
    };
    // Pairs of particles that may meet (self collision), also gathered once a frame.
    const float radius = std::max(0.3f * mean_edge, thickness);  // each particle's reach against the others
    const float fabric_apart = std::max(3.0f * mean_edge, 2.5f * radius);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pairs;
    Grid grid;
    std::vector<std::uint32_t> buckets;

    const glm::vec3 gravity(0.0f, 0.0f, -kGravity);
    const float wind_speed = glm::length(settings.wind);
    const float air = std::max(fabric.air, 0.0f);
    std::vector<glm::vec3> force(n);
    std::vector<float> gusts(tris.size(), 1.0f);
    std::vector<float> reach_of(n, 0.0f), shake(n, 0.0f);
    std::vector<glm::vec3> last_v(n, glm::vec3(0.0f));
    std::vector<glm::vec3> pushed_along(n);  // this step's push out of the scene, if any
    const int max_frames = static_cast<int>(std::ceil(std::max(settings.max_time, frame_dt) * kFrameRate));
    const float record_every = settings.record_rate > 0.0f ? 1.0f / settings.record_rate : 0.0f;
    float next_record = 0.0f;
    const auto record = [&](float time) {
        result.frame_times.push_back(time);
        result.frames.push_back(x);
    };
    if (record_every > 0.0f) {
        record(0.0f);
        next_record = record_every;
    }
    int still_windows = 0;
    std::vector<glm::vec3> snapshot = x;
    std::vector<float> speeds;
    float time = 0.0f;
    for (int frame = 0; frame < max_frames; ++frame) {
        job::check();
        job::progress(static_cast<double>(frame) / max_frames, "simulating cloth");
        // How far each particle may travel this frame, for the candidates' reach: at its speed, sped
        // up at most twice as much as it was in the last frame (and at least by gravity and wind).
        glm::vec3 mean_v(0.0f);
        for (std::size_t i = 0; i < n; ++i) mean_v += v[i];
        mean_v /= static_cast<float>(n);
        const float least = (kGravity + wind_speed * wind_speed) * frame_dt;
        for (std::size_t i = 0; i < n; ++i) {
            const float change = std::max(2.0f * glm::length(v[i] - last_v[i]), least);
            last_v[i] = v[i];
            reach_of[i] = (glm::length(v[i]) + change) * frame_dt + thickness;
            // For pairs only how fast they come together counts: their speed apart from the
            // cloth's average.
            shake[i] = (glm::length(v[i] - mean_v) + change) * frame_dt;
        }
        if (has_moving) {
            moving_corners(time + frame_dt, frame_to);
            float travel = 0.0f;
            for (std::size_t k = 0; k < frame_from.size(); ++k) travel = std::max(travel, glm::length(frame_to[k] - frame_from[k]));
            moving_bvh.emplace(frame_from);
            moving_list.clear();
            for (std::size_t i = 0; i < n; ++i) {
                moving_first[i] = static_cast<std::uint32_t>(moving_list.size());
                if (w[i] == 0.0f) continue;
                const glm::vec3 reach(reach_of[i] + thickness + travel);
                moving_bvh->overlapping(x[i] - reach, x[i] + reach, overlap);
                moving_list.insert(moving_list.end(), overlap.begin(), overlap.end());
            }
            moving_first[n] = static_cast<std::uint32_t>(moving_list.size());
        }
        if (statics != nullptr) {
            near_list.clear();
            for (std::size_t i = 0; i < n; ++i) {
                near_first[i] = static_cast<std::uint32_t>(near_list.size());
                if (w[i] == 0.0f) continue;
                const glm::vec3 reach(reach_of[i] + thickness);
                statics->overlapping(x[i] - reach, x[i] + reach, overlap);
                near_list.insert(near_list.end(), overlap.begin(), overlap.end());
            }
            near_first[n] = static_cast<std::uint32_t>(near_list.size());
            contacts.clear();
            for (std::uint32_t k = 0; k < stretch.size(); ++k) {
                const Constraint& c = stretch[k];
                if (w[c.i] + w[c.j] <= 0.0f) continue;
                if (near_first[c.i] == near_first[c.i + 1] && near_first[c.j] == near_first[c.j + 1]) continue;
                const glm::vec3 reach(std::max(reach_of[c.i], reach_of[c.j]) + thickness);
                const glm::vec3 lo = glm::min(x[c.i], x[c.j]) - reach, hi = glm::max(x[c.i], x[c.j]) + reach;
                statics->overlapping(lo, hi, overlap);
                for (const std::uint32_t tri : overlap) {
                    const std::uint8_t sharp_mask = sharp_edges(tri);
                    if (sharp_mask == 0) continue;
                    const glm::vec3* corner = statics->corners(tri);
                    for (int side = 0; side < 3; ++side) {
                        if (!(sharp_mask & (1u << side))) continue;
                        const glm::vec3 &p = corner[side], &q = corner[(side + 1) % 3];
                        if (glm::any(glm::lessThan(glm::max(p, q), lo)) || glm::any(glm::greaterThan(glm::min(p, q), hi))) continue;
                        contacts.push_back({k, p, q});
                    }
                }
            }
            // The scene's corners (the ends of its sharp edges) within the cloth's reach, then
            // those near each triangle near the scene.
            corner_contacts.clear();
            glm::vec3 cloth_lo(std::numeric_limits<float>::max()), cloth_hi(-std::numeric_limits<float>::max());
            float most_reach = 0.0f;
            for (std::size_t i = 0; i < n; ++i) {
                cloth_lo = glm::min(cloth_lo, x[i]);
                cloth_hi = glm::max(cloth_hi, x[i]);
                most_reach = std::max(most_reach, reach_of[i]);
            }
            const glm::vec3 cloth_reach(most_reach + thickness);
            statics->overlapping(cloth_lo - cloth_reach, cloth_hi + cloth_reach, overlap);
            corner_points.clear();
            for (const std::uint32_t tri : overlap) {
                const std::uint8_t sharp_mask = sharp_edges(tri);
                if (sharp_mask == 0) continue;
                const glm::vec3* corner = statics->corners(tri);
                for (int e = 0; e < 3; ++e) {
                    if ((sharp_mask & (1u << e)) || (sharp_mask & (1u << ((e + 2) % 3)))) corner_points.push_back(corner[e]);
                }
            }
            const auto before = [](const glm::vec3& p, const glm::vec3& q) { return p.x != q.x ? p.x < q.x : p.y != q.y ? p.y < q.y : p.z < q.z; };
            std::sort(corner_points.begin(), corner_points.end(), before);
            corner_points.erase(std::unique(corner_points.begin(), corner_points.end()), corner_points.end());
            if (!corner_points.empty()) {
                // A cell as wide as the widest triangle near the scene with its reach, so the 27 cells
                // around a triangle's center hold every corner it can touch.
                float widest = 0.0f;
                for (const auto& [a, b, c] : tris) {
                    if (near_first[a] == near_first[a + 1] && near_first[b] == near_first[b + 1] && near_first[c] == near_first[c + 1]) continue;
                    const glm::vec3 extent = glm::max(glm::max(x[a], x[b]), x[c]) - glm::min(glm::min(x[a], x[b]), x[c]);
                    widest = std::max(widest, std::max({extent.x, extent.y, extent.z}) + 2.0f * (std::max({reach_of[a], reach_of[b], reach_of[c]}) + thickness));
                }
                corner_grid.build(corner_points, std::max(widest, 1e-4f));
                for (std::uint32_t k = 0; k < tris.size(); ++k) {
                    const auto [a, b, c] = tris[k];
                    if (w[a] + w[b] + w[c] <= 0.0f) continue;
                    if (near_first[a] == near_first[a + 1] && near_first[b] == near_first[b + 1] && near_first[c] == near_first[c + 1]) continue;
                    const glm::vec3 reach(std::max({reach_of[a], reach_of[b], reach_of[c]}) + thickness);
                    const glm::vec3 lo = glm::min(glm::min(x[a], x[b]), x[c]) - reach, hi = glm::max(glm::max(x[a], x[b]), x[c]) + reach;
                    corner_grid.around((x[a] + x[b] + x[c]) / 3.0f, corner_buckets);
                    for (const std::uint32_t bucket : corner_buckets) {
                        for (std::uint32_t e = corner_grid.first[bucket]; e < corner_grid.first[bucket + 1]; ++e) {
                            const glm::vec3& p = corner_points[corner_grid.entries[e]];
                            if (glm::any(glm::lessThan(p, lo)) || glm::any(glm::greaterThan(p, hi))) continue;
                            corner_contacts.push_back({k, p});
                        }
                    }
                }
            }
        }
        if (settings.self_collision) {
            // Two particles can meet this frame only if they are closer than both radii and how far
            // they may come together: at most what each moves apart from the cloth's average,
            // counted up to two edges (folds closing faster than that, as in a flag cracking in a
            // gale, may pass through each other for a moment).
            pairs.clear();
            const float most = 2.0f * mean_edge;
            grid.build(x, 2.0f * radius + most + thickness);
            for (std::uint32_t i = 0; i < n; ++i) {
                grid.around(x[i], buckets);
                for (const std::uint32_t b : buckets) {
                    for (std::uint32_t e = grid.first[b]; e < grid.first[b + 1]; ++e) {
                        const std::uint32_t j = grid.entries[e];
                        if (j <= i || (w[i] == 0.0f && w[j] == 0.0f)) continue;
                        const glm::vec3 d = x[i] - x[j];
                        const float reach = 2.0f * radius + std::min(shake[i] + shake[j], most) + thickness;
                        if (glm::dot(d, d) >= reach * reach) continue;
                        // Neighbors in the fabric are kept apart by the fabric itself: a fold
                        // tighter than an edge or so cannot form between them.
                        const glm::vec3 r = positions[i] - positions[j];
                        if (glm::dot(r, r) < fabric_apart * fabric_apart) continue;
                        pairs.emplace_back(i, j);
                    }
                }
            }
        }

        // Gusts that drift along with the wind, changing slowly: once a frame.
        if (wind_speed > 0.0f) {
            for (std::size_t k = 0; k < tris.size(); ++k) {
                const auto [a, b, c] = tris[k];
                const glm::vec3 center = (x[a] + x[b] + x[c]) / 3.0f;
                gusts[k] = 1.0f + 0.4f * fractal_noise(center * 0.8f - settings.wind * (0.35f * time), 0x91d3u);
            }
        }
        for (int step = 0; step < kSubsteps; ++step) {
            // Forces: wind on each triangle, by how squarely it meets it, with gusts that drift along.
            std::fill(force.begin(), force.end(), glm::vec3(0.0f));
            if (wind_speed > 0.0f) {
                for (std::size_t k = 0; k < tris.size(); ++k) {
                    const auto [a, b, c] = tris[k];
                    glm::vec3 normal = glm::cross(x[b] - x[a], x[c] - x[a]);
                    const float twice = glm::length(normal);
                    if (twice <= 1e-20f) continue;
                    normal /= twice;
                    const glm::vec3 relative = settings.wind * gusts[k] - (v[a] + v[b] + v[c]) / 3.0f;
                    const float across = glm::dot(normal, relative);
                    const glm::vec3 f = 0.6f * (0.5f * twice) * (across * std::abs(across) * normal + 0.05f * (relative - across * normal) * glm::length(relative));
                    for (const std::uint32_t p : {a, b, c}) force[p] += f / 3.0f;
                }
            }
            const float damping = 1.0f / (1.0f + (air + kSolverDamping) * dt);
            for (std::size_t i = 0; i < n; ++i) {
                start[i] = x[i];
                if (w[i] == 0.0f) continue;
                v[i] = (v[i] + (gravity + force[i] * w[i]) * dt) * damping;
                x[i] += v[i] * dt;
            }
            // What moves goes on to where it is at the end of this step, carrying its anchors.
            if (has_moving) {
                const float from = static_cast<float>(step) / static_cast<float>(kSubsteps);
                const float to = static_cast<float>(step + 1) / static_cast<float>(kSubsteps);
                for (std::size_t k = 0; k < frame_from.size(); ++k) {
                    step_from[k] = glm::mix(frame_from[k], frame_to[k], from);
                    step_to[k] = glm::mix(frame_from[k], frame_to[k], to);
                }
                for (const ClothAnchor& a : anchors) x[a.particle] = anchor_point(a, step_to);
            }
            // The fabric holds together: each constraint moves its two particles by their inverse masses.
            const auto solve = [&](const std::vector<Constraint>& list, bool backward = false) {
                for (std::size_t k = 0; k < list.size(); ++k) {
                    const Constraint& c = list[backward ? list.size() - 1 - k : k];
                    const float wi = w[c.i], wj = w[c.j], sum = wi + wj;
                    if (sum <= 0.0f) continue;
                    const glm::vec3 d = x[c.i] - x[c.j];
                    const float length = glm::length(d);
                    if (length <= 1e-12f) continue;
                    const float lambda = -(length - c.rest) / (sum * (1.0f + c.softness));
                    const glm::vec3 move = d * (lambda / length);
                    x[c.i] += wi * move;
                    x[c.j] -= wj * move;
                }
            };
            // Three sweeps, alternating direction, so the edges converge
            // instead of the cloth stretching under its own weight.
            for (int sweep = 0; sweep < kStretchSweeps; ++sweep) solve(stretch, sweep % 2 == 1);
            for (const Hinge& h : bend) {
                const glm::vec3 curve = h.k[0] * x[h.v[0]] + h.k[1] * x[h.v[1]] + h.k[2] * x[h.v[2]] + h.k[3] * x[h.v[3]];
                const float length = glm::length(curve);
                if (length <= 1e-12f) continue;
                const glm::vec3 move = curve * (-(length - h.rest) / length);
                for (int c = 0; c < 4; ++c) x[h.v[c]] += h.move[c] * move;
            }
            // Nothing hangs farther from its nearest pin than it started: a long flag or curtain
            // does not sag longer under its own weight or the wind.
            for (const Tether& tether : tethers) {
                const glm::vec3 d = x[tether.particle] - x[tether.pin];
                const float length = glm::length(d);
                if (length > tether.rest) x[tether.particle] = x[tether.pin] + d * (tether.rest / length);
            }
            // Friction against the scene: the slide along the surface shrinks by friction times the push.
            // Against a moving surface, the slide is measured against how the surface moved (`carried`).
            const auto rub = [&](std::uint32_t i, const glm::vec3& push, const glm::vec3& carried = glm::vec3(0.0f)) {
                const float pushed = glm::length(push);
                if (pushed <= 0.0f) return;
                const glm::vec3 normal = push / pushed;
                const glm::vec3 moved = x[i] - start[i] - carried;
                const glm::vec3 slide = moved - glm::dot(moved, normal) * normal;
                const float length = glm::length(slide);
                if (length > 1e-12f) x[i] -= slide * std::min(1.0f, settings.friction * pushed / length);
            };
            // Folds keep apart.
            std::fill(pushed_along.begin(), pushed_along.end(), glm::vec3(0.0f));
            for (const auto& [i, j] : pairs) {
                const float sum = w[i] + w[j];
                if (sum <= 0.0f) continue;
                const glm::vec3 d = x[i] - x[j];
                const float length = glm::length(d);
                const float gap = 2.0f * radius;
                if (length >= gap || length <= 1e-12f) continue;
                const glm::vec3 move = d * ((gap - length) / (length * sum));
                x[i] += w[i] * move;
                x[j] -= w[j] * move;
                pushed_along[i] += w[i] * move;
                pushed_along[j] -= w[j] * move;
            }
            // What it lies on holds it up, last, so each step ends outside everything.
            for (std::size_t i = 0; i < n; ++i) {
                if (w[i] == 0.0f) continue;
                glm::vec3 push(0.0f);
                if (settings.ground && x[i].z < thickness) {
                    push.z += thickness - x[i].z;
                    x[i].z = thickness;
                }
                if (statics != nullptr) {
                    for (std::uint32_t k = near_first[i]; k < near_first[i + 1]; ++k) {
                        const std::uint32_t tri = near_list[k];
                        const glm::vec3 normal = tri_normal[tri];
                        if (normal == glm::vec3(0.0f)) continue;
                        const glm::vec3* c = statics->corners(tri);
                        // The side it came from is the side it stays on.
                        const float side = glm::dot(start[i] - c[0], normal) >= 0.0f ? 1.0f : -1.0f;
                        bool inside = false;
                        const glm::vec3 closest = closest_on_triangle(x[i], c[0], c[1], c[2], inside);
                        glm::vec3 correction(0.0f);
                        if (inside) {
                            const float depth = glm::dot(x[i] - closest, normal) * side;
                            if (depth >= thickness || depth < -(reach_of[i] + thickness)) continue;
                            correction = (thickness - depth) * side * normal;
                        } else {
                            const glm::vec3 away = x[i] - closest;
                            const float distance = glm::length(away);
                            if (distance >= thickness) continue;
                            const glm::vec3 dir = distance > 1e-9f ? away / distance : side * normal;
                            correction = (thickness - distance) * dir;
                        }
                        x[i] += correction;
                        push += correction;
                    }
                }
                // Moving surfaces the same way, at where they are at the end of this step; the side
                // the particle came from is judged against where the surface was at its start.
                surface_v[i] = glm::vec3(0.0f);
                glm::vec3 carried(0.0f);
                if (has_moving) {
                    int touched = 0;
                    for (std::uint32_t k = moving_first[i]; k < moving_first[i + 1]; ++k) {
                        const std::uint32_t tri = moving_list[k];
                        const glm::vec3* c = &step_to[3 * static_cast<std::size_t>(tri)];
                        const glm::vec3* b = &step_from[3 * static_cast<std::size_t>(tri)];
                        glm::vec3 normal = glm::cross(c[1] - c[0], c[2] - c[0]);
                        const glm::vec3 before = glm::cross(b[1] - b[0], b[2] - b[0]);
                        const float length = glm::length(normal), before_length = glm::length(before);
                        if (length <= 1e-20f || before_length <= 1e-20f) continue;
                        normal /= length;
                        const float side = glm::dot(start[i] - b[0], before) >= 0.0f ? 1.0f : -1.0f;
                        bool inside = false;
                        const glm::vec3 closest = closest_on_triangle(x[i], c[0], c[1], c[2], inside);
                        glm::vec3 correction(0.0f);
                        if (inside) {
                            const float depth = glm::dot(x[i] - closest, normal) * side;
                            if (depth >= thickness || depth < -(reach_of[i] + thickness)) continue;
                            correction = (thickness - depth) * side * normal;
                        } else {
                            const glm::vec3 away = x[i] - closest;
                            const float distance = glm::length(away);
                            if (distance >= thickness) continue;
                            const glm::vec3 dir = distance > 1e-9f ? away / distance : side * normal;
                            correction = (thickness - distance) * dir;
                        }
                        x[i] += correction;
                        push += correction;
                        carried += (c[0] + c[1] + c[2] - b[0] - b[1] - b[2]) / 3.0f;
                        ++touched;
                    }
                    if (touched > 0) {
                        carried /= static_cast<float>(touched);
                        surface_v[i] = carried / dt;
                    }
                }
                pushed_along[i] += push;
                rub(static_cast<std::uint32_t>(i), push, carried);
            }
            // Edges against the scene's edges (a table's rim): pushed out to the side they came from.
            for (const EdgeContact& contact : contacts) {
                const Constraint& c = stretch[contact.edge];
                const float wi = w[c.i], wj = w[c.j];
                const glm::vec3& p = contact.p;
                const glm::vec3& q = contact.q;
                float s = 0.0f, t = 0.0f;
                closest_between_segments(x[c.i], x[c.j], p, q, s, t);
                const glm::vec3 on_cloth = x[c.i] + (x[c.j] - x[c.i]) * s, on_edge = p + (q - p) * t;
                const glm::vec3 gap = on_cloth - on_edge;
                if (glm::dot(gap, gap) >= thickness * thickness) continue;
                float s0 = 0.0f, t0 = 0.0f;
                closest_between_segments(start[c.i], start[c.j], p, q, s0, t0);
                glm::vec3 away = start[c.i] + (start[c.j] - start[c.i]) * s0 - (p + (q - p) * t0);
                const float length = glm::length(away);
                if (length <= 1e-9f) continue;
                away /= length;
                const float depth = glm::dot(gap, away);
                if (depth >= thickness) continue;
                const float a = 1.0f - s, b = s;
                const float denom = wi * a * a + wj * b * b;
                if (denom <= 1e-12f) continue;
                const float lambda = (thickness - depth) / denom;
                for (const auto& [i, share] : {std::pair{c.i, wi * a * lambda}, std::pair{c.j, wj * b * lambda}}) {
                    x[i] += away * share;
                    pushed_along[i] += away * share;
                    rub(i, away * share);
                }
            }
            // The scene's corners against the cloth's triangles: the triangle moves back off the corner,
            // to the side it was on.
            for (const CornerContact& contact : corner_contacts) {
                const auto [a, b, c] = tris[contact.tri];
                const glm::vec3 cross = glm::cross(x[b] - x[a], x[c] - x[a]);
                const float twice_area = glm::length(cross);
                if (twice_area <= 1e-14f) continue;
                const glm::vec3 normal = cross / twice_area;
                const float before = glm::dot(contact.point - start[a], glm::cross(start[b] - start[a], start[c] - start[a]));
                const float side = before >= 0.0f ? 1.0f : -1.0f;  // which side of the cloth the corner was on
                const float height = glm::dot(contact.point - x[a], normal) * side;
                if (height >= thickness || height < -(reach_of[a] + thickness)) continue;
                // Where the corner is over the triangle, by the areas of the three parts it splits it into.
                const glm::vec3 on_plane = contact.point - glm::dot(contact.point - x[a], normal) * normal;
                const float ba = glm::dot(glm::cross(x[b] - on_plane, x[c] - on_plane), normal) / twice_area;
                const float bb = glm::dot(glm::cross(x[c] - on_plane, x[a] - on_plane), normal) / twice_area;
                const float bc = 1.0f - ba - bb;
                if (ba < 0.0f || bb < 0.0f || bc < 0.0f) continue;
                const float denom = w[a] * ba * ba + w[b] * bb * bb + w[c] * bc * bc;
                if (denom <= 1e-12f) continue;
                const glm::vec3 move = normal * (-side * (thickness - height) / denom);
                for (const auto& [i, share] : {std::pair{a, w[a] * ba}, std::pair{b, w[b] * bb}, std::pair{c, w[c] * bc}}) {
                    x[i] += move * share;
                    pushed_along[i] += move * share;
                    rub(i, move * share);
                }
            }
            for (std::size_t i = 0; i < n; ++i) {
                v[i] = w[i] == 0.0f ? glm::vec3(0.0f) : (x[i] - start[i]) / dt;
                // A push out of the scene stops the fall there; it does not throw the cloth back up.
                const float pushed = glm::length(pushed_along[i]);
                if (pushed > 0.0f) {
                    const glm::vec3 normal = pushed_along[i] / pushed;
                    // (A moving surface may push it out as fast as it moves itself.)
                    const float outward = glm::dot(v[i], normal) - std::max(0.0f, glm::dot(surface_v[i], normal));
                    if (outward > 0.0f) v[i] -= std::min(outward, pushed / dt) * normal;
                }
            }
        }
        if (has_moving) std::swap(frame_from, frame_to);
        time += frame_dt;
        while (record_every > 0.0f && time + 1e-6f >= next_record) {
            record(next_record);
            next_record += record_every;
        }
        // At rest: over two windows of a fifth of a second all but a few particles moved less than
        // kSettleMove (where folds press together, some tremble in place without going anywhere).
        // With wind it never is.
        const int window = static_cast<int>(0.2f * kFrameRate);
        const std::size_t quantile = n * 98 / 100;
        if ((frame + 1) % window == 0) {
            speeds.resize(n);
            for (std::size_t i = 0; i < n; ++i) speeds[i] = glm::length(x[i] - snapshot[i]);
            std::nth_element(speeds.begin(), speeds.begin() + static_cast<std::ptrdiff_t>(quantile), speeds.end());
            still_windows = speeds[quantile] < kSettleMove ? still_windows + 1 : 0;
            snapshot = x;
        }
        if (!has_moving && time >= 0.5f && still_windows >= 2) {  // what moves keeps it going
            result.settled = true;
            break;
        }
    }
    result.time = time;
    if (record_every > 0.0f && (result.frame_times.empty() || result.frame_times.back() < time - 1e-4f)) record(time);
    // How stretched the cloth ended: all but the most stretched hundredth of its edges (one edge
    // wrapped tightly over a sharp corner says little).
    std::vector<float> stretched;
    stretched.reserve(stretch.size());
    for (const Constraint& c : stretch) {
        if (c.rest > 1e-9f) stretched.push_back(glm::length(x[c.i] - x[c.j]) / c.rest - 1.0f);
    }
    if (!stretched.empty()) {
        const std::size_t at = stretched.size() * 99 / 100;
        std::nth_element(stretched.begin(), stretched.begin() + static_cast<std::ptrdiff_t>(at), stretched.end());
        result.stretch = std::max(0.0f, stretched[at]);
    }
    result.positions = std::move(x);
    return result;
}

}  // namespace shapeword::ops
