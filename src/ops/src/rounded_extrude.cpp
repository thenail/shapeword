#include "rounded_extrude.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <manifold/polygon.h>

#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::ops::detail {
namespace {

using Contour = std::vector<glm::dvec2>;

double signed_area(const Contour& c) {
    double a = 0.0;
    for (std::size_t i = 0; i < c.size(); ++i) {
        const glm::dvec2& p = c[i];
        const glm::dvec2& q = c[(i + 1) % c.size()];
        a += p.x * q.y - q.x * p.y;
    }
    return 0.5 * a;
}

glm::dvec2 middle(const Contour& c) {
    glm::dvec2 lo(std::numeric_limits<double>::max()), hi(-std::numeric_limits<double>::max());
    for (const glm::dvec2& p : c) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    return 0.5 * (lo + hi);
}

// The section's contours moved `d` inward (outlines counter-clockwise, holes clockwise), without
// repeated points.
std::vector<Contour> contours_of(const manifold::CrossSection& section, double d, double tiny) {
    const manifold::CrossSection moved = d > 0.0 ? section.Offset(-d, manifold::CrossSection::JoinType::Miter, 4.0) : section;
    std::vector<Contour> out;
    for (const manifold::SimplePolygon& p : moved.ToPolygons()) {
        Contour c;
        for (const manifold::vec2& q : p) {
            const glm::dvec2 v(q.x, q.y);
            if (c.empty() || glm::length(v - c.back()) > tiny) c.push_back(v);
        }
        while (c.size() > 1 && glm::length(c.front() - c.back()) <= tiny) c.pop_back();
        if (c.size() >= 3 && std::abs(signed_area(c)) > tiny * tiny) out.push_back(std::move(c));
    }
    return out;
}

// For each contour of `next`, the contour of `ring` it continues: the same way round and nearest.
// Empty when they do not pair one to one (a stroke vanished or split on the way in).
std::vector<std::size_t> pairing(const std::vector<Contour>& ring, const std::vector<Contour>& next) {
    if (ring.size() != next.size()) return {};
    std::vector<std::size_t> to(next.size());
    std::vector<bool> taken(ring.size(), false);
    for (std::size_t b = 0; b < next.size(); ++b) {
        const bool outline = signed_area(next[b]) > 0.0;
        const glm::dvec2 at = middle(next[b]);
        double best = std::numeric_limits<double>::max();
        std::size_t pick = ring.size();
        for (std::size_t a = 0; a < ring.size(); ++a) {
            if ((signed_area(ring[a]) > 0.0) != outline) continue;
            const double d = glm::length(middle(ring[a]) - at);
            if (d < best) {
                best = d;
                pick = a;
            }
        }
        if (pick == ring.size() || taken[pick]) return {};
        taken[pick] = true;
        to[b] = pick;
    }
    return to;
}

// Lengths along a closed contour from its point `start`, as fractions of the whole, one per point
// from there on (the first 0) and a last 1 for the way back to the start.
std::vector<double> fractions(const Contour& c, std::size_t start) {
    std::vector<double> f(c.size() + 1, 0.0);
    for (std::size_t k = 1; k <= c.size(); ++k) {
        f[k] = f[k - 1] + glm::length(c[(start + k) % c.size()] - c[(start + k - 1) % c.size()]);
    }
    for (double& v : f) v /= std::max(f.back(), 1e-300);
    return f;
}

}  // namespace

