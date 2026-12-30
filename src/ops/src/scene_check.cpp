#include "shapeword/ops/scene_check.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <optional>
#include <unordered_map>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

#include "shapeword/ops/bvh.hpp"
#include "shapeword/ops/scene_query.hpp"

namespace shapeword::ops {

namespace {

// Ray casts the whole check may spend, so a huge scene stays quick (the check then says it stopped).
constexpr std::size_t kCastBudget = 3000000;

// A visible mesh object placed in the world, with its triangles indexed in its own space.
struct Shape {
    const Object* object = nullptr;
    std::shared_ptr<const Mesh> mesh;
    // Its triangles indexed, made on first use: many shapes are never hit by a ray at all.
    const Bvh& tree() const {
        if (!bvh) bvh = mesh_bvh(mesh);
        return *bvh;
    }
    mutable std::shared_ptr<const Bvh> bvh;
    glm::mat4 world{1.0f};
    glm::mat4 inverse{1.0f};
    Bounds bounds;  // world box
};

struct ShapeHit {
    float t = 0.0f;
    glm::vec3 normal{0.0f};  // the triangle's world normal, by its winding
    std::size_t triangle = 0;
};

struct Checker {
    const Scene& scene;
    std::vector<Shape> shapes;
    float tol = 0.0005f;  // faces closer than this count as touching or in the same plane
    std::size_t casts = 0;
    bool complete = true;

    bool spend(std::size_t n = 1) {
        if (casts + n > kCastBudget) {
            complete = false;
            return false;
        }
        casts += n;
        return true;
    }

    std::array<glm::vec3, 3> corners(const Shape& s, std::size_t t) const {
        const Mesh& m = *s.mesh;
        std::array<glm::vec3, 3> c;
        for (int k = 0; k < 3; ++k) c[k] = glm::vec3(s.world * glm::vec4(m.positions[m.indices[3 * t + k]], 1.0f));
        return c;
    }

    // Closest hit on `s` along a world ray (direction of unit length) within max_distance.
    bool cast(const Shape& s, const glm::vec3& origin, const glm::vec3& direction, float max_distance, ShapeHit& out) const {
        const glm::vec3 o(s.inverse * glm::vec4(origin, 1.0f));
        const glm::vec3 d(s.inverse * glm::vec4(direction, 0.0f));  // not unit: t stays in world units
        Hit hit;
        if (!s.tree().intersect({o, d, max_distance}, hit)) return false;
        const std::array<glm::vec3, 3> c = corners(s, hit.triangle);
        const glm::vec3 n = glm::cross(c[1] - c[0], c[2] - c[0]);
        const float length = glm::length(n);
        out.t = hit.t;
        out.triangle = hit.triangle;
        out.normal = length > 0.0f ? n / length : -direction;
        return true;
    }

    // Whether a point is inside the closed surface of `s`: the nearest surface is met from behind
    // in two different directions.
    bool inside(const Shape& s, const glm::vec3& p) {
        if (!spend(2)) return false;
        static const glm::vec3 kDirections[2] = {glm::normalize(glm::vec3(0.13f, 0.07f, 1.0f)),
                                                 glm::normalize(glm::vec3(-0.71f, 0.69f, -0.11f))};
        const float reach = glm::length(s.bounds.size()) * 2.0f + 1.0f;
        for (const glm::vec3& d : kDirections) {
            ShapeHit hit;
            if (!leaves(s, p, d, reach, hit)) return false;
        }
        return true;
    }

    // How much of the way out of a point the shape blocks, 0 to 1. A crown has no inside, only leaves with air
    // between them; this tells how well they hide what hangs there.
    float covered(const Shape& s, const glm::vec3& p) {
        constexpr int kWays = 32;
        if (!spend(kWays)) return 0.0f;
        const float reach = glm::length(s.bounds.size()) * 2.0f + 1.0f;
        int blocked = 0;
        for (int k = 0; k < kWays; ++k) {
            const float z = 1.0f - (2.0f * static_cast<float>(k) + 1.0f) / kWays, r = std::sqrt(1.0f - z * z);
            const float turn = 2.3999632f * static_cast<float>(k);  // the golden angle spreads them evenly
            ShapeHit hit;
            if (cast(s, p, {r * std::cos(turn), r * std::sin(turn), z}, reach, hit)) ++blocked;
        }
        return static_cast<float>(blocked) / kWays;
    }

