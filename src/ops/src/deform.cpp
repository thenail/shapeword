#include "shapeword/ops/deform.hpp"

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include "shapeword/ops/bvh.hpp"
#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::ops {
namespace {

void check_axis(int axis, const char* what) {
    if (axis < 0 || axis > 2) throw std::invalid_argument(std::string(what) + " must be x, y or z");
}

// Where each vertex is along the axis: 0 at the low end, 1 at the high end.
struct Span {
    float low = 0.0f, length = 0.0f;
    glm::vec3 center{0.0f};
};

Span span_of(const Mesh& mesh, int axis) {
    const Bounds b = mesh.bounds();
    Span s;
    if (b.empty) return s;
    s.low = b.min[axis];
    s.length = b.max[axis] - b.min[axis];
    s.center = b.center();
    return s;
}

// Smooth value noise in [-1, 1], several octaves, the same everywhere.
float hash(int x, int y, int z, std::uint32_t seed) {
    std::uint32_t h = static_cast<std::uint32_t>(x) * 0x8da6b343u ^ static_cast<std::uint32_t>(y) * 0xd8163841u ^
                      static_cast<std::uint32_t>(z) * 0xcb1ab31fu ^ seed * 0x9e3779b9u;
    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    h *= 0x297a2d39u;
    h ^= h >> 15;
    return static_cast<float>(h & 0xffffffu) / 8388607.5f - 1.0f;
}

float value_noise(const glm::vec3& p, std::uint32_t seed) {
    const glm::vec3 f = glm::floor(p);
    const glm::vec3 t = p - f;
    const glm::vec3 w = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);  // smootherstep: no creases
    const int x = static_cast<int>(f.x), y = static_cast<int>(f.y), z = static_cast<int>(f.z);
    const auto lerp = [](float a, float b, float k) { return a + (b - a) * k; };
    const float c00 = lerp(hash(x, y, z, seed), hash(x + 1, y, z, seed), w.x);
    const float c10 = lerp(hash(x, y + 1, z, seed), hash(x + 1, y + 1, z, seed), w.x);
    const float c01 = lerp(hash(x, y, z + 1, seed), hash(x + 1, y, z + 1, seed), w.x);
    const float c11 = lerp(hash(x, y + 1, z + 1, seed), hash(x + 1, y + 1, z + 1, seed), w.x);
    return lerp(lerp(c00, c10, w.y), lerp(c01, c11, w.y), w.z);
}

}  // namespace

float fractal_noise(const glm::vec3& p, std::uint32_t seed) {
    float sum = 0.0f, amplitude = 1.0f, total = 0.0f, frequency = 1.0f;
    for (int octave = 0; octave < 4; ++octave) {
        sum += amplitude * value_noise(p * frequency + glm::vec3(17.3f * static_cast<float>(octave)), seed + static_cast<std::uint32_t>(octave));
        total += amplitude;
        amplitude *= 0.5f;
        frequency *= 2.0f;
    }
    return sum / total;
}

namespace {

// Groups vertices at the same place (copies split for sharp edges or seams).
std::vector<std::uint32_t> same_place_groups(const Mesh& mesh, std::uint32_t& group_count) {
    const Bounds b = mesh.bounds();
    const float cell = std::max(1e-6f, 1e-5f * glm::length(b.size()));
    std::map<std::tuple<long long, long long, long long>, std::uint32_t> groups;
    std::vector<std::uint32_t> group(mesh.positions.size());
    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        const glm::vec3 q = glm::round(mesh.positions[i] / cell);
        const auto key = std::make_tuple(static_cast<long long>(q.x), static_cast<long long>(q.y), static_cast<long long>(q.z));
        const auto [it, inserted] = groups.emplace(key, static_cast<std::uint32_t>(groups.size()));
        group[i] = it->second;
    }
    group_count = static_cast<std::uint32_t>(groups.size());
    return group;
}

constexpr int kSlices = 32;  // bend, twist and taper cut the shape into this many slices along their axis

