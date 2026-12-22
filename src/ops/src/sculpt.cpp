#include "shapeword/ops/sculpt.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <limits>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

namespace shapeword::ops {
namespace {

using Vertices = std::vector<glm::vec3>;
using Triangles = std::vector<std::uint32_t>;

constexpr float kInfinity = std::numeric_limits<float>::infinity();
constexpr float kPi = 3.14159265358979323846f;

Vertices vertex_normals(const SharedVertexMesh& g) {
    Vertices n(g.positions.size(), glm::vec3(0.0f));
    for (std::size_t t = 0; t + 2 < g.indices.size(); t += 3) {
        const std::uint32_t a = g.indices[t], b = g.indices[t + 1], c = g.indices[t + 2];
        const glm::vec3 face = glm::cross(g.positions[b] - g.positions[a], g.positions[c] - g.positions[a]);  // area-weighted
        n[a] += face;
        n[b] += face;
        n[c] += face;
    }
    for (glm::vec3& v : n) {
        const float l = glm::length(v);
        v = l > 0.0f && std::isfinite(l) ? v / l : glm::vec3(0, 0, 1);
    }
    return n;
}

// Each vertex's neighbours along edges (compressed rows).
struct Neighbours {
    std::vector<std::uint32_t> start, list;
};

Neighbours neighbours(const SharedVertexMesh& g) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;
    edges.reserve(g.indices.size() * 2);
    for (std::size_t t = 0; t + 2 < g.indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = g.indices[t + static_cast<std::size_t>(k)], b = g.indices[t + static_cast<std::size_t>((k + 1) % 3)];
            edges.emplace_back(a, b);
            edges.emplace_back(b, a);
        }
    }
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    Neighbours n;
    n.start.assign(g.positions.size() + 1, 0);
    for (const auto& e : edges) ++n.start[e.first + 1];
    for (std::size_t v = 0; v < g.positions.size(); ++v) n.start[v + 1] += n.start[v];
    n.list.resize(edges.size());
    std::vector<std::uint32_t> fill(n.start.begin(), n.start.end() - 1);
    for (const auto& e : edges) n.list[fill[e.first]++] = e.second;
    return n;
}

float falloff(SculptFalloff f, float x) {
    if (!(x < 1.0f)) return 0.0f;
    x = std::max(x, 0.0f);
    switch (f) {
        case SculptFalloff::Smooth: {
            const float t = 1.0f - x;
            return t * t * (3.0f - 2.0f * t);
        }
        case SculptFalloff::Linear: return 1.0f - x;
        case SculptFalloff::Sharp: return (1.0f - x) * (1.0f - x);
        case SculptFalloff::Sphere: return std::sqrt(std::max(1.0f - x * x, 0.0f));
        case SculptFalloff::Constant: return 1.0f;
    }
    return 0.0f;
}

// The nearest point of a path to p: its distance, the point, and the segment's direction there.
struct Nearest {
    float distance = kInfinity;
    glm::vec3 point{0.0f};
    glm::vec3 along{1.0f, 0.0f, 0.0f};
    float position = 0.0f;  // meters from the path's start
};

Nearest nearest_on_path(const std::vector<glm::vec3>& path, const glm::vec3& p) {
    Nearest best;
    float walked = 0.0f;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        const glm::vec3 a = path[i], b = path[i + 1], ab = b - a;
        const float length2 = glm::dot(ab, ab);
        const float length = std::sqrt(length2);
        const float t = length2 > 0.0f ? std::clamp(glm::dot(p - a, ab) / length2, 0.0f, 1.0f) : 0.0f;
        const glm::vec3 q = a + ab * t;
        const float d = glm::length(p - q);
        if (d < best.distance) {
            best.distance = d;
            best.point = q;
            best.along = length > 0.0f ? ab / length : best.along;
            best.position = walked + t * length;
        }
        walked += length;
    }
    return best;
}

// Shortest distances along edges from the flagged vertices, up to `limit`.
std::vector<float> distances_from(const SharedVertexMesh& g, const Neighbours& n, const std::vector<bool>& from, float limit) {
    std::vector<float> d(g.positions.size(), kInfinity);
    using Item = std::pair<float, std::uint32_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
    for (std::size_t v = 0; v < from.size() && v < g.positions.size(); ++v) {
        if (from[v]) {
            d[v] = 0.0f;
            queue.emplace(0.0f, static_cast<std::uint32_t>(v));
        }
    }
    while (!queue.empty()) {
        const auto [dv, v] = queue.top();
        queue.pop();
        if (dv > d[v]) continue;
        for (std::uint32_t k = n.start[v]; k < n.start[v + 1]; ++k) {
            const std::uint32_t w = n.list[k];
            const float dw = dv + glm::length(g.positions[w] - g.positions[v]);
            if (dw < d[w] && dw <= limit) {
                d[w] = dw;
                queue.emplace(dw, w);
            }
        }
    }
    return d;
}

