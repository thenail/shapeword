#include "shapeword/ops/physics.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

namespace shapeword::ops {
namespace {

constexpr float kStep = 1.0f / 240.0f;  // seconds per step
constexpr int kIterations = 10;          // solver passes per step
constexpr float kGravity = 9.81f;
constexpr float kSlop = 0.001f;          // overlap left alone, so resting contacts stay touching
constexpr float kPushFactor = 0.2f;      // share of an overlap removed per step
constexpr float kMaxPush = 1.0f;         // m/s at most to push overlapping things apart
constexpr float kLinearDamping = 0.04f;  // per second, as Blender's defaults
constexpr float kAngularDamping = 0.1f;
constexpr float kRestSpeed = 0.05f;      // m/s: slower than this ...
constexpr float kRestSpin = 0.15f;       // rad/s
constexpr float kRestTime = 0.5f;        // ... for this long, and a body is at rest
constexpr float kGap = 0.0002f;          // left between things once they have settled, so faces do not overlap
constexpr std::size_t kMaxPairContacts = 8;
constexpr std::size_t kMaxStaticContacts = 12;

// Directions spread evenly over the sphere (a Fibonacci spiral), plus the six axes.
std::vector<glm::vec3> spread_directions(std::size_t count) {
    std::vector<glm::vec3> out = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const float golden = 2.39996323f;
    for (std::size_t i = 0; i < count; ++i) {
        const float z = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
        const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
        const float a = golden * static_cast<float>(i);
        out.emplace_back(r * std::cos(a), r * std::sin(a), z);
    }
    return out;
}

// The points without near repeats (closer than `cell` along every axis).
std::vector<glm::vec3> unique_points(const std::vector<glm::vec3>& points, float cell) {
    std::map<std::tuple<long long, long long, long long>, glm::vec3> seen;
    for (const glm::vec3& p : points) {
        seen.try_emplace({std::llround(p.x / cell), std::llround(p.y / cell), std::llround(p.z / cell)}, p);
        if (seen.size() > 100000) break;  // far more than a hull keeps: sampled anyway
    }
    std::vector<glm::vec3> out;
    out.reserve(seen.size());
    for (const auto& entry : seen) out.push_back(entry.second);
    return out;
}

struct HullFace {
    std::uint32_t v[3];
    glm::vec3 n;
    float d;
    bool alive;
};

HullFace hull_face(const std::vector<glm::vec3>& p, std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    HullFace f{{a, b, c}, glm::cross(p[b] - p[a], p[c] - p[a]), 0.0f, true};
    const float length = glm::length(f.n);
    f.n = length > 0.0f ? f.n / length : glm::vec3(0.0f);
    f.d = glm::dot(f.n, p[a]);
    return f;
}

}  // namespace

ConvexHull convex_hull(const std::vector<glm::vec3>& points, std::size_t max_points) {
    if (points.size() < 4) return {};
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
    for (const glm::vec3& p : points) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    const float extent = glm::length(hi - lo);
    if (!(extent > 0.0f) || !std::isfinite(extent)) return {};
    const float eps = extent * 1e-5f;

    std::vector<glm::vec3> p = unique_points(points, extent * 1e-6f);
    if (p.size() > max_points) {
        // The farthest point in each of many directions.
        std::vector<glm::vec3> chosen;
        for (const glm::vec3& d : spread_directions(max_points)) {
            float best = -std::numeric_limits<float>::max();
            glm::vec3 at(0.0f);
            for (const glm::vec3& q : points) {
                const float s = glm::dot(q, d);
                if (s > best) {
                    best = s;
                    at = q;
                }
            }
            chosen.push_back(at);
        }
        p = unique_points(chosen, extent * 1e-6f);
    }
    if (p.size() < 4) return {};

    // A first tetrahedron from points far apart.
    std::uint32_t i0 = 0;
    for (std::uint32_t i = 1; i < p.size(); ++i) {
        if (p[i].x < p[i0].x) i0 = i;
    }
    const auto farthest = [&](auto&& distance) {
        std::uint32_t best = 0;
        float best_distance = -1.0f;
        for (std::uint32_t i = 0; i < p.size(); ++i) {
            const float d = distance(p[i]);
            if (d > best_distance) {
                best_distance = d;
                best = i;
            }
        }
        return std::pair{best, best_distance};
    };
    const auto [i1, d1] = farthest([&](const glm::vec3& q) { return glm::length(q - p[i0]); });
    if (d1 < eps * 10.0f) return {};
    const glm::vec3 axis = glm::normalize(p[i1] - p[i0]);
    const auto [i2, d2] = farthest([&](const glm::vec3& q) { return glm::length(glm::cross(q - p[i0], axis)); });
    if (d2 < eps * 10.0f) return {};
    const glm::vec3 normal = glm::normalize(glm::cross(p[i1] - p[i0], p[i2] - p[i0]));
    const auto [i3, d3] = farthest([&](const glm::vec3& q) { return std::abs(glm::dot(q - p[i0], normal)); });
    if (d3 < eps * 10.0f) return {};

    std::vector<HullFace> faces;
    const glm::vec3 inside = (p[i0] + p[i1] + p[i2] + p[i3]) * 0.25f;
    for (const auto& [a, b, c] : {std::tuple{i0, i1, i2}, std::tuple{i0, i1, i3}, std::tuple{i1, i2, i3}, std::tuple{i2, i0, i3}}) {
        HullFace f = hull_face(p, a, b, c);
        if (glm::dot(f.n, inside) - f.d > 0.0f) f = hull_face(p, a, c, b);
        faces.push_back(f);
    }

    // Add the other points one at a time, farthest from the middle first.
    std::vector<std::uint32_t> order;
    for (std::uint32_t i = 0; i < p.size(); ++i) {
        if (i != i0 && i != i1 && i != i2 && i != i3) order.push_back(i);
    }
    std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
        return glm::length(p[a] - inside) > glm::length(p[b] - inside);
    });
    std::unordered_map<std::uint64_t, std::uint32_t> edge_face;
    const auto edge_key = [](std::uint32_t a, std::uint32_t b) { return (static_cast<std::uint64_t>(a) << 32) | b; };
    std::vector<bool> visible;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> horizon;
    for (const std::uint32_t i : order) {
        visible.assign(faces.size(), false);
        bool any = false;
        for (std::size_t f = 0; f < faces.size(); ++f) {
            if (faces[f].alive && glm::dot(faces[f].n, p[i]) - faces[f].d > eps) visible[f] = any = true;
        }
        if (!any) continue;
        edge_face.clear();
        for (std::uint32_t f = 0; f < faces.size(); ++f) {
            if (!faces[f].alive) continue;
            for (int k = 0; k < 3; ++k) edge_face[edge_key(faces[f].v[k], faces[f].v[(k + 1) % 3])] = f;
        }
        horizon.clear();
        for (std::uint32_t f = 0; f < faces.size(); ++f) {
            if (!visible[f]) continue;
            for (int k = 0; k < 3; ++k) {
                const std::uint32_t a = faces[f].v[k], b = faces[f].v[(k + 1) % 3];
                const auto twin = edge_face.find(edge_key(b, a));
                if (twin == edge_face.end() || !visible[twin->second]) horizon.emplace_back(a, b);
            }
            faces[f].alive = false;
        }
        for (const auto& [a, b] : horizon) faces.push_back(hull_face(p, a, b, i));
    }

    ConvexHull hull;
    std::vector<std::uint32_t> remap(p.size(), UINT32_MAX);
    for (const HullFace& f : faces) {
        if (!f.alive) continue;
        std::array<std::uint32_t, 3> t{};
        for (int k = 0; k < 3; ++k) {
            if (remap[f.v[k]] == UINT32_MAX) {
                remap[f.v[k]] = static_cast<std::uint32_t>(hull.points.size());
                hull.points.push_back(p[f.v[k]]);
            }
            t[k] = remap[f.v[k]];
        }
        hull.triangles.push_back(t);
    }
    return hull;
}