// Cuts every triangle by `slices - 1` evenly spaced planes across the axis, so a bend or twist has
// rings of vertices to curve through, and nothing more: a box gets one ring per plane instead of
// edges halved until short. A triangle becomes a strip of convex pieces, one per slab it spans;
// neighbours cut their shared edge at the same points, so no cracks open.
Mesh slice_along(const Mesh& mesh, int axis, int slices) {
    const Span s = span_of(mesh, axis);
    if (!(s.length > 0.0f) || slices < 2) return mesh;
    const float step = s.length / static_cast<float>(slices);
    const auto plane = [&](int k) { return s.low + step * static_cast<float>(k); };  // k = 1 .. slices - 1
    Mesh out = mesh;
    const bool has_uvs = out.uvs.size() == out.positions.size();
    const bool has_uvs2 = !out.uvs2.empty() && out.uvs2.size() == out.positions.size();
    const bool has_normals = out.normals.size() == out.positions.size();
    std::map<std::tuple<std::uint32_t, std::uint32_t, int>, std::uint32_t> cuts;
    // Where the edge a-b crosses plane k (computed from the lower index, so both sides agree).
    const auto cut = [&](std::uint32_t a, std::uint32_t b, int k) {
        if (a > b) std::swap(a, b);
        const auto key = std::make_tuple(a, b, k);
        if (const auto it = cuts.find(key); it != cuts.end()) return it->second;
        const float pa = out.positions[a][axis], pb = out.positions[b][axis];
        const float t = std::clamp((plane(k) - pa) / (pb - pa), 0.0f, 1.0f);
        const auto m = static_cast<std::uint32_t>(out.positions.size());
        glm::vec3 p = glm::mix(out.positions[a], out.positions[b], t);
        p[axis] = plane(k);
        out.positions.push_back(p);
        if (has_normals) {
            const glm::vec3 n = glm::mix(out.normals[a], out.normals[b], t);
            out.normals.push_back(glm::length(n) > 1e-12f ? glm::normalize(n) : out.normals[a]);
        }
        if (has_uvs) out.uvs.push_back(glm::mix(out.uvs[a], out.uvs[b], t));
        if (has_uvs2) out.uvs2.push_back(glm::mix(out.uvs2[a], out.uvs2[b], t));
        cuts.emplace(key, m);
        return m;
    };
    // The first plane above a value, and the slab a value is in (0 .. slices - 1).
    const auto first_above = [&](float a) {
        int k = std::max(1, static_cast<int>(std::floor((a - s.low) / step)));
        while (k < slices && plane(k) <= a) ++k;
        while (k > 1 && plane(k - 1) > a) --k;
        return k;
    };
    struct Point {
        std::uint32_t vertex;
        float value;
        int plane;  // the plane it lies on, or 0 for a corner of the triangle
    };
    std::vector<std::uint32_t> indices;
    indices.reserve(mesh.indices.size() * 2);
    std::vector<Point> rim;
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const std::uint32_t v[3] = {mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]};
        const float a[3] = {out.positions[v[0]][axis], out.positions[v[1]][axis], out.positions[v[2]][axis]};
        const float lo = std::min({a[0], a[1], a[2]}), hi = std::max({a[0], a[1], a[2]});
        const int first = first_above(lo);
        if (!(hi > lo) || first >= slices || plane(first) >= hi) {  // within one slab
            indices.insert(indices.end(), {v[0], v[1], v[2]});
            continue;
        }
        // Round the triangle: each corner, then where its edge crosses planes, in order.
        rim.clear();
        for (int e = 0; e < 3; ++e) {
            const int f = (e + 1) % 3;
            rim.push_back({v[e], a[e], 0});
            if (a[e] < a[f]) {
                for (int k = first_above(a[e]); k < slices && plane(k) < a[f]; ++k) rim.push_back({cut(v[e], v[f], k), plane(k), k});
            } else if (a[e] > a[f]) {
                std::vector<Point> down;
                for (int k = first_above(a[f]); k < slices && plane(k) < a[e]; ++k) down.push_back({cut(v[e], v[f], k), plane(k), k});
                rim.insert(rim.end(), down.rbegin(), down.rend());
            }
        }
        // One convex piece per slab the triangle spans: the rim points in it, fanned.
        const int last = first_above(hi);  // planes first .. last - 1 cross the triangle
        for (int slab = first - 1; slab <= last - 1; ++slab) {
            const float below = slab == 0 ? -std::numeric_limits<float>::infinity() : plane(slab);
            const float above = slab + 1 >= slices ? std::numeric_limits<float>::infinity() : plane(slab + 1);
            if (!(std::min(hi, above) > std::max(lo, below))) continue;
            std::uint32_t piece[8];
            int count = 0;
            for (const Point& p : rim) {
                const bool in = p.plane > 0 ? (p.plane == slab || p.plane == slab + 1) : (p.value >= below && p.value <= above);
                if (in && count < 8) piece[count++] = p.vertex;
            }
            for (int k = 1; k + 1 < count; ++k) indices.insert(indices.end(), {piece[0], piece[k], piece[k + 1]});
        }
    }
    out.indices = std::move(indices);
    return out;
}

}  // namespace