    // Where a ray from within the shape comes out of it; false when it starts outside. Closed pieces it only
    // passes through on the way do not count (the leaves in a bush, the parts of a machine made as one mesh).
    bool leaves(const Shape& s, const glm::vec3& p, const glm::vec3& d, float reach, ShapeHit& hit) {
        // On by next to nothing after each surface, for a leaf is thinnest at its edge; by more if that meets
        // the same triangle again.
        const float step = 1e-6f * (1.0f + glm::length(s.bounds.size()));
        float gone = 0.0f;
        int entered = 0;
        std::size_t last = std::numeric_limits<std::size_t>::max();
        for (int k = 0; k < 48; ++k) {
            if (k > 0 && !spend(1)) return false;
            if (!cast(s, p + d * gone, d, reach - gone, hit)) return false;
            hit.t += gone;
            if (hit.triangle == last) {
                gone = hit.t + 20.0f * step;
                if (gone >= reach) return false;
                continue;
            }
            last = hit.triangle;
            if (glm::dot(hit.normal, d) <= 0.0f) {
                ++entered;
            } else if (entered-- == 0) {
                return true;
            }
            gone = hit.t + step;
            if (gone >= reach) return false;
        }
        return false;
    }

};

std::string name(const Shape& s) { return "'" + s.object->name + "'"; }

// Whether it is one of many put down at random, or a tree: crowns and bushes grow into each other, stones lie
// against each other, and nobody set them there one by one.
bool grown(const Scene& scene, const Object& object) {
    if (object.scattered_from != 0) return true;
    const Object* whole = scene.find(family_of(scene, object));
    return whole != nullptr && (whole->scattered_from != 0 || (whole->recipe && whole->recipe->tool == "create_tree"));
}

// Whether it is a crown of separate leaves or needles: thousands of small faces every way, among which nobody
// sees two in one plane flicker.
bool leafy(const Shape& s) {
    const std::string& kind = s.object->kind;
    return (kind == "tree crown" || kind == "bush" || kind == "leaves") && s.mesh->triangle_count() > 2000;
}

// Whether it is a scattered copy (or part of one) that stands on the other thing: rooted there, it is as deep in the
// surface as its slope and curve ask for (leaves on a crown, stones on a hill).
bool rooted_on(const Scene& scene, const Object& copy, const Object& other) {
    const Object* o = &copy;
    for (int depth = 0; depth < 64 && o != nullptr; ++depth) {
        for (const Relation& r : o->relations) {
            if (!r.rooted) continue;
            const Object* surface = scene.find(r.target);
            return surface != nullptr && family_of(scene, *surface) == family_of(scene, other);
        }
        o = o->parent != 0 ? scene.find(o->parent) : nullptr;
    }
    return false;
}

bool overlap(const Bounds& a, const Bounds& b, float margin) {
    return !a.empty && !b.empty && a.min.x <= b.max.x + margin && b.min.x <= a.max.x + margin &&
           a.min.y <= b.max.y + margin && b.min.y <= a.max.y + margin && a.min.z <= b.max.z + margin &&
           b.min.z <= a.max.z + margin;
}

bool contains(const Bounds& b, const glm::vec3& p, float margin = 0.0f) {
    return !b.empty && p.x >= b.min.x - margin && p.x <= b.max.x + margin && p.y >= b.min.y - margin &&
           p.y <= b.max.y + margin && p.z >= b.min.z - margin && p.z <= b.max.z + margin;
}

// Whether two things run into each other the way things are put together: not a mistake, and said with every
// mirror, window and lamp it would bury the warnings that matter. Boxes tell.
bool fitted(const Shape& a, const Shape& b) {
    const glm::vec3 sa = a.bounds.size(), sb = b.bounds.size(), ca = a.bounds.center(), cb = b.bounds.center();
    const glm::vec3 apart = glm::abs(ca - cb);
    const auto within = [&](int k) { return apart[k] <= 0.5f * std::abs(sa[k] - sb[k]) + 0.003f; };
    // Upright panels, one within the other's outline and set into its thickness: glass or a mirror in its
    // frame, a window frame in its wall, a band on a towel.
    for (int k = 0; k < 2; ++k) {
        const int i = 1 - k;
        const auto thin = [&](const glm::vec3& s) { return s[k] <= 0.25f * std::max(s[i], s.z); };
        const bool a_in_b = sa[i] <= sb[i] + 0.006f && sa.z <= sb.z + 0.006f, b_in_a = sb[i] <= sa[i] + 0.006f && sb.z <= sa.z + 0.006f;
        if (thin(sa) && thin(sb) && (a_in_b || b_in_a) && within(i) && within(2) && apart[k] <= 0.5f * std::max(sa[k], sb[k])) return true;
    }
    // On one axis, the end of one in the end of the other: a lamp on its base, a knob on its tap.
    const glm::vec3 shared = glm::min(a.bounds.max, b.bounds.max) - glm::max(a.bounds.min, b.bounds.min);
    for (int k = 0; k < 3; ++k) {
        const int i = (k + 1) % 3, j = (k + 2) % 3;
        const auto centered = [&](int m) { return apart[m] <= 0.05f * std::min(sa[m], sb[m]) + 0.002f; };
        if (centered(i) && centered(j) && shared[k] <= 0.35f * std::min(sa[k], sb[k])) return true;
    }
    // Bars that meet at a corner or cross: the sides of a frame, a window's cross.
    const auto bar = [](const glm::vec3& s) {
        for (int k = 0; k < 3; ++k) {
            if (s[k] >= 4.0f * std::max(s[(k + 1) % 3], s[(k + 2) % 3])) return k;
        }
        return -1;
    };
    const int along_a = bar(sa), along_b = bar(sb);
    return along_a >= 0 && along_b >= 0 && along_a != along_b;
}

// The middle line of a long thin thing (a stem, a straw, a spoon), evenly spaced; empty for anything else.
std::vector<glm::vec3> middle_line(const Shape& s) {
    const std::vector<glm::vec3>& points = s.mesh->positions;
    const std::size_t step = std::max<std::size_t>(1, points.size() / 4096);
    glm::vec3 mean(0.0f);
    float count = 0.0f;
    for (std::size_t i = 0; i < points.size(); i += step, count += 1.0f) mean += glm::vec3(s.world * glm::vec4(points[i], 1.0f));
    mean /= count;
    glm::mat3 spread(0.0f);
    for (std::size_t i = 0; i < points.size(); i += step) {
        const glm::vec3 d = glm::vec3(s.world * glm::vec4(points[i], 1.0f)) - mean;
        spread += glm::outerProduct(d, d);
    }
    glm::vec3 axis = glm::normalize(glm::vec3(0.31f, 0.27f, 0.91f));
    for (int k = 0; k < 24; ++k) {
        const glm::vec3 next = spread * axis;
        if (!(glm::length(next) > 0.0f)) return {};
        axis = glm::normalize(next);
    }
    float low = std::numeric_limits<float>::max(), high = -low, wide = 0.0f;
    for (std::size_t i = 0; i < points.size(); i += step) {
        const glm::vec3 d = glm::vec3(s.world * glm::vec4(points[i], 1.0f)) - mean;
        const float t = glm::dot(d, axis);
        low = std::min(low, t);
        high = std::max(high, t);
        wide = std::max(wide, glm::length(d - t * axis));
    }
    if (!(high - low > 6.0f * wide)) return {};
    constexpr int kSlices = 12;
    std::array<glm::vec4, kSlices> slices{};
    for (std::size_t i = 0; i < points.size(); i += step) {
        const glm::vec3 p(s.world * glm::vec4(points[i], 1.0f));
        const int k = std::clamp(static_cast<int>((glm::dot(p - mean, axis) - low) / (high - low) * kSlices), 0, kSlices - 1);
        slices[static_cast<std::size_t>(k)] += glm::vec4(p, 1.0f);
    }
    std::vector<glm::vec3> corners, line;
    for (const glm::vec4& c : slices) {
        if (c.w > 0.0f) corners.push_back(glm::vec3(c) / c.w);
    }
    const float spacing = (high - low) / 32.0f;
    for (std::size_t i = 0; i + 1 < corners.size(); ++i) {
        const int n = std::max(1, static_cast<int>(glm::distance(corners[i], corners[i + 1]) / spacing));
        for (int k = 0; k < n; ++k) line.push_back(glm::mix(corners[i], corners[i + 1], static_cast<float>(k) / static_cast<float>(n)));
    }
    if (!corners.empty()) line.push_back(corners.back());
    return line;
}

std::string length_text(float meters) {
    char text[32];
    if (meters < 0.01f) std::snprintf(text, sizeof text, "%.1f mm", meters * 1000.0f);
    else if (meters < 1.0f) std::snprintf(text, sizeof text, "%.1f cm", meters * 100.0f);
    else std::snprintf(text, sizeof text, "%.2f m", meters);
    return text;
}

std::string area_text(float square_meters) {
    char text[32];
    if (square_meters < 1.0f) std::snprintf(text, sizeof text, "%.0f cm\xc2\xb2", std::max(square_meters * 1e4f, 1.0f));
    else std::snprintf(text, sizeof text, "%.2f m\xc2\xb2", square_meters);
    return text;
}

// The axis a direction is closest to, as "+Z" etc., or the direction itself when it is slanted.
std::string direction_text(const glm::vec3& n) {
    static const char* kAxes[3] = {"X", "Y", "Z"};
    for (int a = 0; a < 3; ++a) {
        if (std::abs(n[a]) > 0.995f) return std::string(n[a] > 0.0f ? "+" : "-") + kAxes[a];
    }
    char text[64];
    std::snprintf(text, sizeof text, "(%.2f, %.2f, %.2f)", n.x, n.y, n.z);
    return text;
}

// The world box of a mesh's points under a transform.
Bounds world_bounds(const Mesh& m, const glm::mat4& w) {
    const glm::mat3 r(w);
    const glm::vec3 t(w[3]);
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
    for (const glm::vec3& p : m.positions) {
        const glm::vec3 q = r * p + t;
        lo = glm::min(lo, q);
        hi = glm::max(hi, q);
    }
    Bounds b;
    if (!m.positions.empty()) b = Bounds{lo, hi, false};
    return b;
}

// A world box seen from a shape's own space: the box around its corners, which holds every point of it.
Bounds local_box(const Shape& s, const Bounds& world_box) {
    Bounds b;
    for (int k = 0; k < 8; ++k) {
        const glm::vec3 p((k & 1) ? world_box.max.x : world_box.min.x, (k & 2) ? world_box.max.y : world_box.min.y,
                          (k & 4) ? world_box.max.z : world_box.min.z);
        b.expand(glm::vec3(s.inverse * glm::vec4(p, 1.0f)));
    }
    return b;
}

// How much a transform scales areas, when it scales every direction alike (turns and a uniform
// scale): then a mesh's area is its own area times this. Zero for any other transform.
float similarity_area_scale(const glm::mat4& w) {
    const glm::mat3 r(w);
    const float a = glm::dot(r[0], r[0]), b = glm::dot(r[1], r[1]), c = glm::dot(r[2], r[2]);
    const float e = 1e-5f * std::max({a, b, c});
    if (std::abs(a - b) > e || std::abs(a - c) > e || std::abs(glm::dot(r[0], r[1])) > e || std::abs(glm::dot(r[0], r[2])) > e ||
        std::abs(glm::dot(r[1], r[2])) > e) {
        return 0.0f;
    }
    return a;
}

// A point spread evenly over a triangle for sample i of n (a fixed, well spread sequence).
glm::vec3 triangle_point(const std::array<glm::vec3, 3>& c, int i, int n) {
    if (n == 1) return (c[0] + c[1] + c[2]) / 3.0f;
    const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(n);
    const float v = std::fmod(static_cast<float>(i) * 0.618034f + 0.3f, 1.0f);
    const float r = std::sqrt(u);
    return c[0] * (1.0f - r) + c[1] * (r * (1.0f - v)) + c[2] * (r * v);
}

// Faces of `a` that lie in the same plane as faces of `b`, facing the same way: area, and the
// direction they face. Opposite faces in one plane are objects touching, which is fine.
// A face that is pressed against or buried in a third object (two boxes side by side on a floor,
// their bottoms in or under the floor) cannot be seen, so it cannot flicker: looking back through
// it, that object's surface is met from behind. `others` are the shapes near `a`.
float coplanar_area(Checker& ck, const Shape& a, const Shape& b, const std::vector<const Shape*>& others, glm::vec3& normal) {
    Bounds region = b.bounds;
    region.min -= glm::vec3(ck.tol * 4.0f);
    region.max += glm::vec3(ck.tol * 4.0f);
    // The triangles of `a` near `b`, and their total area: about 256 samples spread over it. A box
    // in a's own space around the region skips most of them before they are moved into the world.
    Bounds own = local_box(a, region);
    const glm::vec3 slack = (own.max - own.min) * 1e-5f + glm::vec3(1e-7f);
    own.min -= slack;
    own.max += slack;
    std::vector<std::uint32_t> candidates;
    a.tree().overlapping(own.min, own.max, candidates);
    std::vector<std::size_t> near;
    float total = 0.0f;
    for (const std::uint32_t t : candidates) {
        const std::array<glm::vec3, 3> c = ck.corners(a, t);
        Bounds tb;
        for (const glm::vec3& p : c) tb.expand(p);
        if (!overlap(tb, region, 0.0f)) continue;
        near.push_back(t);
        total += 0.5f * glm::length(glm::cross(c[1] - c[0], c[2] - c[0]));
    }
    if (near.empty() || total <= 0.0f) return 0.0f;
    // Very many triangles: test an even selection of them and scale up.
    const std::size_t stride = std::max<std::size_t>(1, near.size() / 2048);
    float found = 0.0f, weight_sum = 0.0f;
    // Shared area per direction the faces point (two boxes can share both a top and a bottom plane).
    std::vector<std::pair<glm::vec3, float>> directions;
    const float offset = ck.tol * 2.0f;
    for (std::size_t i = 0; i < near.size(); i += stride) {
        const std::array<glm::vec3, 3> c = ck.corners(a, near[i]);
        glm::vec3 n = glm::cross(c[1] - c[0], c[2] - c[0]);
        const float area2 = glm::length(n);
        if (area2 <= 0.0f) continue;
        n /= area2;
        if (n.z < -0.7f) continue;  // faces pointing down are seldom seen
        const float area = 0.5f * area2;
        const int samples = std::clamp(static_cast<int>(std::ceil(area / total * 256.0f)), 1, 16);
        if (!ck.spend(static_cast<std::size_t>(samples))) break;
        weight_sum += area;
        for (int s = 0; s < samples; ++s) {
            const glm::vec3 p = triangle_point(c, s, samples);
            ShapeHit hit;
            if (!ck.cast(b, p + n * offset, -n, offset * 2.0f, hit)) continue;
            if (std::abs(hit.t - offset) > ck.tol || glm::dot(hit.normal, n) < 0.999f) continue;
            bool covered = false;
            for (const Shape* other : others) {
                if (other == &b || !contains(other->bounds, p, ck.tol * 4.0f)) continue;
                ShapeHit h;
                const float reach = glm::length(other->bounds.size()) + offset;
                if (ck.cast(*other, p + n * offset, -n, reach, h) && glm::dot(h.normal, n) < 0.0f) {
                    covered = true;
                    break;
                }
            }
            if (covered) continue;
            found += area / static_cast<float>(samples);
            auto group = std::find_if(directions.begin(), directions.end(), [&](const auto& d) { return glm::dot(d.first, n) > 0.99f; });
            if (group == directions.end()) group = directions.insert(directions.end(), {n, 0.0f});
            group->second += area / static_cast<float>(samples);
        }
    }
    if (found <= 0.0f || weight_sum <= 0.0f) return 0.0f;
    // The largest group, favoring faces that point up, which are the ones most often seen.
    const auto best = std::max_element(directions.begin(), directions.end(), [](const auto& a, const auto& b) {
        return a.second * (1.0f + 0.5f * a.first.z) < b.second * (1.0f + 0.5f * b.first.z);
    });
    normal = best->first;
    return found * (total / weight_sum);
}

float surface_area(const Checker& ck, const Shape& s) {
    float total = 0.0f;
    for (std::size_t t = 0; t < s.mesh->triangle_count(); ++t) {
        const std::array<glm::vec3, 3> c = ck.corners(s, t);
        total += 0.5f * glm::length(glm::cross(c[1] - c[0], c[2] - c[0]));
    }
    return total;
}

// Whether a mesh has open edges (an edge used by only one triangle), with corners matched by
// position since meshes split vertices at sharp edges.
bool has_open_edges(const Mesh& m) {
    const Bounds b = m.bounds();
    const float cell = std::max(glm::length(b.size()), 1e-6f) * 1e-6f;
    std::unordered_map<std::uint64_t, std::uint32_t> ids;
    std::vector<std::uint32_t> weld(m.positions.size());
    for (std::size_t i = 0; i < m.positions.size(); ++i) {
        const glm::vec3 q = glm::round((m.positions[i] - b.min) / cell);
        const std::uint64_t key = (static_cast<std::uint64_t>(q.x) * 73856093ull) ^ (static_cast<std::uint64_t>(q.y) * 19349663ull << 20) ^
                                  (static_cast<std::uint64_t>(q.z) * 83492791ull << 40);
        weld[i] = ids.emplace(key, static_cast<std::uint32_t>(ids.size())).first->second;
    }
    std::unordered_map<std::uint64_t, int> edges;  // signed: +1 one way, -1 the other
    for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = weld[m.indices[t + k]], c = weld[m.indices[t + (k + 1) % 3]];
            if (a == c) continue;
            const std::uint64_t key = (static_cast<std::uint64_t>(std::min(a, c)) << 32) | std::max(a, c);
            edges[key] += a < c ? 1 : -1;
        }
    }
    for (const auto& [key, balance] : edges) {
        if (balance != 0) return true;
    }
    return false;
}

}  // namespace