std::uint64_t edge_key(std::uint32_t a, std::uint32_t b) {
    if (a > b) std::swap(a, b);
    return (static_cast<std::uint64_t>(a) << 32) | b;
}

// Halves every edge longer than `detail` with an end in reach (a vertex flagged in `reach`),
// curving the new points with the surface where it is smooth, over and over until none is left.
// New vertices take the flag `region` of their edge's ends (both flagged). Returns triangles added.
// The point of triangle a, b, c nearest to p (Ericson, Real-Time Collision Detection 5.1.5).
glm::vec3 nearest_on_triangle(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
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
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const float denom = va + vb + vc;
    if (!(std::abs(denom) > 0.0f)) return a;
    return a + ab * (vb / denom) + ac * (vc / denom);
}

// Whether triangle a, b, c comes within r of any of the points.
bool triangle_near(const std::vector<glm::vec3>& points, float r, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    const glm::vec3 center = (a + b + c) / 3.0f;
    const float size = std::max({glm::length(a - center), glm::length(b - center), glm::length(c - center)});
    for (const glm::vec3& p : points) {
        if (glm::length(p - center) > size + r) continue;
        if (glm::length(nearest_on_triangle(p, a, b, c) - p) < r) return true;
    }
    return false;
}

// `near_triangle` (optional) also brings in triangles that no vertex of reaches: a big face under a
// small stroke.
std::size_t refine(SharedVertexMesh& g, const std::function<bool(std::uint32_t)>& in_reach, std::vector<bool>* region, float detail,
                   std::size_t max_triangles,
                   const std::function<bool(const glm::vec3&, const glm::vec3&, const glm::vec3&)>& near_triangle = {}) {
    const std::size_t before = g.indices.size() / 3;
    const float limit2 = detail * detail;
    for (int pass = 0; pass < 24; ++pass) {
        const Vertices normal = vertex_normals(g);
        std::vector<char> reach(g.positions.size());
        for (std::size_t v = 0; v < g.positions.size(); ++v) reach[v] = in_reach(static_cast<std::uint32_t>(v)) ? 1 : 0;
        std::unordered_map<std::uint64_t, std::uint32_t> middle;
        for (std::size_t t = 0; t + 2 < g.indices.size(); t += 3) {
            const std::uint32_t i0 = g.indices[t], i1 = g.indices[t + 1], i2 = g.indices[t + 2];
            bool whole = false;  // the triangle is in reach though none of its corners is
            if (near_triangle && !reach[i0] && !reach[i1] && !reach[i2]) {
                const glm::vec3 &p0 = g.positions[i0], &p1 = g.positions[i1], &p2 = g.positions[i2];
                const float longest = std::max({glm::dot(p1 - p0, p1 - p0), glm::dot(p2 - p1, p2 - p1), glm::dot(p0 - p2, p0 - p2)});
                whole = longest > limit2 && near_triangle(p0, p1, p2);
            }
            for (int k = 0; k < 3; ++k) {
                const std::uint32_t a = g.indices[t + static_cast<std::size_t>(k)], b = g.indices[t + static_cast<std::size_t>((k + 1) % 3)];
                if (!whole && !reach[a] && !reach[b]) continue;
                const glm::vec3 e = g.positions[b] - g.positions[a];
                if (glm::dot(e, e) <= limit2) continue;
                middle.emplace(edge_key(a, b), 0u);
            }
        }
        if (middle.empty()) break;
        // Each split edge adds a triangle on each side.
        if (g.indices.size() / 3 + 2 * middle.size() > max_triangles) {
            throw std::invalid_argument("the sculpted surface would need more than " + std::to_string(max_triangles) +
                                        " triangles: give a larger 'detail' (longest edge in meters) or a smaller radius");
        }
        for (auto& [key, index] : middle) {
            const auto a = static_cast<std::uint32_t>(key >> 32), b = static_cast<std::uint32_t>(key & 0xffffffffu);
            const glm::vec3 pa = g.positions[a], pb = g.positions[b], e = pb - pa;
            glm::vec3 m = 0.5f * (pa + pb);
            const glm::vec3 na = normal[a], nb = normal[b];
            // A cubic along the edge whose ends follow the surface (a sphere stays round as it is
            // cut finer); across sharp edges (a box's) the straight middle keeps them sharp.
            if (glm::dot(na, nb) > 0.8f) m += (nb * glm::dot(nb, e) - na * glm::dot(na, e)) * 0.125f;
            index = static_cast<std::uint32_t>(g.positions.size());
            g.positions.push_back(m);
            if (region != nullptr) region->push_back((*region)[a] && (*region)[b]);
        }
        Triangles next;
        next.reserve(g.indices.size() * 2);
        const auto split = [&](std::uint32_t a, std::uint32_t b) -> std::int64_t {
            auto it = middle.find(edge_key(a, b));
            return it == middle.end() ? -1 : static_cast<std::int64_t>(it->second);
        };
        const auto add = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
            next.push_back(a);
            next.push_back(b);
            next.push_back(c);
        };
        for (std::size_t t = 0; t + 2 < g.indices.size(); t += 3) {
            const std::uint32_t v[3] = {g.indices[t], g.indices[t + 1], g.indices[t + 2]};
            const std::int64_t m[3] = {split(v[0], v[1]), split(v[1], v[2]), split(v[2], v[0])};
            const int count = (m[0] >= 0) + (m[1] >= 0) + (m[2] >= 0);
            if (count == 0) {
                add(v[0], v[1], v[2]);
            } else if (count == 3) {
                const auto m0 = static_cast<std::uint32_t>(m[0]), m1 = static_cast<std::uint32_t>(m[1]), m2 = static_cast<std::uint32_t>(m[2]);
                add(v[0], m0, m2);
                add(m0, v[1], m1);
                add(m2, m1, v[2]);
                add(m0, m1, m2);
            } else if (count == 1) {
                const int k = m[0] >= 0 ? 0 : m[1] >= 0 ? 1 : 2;  // edge v[k] -> v[k+1] is split
                const std::uint32_t a = v[k], b = v[(k + 1) % 3], c = v[(k + 2) % 3];
                const auto s = static_cast<std::uint32_t>(m[k]);
                add(a, s, c);
                add(s, b, c);
            } else {
                const int k = m[0] < 0 ? 0 : m[1] < 0 ? 1 : 2;  // edge v[k] -> v[k+1] is whole
                const std::uint32_t a = v[k], b = v[(k + 1) % 3], c = v[(k + 2) % 3];
                const auto sb = static_cast<std::uint32_t>(m[(k + 1) % 3]);  // on b -> c
                const auto sc = static_cast<std::uint32_t>(m[(k + 2) % 3]);  // on c -> a
                add(sc, sb, c);
                // The quad a, b, sb, sc: cut along its shorter diagonal.
                if (glm::length(g.positions[a] - g.positions[sb]) < glm::length(g.positions[b] - g.positions[sc])) {
                    add(a, b, sb);
                    add(a, sb, sc);
                } else {
                    add(a, b, sc);
                    add(b, sb, sc);
                }
            }
        }
        g.indices = std::move(next);
    }
    return g.indices.size() / 3 - before;
}