Mesh refine_along(const Mesh& mesh, int axis, float max_extent, std::size_t max_vertices) {
    check_axis(axis, "the axis");
    Mesh out = mesh;
    if (!(max_extent > 0.0f)) return out;
    const bool has_uvs = out.uvs.size() == out.positions.size();
    const bool has_uvs2 = !out.uvs2.empty() && out.uvs2.size() == out.positions.size();
    const bool has_normals = out.normals.size() == out.positions.size();
    for (int round = 0; round < 12; ++round) {
        std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> middle;
        const auto split = [&](std::uint32_t a, std::uint32_t b) -> std::int64_t {
            if (std::abs(out.positions[a][axis] - out.positions[b][axis]) <= max_extent) return -1;
            const auto key = std::make_pair(std::min(a, b), std::max(a, b));
            if (const auto it = middle.find(key); it != middle.end()) return it->second;
            const auto m = static_cast<std::uint32_t>(out.positions.size());
            out.positions.push_back(0.5f * (out.positions[a] + out.positions[b]));
            if (has_normals) {
                const glm::vec3 n = out.normals[a] + out.normals[b];
                out.normals.push_back(glm::length(n) > 1e-12f ? glm::normalize(n) : out.normals[a]);
            }
            if (has_uvs) out.uvs.push_back(0.5f * (out.uvs[a] + out.uvs[b]));
            if (has_uvs2) out.uvs2.push_back(0.5f * (out.uvs2[a] + out.uvs2[b]));
            middle.emplace(key, m);
            return m;
        };
        std::vector<std::uint32_t> indices;
        indices.reserve(out.indices.size() * 2);
        bool changed = false;
        const std::vector<std::uint32_t> old = out.indices;
        for (std::size_t t = 0; t + 2 < old.size(); t += 3) {
            std::uint32_t v[3] = {old[t], old[t + 1], old[t + 2]};
            std::int64_t m[3] = {split(v[0], v[1]), split(v[1], v[2]), split(v[2], v[0])};
            const int count = (m[0] >= 0) + (m[1] >= 0) + (m[2] >= 0);
            if (count == 0) {
                indices.insert(indices.end(), {v[0], v[1], v[2]});
                continue;
            }
            changed = true;
            // Turn the triangle so the split edges come first: edge k runs from v[k] to v[k + 1].
            int turn = 0;
            if (count == 1) turn = m[0] >= 0 ? 0 : m[1] >= 0 ? 1 : 2;
            if (count == 2) turn = m[2] < 0 ? 0 : m[0] < 0 ? 1 : 2;  // the unsplit edge goes last
            std::uint32_t a = v[turn], b = v[(turn + 1) % 3], c = v[(turn + 2) % 3];
            const auto mab = static_cast<std::uint32_t>(m[turn]), mbc = static_cast<std::uint32_t>(m[(turn + 1) % 3]);
            if (count == 1) {
                indices.insert(indices.end(), {a, mab, c, mab, b, c});
            } else if (count == 2) {
                indices.insert(indices.end(), {mab, b, mbc, a, mab, mbc, a, mbc, c});
            } else {
                const auto mca = static_cast<std::uint32_t>(m[(turn + 2) % 3]);
                indices.insert(indices.end(), {a, mab, mca, mab, b, mbc, mca, mbc, c, mab, mbc, mca});
            }
        }
        out.indices = std::move(indices);
        if (!changed || out.positions.size() > max_vertices) break;
    }
    return out;
}

