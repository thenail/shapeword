// Box (optionally beveled), extrusion and lathe generators.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <stdexcept>
#include <string>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <manifold/cross_section.h>
#include <manifold/manifold.h>

#include "rounded_extrude.hpp"
#include "shapeword/core/path.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/primitives.hpp"

namespace shapeword::ops {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr std::size_t kMaxProfilePoints = 4096;

[[noreturn]] void fail(const std::string& message) {
    throw std::invalid_argument(message);
}

bool finite(const glm::vec2& p) {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

float cross2(const glm::vec2& a, const glm::vec2& b, const glm::vec2& c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

std::uint32_t add_vertex(Mesh& mesh, const glm::vec3& position, const glm::vec3& normal) {
    mesh.positions.push_back(position);
    mesh.normals.push_back(normal);
    return static_cast<std::uint32_t>(mesh.positions.size() - 1);
}

// Positions along one axis for the face grids of a rounded box: the rounding zone gets
// `segments` points spaced so the surface normal turns in equal angle steps.
std::vector<float> bevel_coordinates(float inner, float bevel, int segments) {
    std::vector<float> coords;
    for (int i = segments; i >= 0; --i) {
        coords.push_back(-(inner + bevel * std::tan(static_cast<float>(i) * kPi / (4.0f * static_cast<float>(segments)))));
    }
    const int first = inner > 0.0f ? 0 : 1;  // with no flat part, the middle point would repeat
    for (int i = first; i <= segments; ++i) {
        coords.push_back(inner + bevel * std::tan(static_cast<float>(i) * kPi / (4.0f * static_cast<float>(segments))));
    }
    return coords;
}

// Removes repeated points, a closing point equal to the first, and points on a straight line.
std::vector<glm::vec2> clean_outline(std::vector<glm::vec2> points, float epsilon) {
    std::vector<glm::vec2> out;
    for (const glm::vec2& p : points) {
        if (out.empty() || glm::length(p - out.back()) > epsilon) {
            out.push_back(p);
        }
    }
    while (out.size() > 1 && glm::length(out.front() - out.back()) <= epsilon) {
        out.pop_back();
    }
    bool changed = true;
    while (changed && out.size() >= 3) {
        changed = false;
        for (std::size_t k = 0; k < out.size(); ++k) {
            const glm::vec2& prev = out[(k + out.size() - 1) % out.size()];
            const glm::vec2& next = out[(k + 1) % out.size()];
            if (std::abs(cross2(prev, out[k], next)) <= epsilon * glm::length(next - prev)) {
                out.erase(out.begin() + static_cast<std::ptrdiff_t>(k));
                changed = true;
                break;
            }
        }
    }
    return out;
}

bool segments_intersect(const glm::vec2& a, const glm::vec2& b, const glm::vec2& c, const glm::vec2& d) {
    const float d1 = cross2(c, d, a);
    const float d2 = cross2(c, d, b);
    const float d3 = cross2(a, b, c);
    const float d4 = cross2(a, b, d);
    if (((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) && ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0))) {
        return true;
    }
    const auto on_segment = [](const glm::vec2& p, const glm::vec2& q, const glm::vec2& r) {
        return std::min(p.x, q.x) <= r.x && r.x <= std::max(p.x, q.x) && std::min(p.y, q.y) <= r.y &&
               r.y <= std::max(p.y, q.y);
    };
    return (d1 == 0 && on_segment(c, d, a)) || (d2 == 0 && on_segment(c, d, b)) || (d3 == 0 && on_segment(a, b, c)) ||
           (d4 == 0 && on_segment(a, b, d));
}

bool point_in_triangle(const glm::vec2& p, const glm::vec2& a, const glm::vec2& b, const glm::vec2& c) {
    return cross2(a, b, p) >= 0.0f && cross2(b, c, p) >= 0.0f && cross2(c, a, p) >= 0.0f;
}

// Ear clipping for a simple counter-clockwise polygon.
std::vector<std::uint32_t> triangulate(const std::vector<glm::vec2>& p) {
    std::vector<std::uint32_t> remaining(p.size());
    std::iota(remaining.begin(), remaining.end(), 0u);
    std::vector<std::uint32_t> triangles;
    while (remaining.size() > 3) {
        bool clipped = false;
        for (std::size_t k = 0; k < remaining.size() && !clipped; ++k) {
            const std::uint32_t i0 = remaining[(k + remaining.size() - 1) % remaining.size()];
            const std::uint32_t i1 = remaining[k];
            const std::uint32_t i2 = remaining[(k + 1) % remaining.size()];
            if (cross2(p[i0], p[i1], p[i2]) <= 0.0f) {
                continue;  // reflex corner: not an ear
            }
            bool blocked = false;
            for (std::uint32_t m : remaining) {
                if (m != i0 && m != i1 && m != i2 && point_in_triangle(p[m], p[i0], p[i1], p[i2])) {
                    blocked = true;
                    break;
                }
            }
            if (!blocked) {
                triangles.insert(triangles.end(), {i0, i1, i2});
                remaining.erase(remaining.begin() + static_cast<std::ptrdiff_t>(k));
                clipped = true;
            }
        }
        if (!clipped) {
            fail("could not fill the outline; make sure it does not cross itself");
        }
    }
    triangles.insert(triangles.end(), remaining.begin(), remaining.end());
    return triangles;
}

void add_triangle(SharedVertexMesh& g, std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    g.indices.insert(g.indices.end(), {a, b, c});
}

}  // namespace

Mesh make_box(const glm::vec3& dimensions, float bevel, int bevel_segments) {
    for (int a = 0; a < 3; ++a) {
        if (!(dimensions[a] > 0.0f) || !std::isfinite(dimensions[a])) {
            fail("box dimensions must be positive numbers");
        }
    }
    if (!(bevel >= 0.0f) || !std::isfinite(bevel)) {
        fail("bevel must be zero or a positive number");
    }
    if (bevel_segments < 1 || bevel_segments > 64) {
        fail("bevel segments must be between 1 and 64");
    }
    const glm::vec3 half = dimensions * 0.5f;
    const float smallest_half = std::min({half.x, half.y, half.z});
    if (bevel > smallest_half * 1.0001f) {
        fail("bevel must be at most half the smallest dimension (" + std::to_string(smallest_half) + ")");
    }
    bevel = std::min(bevel, smallest_half);
    const glm::vec3 inner = glm::max(half - glm::vec3(bevel), glm::vec3(0.0f));
    const int segments = bevel > 0.0f ? bevel_segments : 0;

    Mesh mesh;
    for (int a = 0; a < 3; ++a) {
        const int b = (a + 1) % 3;  // e_b x e_c = e_a
        const int c = (a + 2) % 3;
        const std::vector<float> along_b = segments > 0 ? bevel_coordinates(inner[b], bevel, segments)
                                                        : std::vector<float>{-half[b], half[b]};
        const std::vector<float> along_c = segments > 0 ? bevel_coordinates(inner[c], bevel, segments)
                                                        : std::vector<float>{-half[c], half[c]};
        for (const float sign : {1.0f, -1.0f}) {
            const auto base = static_cast<std::uint32_t>(mesh.positions.size());
            for (float pb : along_b) {
                for (float pc : along_c) {
                    glm::vec3 p(0.0f);
                    p[a] = sign * half[a];
                    p[b] = pb;
                    p[c] = pc;
                    if (segments == 0) {
                        glm::vec3 n(0.0f);
                        n[a] = sign;
                        add_vertex(mesh, p, n);
                        continue;
                    }
                    const glm::vec3 core = glm::clamp(p, -inner, inner);
                    const glm::vec3 n = glm::normalize(p - core);
                    add_vertex(mesh, core + bevel * n, n);
                }
            }
            const auto nc = static_cast<std::uint32_t>(along_c.size());
            for (std::uint32_t i = 0; i + 1 < along_b.size(); ++i) {
                for (std::uint32_t j = 0; j + 1 < nc; ++j) {
                    const std::uint32_t v00 = base + i * nc + j;
                    const std::uint32_t v10 = v00 + nc;
                    const std::uint32_t v11 = v10 + 1;
                    const std::uint32_t v01 = v00 + 1;
                    if (sign > 0.0f) {
                        mesh.indices.insert(mesh.indices.end(), {v00, v10, v11, v00, v11, v01});
                    } else {
                        mesh.indices.insert(mesh.indices.end(), {v00, v11, v10, v00, v01, v11});
                    }
                }
            }
        }
    }
    return mesh;
}

namespace {

// An outline cleaned of repeated and in-line points, checked to be simple, counter-clockwise.
std::vector<glm::vec2> simple_outline(const std::vector<glm::vec2>& outline, const std::string& what) {
    if (outline.size() < 3 || outline.size() > kMaxProfilePoints) {
        fail(what + " needs between 3 and " + std::to_string(kMaxProfilePoints) + " points");
    }
    float extent = 0.0f;
    for (const glm::vec2& p : outline) {
        if (!finite(p)) fail(what + "'s points must be finite numbers");
        extent = std::max({extent, std::abs(p.x), std::abs(p.y)});
    }
    std::vector<glm::vec2> points = clean_outline(outline, 1e-6f * std::max(extent, 1.0f));
    if (points.size() < 3) {
        fail(what + " needs at least 3 distinct points that are not all on one line");
    }
    float area = 0.0f;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const glm::vec2& a = points[i];
        const glm::vec2& b = points[(i + 1) % points.size()];
        area += a.x * b.y - b.x * a.y;
    }
    if (area < 0.0f) {
        std::reverse(points.begin(), points.end());  // counter-clockwise from here on
    }
    const std::size_t n = points.size();
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 1; j < n; ++j) {
            const bool adjacent = j == i + 1 || (i == 0 && j == n - 1);
            if (!adjacent && segments_intersect(points[i], points[(i + 1) % n], points[j], points[(j + 1) % n])) {
                fail(what + " crosses itself; give the points in order around the shape");
            }
        }
    }
    return points;
}