// Gradient noise for roughen (its own copy: sculpting needs no tiling).
float hash01(int x, int y, int z, std::uint32_t seed) {
    std::uint32_t h = static_cast<std::uint32_t>(x) * 0x8da6b343u ^ static_cast<std::uint32_t>(y) * 0xd8163841u ^
                      static_cast<std::uint32_t>(z) * 0xcb1ab31fu ^ seed * 0x165667b1u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return static_cast<float>(h & 0xffffffu) / 16777215.0f;
}

float value_noise(const glm::vec3& p, std::uint32_t seed) {
    const glm::vec3 i = glm::floor(p), f = p - i;
    const glm::vec3 u = f * f * (3.0f - 2.0f * f);
    const int x = static_cast<int>(i.x), y = static_cast<int>(i.y), z = static_cast<int>(i.z);
    float c[8];
    for (int k = 0; k < 8; ++k) c[k] = hash01(x + (k & 1), y + ((k >> 1) & 1), z + ((k >> 2) & 1), seed);
    const float x0 = glm::mix(c[0], c[1], u.x), x1 = glm::mix(c[2], c[3], u.x), x2 = glm::mix(c[4], c[5], u.x), x3 = glm::mix(c[6], c[7], u.x);
    return glm::mix(glm::mix(x0, x1, u.y), glm::mix(x2, x3, u.y), u.z);
}

