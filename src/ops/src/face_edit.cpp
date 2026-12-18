#include "shapeword/ops/face_edit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <manifold/polygon.h>

namespace shapeword::ops {
namespace {

using Index = std::uint32_t;
constexpr Index kNone = std::numeric_limits<Index>::max();

std::uint64_t directed(Index a, Index b) {
    return (static_cast<std::uint64_t>(a) << 32) | b;
}

glm::vec3 cross_of(const std::vector<glm::vec3>& p, const std::vector<Index>& idx, std::size_t t) {
    const glm::vec3& a = p[idx[3 * t]];
    return glm::cross(p[idx[3 * t + 1]] - a, p[idx[3 * t + 2]] - a);
}

glm::vec3 unit_or_zero(const glm::vec3& v) {
    const float length = glm::length(v);
    return length > 0.0f ? v / length : glm::vec3(0.0f);
}

// Per triangle corner, the triangle across the edge from that corner to the next (see FaceMesh).
std::vector<Index> neighbours(const std::vector<Index>& idx, std::size_t vertex_count, bool& closed, bool& manifold) {
    const std::size_t count = idx.size() / 3;
    std::vector<Index> offset(vertex_count + 1, 0);
    for (const Index v : idx) ++offset[v + 1];
    for (std::size_t v = 0; v < vertex_count; ++v) offset[v + 1] += offset[v];
    std::vector<Index> fill(offset.begin(), offset.end() - 1);
    std::vector<Index> around(idx.size());  // triangles at each vertex
    for (std::size_t t = 0; t < count; ++t) {
        for (int k = 0; k < 3; ++k) around[fill[idx[3 * t + k]]++] = static_cast<Index>(t);
    }
    std::vector<Index> result(idx.size(), kNone);
    closed = true;
    manifold = true;
    for (std::size_t t = 0; t < count; ++t) {
        for (int k = 0; k < 3; ++k) {
            const Index a = idx[3 * t + k], b = idx[3 * t + (k + 1) % 3];
            Index found = kNone;
            int matches = 0;
            for (Index i = offset[a]; i < offset[a + 1]; ++i) {
                const Index u = around[i];
                if (u == t) continue;
                if (idx[3 * u] == b || idx[3 * u + 1] == b || idx[3 * u + 2] == b) {
                    found = u;
                    ++matches;
                }
            }
            if (matches == 1) {
                result[3 * t + k] = found;
            } else {
                closed = false;
                if (matches > 1) manifold = false;
            }
        }
    }
    return result;
}

// Closest point to `p` on triangle abc (Ericson, Real-Time Collision Detection 5.1.5).
glm::vec3 closest_on_triangle(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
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
    const float denom = 1.0f / (va + vb + vc);
    return a + ab * (vb * denom) + ac * (vc * denom);
}

std::string meters(float value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.3g", value);
    return text;
}

// The surface being edited: positions and triangles that grow as the edit adds to them.
struct Work {
    std::vector<glm::vec3> pos;
    std::vector<Index> idx;
    std::vector<glm::vec3> plane;  // per triangle, its unit normal before the edit (rings and walls get their own)