void recompute_normals(Mesh& mesh) {
    // Each face's normal weighted by its angle at the corner, so long thin faces (at a sphere's
    // poles, along a bend) do not pull the normal their way.
    std::vector<glm::vec3> own(mesh.positions.size(), glm::vec3(0.0f));
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const std::uint32_t v[3] = {mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]};
        const glm::vec3 n = glm::cross(mesh.positions[v[1]] - mesh.positions[v[0]], mesh.positions[v[2]] - mesh.positions[v[0]]);
        const float length = glm::length(n);
        if (!(length > 1e-20f)) continue;
        for (int k = 0; k < 3; ++k) {
            const glm::vec3 e1 = mesh.positions[v[(k + 1) % 3]] - mesh.positions[v[k]];
            const glm::vec3 e2 = mesh.positions[v[(k + 2) % 3]] - mesh.positions[v[k]];
            const float l1 = glm::length(e1), l2 = glm::length(e2);
            if (!(l1 > 0.0f && l2 > 0.0f)) continue;
            own[v[k]] += n / length * std::acos(std::clamp(glm::dot(e1, e2) / (l1 * l2), -1.0f, 1.0f));
        }
    }
    // Copies of a vertex at one place that were split only for a texture seam (their normals
    // agreed) add up their faces, so no shading line appears along the seam; copies split for a
    // sharp edge stay apart.
    std::uint32_t group_count = 0;
    const std::vector<std::uint32_t> group = same_place_groups(mesh, group_count);
    std::vector<std::vector<std::uint32_t>> members(group_count);
    for (std::size_t i = 0; i < group.size(); ++i) members[group[i]].push_back(static_cast<std::uint32_t>(i));
    const bool had_normals = mesh.normals.size() == mesh.positions.size();
    const auto agree = [&](std::uint32_t a, std::uint32_t b) {
        if (!had_normals) return true;
        const glm::vec3 &na = mesh.normals[a], &nb = mesh.normals[b];
        if (glm::dot(na, na) < 0.25f || glm::dot(nb, nb) < 0.25f) return true;
        return glm::dot(glm::normalize(na), glm::normalize(nb)) > 0.999f;
    };
    std::vector<glm::vec3> sums = own;
    for (const std::vector<std::uint32_t>& copies : members) {
        if (copies.size() < 2) continue;
        for (const std::uint32_t i : copies) {
            glm::vec3 sum(0.0f);
            for (const std::uint32_t j : copies) {
                if (j == i || agree(i, j)) sum += own[j];
            }
            sums[i] = sum;
        }
    }
    mesh.normals.resize(mesh.positions.size());
    for (std::size_t i = 0; i < sums.size(); ++i) {
        const float length = glm::length(sums[i]);
        // A vertex whose faces all collapsed (the tip of a full taper) keeps its old direction.
        if (length > 1e-20f) mesh.normals[i] = sums[i] / length;
        else if (glm::length(mesh.normals[i]) < 0.5f) mesh.normals[i] = glm::vec3(0, 0, 1);
    }
}

Mesh bend(const Mesh& mesh, int axis, int toward, float angle_degrees) {
    check_axis(axis, "the bend axis");
    check_axis(toward, "the bend direction");
    if (axis == toward) throw std::invalid_argument("a shape cannot bend toward the axis it bends along; pick another 'toward'");
    const Span s = span_of(mesh, axis);
    const float angle = glm::radians(angle_degrees);
    if (s.length <= 0.0f) return mesh;
    // Refined even when it does not bend, so the shape has the same vertices at every angle (shape
    // keys made from it fit).
    Mesh out = slice_along(mesh, axis, kSlices);
    const float radius = std::abs(angle) < 1e-6f ? 0.0f : s.length / angle;  // of the center line; negative bends the other way
    for (glm::vec3& p : out.positions) {
        if (radius == 0.0f) break;
        const float along = p[axis] - s.low;
        const float side = p[toward] - s.center[toward];
        const float phi = along / radius;
        const float r = radius - side;  // points on the inside of the bend get a smaller radius
        p[axis] = s.low + r * std::sin(phi);
        p[toward] = s.center[toward] + radius - r * std::cos(phi);
    }
    recompute_normals(out);
    return out;
}

