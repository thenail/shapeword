#include "shapeword/ops/physics.hpp"
#include "shapeword/core/job.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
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
constexpr float kMovingRate = 60.0f;  // poses a second of what moves
constexpr long kStepsPerPose = 4;     // steps from one pose to the next (240 / 60)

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

// One convex piece of a body, in the body's frame.
struct Shape {
    int owner = 0;                  // the body it belongs to
    std::vector<glm::vec3> local;   // corners, from the body's center of mass, in the starting orientation
    std::vector<glm::vec4> planes;  // faces: outward normal and offset (inside: dot(n, p) <= w)
    std::vector<std::array<std::uint32_t, 2>> edges;
    glm::vec3 middle_local{0.0f};   // a point inside it (the center, for a ball)
    float round = 0.0f;             // above 0: a ball of this radius, which rolls on a true sphere
    // This step, in the world.
    std::vector<glm::vec3> corners;
    std::vector<glm::vec4> faces;
    glm::vec3 middle{0.0f};
    glm::vec3 lo{0.0f}, hi{0.0f};
    std::vector<float> outside;  // per corner: how far outside the other shape of the pair (scratch)
};

struct Body {
    std::vector<int> shapes;
    glm::vec3 start{0.0f};  // center of mass at the start
    glm::vec3 x{0.0f};
    glm::quat q{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 v{0.0f}, w{0.0f};
    glm::vec3 push_v{0.0f}, push_w{0.0f};  // split-impulse velocities: undo overlaps without adding speed
    float inv_mass = 0.0f;
    glm::mat3 inv_inertia_local{0.0f};
    glm::mat3 inv_inertia{0.0f};  // in the world, this step
    float radius = 0.0f;
    float friction = 0.5f;
    float rolling = 0.05f;
    float bounce = 0.0f;
    bool asleep = false;
    bool gone = false;
    float slow = 0.0f;
    glm::vec3 lo{0.0f}, hi{0.0f};

    bool moving() const { return !asleep && !gone; }
};

void place(Body& b, std::vector<Shape>& shapes) {
    const glm::mat3 r = glm::mat3_cast(b.q);
    b.lo = glm::vec3(std::numeric_limits<float>::max());
    b.hi = -b.lo;
    for (const int index : b.shapes) {
        Shape& s = shapes[static_cast<std::size_t>(index)];
        s.corners.resize(s.local.size());
        s.lo = glm::vec3(std::numeric_limits<float>::max());
        s.hi = -s.lo;
        for (std::size_t i = 0; i < s.local.size(); ++i) {
            s.corners[i] = r * s.local[i] + b.x;
            s.lo = glm::min(s.lo, s.corners[i]);
            s.hi = glm::max(s.hi, s.corners[i]);
        }
        s.faces.resize(s.planes.size());
        for (std::size_t i = 0; i < s.planes.size(); ++i) {
            const glm::vec3 n = r * glm::vec3(s.planes[i]);
            s.faces[i] = glm::vec4(n, s.planes[i].w + glm::dot(n, b.x));
        }
        s.middle = r * s.middle_local + b.x;
        if (s.round > 0.0f) {
            s.lo = glm::min(s.lo, s.middle - s.round);
            s.hi = glm::max(s.hi, s.middle + s.round);
        }
        b.lo = glm::min(b.lo, s.lo);
        b.hi = glm::max(b.hi, s.hi);
    }
    b.inv_inertia = r * b.inv_inertia_local * glm::transpose(r);
}

// The hull of one piece. Flat pieces (a sheet, a sign) get a thin thickness so they have an inside.
ConvexHull piece_hull(const std::vector<glm::vec3>& points) {
    ConvexHull hull = convex_hull(points, 64);
    if (!hull.triangles.empty() || points.size() < 3) return hull;
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
    for (const glm::vec3& p : points) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    const glm::vec3 size = hi - lo;
    // The plane through three spread points.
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
        hull = convex_hull(thick, 64);
    }
    return hull;
}

// A piece whose corners all lie on one sphere, closely enough that its faces nearly touch that
// sphere (a ball, not a die or a cube), collides as that sphere: it rolls smoothly instead of
// tipping from facet to facet, and spinning in place it touches at one point.
void mark_round(Shape& s) {
    if (s.local.size() < 24) return;
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
    for (const glm::vec3& p : s.local) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    const glm::vec3 center = 0.5f * (lo + hi);
    float nearest = std::numeric_limits<float>::max(), farthest = 0.0f;
    for (const glm::vec3& p : s.local) {
        const float d = glm::length(p - center);
        nearest = std::min(nearest, d);
        farthest = std::max(farthest, d);
    }
    if (!(farthest > 0.0f) || nearest < 0.98f * farthest) return;
    for (const glm::vec4& plane : s.planes) {
        if (plane.w - glm::dot(glm::vec3(plane), center) < 0.9f * farthest) return;
    }
    s.middle_local = center;
    s.round = farthest;
}