    Index add_vertex(const glm::vec3& p) {
        pos.push_back(p);
        return static_cast<Index>(pos.size() - 1);
    }
    void add_triangle(Index a, Index b, Index c, const glm::vec3& normal) {
        idx.insert(idx.end(), {a, b, c});
        plane.push_back(normal);
    }
};

// An edge on the rim of a group, as it runs in the group's triangle `triangle`.
struct RimEdge {
    Index a, b, triangle;
};

std::vector<RimEdge> rim_of(const Work& w, const std::vector<Index>& group) {
    std::unordered_set<std::uint64_t> edges;
    edges.reserve(group.size() * 4);
    for (const Index t : group) {
        for (int k = 0; k < 3; ++k) edges.insert(directed(w.idx[3 * t + k], w.idx[3 * t + (k + 1) % 3]));
    }
    std::vector<RimEdge> rim;
    for (const Index t : group) {
        for (int k = 0; k < 3; ++k) {
            const Index a = w.idx[3 * t + k], b = w.idx[3 * t + (k + 1) % 3];
            if (!edges.count(directed(b, a))) rim.push_back({a, b, t});
        }
    }
    return rim;
}

std::vector<Index> vertices_of(const Work& w, const std::vector<Index>& group) {
    std::vector<Index> vertices;
    vertices.reserve(group.size() * 3);
    for (const Index t : group) {
        for (int k = 0; k < 3; ++k) vertices.push_back(w.idx[3 * t + k]);
    }
    std::sort(vertices.begin(), vertices.end());
    vertices.erase(std::unique(vertices.begin(), vertices.end()), vertices.end());
    return vertices;
}

glm::vec3 area_normal(const Work& w, const std::vector<Index>& group) {
    glm::vec3 sum(0.0f);
    for (const Index t : group) sum += cross_of(w.pos, w.idx, t);
    return sum;
}

glm::vec3 area_center(const Work& w, const std::vector<Index>& group) {
    glm::vec3 sum(0.0f);
    float total = 0.0f;
    for (const Index t : group) {
        const float area = glm::length(cross_of(w.pos, w.idx, t));
        sum += (w.pos[w.idx[3 * t]] + w.pos[w.idx[3 * t + 1]] + w.pos[w.idx[3 * t + 2]]) * (area / 3.0f);
        total += area;
    }
    if (total > 0.0f) return sum / total;
    const std::vector<Index> vertices = vertices_of(w, group);
    glm::vec3 mean(0.0f);
    for (const Index v : vertices) mean += w.pos[v];
    return vertices.empty() ? mean : mean / static_cast<float>(vertices.size());
}

// Where each rim vertex of a group goes when the group is inset by a unit width: a mitred step
// inward along the surface from both of its rim edges.
struct InsetPlan {
    std::vector<RimEdge> rim;
    std::unordered_map<Index, glm::vec3> step;  // rim vertex -> its offset for a width of 1
};

InsetPlan plan_inset(const Work& w, const std::vector<Index>& group) {
    InsetPlan plan;
    plan.rim = rim_of(w, group);
    std::unordered_map<Index, glm::vec3> into, out_of;  // vertex -> inward direction of the edge arriving at it / leaving it
    const glm::vec3 fallback = unit_or_zero(area_normal(w, group));
    for (const RimEdge& e : plan.rim) {
        glm::vec3 n = w.plane[e.triangle];
        if (glm::dot(n, n) == 0.0f) n = fallback;
        const glm::vec3 inward = unit_or_zero(glm::cross(n, w.pos[e.b] - w.pos[e.a]));
        if (!out_of.emplace(e.a, inward).second || !into.emplace(e.b, inward).second) {
            throw std::invalid_argument("the picked faces touch each other only at a corner; inset them with 'individual': true");
        }
    }
    for (const auto& [v, in2] : out_of) {
        const glm::vec3 in1 = into.at(v);
        glm::vec3 m = in1 + in2;
        m = glm::dot(m, m) > 1e-8f ? glm::normalize(m) : in1;
        const float c = std::max(glm::dot(m, in1), 0.2f);
        plan.step[v] = m / c;
    }
    return plan;
}

// True if insetting by `width` keeps every triangle of the group and of its new border facing the
// way it did.
bool inset_fits(const Work& w, const std::vector<Index>& group, const InsetPlan& plan, float width) {
    const auto moved = [&](Index v) {
        const auto it = plan.step.find(v);
        return it == plan.step.end() ? w.pos[v] : w.pos[v] + it->second * width;
    };
    for (const Index t : group) {
        const glm::vec3 a = moved(w.idx[3 * t]), b = moved(w.idx[3 * t + 1]), c = moved(w.idx[3 * t + 2]);
        const glm::vec3 before = cross_of(w.pos, w.idx, t);
        if (glm::dot(glm::cross(b - a, c - a), w.plane[t]) <= 1e-6f * glm::length(before)) return false;
    }
    for (const RimEdge& e : plan.rim) {
        const glm::vec3 a = w.pos[e.a], b = w.pos[e.b], a2 = moved(e.a), b2 = moved(e.b);
        const glm::vec3 n = w.plane[e.triangle];
        if (glm::dot(glm::cross(b - a, b2 - a), n) <= 0.0f || glm::dot(glm::cross(b2 - a, a2 - a), n) <= 0.0f) return false;
    }
    return true;
}

void inset_group(Work& w, const std::vector<Index>& group, float width, FaceEditResult& result) {
    const InsetPlan plan = plan_inset(w, group);
    if (plan.rim.empty()) {
        result.warnings.push_back("the picked faces close all the way around, so they have no edge to inset from");
        return;
    }
    if (!inset_fits(w, group, plan, width)) {
        float lo = 0.0f, hi = width;
        for (int i = 0; i < 24; ++i) {
            const float mid = 0.5f * (lo + hi);
            (inset_fits(w, group, plan, mid) ? lo : hi) = mid;
        }
        throw std::invalid_argument("an inset of " + meters(width) + " m is too wide for these faces: at most about " +
                                    meters(lo * 0.98f) + " m fits");
    }
    std::unordered_map<Index, Index> inner;
    for (const auto& [v, step] : plan.step) inner[v] = w.add_vertex(w.pos[v] + step * width);
    for (const Index t : group) {
        for (int k = 0; k < 3; ++k) {
            const auto it = inner.find(w.idx[3 * t + k]);
            if (it != inner.end()) w.idx[3 * t + k] = it->second;
        }
    }
    for (const RimEdge& e : plan.rim) {
        const glm::vec3 n = w.plane[e.triangle];
        w.add_triangle(e.a, e.b, inner.at(e.b), n);
        w.add_triangle(e.a, inner.at(e.b), inner.at(e.a), n);
    }
}

// Moves the group `distance` along its normals as a shell of even thickness (corners where faces
// meet move diagonally so every face ends up the same distance out) and builds walls along its rim.
void extrude_group(Work& w, const std::vector<Index>& group, float distance, const std::vector<glm::vec3>& original,
                   FaceEditResult& result) {
    const std::vector<RimEdge> rim = rim_of(w, group);
    const std::vector<Index> vertices = vertices_of(w, group);
    // Each vertex's distinct face directions (up to four; more come from curved surfaces, where
    // the first ones are close enough).
    constexpr int kPlanes = 4;
    std::vector<Index> slot(w.pos.size(), kNone);
    for (std::size_t i = 0; i < vertices.size(); ++i) slot[vertices[i]] = static_cast<Index>(i);
    std::vector<glm::vec3> planes(vertices.size() * kPlanes);
    std::vector<int> plane_count(vertices.size(), 0);
    for (const Index t : group) {
        const glm::vec3 n = w.plane[t];
        if (glm::dot(n, n) == 0.0f) continue;
        for (int k = 0; k < 3; ++k) {
            const Index i = slot[w.idx[3 * t + k]];
            glm::vec3* list = &planes[static_cast<std::size_t>(i) * kPlanes];
            int& used = plane_count[i];
            bool known = false;
            for (int j = 0; j < used && !known; ++j) known = glm::dot(list[j], n) > 0.9998f;
            if (!known && used < kPlanes) list[used++] = n;
        }
    }
    std::vector<Index> moved_to(vertices.size());
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        glm::vec3 offset(0.0f);
        const glm::vec3* list = &planes[i * kPlanes];
        if (plane_count[i] > 0) {
            glm::vec3 sum(0.0f);
            for (int j = 0; j < plane_count[i]; ++j) sum += list[j];
            const glm::vec3 n = unit_or_zero(sum);
            float c = 1.0f;
            for (int j = 0; j < plane_count[i]; ++j) c = std::min(c, glm::dot(n, list[j]));
            offset = n * (distance / std::max(c, 0.25f));
        }
        moved_to[i] = w.add_vertex(w.pos[vertices[i]] + offset);
    }
    const auto moved = [&](Index v) { return moved_to[slot[v]]; };