Mesh twist(const Mesh& mesh, int axis, float angle_degrees) {
    check_axis(axis, "the twist axis");
    const Span s = span_of(mesh, axis);
    if (s.length <= 0.0f) return mesh;
    Mesh out = slice_along(mesh, axis, kSlices);  // even at 0 degrees, as bend
    const int u = (axis + 1) % 3, v = (axis + 2) % 3;
    for (glm::vec3& p : out.positions) {
        const float a = glm::radians(angle_degrees) * (p[axis] - s.low) / s.length;
        const float x = p[u] - s.center[u], y = p[v] - s.center[v];
        p[u] = s.center[u] + x * std::cos(a) - y * std::sin(a);
        p[v] = s.center[v] + x * std::sin(a) + y * std::cos(a);
    }
    recompute_normals(out);
    return out;
}

Mesh taper(const Mesh& mesh, int axis, float factor) {
    check_axis(axis, "the taper axis");
    if (factor < 0.0f) throw std::invalid_argument("the taper factor must be 0 or more");
    const Span s = span_of(mesh, axis);
    if (s.length <= 0.0f) return mesh;
    Mesh out = slice_along(mesh, axis, kSlices);  // even at factor 1, as bend
    for (glm::vec3& p : out.positions) {
        const float k = 1.0f + (factor - 1.0f) * (p[axis] - s.low) / s.length;
        for (int c = 0; c < 3; ++c) {
            if (c != axis) p[c] = s.center[c] + (p[c] - s.center[c]) * k;
        }
    }
    recompute_normals(out);
    return out;
}

Mesh displace(const Mesh& mesh, float strength, float size, std::uint32_t seed, int axis, float midlevel) {
    if (!(size > 0.0f)) throw std::invalid_argument("the noise size must be greater than 0");
    Mesh out = mesh;
    if (strength == 0.0f || mesh.positions.empty()) return out;
    // One direction per place, so split copies of a vertex move together.
    std::uint32_t groups = 0;
    const std::vector<std::uint32_t> group = same_place_groups(mesh, groups);
    std::vector<glm::vec3> direction(groups, glm::vec3(0.0f));
    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        if (i < mesh.normals.size()) direction[group[i]] += mesh.normals[i];
    }
    const float rest = 2.0f * std::clamp(midlevel, 0.0f, 1.0f) - 1.0f;  // in the noise's -1..1
    for (std::size_t i = 0; i < out.positions.size(); ++i) {
        glm::vec3 d(0.0f);
        if (axis >= 0 && axis < 3) {
            d[axis] = 1.0f;
        } else {
            d = direction[group[i]];
            if (glm::length(d) < 1e-12f) continue;
            d = glm::normalize(d);
        }
        out.positions[i] += d * (strength * (fractal_noise(mesh.positions[i] / size, seed) - rest));
    }
    recompute_normals(out);
    return out;
}