namespace {

struct Body {
    std::vector<glm::vec3> local;  // corners, from the center of mass, in the starting orientation
    std::vector<glm::vec4> planes;  // faces: outward normal and offset (inside: dot(n, p) <= w)
    std::vector<std::array<std::uint32_t, 2>> edges;
    glm::vec3 start{0.0f};  // center of mass at the start
    glm::vec3 x{0.0f};
    glm::quat q{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 v{0.0f}, w{0.0f};
    glm::vec3 push_v{0.0f}, push_w{0.0f};  // split-impulse velocities: undo overlaps without adding speed
    float inv_mass = 0.0f;
    glm::mat3 inv_inertia_local{0.0f};
    glm::mat3 inv_inertia{0.0f};  // in the world, this step
    float radius = 0.0f;
    bool asleep = false;
    bool gone = false;
    float slow = 0.0f;
    // This step, in the world.
    std::vector<glm::vec3> corners;
    std::vector<glm::vec4> faces;
    glm::vec3 lo{0.0f}, hi{0.0f};
    std::vector<float> outside;  // per corner: how far outside the other body of the pair (scratch)

    bool moving() const { return !asleep && !gone; }
};

void place(Body& b) {
    const glm::mat3 r = glm::mat3_cast(b.q);
    b.corners.resize(b.local.size());
    b.lo = glm::vec3(std::numeric_limits<float>::max());
    b.hi = -b.lo;
    for (std::size_t i = 0; i < b.local.size(); ++i) {
        b.corners[i] = r * b.local[i] + b.x;
        b.lo = glm::min(b.lo, b.corners[i]);
        b.hi = glm::max(b.hi, b.corners[i]);
    }
    b.faces.resize(b.planes.size());
    for (std::size_t i = 0; i < b.planes.size(); ++i) {
        const glm::vec3 n = r * glm::vec3(b.planes[i]);
        b.faces[i] = glm::vec4(n, b.planes[i].w + glm::dot(n, b.x));
    }
    b.inv_inertia = r * b.inv_inertia_local * glm::transpose(r);
}

// Builds a body from the world points of its shape. Flat shapes (a sheet, a sign) get a thin
// thickness so they have an inside.
Body make_body(const std::vector<glm::vec3>& points, std::size_t index) {
    ConvexHull hull = convex_hull(points);
    if (hull.triangles.empty() && points.size() >= 3) {
        glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
        for (const glm::vec3& p : points) {
            lo = glm::min(lo, p);
            hi = glm::max(hi, p);
        }
        const glm::vec3 size = hi - lo;
        // The thinnest axis of the box is the sheet's normal for the common case of an axis-aligned
        // sheet; otherwise use the plane through three spread points.
        glm::vec3 normal(0.0f);
        const std::vector<glm::vec3> spread = unique_points(points, glm::length(size) * 1e-4f + 1e-9f);
        if (spread.size() >= 3) {
            const glm::vec3& a = spread.front();
            std::size_t far = 0;
            for (std::size_t i = 0; i < spread.size(); ++i) {
                if (glm::length(spread[i] - a) > glm::length(spread[far] - a)) far = i;
            }
            float best = 0.0f;
            for (const glm::vec3& c : spread) {
                const glm::vec3 n = glm::cross(spread[far] - a, c - a);
                if (glm::length(n) > best) {
                    best = glm::length(n);
                    normal = n / best;
                }
            }
        }
        if (glm::length(normal) > 0.5f) {
            const float thickness = std::max(0.002f, 0.01f * glm::length(size));
            std::vector<glm::vec3> thick;
            thick.reserve(points.size() * 2);
            for (const glm::vec3& p : points) {
                thick.push_back(p + normal * (thickness * 0.5f));
                thick.push_back(p - normal * (thickness * 0.5f));
            }
            hull = convex_hull(thick);
        }
    }
    if (hull.triangles.empty()) throw std::invalid_argument("body " + std::to_string(index) + " has no volume (it is a line or a point)");

    // Volume, center of mass and inertia, from tetrahedra between a point inside and each face.
    glm::vec3 origin(0.0f);
    for (const glm::vec3& p : hull.points) origin += p;
    origin /= static_cast<float>(hull.points.size());
    double volume = 0.0;
    glm::dvec3 moment(0.0);
    glm::dmat3 covariance(0.0);
    const glm::dmat3 canonical(2.0 / 120, 1.0 / 120, 1.0 / 120, 1.0 / 120, 2.0 / 120, 1.0 / 120, 1.0 / 120, 1.0 / 120, 2.0 / 120);
    for (const auto& t : hull.triangles) {
        const glm::dvec3 a(hull.points[t[0]] - origin), b(hull.points[t[1]] - origin), c(hull.points[t[2]] - origin);
        const glm::dmat3 m(a, b, c);
        const double det = glm::determinant(m);
        volume += det / 6.0;
        moment += det / 6.0 * (a + b + c) / 4.0;
        covariance += det * (m * canonical * glm::transpose(m));
    }
    if (!(volume > 1e-18)) throw std::invalid_argument("body " + std::to_string(index) + " has no volume");
    const glm::dvec3 center = moment / volume;
    covariance -= volume * glm::outerProduct(center, center);
    const double trace = covariance[0][0] + covariance[1][1] + covariance[2][2];
    const glm::dmat3 inertia = glm::dmat3(trace) - covariance;

    Body body;
    body.start = origin + glm::vec3(center);
    body.x = body.start;
    body.inv_mass = static_cast<float>(1.0 / volume);
    body.inv_inertia_local = glm::mat3(glm::inverse(inertia));
    for (const glm::vec3& p : hull.points) {
        body.local.push_back(p - body.start);
        body.radius = std::max(body.radius, glm::length(body.local.back()));
    }
    // Faces, without repeating the planes of coplanar triangles, and the edges between faces.
    std::map<std::pair<std::uint32_t, std::uint32_t>, glm::vec3> edge_normal;
    for (const auto& t : hull.triangles) {
        const glm::vec3 n = glm::normalize(glm::cross(body.local[t[1]] - body.local[t[0]], body.local[t[2]] - body.local[t[0]]));
        const float w = glm::dot(n, body.local[t[0]]);
        const bool repeated = std::any_of(body.planes.begin(), body.planes.end(), [&](const glm::vec4& pl) {
            return glm::dot(glm::vec3(pl), n) > 0.99999f && std::abs(pl.w - w) < body.radius * 1e-5f;
        });
        if (!repeated) body.planes.emplace_back(n, w);
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = t[k], b = t[(k + 1) % 3];
            const auto key = std::minmax(a, b);
            const auto it = edge_normal.find(key);
            if (it == edge_normal.end()) {
                edge_normal.emplace(key, n);
            } else if (glm::dot(it->second, n) < 0.9999f) {
                body.edges.push_back({key.first, key.second});
            }
        }
    }
    return body;
}

struct Contact {
    int a = 0;
    int b = -1;  // -1: something that does not move
    glm::vec3 p{0.0f};
    glm::vec3 n{0.0f};  // pushes body a away from b
    float depth = 0.0f;  // overlap; negative for a gap
    std::uint64_t key = 0;
    glm::vec3 ra{0.0f}, rb{0.0f}, t1{0.0f}, t2{0.0f};
    float mass_n = 0.0f, mass_t1 = 0.0f, mass_t2 = 0.0f;
    float target = 0.0f;  // the normal speed to reach
    float push = 0.0f;    // the separating speed for the split impulse
    float jn = 0.0f, jt1 = 0.0f, jt2 = 0.0f, jp = 0.0f;
};

std::uint64_t contact_key(std::uint64_t a, std::uint64_t b, std::uint64_t kind, std::uint64_t feature) {
    std::uint64_t h = a * 0x9E3779B97F4A7C15ull;
    h ^= (b + 0x632BE59BD9B4E019ull) + (h << 6) + (h >> 2);
    h ^= (kind * 0x85EBCA77C2B2AE63ull) + (h << 6) + (h >> 2);
    h ^= (feature + 0x27D4EB2F165667C5ull) + (h << 6) + (h >> 2);
    return h;
}

// How far a point is outside the body (negative: inside), and the face that says so.
std::pair<float, std::size_t> outside(const Body& body, const glm::vec3& p, float stop = std::numeric_limits<float>::max()) {
    float best = -std::numeric_limits<float>::max();
    std::size_t face = 0;
    for (std::size_t k = 0; k < body.faces.size(); ++k) {
        const float s = glm::dot(glm::vec3(body.faces[k]), p) - body.faces[k].w;
        if (s > best) {
            best = s;
            face = k;
            if (best > stop) break;
        }
    }
    return {best, face};
}

// The part of segment p0-p1 inside the body, as fractions along it; empty when it misses.
bool clip_inside(const Body& body, const glm::vec3& p0, const glm::vec3& p1, float& t0, float& t1) {
    t0 = 0.0f;
    t1 = 1.0f;
    for (const glm::vec4& f : body.faces) {
        const float d0 = glm::dot(glm::vec3(f), p0) - f.w;
        const float d1 = glm::dot(glm::vec3(f), p1) - f.w;
        if (d0 > 0.0f && d1 > 0.0f) return false;
        if (d0 > 0.0f) {
            t0 = std::max(t0, d0 / (d0 - d1));
        } else if (d1 > 0.0f) {
            t1 = std::min(t1, d0 / (d0 - d1));
        }
        if (t0 >= t1) return false;
    }
    return true;
}

// How far `body` must move along `n` for point p (inside it) to come out.
float depth_along(const Body& body, const glm::vec3& p, const glm::vec3& n, float cap) {
    float best = cap;
    for (const glm::vec4& f : body.faces) {
        const float toward = -glm::dot(glm::vec3(f), n);  // p moves along -n relative to the body
        if (toward <= 1e-6f) continue;
        best = std::min(best, (f.w - glm::dot(glm::vec3(f), p)) / toward);
    }
    return std::max(best, 0.0f);
}

// Keeps at most `cap` contacts of list[first..]: the deepest and those spread farthest from it.
void reduce(std::vector<Contact>& list, std::size_t first, std::size_t cap) {
    const std::size_t count = list.size() - first;
    if (count <= cap) return;
    std::vector<Contact> all(list.begin() + static_cast<std::ptrdiff_t>(first), list.end());
    list.resize(first);
    std::size_t deepest = 0;
    for (std::size_t i = 1; i < all.size(); ++i) {
        if (all[i].depth > all[deepest].depth) deepest = i;
    }
    std::vector<float> nearest(all.size(), std::numeric_limits<float>::max());
    std::vector<bool> taken(all.size(), false);
    std::size_t pick = deepest;
    for (std::size_t k = 0; k < cap; ++k) {
        taken[pick] = true;
        list.push_back(all[pick]);
        std::size_t next = pick;
        float far = -1.0f;
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (taken[i]) continue;
            nearest[i] = std::min(nearest[i], glm::length(all[i].p - all[pick].p));
            if (nearest[i] > far) {
                far = nearest[i];
                next = i;
            }
        }
        if (next == pick) break;
        pick = next;
    }
}