SceneCheck check_scene(const Scene& scene, std::size_t max_issues) {
    Checker ck{scene, {}};
    const std::vector<glm::mat4> world = scene.world_matrices();
    Bounds all;
    for (std::size_t i = 0; i < scene.objects().size(); ++i) {
        const Object& o = scene.objects()[i];
        const std::shared_ptr<const Mesh>& mesh = o.shown_mesh();
        if (o.type != ObjectType::Mesh || !o.visible || !mesh || mesh->indices.size() < 3) continue;
        if (std::abs(glm::determinant(glm::mat3(world[i]))) < 1e-12f) continue;  // flattened
        if (o.material.volume_only()) continue;  // smoke and clouds float and pass through things
        Shape s;
        s.object = &o;
        s.mesh = mesh;
        s.world = world[i];
        s.inverse = glm::inverse(world[i]);
        s.bounds = world_bounds(*mesh, world[i]);
        all.expand(s.bounds);
        ck.shapes.push_back(std::move(s));
    }
    // How fine to look goes by the size of what is built: a ground that reaches to the horizon does not count.
    if (!all.empty) {
        Bounds built;
        for (const Shape& s : ck.shapes) {
            const glm::vec3 size = s.bounds.size();
            if (size.z > 0.02f * std::max(size.x, size.y)) built.expand(s.bounds);
        }
        ck.tol = std::max(0.0005f, glm::length((built.empty ? all : built).size()) * 2e-5f);
    }

    SceneCheck result;
    const auto add = [&](std::string kind, std::vector<ObjectId> objects, std::string message) {
        if (result.issues.size() < max_issues) result.issues.push_back({std::move(kind), std::move(objects), std::move(message)});
    };

    // Pairs of objects whose boxes touch, found by sweeping along x.
    std::vector<std::size_t> order(ck.shapes.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return ck.shapes[a].bounds.min.x < ck.shapes[b].bounds.min.x; });
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const Shape& a = ck.shapes[order[i]];
        for (std::size_t j = i + 1; j < order.size(); ++j) {
            const Shape& b = ck.shapes[order[j]];
            if (b.bounds.min.x > a.bounds.max.x + ck.tol * 4.0f) break;
            if (overlap(a.bounds, b.bounds, ck.tol * 4.0f)) pairs.emplace_back(order[i], order[j]);
        }
    }

    std::vector<std::vector<const Shape*>> neighbors(ck.shapes.size());
    for (const auto& [i, j] : pairs) {
        neighbors[i].push_back(&ck.shapes[j]);
        neighbors[j].push_back(&ck.shapes[i]);
    }

    std::vector<float> areas(ck.shapes.size(), -1.0f);
    std::unordered_map<const Mesh*, float> own_areas;  // copies of one mesh, turned and scaled alike
    const auto area_of = [&](std::size_t i) {
        if (areas[i] >= 0.0f) return areas[i];
        const Shape& s = ck.shapes[i];
        const float scale = similarity_area_scale(s.world);
        if (scale > 0.0f) {
            auto it = own_areas.find(s.mesh.get());
            if (it == own_areas.end()) {
                Shape own = s;
                own.world = glm::mat4(1.0f);
                it = own_areas.emplace(s.mesh.get(), surface_area(ck, own)).first;
            }
            areas[i] = it->second * scale;
        } else {
            areas[i] = surface_area(ck, s);
        }
        return areas[i];
    };

    // 1. Faces in the same plane (z-fighting), and objects hidden inside others.
    std::vector<bool> hidden(ck.shapes.size(), false);
    for (const auto& [i, j] : pairs) {
        if (result.issues.size() >= max_issues) break;
        // Sample the smaller surface: any shared face lies on both.
        const bool i_smaller = area_of(i) <= area_of(j);
        const Shape& a = ck.shapes[i_smaller ? i : j];
        const Shape& b = ck.shapes[i_smaller ? j : i];
        glm::vec3 normal(0.0f, 0.0f, 1.0f);
        const float smaller = std::min(area_of(i), area_of(j));
        // Of leaves only a second plant in the very same place is worth telling.
        const bool same_shape = a.mesh == b.mesh || (a.mesh->triangle_count() == b.mesh->triangle_count() && std::abs(area_of(i) - area_of(j)) <= 0.01f * smaller);
        const bool twins = same_shape && glm::length(a.bounds.min - b.bounds.min) + glm::length(a.bounds.max - b.bounds.max) < ck.tol * 4.0f;
        const float shared = leafy(a) || leafy(b) ? (twins ? smaller : 0.0f) : coplanar_area(ck, a, b, neighbors[i_smaller ? i : j], normal);
        if (shared > std::max(1e-4f, smaller * 0.002f)) {
            const std::string step = length_text(std::max(0.001f, ck.tol * 2.0f));
            if (twins) {
                add("coplanar_faces", {a.object->id, b.object->id},
                    name(a) + " and " + name(b) + " are the same shape in the same place (a duplicate left on top?): "
                    "their surfaces flicker (z-fighting). Delete one, or move it");
            } else if (a.mesh == b.mesh) {
                add("coplanar_faces", {a.object->id, b.object->id},
                    name(a) + " and " + name(b) + " are copies of one shape that overlap with faces in the same plane "
                    "(about " + area_text(shared) + "): they flicker there (z-fighting). If they come from "
                    "scatter_objects, scatter again with a larger min_distance or another seed; otherwise move " +
                    name(a) + " about " + step + " along " + direction_text(normal));
            } else {
                add("coplanar_faces", {a.object->id, b.object->id},
                    name(a) + " and " + name(b) + " have faces in the same plane (about " + area_text(shared) + ", facing " +
                    direction_text(normal) + "): they flicker where they overlap (z-fighting) in viewers and in Blender. Move " +
                    name(a) + " about " + step + " along " + direction_text(normal) + " (or resize one) so one face is clearly in front");
            }
        }
        // Hidden inside: the smaller object's box inside the other's, its points inside the other.
        for (const bool flip : {false, true}) {
            const std::size_t inner = flip ? j : i, outer = flip ? i : j;
            const Shape& in = ck.shapes[inner];
            const Shape& out = ck.shapes[outer];
            if (hidden[inner] || out.object->material.transmission > 0.5f) continue;
            if (!contains(out.bounds, in.bounds.min, ck.tol) || !contains(out.bounds, in.bounds.max, ck.tol)) continue;
            // Among leaves nothing is inside, but deep in a bush they hide a thing as well.
            if (leafy(out)) {
                if (grown(scene, *in.object)) continue;
                float covered = 0.0f;
                for (int k = 0; k < 8; ++k) {
                    covered += ck.covered(out, glm::mix(in.bounds.min, in.bounds.max, glm::vec3(k & 1, k >> 1 & 1, k >> 2))) / 8.0f;
                }
                if (covered > 0.88f) {
                    hidden[inner] = true;
                    add("hidden_inside", {in.object->id, out.object->id},
                        name(in) + " is so deep among the leaves of " + name(out) + " that it can hardly be seen: move it out");
                }
                continue;
            }
            bool all_inside = true;
            const std::size_t step = std::max<std::size_t>(1, in.mesh->positions.size() / 24);
            for (std::size_t v = 0; v < in.mesh->positions.size() && all_inside; v += step) {
                const glm::vec3 p(in.world * glm::vec4(in.mesh->positions[v], 1.0f));
                all_inside = ck.inside(out, p);
            }
            // A pane held by its corners in a frame shows between them: the middles of its faces too.
            const std::size_t faces = in.mesh->indices.size() / 3, face_step = std::max<std::size_t>(1, faces / 24);
            for (std::size_t f = 0; f < faces && all_inside; f += face_step) {
                glm::vec3 middle(0.0f);
                for (std::size_t c = 0; c < 3; ++c) middle += in.mesh->positions[in.mesh->indices[3 * f + c]] / 3.0f;
                all_inside = ck.inside(out, glm::vec3(in.world * glm::vec4(middle, 1.0f)));
            }
            if (all_inside && ck.inside(out, in.bounds.center())) {
                hidden[inner] = true;
                add("hidden_inside", {in.object->id, out.object->id},
                    name(in) + " is completely inside " + name(out) + ", so it cannot be seen: move it out, or make " +
                    name(out) + " glass (transmission) if it should show through");
            }
        }
    }

    // 2. Objects floating above what is under them, touching nothing: just above it (a few
    // millimeters short of resting on it), or clearly above something that holds up most of its
    // underside (a roof left in the air when its house was set down).
    const auto moves = [&](const Object& o) {
        for (const Object* p = &o; p != nullptr; p = p->parent != 0 ? scene.find(p->parent) : nullptr) {
            if (!p->animation.empty()) return true;
        }
        return false;
    };
    for (std::size_t i = 0; i < ck.shapes.size() && result.issues.size() < max_issues; ++i) {
        const Shape& a = ck.shapes[i];
        if (hidden[i]) continue;
        // Resting on or leaning against something: nothing to look for. Anything that close is a
        // neighbor already.
        if (std::any_of(neighbors[i].begin(), neighbors[i].end(), [&](const Shape* b) { return overlap(a.bounds, b->bounds, ck.tol); })) continue;
        // Its lowest points.
        std::vector<glm::vec3> low;
        const float band = std::max(ck.tol, a.bounds.size().z * 0.02f);
        for (const glm::vec3& p : a.mesh->positions) {
            const glm::vec3 w(a.world * glm::vec4(p, 1.0f));
            if (w.z <= a.bounds.min.z + band) low.push_back(w);
        }
        if (low.size() > 48) {
            std::vector<glm::vec3> picked;
            for (std::size_t k = 0; k < 48; ++k) picked.push_back(low[k * low.size() / 48]);
            low = std::move(picked);
        }
        const float near_reach = 0.05f;
        // Looking further down only for things that should rest on something: not glowing (a lamp
        // hung over a table), not moving, not part of a ready-made object.
        const Object* parent = a.object->parent != 0 ? scene.find(a.object->parent) : nullptr;
        const bool look_far = std::max({a.object->material.emission.r, a.object->material.emission.g, a.object->material.emission.b}) * a.object->material.emission_strength <= 0.0f &&
                              !(parent && parent->type == ObjectType::Mesh && parent->mesh) && !moves(*a.object);
        const glm::vec3 size = a.bounds.size();
        const float reach = look_far ? std::clamp(std::max({size.x, size.y, size.z}), near_reach, 3.0f) : near_reach;
        // A grid across its footprint at its lowest level too: the lowest points of a roof are its
        // eaves, which overhang the walls under it.
        const std::size_t corners = low.size();
        if (look_far) {
            for (int gx = 0; gx < 5; ++gx) {
                for (int gy = 0; gy < 5; ++gy) {
                    low.emplace_back(a.bounds.min.x + size.x * (static_cast<float>(gx) + 0.5f) / 5.0f,
                                     a.bounds.min.y + size.y * (static_cast<float>(gy) + 0.5f) / 5.0f, a.bounds.min.z);
                }
            }
        }
        float gap = reach;
        std::size_t below = ck.shapes.size();
        int below_hits = 0;
        bool touching = false;
        for (std::size_t j = 0; j < ck.shapes.size() && !touching; ++j) {
            if (j == i) continue;
            const Shape& b = ck.shapes[j];
            if (overlap(a.bounds, b.bounds, ck.tol)) {
                touching = true;  // close enough to rest on or lean against
                break;
            }
            if (b.bounds.max.z > a.bounds.min.z + ck.tol || b.bounds.max.z < a.bounds.min.z - reach) continue;
            if (!overlap(Bounds{{a.bounds.min.x, a.bounds.min.y, b.bounds.min.z}, {a.bounds.max.x, a.bounds.max.y, b.bounds.max.z}, false}, b.bounds, 0.0f)) continue;
            if (!ck.spend(low.size())) break;
            float nearest = reach;
            int hits = 0;  // of the grid
            for (std::size_t k = 0; k < low.size(); ++k) {
                ShapeHit hit;
                if (ck.cast(b, low[k], {0.0f, 0.0f, -1.0f}, reach, hit)) {
                    if (k >= corners) ++hits;
                    nearest = std::min(nearest, hit.t);
                }
            }
            if (nearest < gap) {
                gap = nearest;
                below = j;
                below_hits = hits;
            }
        }
        if (touching || below >= ck.shapes.size() || gap <= ck.tol * 2.0f) continue;
        // Held there by a relation: the distance is meant.
        if (std::any_of(a.object->relations.begin(), a.object->relations.end(), [](const Relation& r) { return (r.owns() & Relation::kZ) != 0; })) continue;
        if (gap < near_reach) {
            add("floating", {a.object->id, ck.shapes[below].object->id},
                name(a) + " floats " + length_text(gap) + " above " + name(ck.shapes[below]) +
                " without touching anything: set it down with place_on (or move it down " + length_text(gap) + ")");
        } else if (look_far && below_hits * 2 >= static_cast<int>(low.size() - corners)) {
            // Over something about its own size (a roof over a house) it probably belongs to that and
            // was left behind when it moved; over a floor or the ground it was simply put too high.
            const Shape& under = ck.shapes[below];
            const glm::vec3 us = under.bounds.size();
            const bool belongs = us.x * us.y < 4.0f * size.x * size.y;
            std::string message = name(a) + " hangs " + length_text(gap) + " above " + name(under) + " without touching anything";
            if (belongs) {
                message += " (was " + name(under) + " moved without it?): move it down " + length_text(gap) +
                           " or set it down with place_on, then set_parent it to " + name(under) + " so they move together";
            } else {
                message += ": move it down " + length_text(gap) + ", set it down with place_on, or move it against what should hold it";
            }
            add("floating", {a.object->id, under.object->id}, message + "; if it should float, ignore this");
        }
    }

    // Objects held up by something of their own that reaches down out of them: flower stems longer than their vase
    // stand on the table, and the vase hangs around them. Set down with all that is attached, it is the lowest point
    // of it all that rests, so nothing floats and only the picture tells. What is meant to carry a thing hardly
    // reaches into it (legs, a lamp's pole, a trunk in its crown) or stands wide (bed posts, wheels).
    std::unordered_map<ObjectId, std::vector<const Shape*>> attached;  // by the shape at the top of what they hang on
    for (const Shape& s : ck.shapes) {
        if (const ObjectId whole = family_of(scene, *s.object); whole != s.object->id && s.object->skin.bones.empty()) attached[whole].push_back(&s);
    }
    for (std::size_t i = 0; i < ck.shapes.size() && result.issues.size() < max_issues; ++i) {
        const Shape& a = ck.shapes[i];
        const auto parts = attached.find(a.object->id);
        if (parts == attached.end() || hidden[i] || grown(scene, *a.object) || moves(*a.object)) continue;
        const Shape* lowest = *std::min_element(parts->second.begin(), parts->second.end(), [](const Shape* u, const Shape* v) { return u->bounds.min.z < v->bounds.min.z; });
        const glm::vec3 size = a.bounds.size();
        const float gap = a.bounds.min.z - lowest->bounds.min.z;
        if (gap <= std::max({0.005f, 0.05f * size.z, ck.tol * 4.0f})) continue;
        const auto apart = [&](const Shape* b) { return family_of(scene, *b->object) != a.object->id; };
        // Held by something else as well (a shelf, a hook).
        if (std::any_of(neighbors[i].begin(), neighbors[i].end(), [&](const Shape* b) { return apart(b) && overlap(a.bounds, b->bounds, ck.tol); })) continue;
        // All that it stands on.
        const float band = std::max(ck.tol * 2.0f, 0.02f * gap);
        Bounds feet;
        bool runs_through = true;
        for (const Shape* part : parts->second) {
            if (part->bounds.min.z > lowest->bounds.min.z + band) continue;
            const float above = part->bounds.max.z - a.bounds.min.z;
            runs_through = runs_through && above >= 0.5f * gap && above >= 0.5f * size.z;
            for (const glm::vec3& p : part->mesh->positions) {
                const glm::vec3 w(part->world * glm::vec4(p, 1.0f));
                if (w.z <= lowest->bounds.min.z + band) feet.expand(w);
            }
        }
        if (!runs_through || feet.empty || feet.size().x > 0.6f * size.x || feet.size().y > 0.6f * size.y) continue;
        const Shape* under = nullptr;
        for (const Shape* b : neighbors[static_cast<std::size_t>(lowest - ck.shapes.data())]) {
            if (apart(b) && overlap(lowest->bounds, b->bounds, ck.tol)) under = b;
        }
        if (under == nullptr && std::abs(lowest->bounds.min.z) > ck.tol * 2.0f) continue;  // it rests on nothing
        const auto others = std::count_if(parts->second.begin(), parts->second.end(), [&](const Shape* s) { return s != lowest && s->bounds.min.z < a.bounds.min.z - ck.tol * 2.0f; });
        add("floating", {a.object->id, lowest->object->id},
            name(a) + " hangs " + length_text(gap) + " above " + (under != nullptr ? name(*under) : "the ground") + ", held up by " + name(*lowest) +
            ", which is attached to it and reaches out below it: move " + name(*lowest) + " up at least " + length_text(gap) +
            (others > 0 ? " (" + std::to_string(others) + (others == 1 ? " other part reaches" : " other parts reach") + " below it too)" : "") +
            ", then set " + name(a) + " down again; if it is to stand on it, ignore this");
    }

    // 3. Objects partly buried: much of their upper surface lies well under another object's surface
    // (a flat path or rug laid at z = 0 on hilly terrain). Straight up from the top faces, the first
    // surface of a neighbor is met from behind, deeper than a part merely set into it (a sink in a
    // worktop, a roof resting on walls).
    for (std::size_t i = 0; i < ck.shapes.size() && result.issues.size() < max_issues; ++i) {
        const Shape& a = ck.shapes[i];
        if (hidden[i] || neighbors[i].empty()) continue;
        const float depth = std::max(0.02f, 0.25f * a.bounds.size().z);
        const ObjectId family = family_of(scene, *a.object);
        const bool among = grown(scene, *a.object);
        // Neighbors that could cover it: not glass (water over a riverbed is fine), not part of the
        // same thing (a trunk in its own crown) nor another tree of the forest, not what it was scattered on, over its footprint and reaching above its lowest
        // top face by more than the depth.
        std::vector<const Shape*> covers;
        for (const Shape* other : neighbors[i]) {
            if (other->object->material.transmission > 0.5f) continue;
            if (other->bounds.max.z < a.bounds.min.z + depth) continue;
            if (other->bounds.max.x < a.bounds.min.x - ck.tol || other->bounds.min.x > a.bounds.max.x + ck.tol ||
                other->bounds.max.y < a.bounds.min.y - ck.tol || other->bounds.min.y > a.bounds.max.y + ck.tol) {
                continue;
            }
            if (family_of(scene, *other->object) == family || (among && grown(scene, *other->object)) || rooted_on(scene, *a.object, *other->object) || fitted(a, *other)) continue;
            covers.push_back(other);
        }
        if (covers.empty()) continue;
        const Mesh& m = *a.mesh;
        const std::size_t count = m.triangle_count();
        const std::size_t stride = std::max<std::size_t>(1, count / 1024);
        std::vector<std::size_t> faces;
        float top = 0.0f;
        for (std::size_t t = 0; t < count; t += stride) {
            const std::array<glm::vec3, 3> c = ck.corners(a, t);
            const glm::vec3 n = glm::cross(c[1] - c[0], c[2] - c[0]);
            const float area2 = glm::length(n);
            if (area2 <= 0.0f || n.z / area2 < 0.5f) continue;  // faces that look up
            faces.push_back(t);
            top += 0.5f * area2;
        }
        if (top <= 0.0f) continue;
        float sampled = 0.0f, buried = 0.0f;
        std::vector<float> under(covers.size(), 0.0f);
        for (const std::size_t t : faces) {
            const std::array<glm::vec3, 3> c = ck.corners(a, t);
            const float area = 0.5f * glm::length(glm::cross(c[1] - c[0], c[2] - c[0]));
            const int samples = std::clamp(static_cast<int>(std::ceil(area / top * 256.0f)), 1, 16);
            for (int k = 0; k < samples; ++k) {
                const glm::vec3 p = triangle_point(c, k, samples) + glm::vec3(0.0f, 0.0f, ck.tol * 2.0f);
                sampled += area / static_cast<float>(samples);
                for (std::size_t n = 0; n < covers.size(); ++n) {
                    const Shape* other = covers[n];
                    if (p.x < other->bounds.min.x || p.x > other->bounds.max.x || p.y < other->bounds.min.y ||
                        p.y > other->bounds.max.y || p.z + depth > other->bounds.max.z) {
                        continue;
                    }
                    if (!ck.spend(2)) break;
                    ShapeHit hit;
                    // Pressed against the other's underside (a light strip under a cabinet): touching, not buried.
                    if (ck.cast(*other, p, {0.0f, 0.0f, -1.0f}, ck.tol * 4.0f, hit) && hit.normal.z < 0.0f) continue;
                    if (ck.leaves(*other, p, {0.0f, 0.0f, 1.0f}, other->bounds.max.z - p.z + ck.tol, hit) && hit.t >= depth) {
                        buried += area / static_cast<float>(samples);
                        under[n] += area;
                        break;
                    }
                }
            }
        }
        if (sampled <= 0.0f || buried < 0.25f * sampled) continue;
        const Shape& over = *covers[static_cast<std::size_t>(std::max_element(under.begin(), under.end()) - under.begin())];
        const int percent = static_cast<int>(std::lround(100.0f * buried / sampled));
        add("buried", {a.object->id, over.object->id},
            name(a) + " is about " + std::to_string(percent) + "% buried under " + name(over) +
            ": its top lies below that surface there, so it shows only in patches. To lay something flat on uneven ground, raise it above " +
            name(over) + " and add a conform modifier with object " + name(over) + "; otherwise move it up");
    }

    // 4. Lamps and cameras inside objects.
    for (std::size_t i = 0; i < scene.objects().size() && result.issues.size() < max_issues; ++i) {
        const Object& o = scene.objects()[i];
        if (o.type == ObjectType::Mesh || o.type == ObjectType::Bone || !o.visible) continue;
        const glm::vec3 p(world[i][3]);
        for (const Shape& s : ck.shapes) {
            if (!contains(s.bounds, p) || !ck.inside(s, p)) continue;
            if (o.type == ObjectType::Light) {
                if (s.object->material.transmission > 0.5f) continue;  // a lamp in a glass bulb is fine
                if (s.object->material.emits()) {  // a flame or bulb that already glows
                    add("light_inside", {o.id, s.object->id},
                        "light '" + o.name + "' is inside " + name(s) + ", which blocks its light: move the light just outside " +
                        name(s) + " (a few cm above a flame), or delete the light and raise " + name(s) +
                        "'s emission_strength, since glowing surfaces light the scene in renders");
                } else {
                    add("light_inside", {o.id, s.object->id},
                        "light '" + o.name + "' is inside " + name(s) + ", which blocks its light: move the light out, make " + name(s) +
                        " glass (transmission), or let " + name(s) + " glow with emission instead");
                }
            } else {
                add("camera_inside", {o.id, s.object->id},
                    "camera '" + o.name + "' is inside " + name(s) + ": its view shows the inside of " + name(s) + "; move the camera out");
            }
            break;
        }
    }

    // 5. Glass without thickness.
    for (const Shape& s : ck.shapes) {
        if (result.issues.size() >= max_issues) break;
        if (s.object->material.transmission < 0.5f || !has_open_edges(*s.mesh)) continue;
        add("thin_glass", {s.object->id},
            name(s) + " is glass but an open surface without thickness: light bends into it and never comes out, so what is "
            "behind looks wrong. Give it thickness (a thin box, or a solidify modifier)");
    }

    // 6. Objects run into each other: a good share of one's points inside the other (a chair leg
    // through a table top, a book half inside a shelf). Parts of one thing, trees and scattered copies among themselves, glass and things already
    // reported hidden are left out; so are objects of very different size, where the small one is
    // likely set into the big one on purpose (a sink in a worktop, a rock bedded in terrain).
    for (const auto& [i, j] : pairs) {
        if (result.issues.size() >= max_issues) break;
        if (hidden[i] || hidden[j]) continue;
        const Shape& p = ck.shapes[i];
        const Shape& q = ck.shapes[j];
        if (p.object->material.transmission > 0.5f || q.object->material.transmission > 0.5f) continue;
        if (family_of(scene, *p.object) == family_of(scene, *q.object)) continue;
        if (grown(scene, *p.object) && grown(scene, *q.object)) continue;
        if (rooted_on(scene, *p.object, *q.object) || rooted_on(scene, *q.object, *p.object)) continue;
        const glm::vec3 sp = p.bounds.size(), sq = q.bounds.size();
        const float vp = std::max(sp.x * sp.y * sp.z, 1e-12f), vq = std::max(sq.x * sq.y * sq.z, 1e-12f);
        if (std::max(vp, vq) > 50.0f * std::min(vp, vq) || fitted(p, q)) continue;
        for (const bool flip : {false, true}) {
            const Shape& in = flip ? q : p;
            const Shape& out = flip ? p : q;
            const std::size_t step = std::max<std::size_t>(1, in.mesh->positions.size() / 48);
            int tested = 0, inside = 0;
            for (std::size_t v = 0; v < in.mesh->positions.size(); v += step) {
                const glm::vec3 w(in.world * glm::vec4(in.mesh->positions[v], 1.0f));
                if (!contains(out.bounds, w, -ck.tol * 4.0f)) {
                    ++tested;
                    continue;
                }
                ++tested;
                inside += ck.inside(out, w) ? 1 : 0;
            }
            if (tested > 0 && inside * 4 >= tested) {
                add("intersecting", {in.object->id, out.object->id},
                    name(in) + " runs into " + name(out) + " (about " + std::to_string(100 * inside / tested) + "% of its points are inside it): "
                    "move them apart, or set it down with place_on; if one should be set into the other, ignore this");
                break;
            }
        }
    }

    // Long thin things that stand in something hollow and leave it through its side instead of its opening:
    // flower stems through a vase, a straw through a glass. They are mostly parts of it, or say to be inside.
    for (std::size_t i = 0; i < ck.shapes.size() && result.issues.size() < max_issues; ++i) {
        const Shape& vessel = ck.shapes[i];
        const glm::vec3 size = vessel.bounds.size();
        if (neighbors[i].empty() || std::max({size.x, size.y, size.z}) > 1.5f || grown(scene, *vessel.object)) continue;
        // In the hollow: walls all around and a floor below, seen from their front, and nothing above.
        const auto in_hollow = [&](const glm::vec3& p) {
            if (!contains(vessel.bounds, p) || !ck.spend(6)) return false;
            const float reach = glm::length(size) + 1.0f;
            ShapeHit hit;
            if (ck.cast(vessel, p, {0.0f, 0.0f, 1.0f}, reach, hit)) return false;
            for (const glm::vec3& d : {glm::vec3(0, 0, -1), glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, -1, 0)}) {
                if (!ck.cast(vessel, p, d, reach, hit)) return false;
            }
            return true;
        };
        for (const Shape* thing : neighbors[i]) {
            if (result.issues.size() >= max_issues) break;
            if (grown(scene, *thing->object) || (contains(vessel.bounds, thing->bounds.min) && contains(vessel.bounds, thing->bounds.max))) continue;
            const std::vector<glm::vec3> line = middle_line(*thing);
            const auto start = std::find_if(line.begin(), line.end(), in_hollow);
            if (start == line.end()) continue;
            // From there both ways: the end that stands on the floor stops there, the other leaves.
            const auto leaves = [&](std::ptrdiff_t way) -> std::optional<glm::vec3> {
                for (std::ptrdiff_t k = start - line.begin(); k + way >= 0 && k + way < static_cast<std::ptrdiff_t>(line.size()); k += way) {
                    const glm::vec3 a = line[static_cast<std::size_t>(k)], d = line[static_cast<std::size_t>(k + way)] - a;
                    const float length = glm::length(d);
                    if (length <= 0.0f || !ck.spend(1)) continue;
                    ShapeHit hit;
                    if (!ck.cast(vessel, a, d / length, length, hit)) continue;
                    const glm::vec3 end = way > 0 ? line.back() : line.front(), at = a + d / length * hit.t;
                    const bool out = end.x < vessel.bounds.min.x || end.x > vessel.bounds.max.x || end.y < vessel.bounds.min.y || end.y > vessel.bounds.max.y || end.z > vessel.bounds.max.z;
                    if (out && std::abs(hit.normal.z) < 0.9f) return at;
                    return std::nullopt;
                }
                return std::nullopt;
            };
            std::optional<glm::vec3> at = leaves(1);
            if (!at) at = leaves(-1);
            if (!at) continue;
            add("pierces", {thing->object->id, vessel.object->id},
                name(*thing) + " goes through the side of " + name(vessel) + " " + length_text(at->z - vessel.bounds.min.z) + " above its bottom instead of out of its opening: "
                "stand it more upright, or bend its path so it passes through the opening");
        }
    }

    // Relations that are said to hold and do not: the solver could not meet them, or the shape has gone.
    // Boxes tell, so only what is clearly off is reported.
    std::unordered_map<ObjectId, const Shape*> shape_of;
    for (const Shape& s : ck.shapes) shape_of.emplace(s.object->id, &s);
    constexpr float kOff = 0.005f;
    const auto shapes_in = [&](ObjectId id) {
        std::vector<const Shape*> out;
        for (const ObjectId part : with_descendants(scene, id)) {
            if (const auto it = shape_of.find(part); it != shape_of.end()) out.push_back(it->second);
        }
        return out;
    };
    for (const Object& o : scene.objects()) {
        if (result.issues.size() >= max_issues) break;
        const bool told = std::any_of(o.relations.begin(), o.relations.end(), [](const Relation& r) {
            return !r.rooted && (r.kind == Relation::Kind::On || r.kind == Relation::Kind::Inside || r.kind == Relation::Kind::Beside);
        });
        if (!told || !o.visible || moves(o)) continue;
        const std::vector<const Shape*> body = shapes_in(o.id);
        if (body.empty()) continue;
        Bounds own;
        for (const Shape* s : body) own.expand(s->bounds);
        for (const Relation& r : o.relations) {
            if (r.rooted) continue;
            const float room = kOff + std::abs(r.gap) + glm::length(o.nudge);
            if (r.kind == Relation::Kind::On && r.target == 0) {
                float low = std::numeric_limits<float>::infinity();
                for (const Shape* s : body) {
                    for (const glm::vec3& p : s->mesh->positions) low = std::min(low, (s->world * glm::vec4(p, 1.0f)).z);
                }
                const float off = low - r.gap - o.nudge.z;
                if (std::abs(off) > kOff) {
                    add("broken_relation", {o.id}, "'" + o.name + "' is said to be on the ground, but is " + length_text(std::abs(off)) + (off > 0.0f ? " above it" : " below it") +
                                                       ": say it again with set_relations, or end the relation");
                }
                continue;
            }
            const Object* target = scene.find(r.target);
            if (target == nullptr || !target->visible) continue;
            Bounds other;
            bool touches = false;
            for (const Shape* s : shapes_in(r.target)) {
                if (std::find(body.begin(), body.end(), s) != body.end()) continue;
                other.expand(s->bounds);
                for (const Shape* b : body) touches = touches || overlap(b->bounds, s->bounds, room);
            }
            if (other.empty) continue;
            if (r.kind == Relation::Kind::On && !touches) {
                add("broken_relation", {o.id, r.target}, "'" + o.name + "' is said to be on '" + target->name + "', but does not touch it: move it over '" + target->name +
                                                             "', or say what it is on with set_relations");
            } else if (r.kind == Relation::Kind::Inside && !contains(other, own.center(), room)) {
                add("broken_relation", {o.id, r.target}, "'" + o.name + "' is said to be inside '" + target->name + "', but is not: say it again with set_relations, or end the relation");
            } else if (r.kind == Relation::Kind::Beside && r.gap >= 0.0f && glm::length(o.nudge) == 0.0f) {
                const glm::vec3 depth = glm::min(own.max, other.max) - glm::max(own.min, other.min);
                if (depth[r.axis] > kOff && depth.x > kOff && depth.y > kOff && depth.z > kOff) {
                    add("broken_relation", {o.id, r.target}, "'" + o.name + "' is said to be beside '" + target->name + "', but reaches " + length_text(depth[r.axis]) +
                                                                 " into its box: give another 'side' or a 'gap'");
                }
            }
        }
    }

    // Cameras that do not show what they are to frame: something stands in the way, or keys moved it.
    for (std::size_t i = 0; i < scene.objects().size() && result.issues.size() < max_issues; ++i) {
        const Object& o = scene.objects()[i];
        if (o.type != ObjectType::Camera || moves(o)) continue;
        for (const Relation& r : o.relations) {
            if (r.kind != Relation::Kind::Frames) continue;
            std::vector<const Shape*> framed;
            r.each_target([&](ObjectId id) {
                for (const Shape* s : shapes_in(id)) framed.push_back(s);
            });
            if (framed.empty()) continue;
            const glm::vec3 eye(world[i][3]);
            const glm::mat4 to_camera = glm::inverse(world[i]);
            const float ty = std::tan(0.5f * vertical_fov(o.camera, 16.0f / 9.0f)) * 1.01f, tx = ty * 16.0f / 9.0f;
            int points = 0, outside = 0, hidden_points = 0;
            std::unordered_map<const Shape*, int> in_the_way;
            const std::size_t each_shape = std::max<std::size_t>(1, 96 / framed.size());
            const std::size_t skip_shapes = std::max<std::size_t>(1, framed.size() / 96);
            for (std::size_t f = 0; f < framed.size(); f += skip_shapes) {
                const Shape& s = *framed[f];
                const std::size_t step = std::max<std::size_t>(1, s.mesh->positions.size() / each_shape);
                for (std::size_t v = 0; v < s.mesh->positions.size(); v += step) {
                    const glm::vec3 p(s.world * glm::vec4(s.mesh->positions[v], 1.0f));
                    const glm::vec3 c(to_camera * glm::vec4(p, 1.0f));
                    ++points;
                    if (c.z >= 0.0f || std::abs(c.x) > -c.z * tx || std::abs(c.y) > -c.z * ty) {
                        ++outside;
                        continue;
                    }
                    const float distance = glm::distance(eye, p);
                    const glm::vec3 direction = (p - eye) / std::max(distance, 1e-6f);
                    if (!ck.spend(ck.shapes.size())) break;
                    for (const Shape& b : ck.shapes) {
                        if (b.object->material.transmission > 0.5f || std::find(framed.begin(), framed.end(), &b) != framed.end()) continue;
                        ShapeHit hit;
                        if (!ck.cast(b, eye, direction, distance * 0.999f, hit)) continue;
                        ++hidden_points;
                        ++in_the_way[&b];
                        break;
                    }
                }
            }
            if (points == 0) continue;
            const Object* first = scene.find(r.target);
            const std::string what = "'" + first->name + "'" + (r.others.empty() ? "" : " and " + std::to_string(r.others.size()) + " more");
            if (outside * 50 > points) {
                add("not_framed", {o.id, r.target}, "camera '" + o.name + "' is to frame " + what + ", but about " + std::to_string(std::max(1, 100 * outside / points)) +
                                                        "% of it is outside the picture: say it again with set_relations 'frames'");
            } else if (hidden_points * 2 > points) {
                const Shape* most = std::max_element(in_the_way.begin(), in_the_way.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
                add("not_framed", {o.id, most->object->id}, "camera '" + o.name + "' is to frame " + what + ", but " + name(*most) + " hides about " +
                                                                std::to_string(100 * hidden_points / points) + "% of it: look from another side ('from'), from higher up ('elevation'), or move " +
                                                                name(*most));
            }
        }
    }

    // 7. Objects that would tip over: resting on their lowest points, with their middle (the
    // middle of their surface) beyond what those points stand on (a lamp leaning on nothing, a
    // plank stood on its edge at a slant, a chair on two legs).
    for (std::size_t i = 0; i < ck.shapes.size() && result.issues.size() < max_issues; ++i) {
        const Shape& a = ck.shapes[i];
        if (hidden[i] || a.object->parent != 0 || moves(*a.object)) continue;
        const float band = std::max(ck.tol * 2.0f, a.bounds.size().z * 0.01f);
        // On the ground or on something whose top is at its bottom.
        bool resting = std::abs(a.bounds.min.z) <= band;
        for (const Shape* b : neighbors[i]) resting = resting || std::abs(b->bounds.max.z - a.bounds.min.z) <= band;
        if (!resting) continue;
        const Mesh& m = *a.mesh;
        std::vector<glm::vec2> feet;
        glm::vec3 middle(0.0f);
        float area = 0.0f;
        for (std::size_t t = 0; t < m.triangle_count(); t += std::max<std::size_t>(1, m.triangle_count() / 4096)) {
            const std::array<glm::vec3, 3> c = ck.corners(a, t);
            const float s = 0.5f * glm::length(glm::cross(c[1] - c[0], c[2] - c[0]));
            middle += s * (c[0] + c[1] + c[2]) / 3.0f;
            area += s;
        }
        if (!(area > 0.0f)) continue;
        middle /= area;
        for (const glm::vec3& v : m.positions) {
            const glm::vec3 w(a.world * glm::vec4(v, 1.0f));
            if (w.z <= a.bounds.min.z + band) feet.emplace_back(w.x, w.y);
        }
        if (feet.empty()) continue;
        // The outline of the feet (Andrew's monotone chain), then how far the middle is beyond it.
        std::sort(feet.begin(), feet.end(), [](const glm::vec2& u, const glm::vec2& w) { return u.x < w.x || (u.x == w.x && u.y < w.y); });
        const auto turn = [](const glm::vec2& o, const glm::vec2& u, const glm::vec2& w) { return (u.x - o.x) * (w.y - o.y) - (u.y - o.y) * (w.x - o.x); };
        std::vector<glm::vec2> hull(2 * feet.size());
        std::size_t k = 0;
        for (std::size_t n = 0; n < feet.size(); ++n) {
            while (k >= 2 && turn(hull[k - 2], hull[k - 1], feet[n]) <= 0.0f) --k;
            hull[k++] = feet[n];
        }
        for (std::size_t n = feet.size() - 1, low = k + 1; n > 0; --n) {
            while (k >= low && turn(hull[k - 2], hull[k - 1], feet[n - 1]) <= 0.0f) --k;
            hull[k++] = feet[n - 1];
        }
        hull.resize(k > 1 ? k - 1 : k);
        const glm::vec2 c(middle.x, middle.y);
        float beyond = 0.0f;
        if (hull.size() >= 3) {
            for (std::size_t n = 0; n < hull.size(); ++n) {
                const glm::vec2 e = hull[(n + 1) % hull.size()] - hull[n];
                const float length = glm::length(e);
                if (length <= 0.0f) continue;
                beyond = std::max(beyond, -turn(hull[n], hull[(n + 1) % hull.size()], c) / length);
            }
        } else {
            // Standing on an edge or a point: how far the middle is from it.
            const glm::vec2 p0 = feet.front(), p1 = feet.back();
            const glm::vec2 e = p1 - p0;
            const float t = glm::dot(e, e) > 0.0f ? std::clamp(glm::dot(c - p0, e) / glm::dot(e, e), 0.0f, 1.0f) : 0.0f;
            beyond = glm::length(c - (p0 + e * t));
        }
        const glm::vec3 size = a.bounds.size();
        if (beyond <= std::max(0.02f * std::max(size.x, size.y), ck.tol * 4.0f)) continue;
        add("tips_over", {a.object->id},
            name(a) + " would tip over: its middle is " + length_text(beyond) + " beyond what it stands on. Stand it upright, "
            "give it a wider base, or let drop_objects settle it; if something beside it holds it up, ignore this");
    }

    // What shows first: a list is read from the top, and only its start is told with a picture.
    const auto weight = [](const SceneIssue& issue) {
        static const std::array<const char*, 12> kOrder = {"camera_inside", "not_framed", "pierces",       "floating",   "broken_relation", "light_inside",
                                                           "tips_over",     "buried",     "coplanar_faces", "thin_glass", "hidden_inside",   "intersecting"};
        return std::find(kOrder.begin(), kOrder.end(), issue.kind) - kOrder.begin();
    };
    std::stable_sort(result.issues.begin(), result.issues.end(), [&](const SceneIssue& a, const SceneIssue& b) { return weight(a) < weight(b); });
    result.complete = ck.complete;
    return result;
}