float fractal(const glm::vec3& p, std::uint32_t seed) {
    float sum = 0.0f, amplitude = 0.5f, total = 0.0f, scale = 1.0f;
    for (int o = 0; o < 4; ++o) {
        sum += amplitude * value_noise(p * scale, seed + static_cast<std::uint32_t>(o));
        total += amplitude;
        amplitude *= 0.5f;
        scale *= 2.03f;
    }
    return sum / total;  // 0..1
}

bool moves_along_normal(SculptTool t) {
    return t == SculptTool::Raise || t == SculptTool::Carve || t == SculptTool::Crease || t == SculptTool::Fold || t == SculptTool::Wrinkles;
}

}  // namespace

SculptResult sculpt(SharedVertexMesh g, const std::vector<SculptStroke>& strokes, const SculptOptions& options) {
    SculptResult result;
    for (std::size_t s = 0; s < strokes.size(); ++s) {
        const SculptStroke& stroke = strokes[s];
        const std::string which = "stroke " + std::to_string(s + 1);
        if (!(stroke.radius > 0.0f) || !std::isfinite(stroke.radius)) throw std::invalid_argument(which + ": 'radius' must be above 0");
        if (!std::isfinite(stroke.strength)) throw std::invalid_argument(which + ": 'strength' must be a number");
        if (!stroke.path.empty() && stroke.path.size() < 2) throw std::invalid_argument(which + ": a 'path' needs two points or more");
        const bool on_path = stroke.path.size() >= 2;
        const bool on_region = !stroke.region.empty();
        const bool everywhere = !stroke.at && !on_path && !on_region;
        std::vector<bool> region = stroke.region;
        if (on_region) region.resize(g.positions.size(), false);

        const float spacing = stroke.spacing > 0.0f ? stroke.spacing : stroke.radius / 3.0f;
        float detail = options.detail > 0.0f ? options.detail : stroke.radius / 6.0f;
        if (options.detail <= 0.0f && (stroke.tool == SculptTool::Crease || stroke.tool == SculptTool::Wrinkles || stroke.tool == SculptTool::Roughen)) {
            detail = std::min(stroke.radius / 10.0f, spacing / 6.0f);
        }
        detail = std::max(detail, 1e-5f);

        // How far each vertex is from the stroke (meters), and for paths where along it.
        std::vector<float> distance;
        std::vector<Nearest> nearest;
        Neighbours links;
        // Where each vertex was before this stroke; vertices it makes, where they were made. A stroke
        // measures from there, so a groove that has sunk in is still on its path.
        std::vector<glm::vec3> start;
        const auto measure = [&]() {
            distance.assign(g.positions.size(), 0.0f);
            if (on_path) nearest.assign(g.positions.size(), Nearest{});
            if (on_region) {
                links = neighbours(g);
                distance = distances_from(g, links, region, stroke.radius * 1.5f);
                return;
            }
            for (std::size_t v = 0; v < g.positions.size(); ++v) {
                const glm::vec3& p = v < start.size() ? start[v] : g.positions[v];
                if (everywhere) {
                    distance[v] = 0.0f;
                } else if (on_path) {
                    nearest[v] = nearest_on_path(stroke.path, p);
                    distance[v] = nearest[v].distance;
                } else {
                    distance[v] = glm::length(p - *stroke.at);
                }
            }
        };
        const auto reach_of = [&](float r) {
            return [&, r](std::uint32_t v) {
                if (everywhere) return true;
                if (on_path) return nearest_on_path(stroke.path, g.positions[v]).distance < r;
                if (on_region) return v < distance.size() && distance[v] < r;
                return glm::length(g.positions[v] - *stroke.at) < r;
            };
        };

        // Points along the stroke (its point, or its path every quarter radius), for triangles none
        // of whose corners it reaches.
        std::vector<glm::vec3> along;
        if (stroke.at) along.push_back(*stroke.at);
        for (std::size_t k = 0; on_path && k + 1 < stroke.path.size(); ++k) {
            const glm::vec3 a = stroke.path[k], b = stroke.path[k + 1];
            const int n = std::clamp(static_cast<int>(std::ceil(glm::length(b - a) / (0.25f * stroke.radius))), 1, 4096);
            for (int i = 0; i <= n; ++i) along.push_back(glm::mix(a, b, static_cast<float>(i) / static_cast<float>(n)));
        }
        std::function<bool(const glm::vec3&, const glm::vec3&, const glm::vec3&)> near_triangle;
        if (!along.empty()) {
            const float r = stroke.radius + detail;
            near_triangle = [&along, r](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) { return triangle_near(along, r, a, b, c); };
        }

        // Displacements are made in steps no taller than a few edges, cutting the surface finer
        // between them, so a tall horn does not stretch a few triangles into spikes.
        const bool displaces = moves_along_normal(stroke.tool) || stroke.tool == SculptTool::Inflate || stroke.tool == SculptTool::Roughen;
        const int steps = displaces ? std::clamp(static_cast<int>(std::ceil(std::abs(stroke.strength) / (2.0f * detail))), 1, 12) : 1;
        start = g.positions;
        float farthest = 0.0f;
        for (int step = 0; step < steps; ++step) {
            if (on_region) measure();  // the region's distances, for refining
            result.added_triangles += refine(g, reach_of(stroke.radius + detail), on_region ? &region : nullptr, detail, options.max_triangles,
                                             near_triangle);
            for (std::size_t v = start.size(); v < g.positions.size(); ++v) start.push_back(g.positions[v]);
            measure();
            const Vertices normal = vertex_normals(g);
            const std::size_t n = g.positions.size();
            std::vector<float> w(n, 0.0f);
            for (std::size_t v = 0; v < n; ++v) w[v] = everywhere ? 1.0f : falloff(stroke.falloff, distance[v] / stroke.radius);

            // The surface's average facing over the reach (Blender's area normal), per path sample
            // for paths so a stroke around a ball follows it.
            glm::vec3 area_normal(0.0f), centroid(0.0f);
            float total = 0.0f;
            for (std::size_t v = 0; v < n; ++v) {
                if (w[v] <= 0.0f) continue;
                area_normal += normal[v] * w[v];
                centroid += g.positions[v] * w[v];
                total += w[v];
            }
            if (total <= 0.0f) break;
            centroid /= total;
            area_normal = glm::length(area_normal) > 1e-12f ? glm::normalize(area_normal) : glm::vec3(0, 0, 1);
            std::vector<glm::vec3> sample_normal;
            float sample_step = stroke.radius * 0.5f;
            if (on_path && !stroke.direction) {
                float length = 0.0f;
                for (std::size_t i = 0; i + 1 < stroke.path.size(); ++i) length += glm::length(stroke.path[i + 1] - stroke.path[i]);
                const int samples = std::clamp(static_cast<int>(length / sample_step) + 1, 1, 4096);
                sample_step = length / static_cast<float>(std::max(samples - 1, 1));
                sample_normal.assign(static_cast<std::size_t>(samples), glm::vec3(0.0f));
                for (std::size_t v = 0; v < n; ++v) {
                    if (w[v] <= 0.0f) continue;
                    const int k = std::clamp(static_cast<int>(std::lround(nearest[v].position / std::max(sample_step, 1e-9f))), 0, samples - 1);
                    sample_normal[static_cast<std::size_t>(k)] += normal[v] * w[v];
                }
                for (glm::vec3& sn : sample_normal) sn = glm::length(sn) > 1e-12f ? glm::normalize(sn) : area_normal;
            }
            const auto direction_at = [&](std::size_t v) {
                if (stroke.direction) return *stroke.direction;
                if (!sample_normal.empty()) {
                    const int k = std::clamp(static_cast<int>(std::lround(nearest[v].position / std::max(sample_step, 1e-9f))), 0,
                                             static_cast<int>(sample_normal.size()) - 1);
                    return sample_normal[static_cast<std::size_t>(k)];
                }
                if (everywhere || on_region) return normal[v];
                return area_normal;
            };
            const float part = 1.0f / static_cast<float>(steps);
            std::vector<glm::vec3> moved = g.positions;
            switch (stroke.tool) {
                case SculptTool::Raise:
                case SculptTool::Carve: {
                    const float sign = stroke.tool == SculptTool::Raise ? 1.0f : -1.0f;
                    for (std::size_t v = 0; v < n; ++v) {
                        if (w[v] > 0.0f) moved[v] += direction_at(v) * (sign * stroke.strength * part * w[v]);
                    }
                    break;
                }
                case SculptTool::Inflate:
                    for (std::size_t v = 0; v < n; ++v) {
                        if (w[v] > 0.0f) moved[v] += normal[v] * (stroke.strength * part * w[v]);
                    }
                    break;
                case SculptTool::Roughen:
                    for (std::size_t v = 0; v < n; ++v) {
                        if (w[v] <= 0.0f) continue;
                        // Read where the vertex was when the stroke began, so the steps add up to one bump.
                        const glm::vec3 at = start[v];
                        const float bump = fractal(at / spacing, stroke.seed) * 2.0f - 1.0f;
                        moved[v] += normal[v] * (stroke.strength * part * w[v] * bump * 1.6f);
                    }
                    break;
                case SculptTool::Crease:
                    for (std::size_t v = 0; v < n; ++v) {
                        if (w[v] <= 0.0f) continue;
                        const float x = distance[v] / stroke.radius;
                        const float groove = std::pow(std::max(1.0f - x, 0.0f), 3.0f);
                        moved[v] -= direction_at(v) * (stroke.strength * part * groove);
                        // Drawn in toward the line too, which makes the crease's bottom sharp.
                        const glm::vec3 center = on_path ? nearest[v].point : stroke.at ? *stroke.at : centroid;
                        glm::vec3 toward = center - g.positions[v];
                        toward -= normal[v] * glm::dot(toward, normal[v]);
                        moved[v] += toward * (0.25f * part * groove);
                    }
                    break;
                case SculptTool::Fold:
                    for (std::size_t v = 0; v < n; ++v) {
                        if (w[v] <= 0.0f) continue;
                        const float u = distance[v] / stroke.radius;
                        const float ridge = std::exp(-(u / 0.35f) * (u / 0.35f)) - 0.45f * std::exp(-((u - 0.7f) / 0.15f) * ((u - 0.7f) / 0.15f));
                        moved[v] += direction_at(v) * (stroke.strength * part * ridge * w[v]);
                    }
                    break;
                case SculptTool::Wrinkles:
                    for (std::size_t v = 0; v < n; ++v) {
                        if (w[v] <= 0.0f) continue;
                        // A groove every `spacing` across the path: narrow, but wider than the edges.
                        const float groove = std::pow(0.5f + 0.5f * std::cos(2.0f * kPi * distance[v] / spacing), 4.0f);
                        moved[v] += direction_at(v) * (stroke.strength * part * w[v] * (0.27f - groove));
                    }
                    break;
                case SculptTool::Smooth: {
                    if (links.start.size() != n + 1) links = neighbours(g);
                    const float amount = std::clamp(stroke.strength, 0.0f, 1.0f);
                    for (int pass = 0; pass < std::clamp(stroke.passes, 1, 100); ++pass) {
                        const std::vector<glm::vec3> before = moved;
                        for (std::size_t v = 0; v < n; ++v) {
                            if (w[v] <= 0.0f || links.start[v] == links.start[v + 1]) continue;
                            glm::vec3 average(0.0f);
                            for (std::uint32_t k = links.start[v]; k < links.start[v + 1]; ++k) average += before[links.list[k]];
                            average /= static_cast<float>(links.start[v + 1] - links.start[v]);
                            moved[v] += (average - before[v]) * (amount * w[v]);
                        }
                    }
                    break;
                }
                case SculptTool::Flatten: {
                    const float amount = std::clamp(stroke.strength, 0.0f, 1.0f);
                    for (std::size_t v = 0; v < n; ++v) {
                        if (w[v] > 0.0f) moved[v] -= area_normal * (glm::dot(g.positions[v] - centroid, area_normal) * amount * w[v]);
                    }
                    break;
                }
                case SculptTool::Pinch: {
                    const float amount = std::clamp(stroke.strength, 0.0f, 1.0f);
                    for (std::size_t v = 0; v < n; ++v) {
                        if (w[v] <= 0.0f) continue;
                        const glm::vec3 center = on_path ? nearest[v].point : stroke.at ? *stroke.at : centroid;
                        glm::vec3 toward = center - g.positions[v];
                        toward -= normal[v] * glm::dot(toward, normal[v]);
                        moved[v] += toward * (amount * w[v] * 0.5f);
                    }
                    break;
                }
            }
            g.positions = std::move(moved);
        }
        SculptStrokeReport report;
        for (std::size_t v = 0; v < g.positions.size(); ++v) {
            // Vertices made during the stroke count from where the surface was (about) before it.
            const float d = glm::length(g.positions[v] - start[v]);
            if (d > 1e-7f) ++report.vertices;
            farthest = std::max(farthest, d);
        }
        report.moved = farthest;
        if (report.vertices == 0 && !everywhere) {
            result.warnings.push_back(which + " reached no part of the surface: put its point or path on (or within its radius of) the surface");
        }
        result.strokes.push_back(report);
    }
    result.geometry = std::move(g);
    return result;
}

}  // namespace shapeword::ops