class World {
public:
    World(std::vector<Body> bodies, const Bvh* statics, const DropSettings& settings)
        : bodies_(std::move(bodies)), statics_(statics), settings_(settings) {
        float low = settings.ground ? 0.0f : std::numeric_limits<float>::max();
        if (statics_ != nullptr && statics_->triangle_count() > 0) low = std::min(low, statics_->min().z);
        for (Body& b : bodies_) {
            place(b);
            low = std::min(low, b.lo.z);
        }
        floor_ = low - 50.0f;
    }

    // One step; false once everything has stopped.
    bool step() {
        for (Body& b : bodies_) {
            if (!b.moving()) continue;
            b.v.z -= kGravity * kStep;
            b.v *= std::pow(1.0f - kLinearDamping, kStep);
            b.w *= std::pow(1.0f - kAngularDamping, kStep);
        }
        find_contacts();
        solve();
        bool any = false;
        for (Body& b : bodies_) {
            if (!b.moving()) continue;
            b.x += (b.v + b.push_v) * kStep;
            const glm::vec3 spin = b.w + b.push_w;
            b.q = glm::normalize(b.q + glm::quat(0.0f, spin.x, spin.y, spin.z) * b.q * (0.5f * kStep));
            b.push_v = b.push_w = glm::vec3(0.0f);
            place(b);
            if (b.x.z < floor_) {
                b.gone = true;
                b.v = b.w = glm::vec3(0.0f);
                continue;
            }
            const bool slow = glm::length(b.v) < kRestSpeed && glm::length(b.w) < kRestSpin;
            b.slow = slow ? b.slow + kStep : 0.0f;
            if (b.slow >= kRestTime) {
                b.asleep = true;
                b.v = b.w = glm::vec3(0.0f);
            }
            any = any || b.moving();
        }
        return any;
    }