std::optional<SceneIssue> check_view(const Scene& scene, const Object& camera, float aspect) {
    if (camera.type != ObjectType::Camera || !(aspect > 0.0f)) return std::nullopt;
    const SceneGeometry geometry(scene);
    if (geometry.empty()) return std::nullopt;
    glm::mat4 world = scene.world_matrix(camera);
    for (int axis = 0; axis < 3; ++axis) {
        const float length = glm::length(glm::vec3(world[axis]));
        if (length > 0.0f) world[axis] /= length;
    }
    const glm::vec3 eye(world[3]);
    const glm::mat3 basis(world);
    const float tan_half = std::tan(vertical_fov(camera.camera, aspect) * 0.5f);
    // A grid of rays over the picture: which object each meets first, and how far away.
    constexpr int kAcross = 32, kDown = 24;
    std::unordered_map<ObjectId, std::pair<int, float>> seen;  // rays, nearest distance
    for (int y = 0; y < kDown; ++y) {
        for (int x = 0; x < kAcross; ++x) {
            const float px = (2.0f * (static_cast<float>(x) + 0.5f) / kAcross - 1.0f) * tan_half * aspect;
            const float py = (1.0f - 2.0f * (static_cast<float>(y) + 0.5f) / kDown) * tan_half;
            const glm::vec3 d = glm::normalize(basis * glm::vec3(px, py, -1.0f));
            const std::optional<SceneHit> hit = geometry.cast(eye + d * camera.camera.clip_start, d, camera.camera.clip_end);
            if (!hit) continue;
            const Object* part = scene.find(hit->object);
            if (part == nullptr) continue;
            // Counted per thing: a tree's crown and trunk together.
            auto& entry = seen.try_emplace(family_of(scene, *part), 0, hit->distance).first->second;
            ++entry.first;
            entry.second = std::min(entry.second, hit->distance + camera.camera.clip_start);
        }
    }
    if (seen.empty()) return std::nullopt;
    const auto most = std::max_element(seen.begin(), seen.end(), [](const auto& a, const auto& b) { return a.second.first < b.second.first; });
    const float share = static_cast<float>(most->second.first) / (kAcross * kDown);
    const float near = most->second.second;
    const float scene_distance = glm::length(geometry.bounds().center() - eye);
    const auto percent = [](float share) { return std::to_string(static_cast<int>(std::lround(share * 100.0f))) + "%"; };
    // One object close in front of the camera.
    const Object* blocker = scene.find(most->first);
    if (blocker != nullptr && share >= 0.5f && near < 0.2f * scene_distance) {
        const std::string who = "'" + blocker->name + "'";
        return SceneIssue{"view_blocked", {camera.id, blocker->id},
                          "camera '" + camera.name + "' is " + length_text(near) + " from " + who + ", which fills about " + percent(share) +
                              " of its view and hides the scene behind it: move the camera to a clear spot (or move or delete " + who + ")"};
    }
    // Scattered copies (trees, rocks) crowding round the camera: never the subject.
    struct Crowd {
        int rays = 0;
        std::vector<std::pair<float, ObjectId>> copies;  // distance, copy
    };
    std::unordered_map<ObjectId, Crowd> crowds;  // per group
    for (const auto& [id, entry] : seen) {
        const Object* copy = scene.find(id);
        // Only scattered copies: the parts of an imported model or of a thing in a group are what is shown.
        if (copy == nullptr || copy->parent == 0 || copy->scattered_from == 0 || !(entry.second < 0.4f * scene_distance)) continue;
        const Object* group = scene.find(copy->parent);
        if (group == nullptr || group->type != ObjectType::Mesh || group->mesh) continue;  // a group: no shape of its own
        Crowd& crowd = crowds[group->id];
        crowd.rays += entry.first;
        crowd.copies.emplace_back(entry.second, id);
    }
    for (auto& [group_id, crowd] : crowds) {
        const float crowd_share = static_cast<float>(crowd.rays) / (kAcross * kDown);
        if (crowd_share < 0.5f) continue;
        std::sort(crowd.copies.begin(), crowd.copies.end());
        std::string names;
        std::vector<ObjectId> objects{camera.id};
        for (std::size_t k = 0; k < crowd.copies.size() && k < 3; ++k) {
            names += (k == 0 ? "" : ", ") + ("'" + scene.find(crowd.copies[k].second)->name + "'");
            objects.push_back(crowd.copies[k].second);
        }
        return SceneIssue{"view_blocked", objects,
                          "camera '" + camera.name + "' stands among the copies in '" + scene.find(group_id)->name + "': the nearest (" + names +
                              ", from " + length_text(crowd.copies.front().first) + ") fill about " + percent(crowd_share) +
                              " of its view and hide the scene behind them. Move the camera to a clear spot, or delete those copies"};
    }
    return std::nullopt;
}

}  // namespace shapeword::ops