    if (distance < 0.0f) {
        // How far the object reaches behind the faces: pushing in farther breaks out of its far side.
        const glm::vec3 n = unit_or_zero(area_normal(w, group));
        const glm::vec3 c = area_center(w, group);
        float behind = 0.0f;
        for (const glm::vec3& p : original) behind = std::max(behind, glm::dot(c - p, n));
        if (glm::dot(n, n) > 0.0f && -distance >= behind * 0.999f) {
            result.warnings.push_back("pushed in " + meters(-distance) + " m, but the object is only " + meters(behind) +
                                      " m deep behind these faces, so they come out of its far side; to cut a hole through it use a boolean");
        }
    }

    for (const Index t : group) {
        for (int k = 0; k < 3; ++k) w.idx[3 * t + k] = moved(w.idx[3 * t + k]);
    }
    for (const RimEdge& e : rim) {
        const glm::vec3 wall = unit_or_zero(glm::cross(w.pos[e.b] - w.pos[e.a], w.pos[moved(e.b)] - w.pos[e.a]));
        w.add_triangle(e.a, e.b, moved(e.b), wall);
        w.add_triangle(e.a, moved(e.b), moved(e.a), wall);
    }
}

// Splits each picked face into a grid of cells (see FaceEdit::columns) and returns the cells as
// groups. Neighbouring triangles get the new points on their shared edges, so no gap opens.
std::vector<std::vector<Index>> split_into_grid(Work& w, const FaceMesh& faces, const std::vector<bool>& selected, int columns, int rows) {
    const std::size_t count = w.idx.size() / 3;
    std::vector<std::vector<Index>> triangles_of(faces.face_count());
    for (std::size_t t = 0; t < count; ++t) {
        if (selected[faces.face_of[t]]) triangles_of[faces.face_of[t]].push_back(static_cast<Index>(t));
    }
    std::vector<bool> dead(count, false);
    // Points added along an edge, from its lower-numbered end to the other.
    std::unordered_map<std::uint64_t, std::vector<Index>> edge_points;
    const auto points_on = [&](Index a, Index b, int pieces) {
        const Index lo = std::min(a, b), hi = std::max(a, b);
        auto [it, added] = edge_points.try_emplace(directed(lo, hi));
        if (added) {
            for (int k = 1; k < pieces; ++k) {
                const float f = static_cast<float>(k) / static_cast<float>(pieces);
                it->second.push_back(w.add_vertex(w.pos[lo] * (1.0f - f) + w.pos[hi] * f));
            }
        } else if (it->second.size() != static_cast<std::size_t>(pieces - 1)) {
            throw std::invalid_argument("two picked faces share an edge that their grids split differently; give them the same number of cells along it");
        }
        std::vector<Index> points = it->second;
        if (a != lo) std::reverse(points.begin(), points.end());
        return points;
    };

    struct Cell {
        Index corner[4];
        glm::vec3 normal;
    };
    std::vector<Cell> cells;
    for (std::size_t f = 0; f < faces.face_count(); ++f) {
        if (!selected[f]) continue;
        for (const Index t : triangles_of[f]) dead[t] = true;
        // The face's outline, then its corners.
        std::unordered_map<Index, Index> next;
        for (const RimEdge& e : rim_of(w, triangles_of[f])) next[e.a] = e.b;
        std::vector<Index> loop;
        Index v = next.begin()->first;
        do {
            loop.push_back(v);
            const auto it = next.find(v);
            if (it == next.end() || loop.size() > next.size()) throw std::invalid_argument("a picked face has an outline a grid cannot follow");
            v = it->second;
        } while (v != loop.front());
        if (loop.size() != 4 || next.size() != 4) {
            throw std::invalid_argument("a grid needs faces with four corners and nothing else on their edges; one of the picked faces has " +
                                        std::to_string(loop.size()) + " points around it");
        }
        // Start from the bottom edge (on a wall) or the edge most along x (on a level face).
        const glm::vec3 n = faces.normal[f];
        int start = 0;
        float best = std::numeric_limits<float>::infinity();
        for (int i = 0; i < 4; ++i) {
            const glm::vec3 a = w.pos[loop[i]], b = w.pos[loop[(i + 1) % 4]];
            const glm::vec3 d = unit_or_zero(b - a);
            const float score = std::abs(n.z) > 0.9f ? -d.x : std::abs(d.z) * 10.0f + 0.5f * (a.z + b.z);
            if (score < best - 1e-6f) {
                best = score;
                start = i;
            }
        }
        const Index c0 = loop[start], c1 = loop[(start + 1) % 4], c2 = loop[(start + 2) % 4], c3 = loop[(start + 3) % 4];
        const std::vector<Index> bottom = points_on(c0, c1, columns), top = points_on(c3, c2, columns);
        const std::vector<Index> left = points_on(c0, c3, rows), right = points_on(c1, c2, rows);
        std::vector<Index> grid(static_cast<std::size_t>((columns + 1) * (rows + 1)));
        const auto at = [&](int i, int j) -> Index& { return grid[static_cast<std::size_t>(j * (columns + 1) + i)]; };
        for (int j = 0; j <= rows; ++j) {
            for (int i = 0; i <= columns; ++i) {
                Index& p = at(i, j);
                if (j == 0) {
                    p = i == 0 ? c0 : i == columns ? c1 : bottom[i - 1];
                } else if (j == rows) {
                    p = i == 0 ? c3 : i == columns ? c2 : top[i - 1];
                } else if (i == 0) {
                    p = left[j - 1];
                } else if (i == columns) {
                    p = right[j - 1];
                } else {
                    const float u = static_cast<float>(i) / static_cast<float>(columns), s = static_cast<float>(j) / static_cast<float>(rows);
                    p = w.add_vertex(w.pos[c0] * ((1 - u) * (1 - s)) + w.pos[c1] * (u * (1 - s)) + w.pos[c2] * (u * s) + w.pos[c3] * ((1 - u) * s));
                }
            }
        }
        for (int j = 0; j < rows; ++j) {
            for (int i = 0; i < columns; ++i) cells.push_back({{at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)}, n});
        }
    }