    // Once everything has stopped: the small overlaps resting contacts keep are pushed apart until
    // touching things are a fraction of a millimeter apart, so their faces do not show through each
    // other. Moves positions only.
    void separate() {
        std::vector<bool> asleep;
        for (Body& b : bodies_) {
            asleep.push_back(b.asleep);
            b.asleep = false;
            b.v = b.w = b.push_v = b.push_w = glm::vec3(0.0f);
        }
        for (int round = 0; round < 40; ++round) {
            find_contacts();
            float worst = 0.0f;
            for (Contact& c : contacts_) {
                c.ra = c.p - bodies_[static_cast<std::size_t>(c.a)].x;
                c.rb = c.b >= 0 ? c.p - bodies_[static_cast<std::size_t>(c.b)].x : glm::vec3(0.0f);
                c.mass_n = effective_mass(c, c.n);
                c.push = std::max(c.depth + kGap, 0.0f) * 0.5f / kStep;
                c.jp = 0.0f;
                worst = std::max(worst, c.depth + kGap);
            }
            if (worst < 0.00005f) break;
            for (int pass = 0; pass < kIterations; ++pass) {
                for (Contact& c : contacts_) {
                    if (c.push <= 0.0f) continue;
                    const float pv = glm::dot(c.n, push_velocity(c.a, c.ra) - push_velocity(c.b, c.rb));
                    const float jp = std::max(c.jp + (c.push - pv) * c.mass_n, 0.0f);
                    apply_push(c, c.n * (jp - c.jp));
                    c.jp = jp;
                }
            }
            for (Body& b : bodies_) {
                if (b.gone) continue;
                b.x += b.push_v * kStep;
                b.q = glm::normalize(b.q + glm::quat(0.0f, b.push_w.x, b.push_w.y, b.push_w.z) * b.q * (0.5f * kStep));
                b.push_v = b.push_w = glm::vec3(0.0f);
                place(b);
            }
        }
        contacts_.clear();
        for (std::size_t i = 0; i < bodies_.size(); ++i) bodies_[i].asleep = asleep[i];
    }