// Solidify keeping texture coordinates: the outer surface is the mesh's own vertices, seams and all;
// the inner one copies them with the same coordinates, moved by `shift` (per welded vertex); rim
// faces along open edges take the coordinates of the edge they close. `kept` maps each welded
// triangle to the mesh's, corner for corner.
static Mesh solidify_textured(const Mesh& source, const SharedVertexMesh& surface, const std::vector<std::uint32_t>& kept,
                       const std::vector<glm::vec3>& shift) {
    // Normals tell the shells from the rim below; a mesh without them gets its own first.
    Mesh with_normals;
    if (source.normals.size() != source.positions.size()) {
        with_normals = source;
        recompute_normals(with_normals);
    }
    const Mesh& mesh = with_normals.positions.empty() ? source : with_normals;
    const std::size_t count = mesh.positions.size();
    // Each of the mesh's vertices, as the welded vertex it became.
    std::vector<std::uint32_t> welded_of(count, UINT32_MAX);
    for (std::size_t t = 0; t < kept.size(); ++t) {
        for (int k = 0; k < 3; ++k) {
            welded_of[mesh.indices[kept[t] * 3 + static_cast<std::size_t>(k)]] = surface.indices[t * 3 + static_cast<std::size_t>(k)];
        }
    }
    Mesh out;
    out.positions = mesh.positions;
    out.uvs = mesh.uvs;
    const bool uvs2 = mesh.uvs2.size() == count && count > 0;
    if (uvs2) out.uvs2 = mesh.uvs2;
    out.normals = mesh.normals;
    out.positions.reserve(2 * count);
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t w = welded_of[i];
        out.positions.push_back(mesh.positions[i] + (w == UINT32_MAX ? glm::vec3(0.0f) : shift[w]));
        out.uvs.push_back(mesh.uvs[i]);
        if (uvs2) out.uvs2.push_back(mesh.uvs2[i]);
        out.normals.push_back(-out.normals[i]);
    }
    const auto inner = [count](std::uint32_t i) { return static_cast<std::uint32_t>(i + count); };
    for (const std::uint32_t t : kept) {
        const std::uint32_t a = mesh.indices[t * 3], b = mesh.indices[t * 3 + 1], c = mesh.indices[t * 3 + 2];
        out.indices.insert(out.indices.end(), {a, b, c});
    }
    for (const std::uint32_t t : kept) {  // the inner surface faces the other way
        const std::uint32_t a = mesh.indices[t * 3], b = mesh.indices[t * 3 + 1], c = mesh.indices[t * 3 + 2];
        out.indices.insert(out.indices.end(), {inner(a), inner(c), inner(b)});
    }
    // Open edges of the welded surface, with the mesh's corners that run them.
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> uses;
    for (std::size_t t = 0; t + 2 < surface.indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = surface.indices[t + static_cast<std::size_t>(k)], b = surface.indices[t + static_cast<std::size_t>((k + 1) % 3)];
            ++uses[{std::min(a, b), std::max(a, b)}];
        }
    }
    struct RimEdge {
        std::uint32_t a, b;  // the mesh's vertices, in their triangle's order
        glm::vec3 normal;
    };
    std::vector<RimEdge> rim;
    std::vector<glm::vec3> rim_normal(surface.positions.size(), glm::vec3(0.0f));
    for (std::size_t t = 0; t < kept.size(); ++t) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t wa = surface.indices[t * 3 + static_cast<std::size_t>(k)], wb = surface.indices[t * 3 + static_cast<std::size_t>((k + 1) % 3)];
            if (uses[{std::min(wa, wb), std::max(wa, wb)}] != 1) continue;
            const std::uint32_t a = mesh.indices[kept[t] * 3 + static_cast<std::size_t>(k)];
            const std::uint32_t b = mesh.indices[kept[t] * 3 + static_cast<std::size_t>((k + 1) % 3)];
            // The quad b, a, a', b' faces outward across the edge.
            const glm::vec3 normal = glm::cross(out.positions[a] - out.positions[b], out.positions[inner(a)] - out.positions[b]);
            rim.push_back({a, b, normal});
            rim_normal[wa] += normal;
            rim_normal[wb] += normal;
        }
    }
    for (const RimEdge& e : rim) {
        const auto add = [&](std::uint32_t from) {
            const std::uint32_t w = welded_of[from % count];
            const glm::vec3 n = rim_normal[w];
            out.positions.push_back(out.positions[from]);
            out.uvs.push_back(out.uvs[from]);
            if (uvs2) out.uvs2.push_back(out.uvs2[from]);
            out.normals.push_back(glm::length(n) > 0.0f ? glm::normalize(n) : glm::vec3(0.0f));
            return static_cast<std::uint32_t>(out.positions.size() - 1);
        };
        const std::uint32_t b = add(e.b), a = add(e.a), ia = add(inner(e.a)), ib = add(inner(e.b));
        out.indices.insert(out.indices.end(), {b, a, ia, b, ia, ib});
    }
    // Rim normals were set to agree along the rim and differ from the shells, so the rim shades
    // smoothly around and stays a crisp edge where it meets them.
    recompute_normals(out);
    return out;
}