// The point of a convex shape nearest p, and how far p is outside it (negative: inside, the
// nearest face then).
std::pair<glm::vec3, float> nearest_on(const Shape& shape, const glm::vec3& p) {
    float best = -std::numeric_limits<float>::max();
    std::size_t face = 0;
    for (std::size_t k = 0; k < shape.faces.size(); ++k) {
        const float s = glm::dot(glm::vec3(shape.faces[k]), p) - shape.faces[k].w;
        if (s > best) {
            best = s;
            face = k;
        }
    }
    const glm::vec3 on_face = p - glm::vec3(shape.faces[face]) * best;
    if (best <= 0.0f) return {on_face, best};
    bool inside = true;
    for (const glm::vec4& f : shape.faces) {
        if (glm::dot(glm::vec3(f), on_face) - f.w > 1e-5f + 1e-4f * best) {
            inside = false;
            break;
        }
    }
    if (inside) return {on_face, best};
    // Nearest to an edge or a corner.
    glm::vec3 nearest = shape.corners.front();
    float distance = glm::length(p - nearest);
    for (const auto& [i, j] : shape.edges) {
        const glm::vec3 a = shape.corners[i], d = shape.corners[j] - a;
        const float len2 = glm::dot(d, d);
        const float t = len2 > 0.0f ? std::clamp(glm::dot(p - a, d) / len2, 0.0f, 1.0f) : 0.0f;
        const glm::vec3 q = a + d * t;
        const float dq = glm::length(p - q);
        if (dq < distance) {
            distance = dq;
            nearest = q;
        }
    }
    for (const glm::vec3& c : shape.corners) {
        const float dq = glm::length(p - c);
        if (dq < distance) {
            distance = dq;
            nearest = c;
        }
    }
    return {nearest, distance};
}

// The point of triangle v nearest p.
glm::vec3 nearest_on_triangle(const glm::vec3* v, const glm::vec3& p) {
    const glm::vec3 ab = v[1] - v[0], ac = v[2] - v[0], ap = p - v[0];
    const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return v[0];
    const glm::vec3 bp = p - v[1];
    const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return v[1];
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return v[0] + ab * (d1 / (d1 - d3));
    const glm::vec3 cp = p - v[2];
    const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return v[2];
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return v[0] + ac * (d2 / (d2 - d6));
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) return v[1] + (v[2] - v[1]) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const float denom = 1.0f / (va + vb + vc);
    return v[0] + ab * (vb * denom) + ac * (vc * denom);
}

// Builds a body from the world points of its pieces, appending its shapes. Mass, center of mass
// and inertia are those of the pieces' hulls together, at the body's density.
// The velocity of a moving triangle at a point near it: its corners' velocities, weighted by
// where the point lies over the triangle (clamped to it).
glm::vec3 surface_velocity(const glm::vec3* v, const glm::vec3* velocities, const glm::vec3& p) {
    const glm::vec3 e0 = v[1] - v[0], e1 = v[2] - v[0], d = p - v[0];
    const float d00 = glm::dot(e0, e0), d01 = glm::dot(e0, e1), d11 = glm::dot(e1, e1);
    const float denom = d00 * d11 - d01 * d01;
    if (!(std::abs(denom) > 1e-20f)) return (velocities[0] + velocities[1] + velocities[2]) / 3.0f;
    const float d20 = glm::dot(d, e0), d21 = glm::dot(d, e1);
    float b1 = std::clamp((d11 * d20 - d01 * d21) / denom, 0.0f, 1.0f);
    float b2 = std::clamp((d00 * d21 - d01 * d20) / denom, 0.0f, 1.0f);
    if (b1 + b2 > 1.0f) {
        const float total = b1 + b2;
        b1 /= total;
        b2 /= total;
    }
    return velocities[0] * (1.0f - b1 - b2) + velocities[1] * b1 + velocities[2] * b2;
}