    const std::vector<Body>& bodies() const { return bodies_; }

private:
    float margin(const Body& b) const { return 0.002f + glm::length(b.v) * kStep * 1.5f + glm::length(b.w) * b.radius * kStep; }

    void wake(Body& b) {
        if (!b.asleep) return;
        b.asleep = false;
        b.slow = 0.0f;
    }

    void find_contacts() {
        previous_.clear();
        for (const Contact& c : contacts_) previous_.emplace(c.key, std::array<float, 3>{c.jn, c.jt1, c.jt2});
        contacts_.clear();

        // Pairs of bodies whose boxes meet: sweep along x.
        std::vector<std::uint32_t> order(bodies_.size());
        std::iota(order.begin(), order.end(), 0u);
        std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return bodies_[a].lo.x < bodies_[b].lo.x; });
        for (std::size_t i = 0; i < order.size(); ++i) {
            Body& a = bodies_[order[i]];
            if (a.gone) continue;
            const float ma = margin(a);
            for (std::size_t j = i + 1; j < order.size(); ++j) {
                Body& b = bodies_[order[j]];
                if (b.lo.x > a.hi.x + ma + margin(b)) break;
                if (b.gone || (!a.moving() && !b.moving())) continue;
                const float m = ma + margin(b);
                if (b.lo.y > a.hi.y + m || a.lo.y > b.hi.y + m || b.lo.z > a.hi.z + m || a.lo.z > b.hi.z + m) continue;
                // Something moving fast enough wakes what it runs into.
                for (auto [mover, sleeper] : {std::pair{&a, &b}, std::pair{&b, &a}}) {
                    if (mover->moving() && sleeper->asleep && glm::length(mover->v) + glm::length(mover->w) * mover->radius > 0.3f) wake(*sleeper);
                }
                pair_contacts(static_cast<int>(order[i]), static_cast<int>(order[j]), m);
            }
        }
        for (std::size_t i = 0; i < bodies_.size(); ++i) {
            if (bodies_[i].moving()) static_contacts(static_cast<int>(i));
        }
        for (Contact& c : contacts_) {
            if (const auto it = previous_.find(c.key); it != previous_.end()) {
                c.jn = it->second[0];
                c.jt1 = it->second[1];
                c.jt2 = it->second[2];
            }
        }
    }

    void pair_contacts(int ia, int ib, float m) {
        const std::size_t first = contacts_.size();
        Body& a = bodies_[static_cast<std::size_t>(ia)];
        Body& b = bodies_[static_cast<std::size_t>(ib)];
        // Corners of each inside (or just short of) the other; when none are, edges that pass through
        // it (two boxes crossed edge to edge).
        for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1 && contacts_.size() > first) break;
        for (int side = 0; side < 2; ++side) {
            Body& from = side == 0 ? a : b;
            Body& into = side == 0 ? b : a;
            const float sign = side == 0 ? 1.0f : -1.0f;  // contact normals push a away from b
            if (pass == 0) from.outside.assign(from.corners.size(), 1.0f);
            for (std::size_t i = 0; pass == 0 && i < from.corners.size(); ++i) {
                const glm::vec3& p = from.corners[i];
                if (glm::any(glm::lessThan(p, into.lo - m)) || glm::any(glm::greaterThan(p, into.hi + m))) continue;
                const auto [s, face] = outside(into, p, m);
                from.outside[i] = s;
                if (s >= m) continue;
                Contact c;
                c.a = ia;
                c.b = ib;
                c.p = p;
                c.n = sign * glm::vec3(into.faces[face]);
                c.depth = -s;
                c.key = contact_key(static_cast<std::uint64_t>(ia), static_cast<std::uint64_t>(ib), static_cast<std::uint64_t>(side), i);
                contacts_.push_back(c);
            }
            for (std::size_t e = 0; pass == 1 && e < from.edges.size(); ++e) {
                const auto [i, j] = from.edges[e];
                if (from.outside[i] <= 0.0f || from.outside[j] <= 0.0f) continue;  // a corner is in: that contact covers it
                const glm::vec3 p0 = from.corners[i], p1 = from.corners[j];
                if (glm::any(glm::lessThan(glm::max(p0, p1), into.lo)) || glm::any(glm::greaterThan(glm::min(p0, p1), into.hi))) continue;
                float t0 = 0.0f, t1 = 0.0f;
                if (!clip_inside(into, p0, p1, t0, t1)) continue;
                const glm::vec3 mid = p0 + (p1 - p0) * (0.5f * (t0 + t1));
                const auto [s, face] = outside(into, mid);
                Contact c;
                c.a = ia;
                c.b = ib;
                c.p = mid;
                c.n = sign * glm::vec3(into.faces[face]);
                c.depth = -s;
                c.key = contact_key(static_cast<std::uint64_t>(ia), static_cast<std::uint64_t>(ib), 2u + static_cast<std::uint64_t>(side), e);
                contacts_.push_back(c);
            }
        }
        }
        reduce(contacts_, first, kMaxPairContacts);
    }

    void static_contacts(int ia) {
        const std::size_t first = contacts_.size();
        Body& a = bodies_[static_cast<std::size_t>(ia)];
        const float m = margin(a);
        const float reach = std::max(0.25f * a.radius, glm::length(a.v) * kStep * 2.0f);  // how deep a corner may be and still be pushed back out
        const std::uint64_t ground_id = 0xFFFFFFFFull;
        if (settings_.ground && a.lo.z < m) {
            for (std::size_t i = 0; i < a.corners.size(); ++i) {
                if (a.corners[i].z >= m) continue;
                Contact c;
                c.a = ia;
                c.p = a.corners[i];
                c.n = {0, 0, 1};
                c.depth = -a.corners[i].z;
                c.key = contact_key(static_cast<std::uint64_t>(ia), ground_id, 0, i);
                contacts_.push_back(c);
            }
        }
        if (statics_ != nullptr && statics_->triangle_count() > 0) {
            triangles_.clear();
            statics_->overlapping(a.lo - m, a.hi + m, triangles_);
            for (const std::uint32_t t : triangles_) {
                const glm::vec3* v = statics_->corners(t);
                glm::vec3 n = glm::cross(v[1] - v[0], v[2] - v[0]);
                const float area2 = glm::length(n);
                if (!(area2 > 1e-12f)) continue;
                n /= area2;
                if (glm::dot(n, a.x - v[0]) <= 0.0f) continue;  // a is behind it: that side is not this one's
                // Corners of a just above or below the triangle.
                for (std::size_t i = 0; i < a.corners.size(); ++i) {
                    const glm::vec3& p = a.corners[i];
                    const float s = glm::dot(n, p - v[0]);
                    if (s >= m || s < -reach) continue;
                    // Within the triangle, seen along its normal?
                    const glm::vec3 q = p - n * s;
                    const float tolerance = -1e-5f * area2;
                    if (glm::dot(glm::cross(v[1] - v[0], q - v[0]), n) < tolerance) continue;
                    if (glm::dot(glm::cross(v[2] - v[1], q - v[1]), n) < tolerance) continue;
                    if (glm::dot(glm::cross(v[0] - v[2], q - v[2]), n) < tolerance) continue;
                    Contact c;
                    c.a = ia;
                    c.p = p;
                    c.n = n;
                    c.depth = -s;
                    c.key = contact_key(static_cast<std::uint64_t>(ia), t, 0, i);
                    contacts_.push_back(c);
                }
                // Triangle corners inside a, and triangle edges through it (a rail across a plank).
                float out[3];
                for (int k = 0; k < 3; ++k) {
                    out[k] = outside(a, v[k], 0.0f).first;
                    if (out[k] >= 0.0f) continue;
                    Contact c;
                    c.a = ia;
                    c.p = v[k];
                    c.n = n;
                    c.depth = depth_along(a, v[k], n, reach);
                    c.key = contact_key(static_cast<std::uint64_t>(ia), t, 1, static_cast<std::uint64_t>(k));
                    contacts_.push_back(c);
                }
                for (int k = 0; k < 3; ++k) {
                    if (out[k] < 0.0f || out[(k + 1) % 3] < 0.0f) continue;
                    float t0 = 0.0f, t1 = 0.0f;
                    if (!clip_inside(a, v[k], v[(k + 1) % 3], t0, t1)) continue;
                    const glm::vec3 mid = v[k] + (v[(k + 1) % 3] - v[k]) * (0.5f * (t0 + t1));
                    Contact c;
                    c.a = ia;
                    c.p = mid;
                    c.n = n;
                    c.depth = depth_along(a, mid, n, reach);
                    c.key = contact_key(static_cast<std::uint64_t>(ia), t, 2, static_cast<std::uint64_t>(k));
                    contacts_.push_back(c);
                }
            }
        }
        reduce(contacts_, first, kMaxStaticContacts);
    }

    // Velocity of body i at offset r, or zero for something that stays put.
    glm::vec3 velocity(int i, const glm::vec3& r) const {
        if (i < 0) return glm::vec3(0.0f);
        const Body& b = bodies_[static_cast<std::size_t>(i)];
        return b.v + glm::cross(b.w, r);
    }

    glm::vec3 push_velocity(int i, const glm::vec3& r) const {
        if (i < 0) return glm::vec3(0.0f);
        const Body& b = bodies_[static_cast<std::size_t>(i)];
        return b.push_v + glm::cross(b.push_w, r);
    }

    bool dynamic(int i) const { return i >= 0 && bodies_[static_cast<std::size_t>(i)].moving(); }

    float effective_mass(const Contact& c, const glm::vec3& d) const {
        float k = 0.0f;
        for (auto [i, r] : {std::pair{c.a, c.ra}, std::pair{c.b, c.rb}}) {
            if (!dynamic(i)) continue;
            const Body& b = bodies_[static_cast<std::size_t>(i)];
            k += b.inv_mass + glm::dot(d, glm::cross(b.inv_inertia * glm::cross(r, d), r));
        }
        return k > 0.0f ? 1.0f / k : 0.0f;
    }

    void apply(const Contact& c, const glm::vec3& impulse) {
        if (dynamic(c.a)) {
            Body& a = bodies_[static_cast<std::size_t>(c.a)];
            a.v += impulse * a.inv_mass;
            a.w += a.inv_inertia * glm::cross(c.ra, impulse);
        }
        if (dynamic(c.b)) {
            Body& b = bodies_[static_cast<std::size_t>(c.b)];
            b.v -= impulse * b.inv_mass;
            b.w -= b.inv_inertia * glm::cross(c.rb, impulse);
        }
    }

    void apply_push(const Contact& c, const glm::vec3& impulse) {
        if (dynamic(c.a)) {
            Body& a = bodies_[static_cast<std::size_t>(c.a)];
            a.push_v += impulse * a.inv_mass;
            a.push_w += a.inv_inertia * glm::cross(c.ra, impulse);
        }
        if (dynamic(c.b)) {
            Body& b = bodies_[static_cast<std::size_t>(c.b)];
            b.push_v -= impulse * b.inv_mass;
            b.push_w -= b.inv_inertia * glm::cross(c.rb, impulse);
        }
    }

    void solve() {
        for (Contact& c : contacts_) {
            c.ra = c.p - bodies_[static_cast<std::size_t>(c.a)].x;
            c.rb = c.b >= 0 ? c.p - bodies_[static_cast<std::size_t>(c.b)].x : glm::vec3(0.0f);
            c.t1 = std::abs(c.n.x) < 0.57f ? glm::normalize(glm::cross(c.n, glm::vec3(1, 0, 0))) : glm::normalize(glm::cross(c.n, glm::vec3(0, 1, 0)));
            c.t2 = glm::cross(c.n, c.t1);
            c.mass_n = effective_mass(c, c.n);
            c.mass_t1 = effective_mass(c, c.t1);
            c.mass_t2 = effective_mass(c, c.t2);
            const float vn = glm::dot(c.n, velocity(c.a, c.ra) - velocity(c.b, c.rb));
            // A gap may close this step, but no further; bouncing keeps part of a fast approach.
            c.target = c.depth < 0.0f ? c.depth / kStep : 0.0f;
            if (settings_.bounce > 0.0f && vn < -1.0f) c.target = std::max(c.target, -settings_.bounce * vn);
            c.push = c.depth > kSlop ? std::min(kPushFactor * (c.depth - kSlop) / kStep, kMaxPush) : 0.0f;
            c.jp = 0.0f;
            apply(c, c.n * c.jn + c.t1 * c.jt1 + c.t2 * c.jt2);
        }
        const float mu = settings_.friction;
        for (int pass = 0; pass < kIterations; ++pass) {
            for (Contact& c : contacts_) {
                const glm::vec3 dv = velocity(c.a, c.ra) - velocity(c.b, c.rb);
                // Friction, within the cone the normal impulse allows.
                const float limit = mu * c.jn;
                float j1 = c.jt1 - glm::dot(c.t1, dv) * c.mass_t1;
                float j2 = c.jt2 - glm::dot(c.t2, dv) * c.mass_t2;
                // A round cone, not a square one: the same grip sliding in any direction.
                const float sideways = std::sqrt(j1 * j1 + j2 * j2);
                if (sideways > limit) {
                    const float keep = sideways > 0.0f ? limit / sideways : 0.0f;
                    j1 *= keep;
                    j2 *= keep;
                }
                apply(c, c.t1 * (j1 - c.jt1) + c.t2 * (j2 - c.jt2));
                c.jt1 = j1;
                c.jt2 = j2;
                const float vn = glm::dot(c.n, velocity(c.a, c.ra) - velocity(c.b, c.rb));
                const float jn = std::max(c.jn + (c.target - vn) * c.mass_n, 0.0f);
                apply(c, c.n * (jn - c.jn));
                c.jn = jn;
                if (c.push > 0.0f) {
                    const float pv = glm::dot(c.n, push_velocity(c.a, c.ra) - push_velocity(c.b, c.rb));
                    const float jp = std::max(c.jp + (c.push - pv) * c.mass_n, 0.0f);
                    apply_push(c, c.n * (jp - c.jp));
                    c.jp = jp;
                }
            }
        }
        for (Body& b : bodies_) {
            if (!b.moving()) continue;
            const float speed = glm::length(b.v);
            if (speed > 60.0f) b.v *= 60.0f / speed;
            const float spin = glm::length(b.w);
            if (spin > 100.0f) b.w *= 100.0f / spin;
        }
    }

    std::vector<Body> bodies_;
    const Bvh* statics_;
    DropSettings settings_;
    float floor_ = 0.0f;
    std::vector<Contact> contacts_;
    std::unordered_map<std::uint64_t, std::array<float, 3>> previous_;
    std::vector<std::uint32_t> triangles_;
};