manifold::SimplePolygon polygon_of(const std::vector<glm::vec2>& points, bool reversed) {
    manifold::SimplePolygon p;
    for (const glm::vec2& q : points) p.push_back({q.x, q.y});
    if (reversed) std::reverse(p.begin(), p.end());
    return p;
}

// An outline with holes (or rounded edges), extruded through the cross-section library and centered on z = 0.
Mesh extrude_with_holes(const std::vector<glm::vec2>& points, float height, const std::vector<std::vector<glm::vec2>>& holes, float bevel,
                        int bevel_segments, float* bevel_used) {
    const manifold::CrossSection outer(polygon_of(points, false));
    manifold::Polygons contours = {polygon_of(points, false)};
    for (std::size_t h = 0; h < holes.size(); ++h) {
        const std::string what = "hole " + std::to_string(h + 1);
        const std::vector<glm::vec2> hole = simple_outline(holes[h], what);
        const manifold::CrossSection cut(polygon_of(hole, false));
        // Inside the outline: what of it lies outside would be lost.
        if ((cut - outer).Area() > 1e-6 * cut.Area()) fail(what + " is not inside the outline");
        contours.push_back(polygon_of(hole, true));  // clockwise: it takes away where it lies
    }
    // Positive: overlapping holes stay one hole.
    const manifold::CrossSection section(contours, manifold::CrossSection::FillRule::Positive);
    if (section.IsEmpty()) fail("the holes leave nothing of the outline");
    if (bevel > 0.0f) {
        detail::RoundedExtrusion rounded = detail::rounded_extrude(section, height, bevel, bevel_segments, 40.0f);
        for (glm::vec3& p : rounded.mesh.positions) p.z -= 0.5f * height;
        if (bevel_used != nullptr) *bevel_used = rounded.bevel;
        return std::move(rounded.mesh);
    }
    const manifold::MeshGL out = manifold::Manifold::Extrude(section.ToPolygons(), height).GetMeshGL();
    SharedVertexMesh g;
    const std::size_t stride = out.numProp;
    for (std::size_t v = 0; v < out.NumVert(); ++v) {
        g.positions.emplace_back(out.vertProperties[v * stride], out.vertProperties[v * stride + 1], out.vertProperties[v * stride + 2] - 0.5f * height);
    }
    g.indices = out.triVerts;
    return with_auto_smooth_normals(g);
}

}  // namespace