Mesh solidify(const Mesh& mesh, float thickness) {
    const bool has_uvs = !mesh.uvs.empty() && mesh.uvs.size() == mesh.positions.size();
    std::vector<std::uint32_t> kept;
    const SharedVertexMesh surface = weld(mesh, has_uvs ? &kept : nullptr);
    const std::size_t n = surface.positions.size();
    if (n == 0 || surface.indices.empty()) throw std::invalid_argument("there is no surface to thicken");
    // Smooth vertex normals of the welded surface.
    std::vector<glm::vec3> normals(n, glm::vec3(0.0f));
    for (std::size_t t = 0; t + 2 < surface.indices.size(); t += 3) {
        const std::uint32_t a = surface.indices[t], b = surface.indices[t + 1], c = surface.indices[t + 2];
        const glm::vec3 e1 = surface.positions[b] - surface.positions[a], e2 = surface.positions[c] - surface.positions[a];
        const glm::vec3 face = glm::cross(e1, e2);
        if (glm::length(face) < 1e-20f) continue;
        // Weighted by the corner angle, so a vertex's normal does not lean toward where faces are split finely.
        const glm::vec3 unit = glm::normalize(face);
        const std::uint32_t corners[3] = {a, b, c};
        for (int k = 0; k < 3; ++k) {
            const glm::vec3 p = surface.positions[corners[k]];
            const glm::vec3 u = surface.positions[corners[(k + 1) % 3]] - p, v = surface.positions[corners[(k + 2) % 3]] - p;
            const float lu = glm::length(u), lv = glm::length(v);
            if (lu <= 0.0f || lv <= 0.0f) continue;
            normals[corners[k]] += unit * std::acos(std::clamp(glm::dot(u, v) / (lu * lv), -1.0f, 1.0f));
        }
    }
    for (glm::vec3& normal : normals) {
        const float length = glm::length(normal);
        normal = length > 0.0f ? normal / length : glm::vec3(0.0f);
    }
    // Even thickness: at a corner the vertex normal leans away from each face, so moving the
    // vertex `thickness` along it leaves a thinner wall; move it further by 1 / cos of the lean,
    // averaged over its faces by corner angle (at most 3 times, at a needle-sharp tip).
    std::vector<float> lean(n, 0.0f), lean_weight(n, 0.0f);
    for (std::size_t t = 0; t + 2 < surface.indices.size(); t += 3) {
        const std::uint32_t corners[3] = {surface.indices[t], surface.indices[t + 1], surface.indices[t + 2]};
        const glm::vec3 face = glm::cross(surface.positions[corners[1]] - surface.positions[corners[0]], surface.positions[corners[2]] - surface.positions[corners[0]]);
        if (glm::length(face) < 1e-20f) continue;
        const glm::vec3 unit = glm::normalize(face);
        for (int k = 0; k < 3; ++k) {
            const glm::vec3 p = surface.positions[corners[k]];
            const glm::vec3 u = surface.positions[corners[(k + 1) % 3]] - p, v = surface.positions[corners[(k + 2) % 3]] - p;
            const float lu = glm::length(u), lv = glm::length(v);
            if (lu <= 0.0f || lv <= 0.0f) continue;
            const float angle = std::acos(std::clamp(glm::dot(u, v) / (lu * lv), -1.0f, 1.0f));
            lean[corners[k]] += angle * glm::dot(unit, normals[corners[k]]);
            lean_weight[corners[k]] += angle;
        }
    }
    std::vector<glm::vec3> shift(n);
    for (std::size_t i = 0; i < n; ++i) {
        const float c = lean_weight[i] > 0.0f ? lean[i] / lean_weight[i] : 1.0f;
        const float even = 1.0f / std::max(c, 1.0f / 3.0f);
        shift[i] = -normals[i] * (thickness * even);
    }
    if (has_uvs) return solidify_textured(mesh, surface, kept, shift);
    SharedVertexMesh result;
    result.positions = surface.positions;
    result.positions.reserve(2 * n);
    for (std::size_t i = 0; i < n; ++i) result.positions.push_back(surface.positions[i] + shift[i]);
    const auto inner = [n](std::uint32_t i) { return static_cast<std::uint32_t>(i + n); };
    result.indices = surface.indices;
    for (std::size_t t = 0; t + 2 < surface.indices.size(); t += 3) {  // the inner surface faces the other way
        result.indices.insert(result.indices.end(), {inner(surface.indices[t]), inner(surface.indices[t + 2]), inner(surface.indices[t + 1])});
    }
    // Rim along open edges: edges used once, in the direction their triangle runs them.
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> uses;
    for (std::size_t t = 0; t + 2 < surface.indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = surface.indices[t + static_cast<std::size_t>(k)], b = surface.indices[t + static_cast<std::size_t>((k + 1) % 3)];
            ++uses[{std::min(a, b), std::max(a, b)}];
        }
    }
    for (std::size_t t = 0; t + 2 < surface.indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = surface.indices[t + static_cast<std::size_t>(k)], b = surface.indices[t + static_cast<std::size_t>((k + 1) % 3)];
            if (uses[{std::min(a, b), std::max(a, b)}] != 1) continue;
            result.indices.insert(result.indices.end(), {b, a, inner(a), b, inner(a), inner(b)});
        }
    }
    return with_auto_smooth_normals(result);
}