glm::mat4 motion_of(const Body& b) {
    return glm::translate(glm::mat4(1.0f), b.x) * glm::mat4_cast(b.q) * glm::translate(glm::mat4(1.0f), -b.start);
}

}  // namespace

DropResult simulate_drop(const std::vector<std::vector<glm::vec3>>& bodies, const Bvh* statics, const DropSettings& settings) {
    std::vector<Body> made;
    made.reserve(bodies.size());
    for (std::size_t i = 0; i < bodies.size(); ++i) made.push_back(make_body(bodies[i], i));
    World world(std::move(made), statics, settings);

    DropResult result;
    const bool record = settings.record_rate > 0.0f;
    if (record) result.frames.resize(bodies.size());
    const auto take_frame = [&](float time) {
        result.frame_times.push_back(time);
        for (std::size_t i = 0; i < world.bodies().size(); ++i) result.frames[i].push_back(motion_of(world.bodies()[i]));
    };
    if (record) take_frame(0.0f);
    const long steps = static_cast<long>(std::ceil(settings.max_time / kStep));
    long frame = 1;
    long done = 0;
    bool moving = !bodies.empty();
    while (moving && done < steps) {
        moving = world.step();
        ++done;
        const float time = static_cast<float>(done) * kStep;
        if (record && time + 1e-6f >= static_cast<float>(frame) / settings.record_rate) {
            take_frame(static_cast<float>(frame) / settings.record_rate);
            ++frame;
        }
    }
    result.time = static_cast<float>(done) * kStep;
    world.separate();
    if (record) {
        if (result.frame_times.back() < result.time - 1e-4f) {
            take_frame(result.time);
        } else {
            for (std::size_t i = 0; i < world.bodies().size(); ++i) result.frames[i].back() = motion_of(world.bodies()[i]);
        }
    }
    for (const Body& b : world.bodies()) {
        result.motion.push_back(motion_of(b));
        result.settled.push_back(b.asleep);
        result.fell_away.push_back(b.gone);
    }
    return result;
}

}  // namespace shapeword::ops