Mesh make_extrusion(const std::vector<glm::vec2>& outline, float height, const std::vector<std::vector<glm::vec2>>& holes, float bevel,
                    int bevel_segments, float* bevel_used) {
    if (!(height > 0.0f) || !std::isfinite(height)) {
        fail("extrusion height must be a positive number");
    }
    if (holes.size() > 256) fail("at most 256 holes");
    if (!(bevel >= 0.0f) || !std::isfinite(bevel)) fail("'bevel' must be 0 or more meters");
    if (bevel_segments < 1 || bevel_segments > 16) fail("'bevel_segments' must be between 1 and 16");
    if (bevel_used != nullptr) *bevel_used = 0.0f;
    std::vector<glm::vec2> points = simple_outline(outline, "the outline");
    if (!holes.empty() || bevel > 0.0f) return extrude_with_holes(points, height, holes, bevel, bevel_segments, bevel_used);
    const std::size_t n = points.size();

    const std::vector<std::uint32_t> cap = triangulate(points);
    SharedVertexMesh g;
    const float h = height * 0.5f;
    for (const glm::vec2& p : points) g.positions.emplace_back(p.x, p.y, -h);
    for (const glm::vec2& p : points) g.positions.emplace_back(p.x, p.y, h);
    const auto top = static_cast<std::uint32_t>(n);
    for (std::size_t t = 0; t < cap.size(); t += 3) {
        add_triangle(g, top + cap[t], top + cap[t + 1], top + cap[t + 2]);
        add_triangle(g, cap[t], cap[t + 2], cap[t + 1]);
    }
    for (std::uint32_t i = 0; i < n; ++i) {
        const std::uint32_t j = (i + 1) % static_cast<std::uint32_t>(n);
        add_triangle(g, i, j, top + j);
        add_triangle(g, i, top + j, top + i);
    }
    return with_auto_smooth_normals(g);
}