Mesh conform(const Mesh& mesh, const std::vector<glm::vec3>& target_triangles, const glm::vec3& direction, float gap) {
    if (!(glm::length(direction) > 1e-6f)) throw std::invalid_argument("the direction must not be zero");
    if (target_triangles.size() < 3) throw std::invalid_argument("the target has no surface");
    const glm::vec3 d = glm::normalize(direction);
    const Bounds bounds = mesh.bounds();
    if (bounds.empty) return mesh;
    // About 48 pieces across the shape's largest side, so it can follow what is under it.
    const float largest = std::max({bounds.size().x, bounds.size().y, bounds.size().z});
    Mesh out = mesh;
    for (int axis = 0; axis < 3; ++axis) out = refine_along(out, axis, largest / 48.0f, 400000);

    const Bvh target(target_triangles);
    float lead = -std::numeric_limits<float>::infinity(), back = std::numeric_limits<float>::infinity();
    for (const glm::vec3& p : out.positions) {
        lead = std::max(lead, glm::dot(p, d));
        back = std::min(back, glm::dot(p, d));
    }
    // Rays start behind both the shape and the target, so a shape sunk into the target still finds
    // the target's near side.
    float target_back = std::numeric_limits<float>::infinity(), target_front = -std::numeric_limits<float>::infinity();
    for (const glm::vec3& p : target_triangles) {
        target_back = std::min(target_back, glm::dot(p, d));
        target_front = std::max(target_front, glm::dot(p, d));
    }
    const float start = std::min(back, target_back) - 1.0f;
    const float reach = std::max(lead, target_front) - start + 1.0f;
    std::vector<glm::vec3> moved(out.positions.size());
    std::vector<bool> hit(out.positions.size(), false);
    glm::vec3 total(0.0f);
    std::size_t hits = 0;
    for (std::size_t i = 0; i < out.positions.size(); ++i) {
        const glm::vec3 p = out.positions[i];
        const float depth = glm::dot(p, d);
        const Ray ray{p + d * (start - depth), d, reach};
        Hit h;
        if (!target.intersect(ray, h)) continue;
        const glm::vec3 surface = ray.origin + d * h.t;
        moved[i] = surface - d * (lead - depth + gap) - p;
        hit[i] = true;
        total += moved[i];
        ++hits;
    }
    if (hits == 0) throw std::invalid_argument("the target is not in that direction from this object");
    const glm::vec3 average = total / static_cast<float>(hits);
    for (std::size_t i = 0; i < out.positions.size(); ++i) out.positions[i] += hit[i] ? moved[i] : average;
    recompute_normals(out);
    return out;
}

}  // namespace shapeword::ops