RoundedExtrusion rounded_extrude(const manifold::CrossSection& section, float depth, float bevel, int segments, float smooth_angle) {
    const manifold::vec2 size = section.Bounds().Size();
    const double tiny = 1e-7 * std::max({size.x, size.y, 1e-6});
    segments = std::clamp(segments, 1, 16);
    const std::vector<Contour> outline = contours_of(section, 0.0, tiny);

    // The rings from the back face to the front one, each the outline inset by its share of the
    // rounding; a rounding too wide for the thin parts (they would vanish or split) is narrowed.
    double r = std::clamp(static_cast<double>(bevel), 0.0, 0.5 * depth);
    std::vector<double> insets, heights;
    std::vector<std::vector<Contour>> shapes;  // per inset step, from the outline (0) to r
    std::vector<std::vector<std::size_t>> links;  // links[k][b]: contour of shapes[k] that shapes[k+1]'s b continues
    for (int attempt = 0;; ++attempt) {
        shapes = {outline};
        links.clear();
        bool fits = r > 0.0;
        for (int i = segments - 1; fits && i >= 0; --i) {
            const double a = 0.5 * std::numbers::pi * i / segments;
            shapes.push_back(contours_of(section, r * (1.0 - std::sin(a)), tiny));
            links.push_back(pairing(shapes[shapes.size() - 2], shapes.back()));
            fits = !links.back().empty();
        }
        if (fits || r <= 0.0) break;
        r = attempt < 16 ? r * 0.7 : 0.0;
    }
    if (r <= 0.0) {
        shapes = {outline, outline};
        links = {{}};
        for (std::size_t c = 0; c < outline.size(); ++c) links[0].push_back(c);
    }
    // Ring list: (shape index, height). The back rounding runs from the inset face out to the
    // outline, the front one back in.
    std::vector<std::pair<std::size_t, double>> rings;
    const std::size_t steps = shapes.size() - 1;  // 1 without rounding
    if (r <= 0.0) {
        rings = {{0, 0.0}, {0, static_cast<double>(depth)}};
    } else {
        for (int i = 0; i <= segments; ++i) {
            const double a = 0.5 * std::numbers::pi * i / segments;
            rings.emplace_back(steps - static_cast<std::size_t>(i), r * (1.0 - std::cos(a)));
        }
        const bool meet = depth - 2.0 * r <= 1e-6 * depth;
        for (int i = meet ? segments - 1 : segments; i >= 0; --i) {
            const double a = 0.5 * std::numbers::pi * i / segments;
            rings.emplace_back(steps - static_cast<std::size_t>(i), depth - r * (1.0 - std::cos(a)));
        }
    }

    SharedVertexMesh g;
    // First vertex of every contour of every ring.
    std::vector<std::vector<std::uint32_t>> first(rings.size());
    for (std::size_t k = 0; k < rings.size(); ++k) {
        for (const Contour& c : shapes[rings[k].first]) {
            first[k].push_back(static_cast<std::uint32_t>(g.positions.size()));
            for (const glm::dvec2& q : c) {
                g.positions.emplace_back(static_cast<float>(q.x), static_cast<float>(q.y), static_cast<float>(rings[k].second));
            }
        }
    }
    // The wall between two rings: each pair of contours zipped along their length, starting from
    // the points nearest each other.
    const auto zip = [&](std::size_t lower, std::size_t ca, std::size_t upper, std::size_t cb) {
        const Contour& A = shapes[rings[lower].first][ca];
        const Contour& B = shapes[rings[upper].first][cb];
        std::size_t sb = 0;
        for (std::size_t j = 1; j < B.size(); ++j) {
            if (glm::length(B[j] - A[0]) < glm::length(B[sb] - A[0])) sb = j;
        }
        const std::vector<double> fa = fractions(A, 0), fb = fractions(B, sb);
        const auto a_at = [&](std::size_t i) { return first[lower][ca] + static_cast<std::uint32_t>(i % A.size()); };
        const auto b_at = [&](std::size_t j) { return first[upper][cb] + static_cast<std::uint32_t>((sb + j) % B.size()); };
        std::size_t i = 0, j = 0;
        while (i < A.size() || j < B.size()) {
            const bool along_a = j == B.size() || (i < A.size() && fa[i + 1] <= fb[j + 1]);
            if (along_a) {
                g.indices.insert(g.indices.end(), {a_at(i), a_at(i + 1), b_at(j)});
                ++i;
            } else {
                g.indices.insert(g.indices.end(), {a_at(i), b_at(j + 1), b_at(j)});
                ++j;
            }
        }
    };
    for (std::size_t k = 0; k + 1 < rings.size(); ++k) {
        const std::size_t sa = rings[k].first, sb = rings[k + 1].first;
        if (sa == sb) {
            for (std::size_t c = 0; c < shapes[sa].size(); ++c) zip(k, c, k + 1, c);
        } else if (sb + 1 == sa) {  // outward: shapes[sa]'s b continues shapes[sb]'s links[sb][b]
            for (std::size_t b = 0; b < shapes[sa].size(); ++b) zip(k, b, k + 1, links[sb][b]);
        } else {  // inward
            for (std::size_t b = 0; b < shapes[sb].size(); ++b) zip(k, links[sa][b], k + 1, b);
        }
    }
    // Both faces: the innermost shape, triangulated once.
    manifold::Polygons face;
    for (const Contour& c : shapes[rings.front().first]) {
        manifold::SimplePolygon p;
        for (const glm::dvec2& q : c) p.push_back({q.x, q.y});
        face.push_back(std::move(p));
    }
    const std::uint32_t back = first.front().empty() ? 0 : first.front()[0], front = first.back().empty() ? 0 : first.back()[0];
    for (const manifold::ivec3& t : manifold::Triangulate(face)) {
        const auto a = static_cast<std::uint32_t>(t.x), b = static_cast<std::uint32_t>(t.y), c = static_cast<std::uint32_t>(t.z);
        g.indices.insert(g.indices.end(), {front + a, front + b, front + c, back + a, back + c, back + b});
    }
    return {with_auto_smooth_normals(g, smooth_angle), static_cast<float>(r)};
}

}  // namespace shapeword::ops::detail