    // Rebuild the triangle list: untouched triangles, neighbours re-cut through the new points, cells.
    Work out{std::move(w.pos), {}, {}};
    for (std::size_t t = 0; t < count; ++t) {
        if (dead[t]) continue;
        std::vector<Index> polygon;
        for (int k = 0; k < 3; ++k) {
            const Index a = w.idx[3 * t + k], b = w.idx[3 * t + (k + 1) % 3];
            polygon.push_back(a);
            const auto it = edge_points.find(directed(std::min(a, b), std::max(a, b)));
            if (it == edge_points.end()) continue;
            if (a < b) {
                polygon.insert(polygon.end(), it->second.begin(), it->second.end());
            } else {
                polygon.insert(polygon.end(), it->second.rbegin(), it->second.rend());
            }
        }
        if (polygon.size() == 3) {
            out.add_triangle(polygon[0], polygon[1], polygon[2], w.plane[t]);
            continue;
        }
        const glm::vec3 n = w.plane[t];
        const glm::vec3 helper = std::abs(n.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
        const glm::vec3 ax = glm::normalize(glm::cross(n, helper));
        const glm::vec3 ay = glm::cross(n, ax);
        manifold::SimplePolygonIdx outline;
        for (const Index p : polygon) outline.push_back({manifold::vec2(glm::dot(out.pos[p], ax), glm::dot(out.pos[p], ay)), static_cast<int>(p)});
        std::vector<manifold::ivec3> pieces;
        try {
            pieces = manifold::TriangulateIdx({outline});
        } catch (const std::exception&) {
        }
        if (pieces.size() != polygon.size() - 2) throw std::invalid_argument("could not join the grid to the faces around it");
        for (const manifold::ivec3& p : pieces) out.add_triangle(static_cast<Index>(p[0]), static_cast<Index>(p[1]), static_cast<Index>(p[2]), n);
    }
    std::vector<std::vector<Index>> groups;
    for (const Cell& c : cells) {
        const Index first = static_cast<Index>(out.idx.size() / 3);
        out.add_triangle(c.corner[0], c.corner[1], c.corner[2], c.normal);
        out.add_triangle(c.corner[0], c.corner[2], c.corner[3], c.normal);
        groups.push_back({first, first + 1});
    }
    w = std::move(out);
    return groups;
}

// Joins the triangles of each flat face into one polygon again and triangulates it afresh, leaving
// out vertices that only sit in the middle of a face or partway along a straight edge (an extruded
// wall continues the side below it: one face, one straight corner edge). Bevels then see plain
// corners, and there are fewer triangles. Leaves the geometry as it is where it cannot.
SharedVertexMesh tidy(const SharedVertexMesh& geometry, bool& closed) {
    const FaceMesh faces = flat_faces(geometry);
    closed = faces.closed;
    if (!faces.manifold) return geometry;
    const std::vector<glm::vec3>& pos = faces.geometry.positions;
    const std::vector<Index>& idx = faces.geometry.indices;
    const std::size_t count = idx.size() / 3;
    const std::size_t face_count = faces.face_count();

    // The triangles of each face, listed together.
    std::vector<Index> first(face_count + 1, 0);
    for (std::size_t t = 0; t < count; ++t) ++first[faces.face_of[t] + 1];
    for (std::size_t f = 0; f < face_count; ++f) first[f + 1] += first[f];
    std::vector<Index> members(count);
    {
        std::vector<Index> fill(first.begin(), first.end() - 1);
        for (std::size_t t = 0; t < count; ++t) members[fill[faces.face_of[t]]++] = static_cast<Index>(t);
    }

    // A face's outline: its edges with no triangle of the same face across, sorted by their start.
    // False if the face touches itself at a corner (two edges leave one vertex).
    using Edge = std::pair<Index, Index>;
    std::vector<Edge> rim;
    const auto outline = [&](std::size_t f) {
        rim.clear();
        for (Index i = first[f]; i < first[f + 1]; ++i) {
            const Index t = members[i];
            for (int k = 0; k < 3; ++k) {
                const Index u = faces.neighbour[3 * t + k];
                if (u == kNone || faces.face_of[u] != f) rim.emplace_back(idx[3 * t + k], idx[3 * t + (k + 1) % 3]);
            }
        }
        std::sort(rim.begin(), rim.end());
        for (std::size_t i = 1; i < rim.size(); ++i) {
            if (rim[i].first == rim[i - 1].first) return false;
        }
        return true;
    };
    const auto next_of = [&](Index v) {
        const auto it = std::lower_bound(rim.begin(), rim.end(), Edge(v, 0));
        return it != rim.end() && it->first == v ? it->second : kNone;
    };

    // A vertex can go if every face around it has it inside or on a straight stretch of its outline.
    std::vector<bool> removable(pos.size(), true);
    std::vector<bool> keep_face(face_count, false);  // left as it is
    const auto keep_vertices_of = [&](std::size_t f) {
        for (Index i = first[f]; i < first[f + 1]; ++i) {
            for (int k = 0; k < 3; ++k) removable[idx[3 * members[i] + k]] = false;
        }
    };
    for (std::size_t f = 0; f < face_count; ++f) {
        if (first[f + 1] - first[f] < 2 || !outline(f)) {
            keep_face[f] = true;
            keep_vertices_of(f);
            continue;
        }
        for (const auto& [p, v] : rim) {
            const Index n = next_of(v);
            if (n == kNone) {
                keep_face[f] = true;
                keep_vertices_of(f);
                break;
            }
            const glm::vec3 in = pos[v] - pos[p], out = pos[n] - pos[v];
            const bool straight = glm::dot(in, out) > 0.0f && glm::length(glm::cross(in, out)) <= 1e-5f * glm::length(in) * glm::length(out);
            if (!straight) removable[v] = false;
        }
    }
    if (std::none_of(removable.begin(), removable.end(), [](bool b) { return b; })) return geometry;

    // Triangulate the faces that lose vertices. A face that will not triangulate keeps its own
    // triangles, and so its vertices (the faces next to it must keep them too): go round again.
    std::vector<std::vector<Index>> fresh(face_count);
    for (int round = 0;; ++round) {
        if (round == 8) return geometry;
        bool changed = false;
        for (std::size_t f = 0; f < face_count; ++f) {
            fresh[f].clear();
            if (keep_face[f]) continue;
            bool loses = false;
            for (Index i = first[f]; i < first[f + 1] && !loses; ++i) {
                for (int k = 0; k < 3; ++k) loses = loses || removable[idx[3 * members[i] + k]];
            }
            if (!loses) continue;
            outline(f);
            const glm::vec3 n = faces.normal[f];
            const glm::vec3 helper = std::abs(n.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
            const glm::vec3 ax = glm::normalize(glm::cross(n, helper));
            const glm::vec3 ay = glm::cross(n, ax);
            manifold::PolygonsIdx polygons;
            std::size_t total = 0;
            bool ok = true;
            std::vector<bool> traced(rim.size(), false);
            for (std::size_t s = 0; s < rim.size() && ok; ++s) {
                if (traced[s]) continue;
                manifold::SimplePolygonIdx polygon;
                std::size_t e = s;
                for (std::size_t guard = 0; !traced[e]; ++guard) {
                    traced[e] = true;
                    const Index v = rim[e].first;
                    if (!removable[v]) polygon.push_back({manifold::vec2(glm::dot(pos[v], ax), glm::dot(pos[v], ay)), static_cast<int>(v)});
                    e = static_cast<std::size_t>(std::lower_bound(rim.begin(), rim.end(), Edge(rim[e].second, 0)) - rim.begin());
                    if (guard > rim.size()) ok = false;
                }
                if (e != s || polygon.size() < 3) ok = false;
                total += polygon.size();
                polygons.push_back(std::move(polygon));
            }
            std::vector<manifold::ivec3> result;
            if (ok) {
                try {
                    result = manifold::TriangulateIdx(polygons);
                } catch (const std::exception&) {
                    ok = false;
                }
            }
            // One outline with h holes and n corners in all makes n + 2h - 2 triangles.
            ok = ok && result.size() == total + 2 * (polygons.size() - 1) - 2;
            for (std::size_t i = 0; ok && i < result.size(); ++i) {
                const Index a = static_cast<Index>(result[i][0]), b = static_cast<Index>(result[i][1]), c = static_cast<Index>(result[i][2]);
                ok = glm::dot(glm::cross(pos[b] - pos[a], pos[c] - pos[a]), n) > 0.0f;
                fresh[f].insert(fresh[f].end(), {a, b, c});
            }
            if (!ok) {
                keep_face[f] = true;
                keep_vertices_of(f);
                fresh[f].clear();
                changed = true;
            }
        }
        if (!changed) break;
    }

    SharedVertexMesh out;
    std::vector<Index> remap(pos.size(), kNone);
    const auto emit = [&](Index v) {
        if (remap[v] == kNone) {
            remap[v] = static_cast<Index>(out.positions.size());
            out.positions.push_back(pos[v]);
        }
        out.indices.push_back(remap[v]);
    };
    for (std::size_t f = 0; f < face_count; ++f) {
        if (!fresh[f].empty()) {
            for (const Index v : fresh[f]) emit(v);
        } else {
            for (Index i = first[f]; i < first[f + 1]; ++i) {
                for (int k = 0; k < 3; ++k) emit(idx[3 * members[i] + k]);
            }
        }
    }
    return out;
}

}  // namespace

FaceMesh flat_faces(SharedVertexMesh geometry, float angle_degrees) {
    FaceMesh faces;
    faces.geometry = std::move(geometry);
    const std::vector<glm::vec3>& pos = faces.geometry.positions;
    const std::vector<Index>& idx = faces.geometry.indices;
    const std::size_t count = idx.size() / 3;

    std::vector<glm::vec3> normal(count);
    std::vector<float> area(count);
    Bounds bounds;
    for (const glm::vec3& p : pos) bounds.expand(p);
    const float tolerance = 1e-4f * glm::length(bounds.size()) + 1e-7f;
    for (std::size_t t = 0; t < count; ++t) {
        const glm::vec3 c = cross_of(pos, idx, t);
        area[t] = 0.5f * glm::length(c);
        normal[t] = unit_or_zero(c);
    }
    faces.neighbour = neighbours(idx, pos.size(), faces.closed, faces.manifold);
    const float cos_limit = std::cos(glm::radians(angle_degrees));

    faces.face_of.assign(count, kNone);
    std::vector<Index> stack;
    for (std::size_t seed = 0; seed < count; ++seed) {
        if (faces.face_of[seed] != kNone) continue;
        const Index face = static_cast<Index>(faces.normal.size());
        const glm::vec3 n = normal[seed];
        const glm::vec3 origin = pos[idx[3 * seed]];
        faces.face_of[seed] = face;
        stack.assign(1, static_cast<Index>(seed));
        glm::vec3 weighted(0.0f), centered(0.0f), mean(0.0f);
        float total = 0.0f;
        std::size_t members = 0;
        while (!stack.empty()) {
            const Index t = stack.back();
            stack.pop_back();
            const glm::vec3 centroid = (pos[idx[3 * t]] + pos[idx[3 * t + 1]] + pos[idx[3 * t + 2]]) / 3.0f;
            weighted += normal[t] * area[t];
            centered += centroid * area[t];
            total += area[t];
            mean += centroid;
            ++members;
            if (glm::dot(n, n) == 0.0f) continue;  // a collapsed seed stays a face of its own
            for (int k = 0; k < 3; ++k) {
                const Index u = faces.neighbour[3 * t + k];
                if (u == kNone || faces.face_of[u] != kNone) continue;
                const bool collapsed = glm::dot(normal[u], normal[u]) == 0.0f;
                if (!collapsed && glm::dot(normal[u], n) < cos_limit) continue;
                bool in_plane = true;
                for (int j = 0; j < 3 && in_plane; ++j) in_plane = std::abs(glm::dot(pos[idx[3 * u + j]] - origin, n)) <= tolerance;
                if (!in_plane) continue;
                faces.face_of[u] = face;
                stack.push_back(u);
            }
        }
        const glm::vec3 face_normal = unit_or_zero(weighted);
        faces.normal.push_back(glm::dot(face_normal, face_normal) > 0.0f ? face_normal : n);
        faces.center.push_back(total > 0.0f ? centered / total : mean / static_cast<float>(members));
        faces.area.push_back(total);
    }
    return faces;
}

std::vector<bool> select_faces(const FaceMesh& faces, const FaceQuery& query) {
    const std::size_t count = faces.face_count();
    std::vector<bool> picked(count, true);
    glm::vec3 direction(0.0f);
    if (query.facing) {
        direction = unit_or_zero(*query.facing);
        const float cos_limit = std::cos(glm::radians(query.angle));
        for (std::size_t f = 0; f < count; ++f) picked[f] = glm::dot(faces.normal[f], direction) >= cos_limit - 1e-6f;
    }
    if (query.within) {
        const Bounds& box = *query.within;
        const float slack = 1e-5f * (glm::length(box.size()) + 1.0f);
        for (std::size_t f = 0; f < count; ++f) {
            const glm::vec3& c = faces.center[f];
            for (int k = 0; k < 3; ++k) {
                if (c[k] < box.min[k] - slack || c[k] > box.max[k] + slack) picked[f] = false;
            }
        }
    }
    if (query.outermost && query.facing) {
        float best = -std::numeric_limits<float>::infinity();
        Bounds bounds;
        for (const glm::vec3& p : faces.geometry.positions) bounds.expand(p);
        for (std::size_t f = 0; f < count; ++f) {
            if (picked[f]) best = std::max(best, glm::dot(faces.center[f], direction));
        }
        const float slack = 1e-3f * glm::length(bounds.size()) + 1e-6f;
        for (std::size_t f = 0; f < count; ++f) {
            if (picked[f] && glm::dot(faces.center[f], direction) < best - slack) picked[f] = false;
        }
    }
    if (query.at) {
        const std::vector<glm::vec3>& pos = faces.geometry.positions;
        const std::vector<Index>& idx = faces.geometry.indices;
        Index nearest = kNone;
        float best = std::numeric_limits<float>::infinity();
        for (std::size_t t = 0; t < idx.size() / 3; ++t) {
            const Index f = faces.face_of[t];
            if (!picked[f]) continue;
            const glm::vec3 q = closest_on_triangle(*query.at, pos[idx[3 * t]], pos[idx[3 * t + 1]], pos[idx[3 * t + 2]]);
            const float d = glm::dot(q - *query.at, q - *query.at);
            if (d < best) {
                best = d;
                nearest = f;
            }
        }
        std::fill(picked.begin(), picked.end(), false);
        if (nearest != kNone) picked[nearest] = true;
    }
    return picked;
}

FaceEditResult edit_faces(const FaceMesh& faces, const std::vector<bool>& selected, const FaceEdit& edit) {
    if (selected.size() != faces.face_count()) throw std::invalid_argument("face selection does not match the mesh");
    const std::vector<glm::vec3>& original = faces.geometry.positions;
    Work w{original, faces.geometry.indices, {}};
    const std::size_t count = w.idx.size() / 3;
    w.plane.resize(count);
    for (std::size_t t = 0; t < count; ++t) w.plane[t] = unit_or_zero(cross_of(w.pos, w.idx, t));

    // Groups of triangles that move together: each flat face, or each run of picked faces that share edges.
    std::vector<std::vector<Index>> groups;
    if (edit.columns < 1 || edit.rows < 1) throw std::invalid_argument("a grid needs at least 1 column and 1 row");
    if (edit.columns > 1 || edit.rows > 1) {
        groups = split_into_grid(w, faces, selected, edit.columns, edit.rows);
    } else if (edit.individual) {
        std::vector<Index> group_of(faces.face_count(), kNone);
        for (std::size_t t = 0; t < count; ++t) {
            const Index f = faces.face_of[t];
            if (!selected[f]) continue;
            if (group_of[f] == kNone) {
                group_of[f] = static_cast<Index>(groups.size());
                groups.emplace_back();
            }
            groups[group_of[f]].push_back(static_cast<Index>(t));
        }
    } else {
        std::vector<bool> seen(count, false);
        for (std::size_t seed = 0; seed < count; ++seed) {
            if (seen[seed] || !selected[faces.face_of[seed]]) continue;
            std::vector<Index> group;
            std::vector<Index> stack{static_cast<Index>(seed)};
            seen[seed] = true;
            while (!stack.empty()) {
                const Index t = stack.back();
                stack.pop_back();
                group.push_back(t);
                for (int k = 0; k < 3; ++k) {
                    const Index u = faces.neighbour[3 * t + k];
                    if (u == kNone || seen[u] || !selected[faces.face_of[u]]) continue;
                    seen[u] = true;
                    stack.push_back(u);
                }
            }
            std::sort(group.begin(), group.end());
            groups.push_back(std::move(group));
        }
    }
    if (groups.empty()) throw std::invalid_argument("no faces are picked");

    FaceEditResult result;
    if (edit.inset != 0.0f) {
        if (!(edit.inset > 0.0f)) throw std::invalid_argument("'inset' must be greater than 0");
        for (const auto& group : groups) inset_group(w, group, edit.inset, result);
    }
    if (edit.extrude != 0.0f) {
        for (const auto& group : groups) extrude_group(w, group, edit.extrude, original, result);
    }
    // Scale and move each vertex once, even where groups share it.
    std::vector<bool> done(w.pos.size(), false);
    if (edit.scale != glm::vec3(1.0f)) {
        for (const auto& group : groups) {
            const glm::vec3 center = area_center(w, group);
            for (const Index v : vertices_of(w, group)) {
                if (done[v]) continue;
                done[v] = true;
                w.pos[v] = center + (w.pos[v] - center) * edit.scale;
            }
        }
    }
    if (edit.move != glm::vec3(0.0f)) {
        std::fill(done.begin(), done.end(), false);
        for (const auto& group : groups) {
            for (const Index v : vertices_of(w, group)) {
                if (done[v]) continue;
                done[v] = true;
                w.pos[v] += edit.move;
            }
        }
    }

    // Report where the picked faces are now.
    glm::vec3 normal(0.0f), center(0.0f);
    float total = 0.0f;
    for (const auto& group : groups) {
        for (const Index t : group) {
            const glm::vec3 c = cross_of(w.pos, w.idx, t);
            const float area = glm::length(c);
            normal += c;
            center += (w.pos[w.idx[3 * t]] + w.pos[w.idx[3 * t + 1]] + w.pos[w.idx[3 * t + 2]]) * (area / 3.0f);
            total += area;
            ++result.triangles;
        }
    }
    result.area = 0.5f * total;
    if (total > 0.0f) {
        result.center = center / total;
        if (glm::length(normal) > 0.98f * total) result.normal = glm::normalize(normal);
    } else {
        result.center = area_center(w, groups.front());
    }

    // Keep only the vertices still in use.
    Mesh mesh;
    std::vector<Index> remap(w.pos.size(), kNone);
    mesh.indices.reserve(w.idx.size());
    for (const Index v : w.idx) {
        if (remap[v] == kNone) {
            remap[v] = static_cast<Index>(mesh.positions.size());
            mesh.positions.push_back(w.pos[v]);
        }
        mesh.indices.push_back(remap[v]);
    }
    // Merge vertices that met only when a face was scaled to a point or a line.
    SharedVertexMesh merged;
    if (edit.scale.x < 1e-4f || edit.scale.y < 1e-4f || edit.scale.z < 1e-4f) {
        merged = weld(mesh);
    } else {
        merged.positions = std::move(mesh.positions);
        merged.indices = std::move(mesh.indices);
    }
    result.geometry = tidy(merged, result.closed);
    return result;
}

}  // namespace shapeword::ops