Body make_body(const DropBody& input, std::size_t index, std::vector<Shape>& shapes) {
    std::vector<ConvexHull> hulls;
    for (const std::vector<glm::vec3>& piece : input.pieces) {
        ConvexHull hull = piece_hull(piece);
        if (!hull.triangles.empty()) hulls.push_back(std::move(hull));
    }
    if (hulls.empty()) throw std::invalid_argument("body " + std::to_string(index) + " has no volume (it is a line or a point)");

    // Volume, center of mass and inertia, from tetrahedra between a point and each face.
    glm::vec3 origin(0.0f);
    std::size_t count = 0;
    for (const ConvexHull& hull : hulls) {
        for (const glm::vec3& p : hull.points) origin += p;
        count += hull.points.size();
    }
    origin /= static_cast<float>(count);
    double volume = 0.0;
    glm::dvec3 moment(0.0);
    glm::dmat3 covariance(0.0);
    const glm::dmat3 canonical(2.0 / 120, 1.0 / 120, 1.0 / 120, 1.0 / 120, 2.0 / 120, 1.0 / 120, 1.0 / 120, 1.0 / 120, 2.0 / 120);
    for (const ConvexHull& hull : hulls) {
        for (const auto& t : hull.triangles) {
            const glm::dvec3 a(hull.points[t[0]] - origin), b(hull.points[t[1]] - origin), c(hull.points[t[2]] - origin);
            const glm::dmat3 m(a, b, c);
            const double det = glm::determinant(m);
            volume += det / 6.0;
            moment += det / 6.0 * (a + b + c) / 4.0;
            covariance += det * (m * canonical * glm::transpose(m));
        }
    }
    if (!(volume > 1e-18)) throw std::invalid_argument("body " + std::to_string(index) + " has no volume");
    const glm::dvec3 center = moment / volume;
    covariance -= volume * glm::outerProduct(center, center);
    const double trace = covariance[0][0] + covariance[1][1] + covariance[2][2];
    const glm::dmat3 inertia = glm::dmat3(trace) - covariance;
    const double density = std::max(static_cast<double>(input.density), 1e-6);

    Body body;
    body.start = origin + glm::vec3(center);
    body.x = body.start;
    body.inv_mass = static_cast<float>(1.0 / (volume * density));
    body.inv_inertia_local = glm::mat3(glm::inverse(inertia * density));
    body.friction = input.friction;
    body.bounce = input.bounce;
    body.rolling = input.rolling;
    body.v = input.velocity;
    body.w = input.spin;
    for (const ConvexHull& hull : hulls) {
        Shape s;
        s.owner = -1;  // set by the caller
        for (const glm::vec3& p : hull.points) {
            s.local.push_back(p - body.start);
            s.middle_local += s.local.back();
            body.radius = std::max(body.radius, glm::length(s.local.back()));
        }
        s.middle_local /= static_cast<float>(s.local.size());
        float size = 0.0f;
        for (const glm::vec3& p : s.local) size = std::max(size, glm::length(p - s.middle_local));
        // Faces, without repeating the planes of coplanar triangles, and the edges between faces.
        std::map<std::pair<std::uint32_t, std::uint32_t>, glm::vec3> edge_normal;
        for (const auto& t : hull.triangles) {
            const glm::vec3 n = glm::normalize(glm::cross(s.local[t[1]] - s.local[t[0]], s.local[t[2]] - s.local[t[0]]));
            const float w = glm::dot(n, s.local[t[0]]);
            const bool repeated = std::any_of(s.planes.begin(), s.planes.end(), [&](const glm::vec4& pl) {
                return glm::dot(glm::vec3(pl), n) > 0.99999f && std::abs(pl.w - w) < size * 1e-5f;
            });
            if (!repeated) s.planes.emplace_back(n, w);
            for (int k = 0; k < 3; ++k) {
                const std::uint32_t a = t[k], b = t[(k + 1) % 3];
                const auto key = std::minmax(a, b);
                const auto it = edge_normal.find(key);
                if (it == edge_normal.end()) {
                    edge_normal.emplace(key, n);
                } else if (glm::dot(it->second, n) < 0.9999f) {
                    s.edges.push_back({key.first, key.second});
                }
            }
        }
        mark_round(s);
        body.shapes.push_back(static_cast<int>(shapes.size()));
        shapes.push_back(std::move(s));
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
    float mu = 0.5f;      // friction between the two
    float bounce = 0.0f;  // restitution between the two
    float rolling = 0.0f; // rolling resistance between the two
    glm::vec3 jr{0.0f};   // the turning impulse it has resisted with this step
    glm::vec3 ra{0.0f}, rb{0.0f}, t1{0.0f}, t2{0.0f};
    float mass_n = 0.0f, mass_t1 = 0.0f, mass_t2 = 0.0f;
    float target = 0.0f;  // the normal speed to reach
    float push = 0.0f;    // the separating speed for the split impulse
    float jn = 0.0f, jt1 = 0.0f, jt2 = 0.0f, jp = 0.0f;
    glm::vec3 surface_v{0.0f};  // with b = -1: how fast what it touches moves there (zero for what stays put)
};

std::uint64_t contact_key(std::uint64_t a, std::uint64_t b, std::uint64_t kind, std::uint64_t feature) {
    std::uint64_t h = a * 0x9E3779B97F4A7C15ull;
    h ^= (b + 0x632BE59BD9B4E019ull) + (h << 6) + (h >> 2);
    h ^= (kind * 0x85EBCA77C2B2AE63ull) + (h << 6) + (h >> 2);
    h ^= (feature + 0x27D4EB2F165667C5ull) + (h << 6) + (h >> 2);
    return h;
}

// How far a point is outside the shape (negative: inside), and the face that says so.
std::pair<float, std::size_t> outside(const Shape& shape, const glm::vec3& p, float stop = std::numeric_limits<float>::max()) {
    float best = -std::numeric_limits<float>::max();
    std::size_t face = 0;
    for (std::size_t k = 0; k < shape.faces.size(); ++k) {
        const float s = glm::dot(glm::vec3(shape.faces[k]), p) - shape.faces[k].w;
        if (s > best) {
            best = s;
            face = k;
            if (best > stop) break;
        }
    }
    return {best, face};
}

// The part of segment p0-p1 inside the shape, as fractions along it; empty when it misses.
bool clip_inside(const Shape& shape, const glm::vec3& p0, const glm::vec3& p1, float& t0, float& t1) {
    t0 = 0.0f;
    t1 = 1.0f;
    for (const glm::vec4& f : shape.faces) {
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

// How far `shape` must move along `n` for point p (inside it) to come out.
float depth_along(const Shape& shape, const glm::vec3& p, const glm::vec3& n, float cap) {
    float best = cap;
    for (const glm::vec4& f : shape.faces) {
        const float toward = -glm::dot(glm::vec3(f), n);  // p moves along -n relative to the shape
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
    World(std::vector<Body> bodies, std::vector<Shape> shapes, const Bvh* statics, const DropSettings& settings, const MovingSurface* moving)
        : bodies_(std::move(bodies)), shapes_(std::move(shapes)), statics_(statics), settings_(settings) {
        float low = settings.ground ? 0.0f : std::numeric_limits<float>::max();
        if (statics_ != nullptr && statics_->triangle_count() > 0) low = std::min(low, statics_->min().z);
        if (moving != nullptr && moving->triangle_count > 0 && moving->corners_at) {
            moving_ = moving;
            moving_->corners_at(0.0f, frame_to_);
            if (frame_to_.size() != 3 * moving_->triangle_count) throw std::invalid_argument("the moving surface has the wrong number of corners");
            for (const glm::vec3& c : frame_to_) low = std::min(low, c.z);
        }
        for (Body& b : bodies_) {
            place(b, shapes_);
            low = std::min(low, b.lo.z);
        }
        floor_ = low - 50.0f;
    }

    // Whether what moves by itself has not come to its end yet.
    bool still_driven() const { return moving_ != nullptr && !ended_; }

    // One step; false once everything has stopped.
    bool step() {
        if (moving_ != nullptr) advance_moving();
        for (Body& b : bodies_) {
            if (!b.moving()) continue;
            b.v.z -= kGravity * kStep;
            b.v *= std::pow(1.0f - kLinearDamping, kStep);
            b.w *= std::pow(1.0f - kAngularDamping, kStep);
        }
        find_contacts();
        solve();
        for (Body& b : bodies_) {
            if (!b.moving()) continue;
            b.x += (b.v + b.push_v) * kStep;
            const glm::vec3 spin = b.w + b.push_w;
            b.q = glm::normalize(b.q + glm::quat(0.0f, spin.x, spin.y, spin.z) * b.q * (0.5f * kStep));
            b.push_v = b.push_w = glm::vec3(0.0f);
            place(b, shapes_);
            if (b.x.z < floor_) {
                b.gone = true;
                b.v = b.w = glm::vec3(0.0f);
                continue;
            }
            const bool slow = glm::length(b.v) < kRestSpeed && glm::length(b.w) < kRestSpin;
            b.slow = slow ? b.slow + kStep : 0.0f;
        }
        // A thing that has been still long enough sleeps (and a knock wakes it again), whatever the
        // things it touches do, so a ball still rolling at the edge of a pile does not keep the whole
        // pile awake. Things that touch are also put to sleep together once all of them are still.
        std::vector<int> island(bodies_.size());
        std::iota(island.begin(), island.end(), 0);
        const auto root = [&](int i) {
            while (island[static_cast<std::size_t>(i)] != i) i = island[static_cast<std::size_t>(i)] = island[static_cast<std::size_t>(island[static_cast<std::size_t>(i)])];
            return i;
        };
        for (const Contact& c : contacts_) {
            if (c.b < 0 || !dynamic(c.a) || !dynamic(c.b)) continue;
            island[static_cast<std::size_t>(root(c.a))] = root(c.b);
        }
        std::vector<float> stillest(bodies_.size(), std::numeric_limits<float>::max());
        for (std::size_t i = 0; i < bodies_.size(); ++i) {
            if (bodies_[i].moving()) stillest[static_cast<std::size_t>(root(static_cast<int>(i)))] = std::min(stillest[static_cast<std::size_t>(root(static_cast<int>(i)))], bodies_[i].slow);
        }
        bool any = false;
        for (std::size_t i = 0; i < bodies_.size(); ++i) {
            Body& b = bodies_[i];
            if (!b.moving()) continue;
            if (stillest[static_cast<std::size_t>(root(static_cast<int>(i)))] >= kRestTime || b.slow >= kRestTime) {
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
                place(b, shapes_);
            }
        }
        contacts_.clear();
        for (std::size_t i = 0; i < bodies_.size(); ++i) bodies_[i].asleep = asleep[i];
    }

    const std::vector<Body>& bodies() const { return bodies_; }

private:
    float margin(const Body& b) const { return 0.002f + glm::length(b.v) * kStep * 1.5f + glm::length(b.w) * b.radius * kStep; }

    // What moves is posed kMovingRate times a second and goes straight from one pose to the next
    // over the steps between: each step it is where it is at the step's start, moving at that
    // frame's speed.
    void advance_moving() {
        const long sub = steps_ % kStepsPerPose;
        if (sub == 0 && !ended_) {
            ended_ = static_cast<float>(steps_ / kStepsPerPose) / kMovingRate >= moving_->ends_at;  // this pose is its last
            frame_from_.swap(frame_to_);
            moving_->corners_at(static_cast<float>(steps_ / kStepsPerPose + 1) / kMovingRate, frame_to_);
            if (frame_to_.size() != frame_from_.size()) frame_to_ = frame_from_;
            frame_travel_ = 0.0f;
            frame_speed_.resize(frame_from_.size() / 3);
            for (std::size_t t = 0; t < frame_speed_.size(); ++t) {
                float most = 0.0f;
                for (std::size_t k = 3 * t; k < 3 * t + 3; ++k) most = std::max(most, glm::length(frame_to_[k] - frame_from_[k]));
                frame_speed_[t] = most * kMovingRate;
                frame_travel_ = std::max(frame_travel_, most);
            }
            moving_bvh_.emplace(frame_from_);
        }
        along_ = static_cast<float>(sub) / static_cast<float>(kStepsPerPose);
        ++steps_;
    }

    // Triangle t of what moves, now, and its corners' velocities.
    void moving_triangle(std::uint32_t t, glm::vec3* corners, glm::vec3* velocities) const {
        for (std::size_t k = 0; k < 3; ++k) {
            const glm::vec3& a = frame_from_[3 * static_cast<std::size_t>(t) + k];
            const glm::vec3& b = frame_to_[3 * static_cast<std::size_t>(t) + k];
            corners[k] = a + (b - a) * along_;
            velocities[k] = (b - a) * kMovingRate;
        }
    }

    // Every triangle near the box that holds things up: what stays put (velocities null), then what
    // moves (with the extra reach it may come from this step). fn(corners, key, velocities, extra).
    template <class F>
    void each_holding_triangle(const glm::vec3& lo, const glm::vec3& hi, F&& fn) {
        if (statics_ != nullptr && statics_->triangle_count() > 0) {
            statics_->overlapping(lo, hi, triangles_);
            for (const std::uint32_t t : triangles_) fn(statics_->corners(t), static_cast<std::uint64_t>(t), static_cast<const glm::vec3*>(nullptr), 0.0f);
        }
        if (moving_ != nullptr && moving_bvh_) {
            moving_bvh_->overlapping(lo - glm::vec3(frame_travel_), hi + glm::vec3(frame_travel_), triangles_);
            glm::vec3 corners[3], velocities[3];
            for (const std::uint32_t t : triangles_) {
                moving_triangle(t, corners, velocities);
                fn(static_cast<const glm::vec3*>(corners), (1ull << 32) + t, static_cast<const glm::vec3*>(velocities), frame_speed_[t] * kStep * 1.5f);
            }
        }
    }

    // A sleeping thing that something moving reaches wakes up.
    void wake_by_moving() {
        if (moving_ == nullptr || !moving_bvh_) return;
        for (Body& b : bodies_) {
            if (!b.asleep) continue;
            moving_bvh_->overlapping(b.lo - glm::vec3(frame_travel_ + 0.01f), b.hi + glm::vec3(frame_travel_ + 0.01f), triangles_);
            for (const std::uint32_t t : triangles_) {
                if (frame_speed_[t] > 1e-4f) {
                    wake(b);
                    break;
                }
            }
        }
    }

    void wake(Body& b) {
        if (!b.asleep) return;
        b.asleep = false;
        b.slow = 0.0f;
    }

    Body& owner(const Shape& s) { return bodies_[static_cast<std::size_t>(s.owner)]; }

    void find_contacts() {
        previous_.clear();
        for (const Contact& c : contacts_) previous_.emplace(c.key, std::array<float, 3>{c.jn, c.jt1, c.jt2});
        contacts_.clear();

        // Pairs of shapes of different bodies whose boxes meet: sweep along x.
        std::vector<std::uint32_t> order(shapes_.size());
        std::iota(order.begin(), order.end(), 0u);
        std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return shapes_[a].lo.x < shapes_[b].lo.x; });
        for (std::size_t i = 0; i < order.size(); ++i) {
            const Shape& sa = shapes_[order[i]];
            Body& a = owner(sa);
            if (a.gone) continue;
            const float ma = margin(a);
            for (std::size_t j = i + 1; j < order.size(); ++j) {
                const Shape& sb = shapes_[order[j]];
                Body& b = owner(sb);
                const float mb = margin(b);
                if (sb.lo.x > sa.hi.x + ma + mb) break;
                if (sa.owner == sb.owner || b.gone || (!a.moving() && !b.moving())) continue;
                const float m = ma + mb;
                if (sb.lo.y > sa.hi.y + m || sa.lo.y > sb.hi.y + m || sb.lo.z > sa.hi.z + m || sa.lo.z > sb.hi.z + m) continue;
                // Something moving fast enough wakes what it runs into.
                for (auto [mover, sleeper] : {std::pair{&a, &b}, std::pair{&b, &a}}) {
                    if (mover->moving() && sleeper->asleep && glm::length(mover->v) + glm::length(mover->w) * mover->radius > 0.3f) wake(*sleeper);
                }
                pair_contacts(static_cast<int>(order[i]), static_cast<int>(order[j]), m);
            }
        }
        wake_by_moving();
        for (std::size_t i = 0; i < shapes_.size(); ++i) {
            if (owner(shapes_[i]).moving()) static_contacts(static_cast<int>(i));
        }
        for (Contact& c : contacts_) {
            if (const auto it = previous_.find(c.key); it != previous_.end()) {
                c.jn = it->second[0];
                c.jt1 = it->second[1];
                c.jt2 = it->second[2];
            }
        }
    }

    // Friction and bounce where two bodies meet (or one meets what stays put, which has the
    // settings' own): friction the geometric mean, so equal values stay as they are; bounce the
    // livelier of the two.
    void mix(Contact& c) const {
        const Body& a = bodies_[static_cast<std::size_t>(c.a)];
        const float fb = c.b >= 0 ? bodies_[static_cast<std::size_t>(c.b)].friction : settings_.friction;
        const float bb = c.b >= 0 ? bodies_[static_cast<std::size_t>(c.b)].bounce : settings_.bounce;
        c.mu = std::sqrt(std::max(a.friction, 0.0f) * std::max(fb, 0.0f));
        c.bounce = std::max(a.bounce, bb);
        const float rb = c.b >= 0 ? bodies_[static_cast<std::size_t>(c.b)].rolling : settings_.rolling;
        c.rolling = 0.5f * (std::max(a.rolling, 0.0f) + std::max(rb, 0.0f));
    }

    void pair_contacts(int ia, int ib, float m) {
        const std::size_t first = contacts_.size();
        Shape& a = shapes_[static_cast<std::size_t>(ia)];
        Shape& b = shapes_[static_cast<std::size_t>(ib)];
        if (a.round > 0.0f || b.round > 0.0f) {
            round_pair_contact(ia, ib, m);
            for (std::size_t k = first; k < contacts_.size(); ++k) mix(contacts_[k]);
            return;
        }
        // Corners of each inside (or just short of) the other; when none are, edges that pass through
        // it (two boxes crossed edge to edge).
        for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1 && contacts_.size() > first) break;
        for (int side = 0; side < 2; ++side) {
            Shape& from = side == 0 ? a : b;
            Shape& into = side == 0 ? b : a;
            const float sign = side == 0 ? 1.0f : -1.0f;  // contact normals push a away from b
            if (pass == 0) from.outside.assign(from.corners.size(), 1.0f);
            for (std::size_t i = 0; pass == 0 && i < from.corners.size(); ++i) {
                const glm::vec3& p = from.corners[i];
                if (glm::any(glm::lessThan(p, into.lo - m)) || glm::any(glm::greaterThan(p, into.hi + m))) continue;
                const auto [s, face] = outside(into, p, m);
                from.outside[i] = s;
                if (s >= m) continue;
                Contact c;
                c.a = a.owner;
                c.b = b.owner;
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
                c.a = a.owner;
                c.b = b.owner;
                c.p = mid;
                c.n = sign * glm::vec3(into.faces[face]);
                c.depth = -s;
                c.key = contact_key(static_cast<std::uint64_t>(ia), static_cast<std::uint64_t>(ib), 2u + static_cast<std::uint64_t>(side), e);
                contacts_.push_back(c);
            }
        }
        }
        reduce(contacts_, first, kMaxPairContacts);
        for (std::size_t k = first; k < contacts_.size(); ++k) mix(contacts_[k]);
    }

    // One contact where a ball meets another shape: along the line between the ball's center and
    // the nearest point of the other.
    void round_pair_contact(int ia, int ib, float m) {
        const Shape& a = shapes_[static_cast<std::size_t>(ia)];
        const Shape& b = shapes_[static_cast<std::size_t>(ib)];
        Contact c;
        c.a = a.owner;
        c.b = b.owner;
        c.key = contact_key(static_cast<std::uint64_t>(ia), static_cast<std::uint64_t>(ib), 4, 0);
        if (a.round > 0.0f && b.round > 0.0f) {
            const glm::vec3 d = a.middle - b.middle;
            const float distance = glm::length(d);
            if (distance >= a.round + b.round + m) return;
            c.n = distance > 1e-9f ? d / distance : glm::vec3(0, 0, 1);
            c.depth = a.round + b.round - distance;
            c.p = b.middle + c.n * (b.round - 0.5f * c.depth);
        } else {
            const bool ball_is_a = a.round > 0.0f;
            const Shape& ball = ball_is_a ? a : b;
            const Shape& other = ball_is_a ? b : a;
            const auto [q, distance] = nearest_on(other, ball.middle);
            if (distance >= ball.round + m) return;
            // Outside, from the nearest point to the center; inside (distance < 0), along the
            // nearest face's normal, which the same division gives.
            const glm::vec3 n = std::abs(distance) > 1e-6f ? (ball.middle - q) / distance
                                                           : glm::normalize(ball.middle - other.middle + glm::vec3(0, 0, 1e-6f));
            c.n = ball_is_a ? n : -n;
            c.depth = ball.round - distance;
            c.p = q;
        }
        contacts_.push_back(c);
    }

    // Where a ball touches the ground or what stays put: one contact per surface it meets.
    void round_static_contacts(int ia) {
        const std::size_t first = contacts_.size();
        const Shape& a = shapes_[static_cast<std::size_t>(ia)];
        const float m = margin(bodies_[static_cast<std::size_t>(a.owner)]);
        const float r = a.round;
        if (settings_.ground && a.middle.z - r < m) {
            Contact c;
            c.a = a.owner;
            c.p = {a.middle.x, a.middle.y, 0.0f};
            c.n = {0, 0, 1};
            c.depth = r - a.middle.z;
            c.key = contact_key(static_cast<std::uint64_t>(ia), 0xFFFFFFFFull, 0, 0);
            contacts_.push_back(c);
        }
        each_holding_triangle(a.lo - m, a.hi + m, [&](const glm::vec3* v, std::uint64_t t, const glm::vec3* velocities, float extra) {
            glm::vec3 face = glm::cross(v[1] - v[0], v[2] - v[0]);
            const float area2 = glm::length(face);
            if (!(area2 > 1e-12f)) return;
            face /= area2;
            if (glm::dot(face, a.middle - v[0]) <= 0.0f) return;  // behind it
            const glm::vec3 q = nearest_on_triangle(v, a.middle);
            const glm::vec3 d = a.middle - q;
            const float distance = glm::length(d);
            if (distance >= r + m + extra) return;
            const glm::vec3 n = distance > 1e-6f ? d / distance : face;
            // The two triangles of a flat floor meet the ball at the same point: count it once.
            for (std::size_t k = first; k < contacts_.size(); ++k) {
                if (glm::length(contacts_[k].p - q) < 0.01f * r && glm::dot(contacts_[k].n, n) > 0.999f) return;
            }
            Contact c;
            c.a = a.owner;
            c.p = q;
            c.n = n;
            c.depth = r - distance;
            c.key = contact_key(static_cast<std::uint64_t>(ia), t, 3, 0);
            if (velocities != nullptr) c.surface_v = surface_velocity(v, velocities, q);
            contacts_.push_back(c);
        });
        reduce(contacts_, first, kMaxStaticContacts);
        for (std::size_t k = first; k < contacts_.size(); ++k) mix(contacts_[k]);
    }

    void static_contacts(int ia) {
        if (shapes_[static_cast<std::size_t>(ia)].round > 0.0f) {
            round_static_contacts(ia);
            return;
        }
        const std::size_t first = contacts_.size();
        const Shape& a = shapes_[static_cast<std::size_t>(ia)];
        const Body& body = bodies_[static_cast<std::size_t>(a.owner)];
        const float m = margin(body);
        const float reach = std::max(0.25f * body.radius, glm::length(body.v) * kStep * 2.0f);  // how deep a corner may be and still be pushed back out
        const std::uint64_t ground_id = 0xFFFFFFFFull;
        if (settings_.ground && a.lo.z < m) {
            for (std::size_t i = 0; i < a.corners.size(); ++i) {
                if (a.corners[i].z >= m) continue;
                Contact c;
                c.a = a.owner;
                c.p = a.corners[i];
                c.n = {0, 0, 1};
                c.depth = -a.corners[i].z;
                c.key = contact_key(static_cast<std::uint64_t>(ia), ground_id, 0, i);
                contacts_.push_back(c);
            }
        }
        each_holding_triangle(a.lo - m, a.hi + m, [&](const glm::vec3* v, std::uint64_t t, const glm::vec3* velocities, float extra) {
            glm::vec3 n = glm::cross(v[1] - v[0], v[2] - v[0]);
            const float area2 = glm::length(n);
            if (!(area2 > 1e-12f)) return;
            n /= area2;
            if (glm::dot(n, a.middle - v[0]) <= 0.0f) return;  // a is behind it: that side is not this one's
            const float deep = reach + extra;  // something moving may have come in farther this step
            // Corners of a just above or below the triangle.
            for (std::size_t i = 0; i < a.corners.size(); ++i) {
                const glm::vec3& p = a.corners[i];
                const float s = glm::dot(n, p - v[0]);
                if (s >= m + extra || s < -deep) continue;
                // Within the triangle, seen along its normal?
                const glm::vec3 q = p - n * s;
                const float tolerance = -1e-5f * area2;
                if (glm::dot(glm::cross(v[1] - v[0], q - v[0]), n) < tolerance) continue;
                if (glm::dot(glm::cross(v[2] - v[1], q - v[1]), n) < tolerance) continue;
                if (glm::dot(glm::cross(v[0] - v[2], q - v[2]), n) < tolerance) continue;
                Contact c;
                c.a = a.owner;
                c.p = p;
                c.n = n;
                c.depth = -s;
                if (velocities != nullptr) c.surface_v = surface_velocity(v, velocities, c.p);
                c.key = contact_key(static_cast<std::uint64_t>(ia), t, 0, i);
                contacts_.push_back(c);
            }
            // Triangle corners inside a, and triangle edges through it (a rail across a plank).
            float out[3];
            for (int k = 0; k < 3; ++k) {
                out[k] = outside(a, v[k], 0.0f).first;
                if (out[k] >= 0.0f) continue;
                Contact c;
                c.a = a.owner;
                c.p = v[k];
                c.n = n;
                c.depth = depth_along(a, v[k], n, deep);
                if (velocities != nullptr) c.surface_v = surface_velocity(v, velocities, c.p);
                c.key = contact_key(static_cast<std::uint64_t>(ia), t, 1, static_cast<std::uint64_t>(k));
                contacts_.push_back(c);
            }
            for (int k = 0; k < 3; ++k) {
                if (out[k] < 0.0f || out[(k + 1) % 3] < 0.0f) continue;
                float t0 = 0.0f, t1 = 0.0f;
                if (!clip_inside(a, v[k], v[(k + 1) % 3], t0, t1)) continue;
                const glm::vec3 mid = v[k] + (v[(k + 1) % 3] - v[k]) * (0.5f * (t0 + t1));
                Contact c;
                c.a = a.owner;
                c.p = mid;
                c.n = n;
                c.depth = depth_along(a, mid, n, deep);
                if (velocities != nullptr) c.surface_v = surface_velocity(v, velocities, c.p);
                c.key = contact_key(static_cast<std::uint64_t>(ia), t, 2, static_cast<std::uint64_t>(k));
                contacts_.push_back(c);
            }
        });
        reduce(contacts_, first, kMaxStaticContacts);
        for (std::size_t k = first; k < contacts_.size(); ++k) mix(contacts_[k]);
    }

    // Velocity of body i at offset r, or zero for something that stays put.
    glm::vec3 velocity(int i, const glm::vec3& r) const {
        if (i < 0) return glm::vec3(0.0f);
        const Body& b = bodies_[static_cast<std::size_t>(i)];
        return b.v + glm::cross(b.w, r);
    }

    // How fast what body a touches moves at the contact: the other body, or the surface.
    glm::vec3 other_velocity(const Contact& c) const { return c.b >= 0 ? velocity(c.b, c.rb) : c.surface_v; }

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

    // Rolling resistance: a turning impulse against the two bodies' relative turning (rolling and
    // spinning in place), at most rolling x the normal impulse x the reach to the contact, so a
    // rolled ball slows to a stop and a spun one stops spinning.
    void resist_turning(Contact& c) {
        const auto spin_of = [&](int i) { return dynamic(i) ? bodies_[static_cast<std::size_t>(i)].w : glm::vec3(0.0f); };
        const glm::vec3 relative = spin_of(c.a) - spin_of(c.b);
        const float speed = glm::length(relative);
        if (speed < 1e-9f) return;
        const glm::vec3 d = relative / speed;
        float k = 0.0f;
        if (dynamic(c.a)) k += glm::dot(d, bodies_[static_cast<std::size_t>(c.a)].inv_inertia * d);
        if (dynamic(c.b)) k += glm::dot(d, bodies_[static_cast<std::size_t>(c.b)].inv_inertia * d);
        if (k <= 0.0f) return;
        glm::vec3 total = c.jr - d * (speed / k);
        const float limit = c.rolling * c.jn * std::max(glm::length(c.ra), 1e-3f);
        const float l = glm::length(total);
        if (l > limit) total *= limit / l;
        const glm::vec3 delta = total - c.jr;
        c.jr = total;
        if (dynamic(c.a)) bodies_[static_cast<std::size_t>(c.a)].w += bodies_[static_cast<std::size_t>(c.a)].inv_inertia * delta;
        if (dynamic(c.b)) bodies_[static_cast<std::size_t>(c.b)].w -= bodies_[static_cast<std::size_t>(c.b)].inv_inertia * delta;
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
            const float vn = glm::dot(c.n, velocity(c.a, c.ra) - other_velocity(c));
            // A gap may close this step, but no further; bouncing keeps part of a fast approach.
            c.target = c.depth < 0.0f ? c.depth / kStep : 0.0f;
            if (c.bounce > 0.0f && vn < -1.0f) c.target = std::max(c.target, -c.bounce * vn);
            c.push = c.depth > kSlop ? std::min(kPushFactor * (c.depth - kSlop) / kStep, kMaxPush) : 0.0f;
            c.jp = 0.0f;
            c.jr = glm::vec3(0.0f);
            apply(c, c.n * c.jn + c.t1 * c.jt1 + c.t2 * c.jt2);
        }
        for (int pass = 0; pass < kIterations; ++pass) {
            for (Contact& c : contacts_) {
                const glm::vec3 dv = velocity(c.a, c.ra) - other_velocity(c);
                // Friction, within the cone the normal impulse allows.
                const float limit = c.mu * c.jn;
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
                if (c.rolling > 0.0f && c.jn > 0.0f) resist_turning(c);
                const float vn = glm::dot(c.n, velocity(c.a, c.ra) - other_velocity(c));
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
    std::vector<Shape> shapes_;
    const Bvh* statics_;
    DropSettings settings_;
    float floor_ = 0.0f;
    std::vector<Contact> contacts_;
    std::unordered_map<std::uint64_t, std::array<float, 3>> previous_;
    std::vector<std::uint32_t> triangles_;
    // What moves: its poses at the start and end of this frame, how far and fast each triangle goes
    // in it, and how far along the frame this step is.
    const MovingSurface* moving_ = nullptr;
    std::vector<glm::vec3> frame_from_, frame_to_;
    std::vector<float> frame_speed_;
    float frame_travel_ = 0.0f;
    bool ended_ = false;  // what moves has stopped for good
    float along_ = 0.0f;
    long steps_ = 0;
    std::optional<Bvh> moving_bvh_;
};

glm::mat4 motion_of(const Body& b) {
    return glm::translate(glm::mat4(1.0f), b.x) * glm::mat4_cast(b.q) * glm::translate(glm::mat4(1.0f), -b.start);
}

}  // namespace

DropResult simulate_drop(const std::vector<DropBody>& bodies, const Bvh* statics, const DropSettings& settings, const MovingSurface* moving) {
    std::vector<Body> made;
    std::vector<Shape> shapes;
    made.reserve(bodies.size());
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const std::size_t first = shapes.size();
        made.push_back(make_body(bodies[i], i, shapes));
        for (std::size_t s = first; s < shapes.size(); ++s) shapes[s].owner = static_cast<int>(i);
    }
    World world(std::move(made), std::move(shapes), statics, settings, moving);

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
    bool running = !bodies.empty();
    while (running && done < steps) {
        job::check();
        if (done % 24 == 0) job::progress(static_cast<double>(done) / static_cast<double>(steps), "dropping objects");
        running = world.step() || world.still_driven();  // what moves may yet knock things on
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

DropResult simulate_drop(const std::vector<std::vector<glm::vec3>>& bodies, const Bvh* statics, const DropSettings& settings, const MovingSurface* moving) {
    std::vector<DropBody> each(bodies.size());
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        each[i].pieces = {bodies[i]};
        each[i].friction = settings.friction;
        each[i].bounce = settings.bounce;
        each[i].rolling = settings.rolling;
    }
    return simulate_drop(each, statics, settings, moving);
}

}  // namespace shapeword::ops