Mesh make_lathe(const std::vector<glm::vec2>& profile, int segments, bool smooth) {
    if (profile.size() < 2 || profile.size() > kMaxProfilePoints) {
        fail("a lathe profile needs between 2 and " + std::to_string(kMaxProfilePoints) + " points");
    }
    if (segments < 3 || segments > 1024) {
        fail("lathe segments must be between 3 and 1024");
    }
    float extent = 0.0f;
    for (const glm::vec2& p : profile) {
        if (!finite(p)) fail("profile points must be finite numbers");
        if (p.x < 0.0f) fail("profile radius values must not be negative (they are distances from the Z axis)");
        extent = std::max({extent, p.x, std::abs(p.y)});
    }
    const float epsilon = 1e-6f * std::max(extent, 1.0f);
    std::vector<glm::vec2> points;
    for (const glm::vec2& p : profile) {
        if (points.empty() || glm::length(p - points.back()) > epsilon) points.push_back(p);
    }
    if (points.size() < 2) {
        fail("the profile needs at least 2 distinct points");
    }
    if (smooth && points.size() > 2) {
        // A curve through the points, 8 steps between each two; never inside the axis.
        std::vector<glm::vec3> through;
        for (const glm::vec2& p : points) through.emplace_back(p.x, 0.0f, p.y);
        std::vector<glm::vec2> curve;
        for (const glm::vec3& p : smooth_path(through, false, 8)) {
            const glm::vec2 q(std::max(p.x, 0.0f), p.z);
            if (curve.empty() || glm::length(q - curve.back()) > epsilon) curve.push_back(q);
        }
        points = std::move(curve);
    }

    SharedVertexMesh g;
    std::vector<std::uint32_t> start(points.size());
    std::vector<bool> on_axis(points.size());
    for (std::size_t j = 0; j < points.size(); ++j) {
        start[j] = static_cast<std::uint32_t>(g.positions.size());
        on_axis[j] = points[j].x <= epsilon;
        if (on_axis[j]) {
            g.positions.emplace_back(0.0f, 0.0f, points[j].y);
            continue;
        }
        for (int s = 0; s < segments; ++s) {
            const float angle = 2.0f * kPi * static_cast<float>(s) / static_cast<float>(segments);
            g.positions.emplace_back(points[j].x * std::cos(angle), points[j].x * std::sin(angle), points[j].y);
        }
    }
    const auto seg = static_cast<std::uint32_t>(segments);
    for (std::size_t j = 0; j + 1 < points.size(); ++j) {
        if (on_axis[j] && on_axis[j + 1]) continue;
        for (std::uint32_t s = 0; s < seg; ++s) {
            const std::uint32_t s1 = (s + 1) % seg;
            const std::uint32_t a0 = on_axis[j] ? start[j] : start[j] + s;
            const std::uint32_t a1 = on_axis[j] ? start[j] : start[j] + s1;
            const std::uint32_t b0 = on_axis[j + 1] ? start[j + 1] : start[j + 1] + s;
            const std::uint32_t b1 = on_axis[j + 1] ? start[j + 1] : start[j + 1] + s1;
            if (!on_axis[j]) add_triangle(g, a0, a1, b1);
            if (!on_axis[j + 1]) add_triangle(g, a0, b1, b0);
        }
    }

    // Face outward whichever way the profile was drawn.
    double volume = 0.0;
    for (std::size_t t = 0; t < g.indices.size(); t += 3) {
        const glm::dvec3 a(g.positions[g.indices[t]]);
        const glm::dvec3 b(g.positions[g.indices[t + 1]]);
        const glm::dvec3 c(g.positions[g.indices[t + 2]]);
        volume += glm::dot(a, glm::cross(b, c));
    }
    if (volume < 0.0) {
        for (std::size_t t = 0; t < g.indices.size(); t += 3) std::swap(g.indices[t + 1], g.indices[t + 2]);
    }
    return with_auto_smooth_normals(g);
}

}  // namespace shapeword::ops
