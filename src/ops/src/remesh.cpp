#include "shapeword/ops/remesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::ops {

namespace {

using Index = std::uint32_t;

std::uint64_t cell_key(std::int64_t x, std::int64_t y, std::int64_t z) {
    const auto part = [](std::int64_t v) { return static_cast<std::uint64_t>(v) & 0x1fffffu; };
    return part(x) | (part(y) << 21) | (part(z) << 42);
}

// Triangles over shared vertices, without the ones that collapsed, and with pairs that lie on top of
// each other removed: two facing opposite ways are a wall of no thickness (both go), two facing the
// same way are one triangle twice (one goes).
std::vector<Index> clean_triangles(const std::vector<Index>& indices) {
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> by_corners;  // sorted corners -> triangles
    std::vector<char> keep(indices.size() / 3, 1);
    const auto corners_key = [](Index a, Index b, Index c) {
        Index s[3] = {a, b, c};
        std::sort(s, s + 3);
        return (static_cast<std::uint64_t>(s[0]) * 0x9E3779B97F4A7C15ull) ^ (static_cast<std::uint64_t>(s[1]) << 21) ^
               (static_cast<std::uint64_t>(s[2]) << 42) ^ s[2];
    };
    const auto same_corners = [&](std::size_t t, std::size_t u) {
        Index a[3] = {indices[t * 3], indices[t * 3 + 1], indices[t * 3 + 2]};
        Index b[3] = {indices[u * 3], indices[u * 3 + 1], indices[u * 3 + 2]};
        std::sort(a, a + 3);
        std::sort(b, b + 3);
        return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
    };
    const auto same_turn = [&](std::size_t t, std::size_t u) {
        for (int r = 0; r < 3; ++r) {
            if (indices[t * 3] == indices[u * 3 + r] && indices[t * 3 + 1] == indices[u * 3 + (r + 1) % 3]) return true;
        }
        return false;
    };
    for (std::size_t t = 0; t * 3 < indices.size(); ++t) {
        const Index a = indices[t * 3], b = indices[t * 3 + 1], c = indices[t * 3 + 2];
        if (a == b || b == c || a == c) {
            keep[t] = 0;
            continue;
        }
        std::vector<std::size_t>& list = by_corners[corners_key(a, b, c)];
        bool twin = false;
        for (std::size_t& other : list) {
            if (other == SIZE_MAX || !same_corners(t, other)) continue;
            if (!same_turn(t, other)) {
                keep[other] = 0;  // the two cancel
                other = SIZE_MAX;
            }
            keep[t] = 0;
            twin = true;
            break;
        }
        if (!twin) list.push_back(t);
    }
    std::vector<Index> out;
    out.reserve(indices.size());
    for (std::size_t t = 0; t < keep.size(); ++t) {
        if (keep[t]) out.insert(out.end(), {indices[t * 3], indices[t * 3 + 1], indices[t * 3 + 2]});
    }
    return out;
}

// ---- decimate -------------------------------------------------------------------------------------

// A symmetric 4x4 matrix: the sum of squared distances to a set of planes.
struct Quadric {
    double a2 = 0, ab = 0, ac = 0, ad = 0, b2 = 0, bc = 0, bd = 0, c2 = 0, cd = 0, d2 = 0;

    void add_plane(const glm::dvec3& n, double d, double weight) {
        a2 += weight * n.x * n.x;
        ab += weight * n.x * n.y;
        ac += weight * n.x * n.z;
        ad += weight * n.x * d;
        b2 += weight * n.y * n.y;
        bc += weight * n.y * n.z;
        bd += weight * n.y * d;
        c2 += weight * n.z * n.z;
        cd += weight * n.z * d;
        d2 += weight * d * d;
    }
    Quadric& operator+=(const Quadric& q) {
        a2 += q.a2, ab += q.ab, ac += q.ac, ad += q.ad, b2 += q.b2, bc += q.bc, bd += q.bd, c2 += q.c2, cd += q.cd, d2 += q.d2;
        return *this;
    }
    double error(const glm::dvec3& v) const {
        return a2 * v.x * v.x + 2 * ab * v.x * v.y + 2 * ac * v.x * v.z + 2 * ad * v.x + b2 * v.y * v.y + 2 * bc * v.y * v.z +
               2 * bd * v.y + c2 * v.z * v.z + 2 * cd * v.z + d2;
    }
    // The point of least error, if the planes pin one down.
    bool best(glm::dvec3& out) const {
        const double det = a2 * (b2 * c2 - bc * bc) - ab * (ab * c2 - bc * ac) + ac * (ab * bc - b2 * ac);
        const double scale = std::max({std::abs(a2), std::abs(b2), std::abs(c2), 1e-300});
        if (std::abs(det) < 1e-9 * scale * scale * scale) return false;
        const double x = -(ad * (b2 * c2 - bc * bc) - ab * (bd * c2 - bc * cd) + ac * (bd * bc - b2 * cd)) / det;
        const double y = -(a2 * (bd * c2 - cd * bc) - ad * (ab * c2 - bc * ac) + ac * (ab * cd - bd * ac)) / det;
        const double z = -(a2 * (b2 * cd - bc * bd) - ab * (ab * cd - bd * ac) + ad * (ab * bc - b2 * ac)) / det;
        out = {x, y, z};
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
    }
};

struct Candidate {
    double cost;
    Index u, v;
};

// Quadric edge collapse in passes: each pass sorts the edges by cost and collapses the cheapest,
// skipping any edge at a vertex an earlier collapse of the same pass kept (its cost is out of date).
class Decimator {
public:
    explicit Decimator(const SharedVertexMesh& g) : positions_(g.positions.begin(), g.positions.end()) {
        const std::size_t vertices = positions_.size(), triangles = g.indices.size() / 3;
        faces_.resize(triangles);
        alive_.assign(triangles, 1);
        quadric_.resize(vertices);
        dead_.assign(vertices, 0);
        border_.assign(vertices, 0);
        std::vector<std::uint32_t> count(vertices + 1, 0);
        for (std::size_t t = 0; t < triangles; ++t) {
            faces_[t] = {g.indices[t * 3], g.indices[t * 3 + 1], g.indices[t * 3 + 2]};
            for (const Index v : faces_[t]) ++count[v];
            const glm::dvec3 n = normal(faces_[t]);
            const double length = glm::length(n);
            if (!(length > 0.0)) continue;
            const glm::dvec3 unit = n / length;
            Quadric q;
            q.add_plane(unit, -glm::dot(unit, positions_[faces_[t][0]]), 0.5 * length);
            for (const Index v : faces_[t]) quadric_[v] += q;
        }
        faces_of_.resize(vertices);
        for (std::size_t v = 0; v < vertices; ++v) faces_of_[v].reserve(count[v]);
        for (std::size_t t = 0; t < triangles; ++t) {
            for (const Index v : faces_[t]) faces_of_[v].push_back(static_cast<Index>(t));
        }
        // Open edges: a directed edge whose reverse no face has. A steep plane along each keeps the
        // border where it is.
        std::vector<std::uint64_t> directed;
        directed.reserve(triangles * 3);
        for (const auto& f : faces_) {
            for (int k = 0; k < 3; ++k) directed.push_back((static_cast<std::uint64_t>(f[k]) << 32) | f[(k + 1) % 3]);
        }
        std::sort(directed.begin(), directed.end());
        for (std::size_t t = 0; t < triangles; ++t) {
            const auto& f = faces_[t];
            const glm::dvec3 n = normal(f);
            if (!(glm::length(n) > 0.0)) continue;
            for (int k = 0; k < 3; ++k) {
                const Index a = f[k], b = f[(k + 1) % 3];
                if (std::binary_search(directed.begin(), directed.end(), (static_cast<std::uint64_t>(b) << 32) | a)) continue;
                border_[a] = border_[b] = 1;
                const glm::dvec3 along = positions_[b] - positions_[a];
                glm::dvec3 side = glm::cross(along, n);
                const double l = glm::length(side);
                if (!(l > 0.0)) continue;
                side /= l;
                Quadric q;
                q.add_plane(side, -glm::dot(side, positions_[a]), 100.0 * glm::dot(along, along));
                quadric_[a] += q;
                quadric_[b] += q;
            }
        }
        living_ = triangles;
    }

    void run(std::size_t target) {
        std::vector<Candidate> edges;
        std::vector<char> locked(positions_.size(), 0);
        std::vector<Index> touched;
        while (living_ > target) {
            // Every edge once, with its cost.
            edges.clear();
            for (std::size_t t = 0; t < faces_.size(); ++t) {
                if (!alive_[t]) continue;
                const auto& f = faces_[t];
                for (int k = 0; k < 3; ++k) {
                    const Index a = f[k], b = f[(k + 1) % 3];
                    // An inner edge appears in two faces, once each way: take it from the face where
                    // it runs low to high. An open edge appears once.
                    if (a > b && !(border_[a] && border_[b])) continue;
                    glm::dvec3 to;
                    edges.push_back({plan(a, b, to), std::min(a, b), std::max(a, b)});
                }
            }
            if (edges.empty()) break;
            // The cheapest half of what is still to go, in order.
            const std::size_t wanted = std::min(edges.size(), std::max<std::size_t>((living_ - target) / 2, 1));
            const auto by_cost = [](const Candidate& x, const Candidate& y) { return x.cost < y.cost || (x.cost == y.cost && (x.u < y.u || (x.u == y.u && x.v < y.v))); };
            std::nth_element(edges.begin(), edges.begin() + static_cast<std::ptrdiff_t>(wanted - 1), edges.end(), by_cost);
            std::sort(edges.begin(), edges.begin() + static_cast<std::ptrdiff_t>(wanted), by_cost);
            std::size_t collapsed = 0;
            for (std::size_t e = 0; e < wanted && living_ > target; ++e) {
                const Index u = edges[e].u, v = edges[e].v;
                if (dead_[u] || dead_[v] || locked[u] || locked[v]) continue;
                glm::dvec3 to;
                plan(u, v, to);
                if (!can_collapse(u, v, to)) continue;
                // The edges at u now cost something else: leave them for the next pass. (No other
                // edge's cost changes; whether it may still collapse is checked when its turn comes.)
                collapse(u, v, to);
                locked[u] = 1;
                touched.push_back(u);
                ++collapsed;
            }
            for (const Index w : touched) locked[w] = 0;
            touched.clear();
            if (collapsed == 0) break;  // nothing more can go without harm
        }
    }

    SharedVertexMesh result() const {
        SharedVertexMesh out;
        std::vector<Index> remap(positions_.size(), UINT32_MAX);
        for (std::size_t t = 0; t < faces_.size(); ++t) {
            if (!alive_[t]) continue;
            for (const Index v : faces_[t]) {
                if (remap[v] == UINT32_MAX) {
                    remap[v] = static_cast<Index>(out.positions.size());
                    out.positions.push_back(glm::vec3(positions_[v]));
                }
                out.indices.push_back(remap[v]);
            }
        }
        return out;
    }

private:
    glm::dvec3 normal(const std::array<Index, 3>& f) const {
        return glm::cross(positions_[f[1]] - positions_[f[0]], positions_[f[2]] - positions_[f[0]]);
    }

    double plan(Index u, Index v, glm::dvec3& to) const {
        Quadric q = quadric_[u];
        q += quadric_[v];
        const glm::dvec3 pu = positions_[u], pv = positions_[v];
        // A border vertex stays on the border: never pull it inside.
        if (border_[u] != border_[v]) {
            to = border_[u] ? pu : pv;
            return std::max(q.error(to), 0.0);
        }
        double best = std::numeric_limits<double>::max();
        glm::dvec3 optimal;
        if (q.best(optimal) && glm::length(optimal - 0.5 * (pu + pv)) <= 2.0 * glm::length(pu - pv) + 1e-12) {
            best = q.error(optimal);
            to = optimal;
        }
        for (const glm::dvec3& p : {pu, pv, 0.5 * (pu + pv)}) {
            const double e = q.error(p);
            if (e < best) {
                best = e;
                to = p;
            }
        }
        return std::max(best, 0.0);
    }

    void neighbours(Index v, std::vector<Index>& out) const {
        out.clear();
        for (const Index t : faces_of_[v]) {
            if (!alive_[t]) continue;
            for (const Index w : faces_[t]) {
                if (w != v) out.push_back(w);
            }
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }

    // Leaves the neighbours of u and v in scratch_u_ and scratch_v_.
    bool can_collapse(Index u, Index v, const glm::dvec3& to) {
        // The edge's faces, and the link condition: u and v may share no neighbour but the far
        // corners of those faces, or the surface would pinch.
        int shared_faces = 0;
        for (const Index t : faces_of_[u]) {
            if (!alive_[t]) continue;
            const auto& f = faces_[t];
            if (f[0] == v || f[1] == v || f[2] == v) ++shared_faces;
        }
        if (shared_faces == 0 || shared_faces > 2) return false;
        neighbours(u, scratch_u_);
        neighbours(v, scratch_v_);
        std::size_t common = 0;
        for (std::size_t i = 0, j = 0; i < scratch_u_.size() && j < scratch_v_.size();) {
            if (scratch_u_[i] < scratch_v_[j]) ++i;
            else if (scratch_u_[i] > scratch_v_[j]) ++j;
            else ++common, ++i, ++j;
        }
        if (common != static_cast<std::size_t>(shared_faces)) return false;
        if (shared_faces == 2 && border_[u] && border_[v]) return false;  // would join two borders
        // No face may turn over or become a sliver.
        for (const Index w : {u, v}) {
            for (const Index t : faces_of_[w]) {
                if (!alive_[t]) continue;
                const auto& f = faces_[t];
                if ((f[0] == u || f[1] == u || f[2] == u) && (f[0] == v || f[1] == v || f[2] == v)) continue;
                std::array<glm::dvec3, 3> p;
                for (int k = 0; k < 3; ++k) p[k] = (f[k] == u || f[k] == v) ? to : positions_[f[k]];
                const glm::dvec3 before = normal(f);
                const glm::dvec3 after = glm::cross(p[1] - p[0], p[2] - p[0]);
                const double lb = glm::length(before), la = glm::length(after);
                if (!(la > 0.0) || !(lb > 0.0)) return false;
                if (glm::dot(before, after) < 0.2 * lb * la) return false;
            }
        }
        return true;
    }

    void collapse(Index u, Index v, const glm::dvec3& to) {
        for (const Index t : faces_of_[v]) {
            if (!alive_[t]) continue;
            auto& f = faces_[t];
            if (f[0] == u || f[1] == u || f[2] == u) {
                alive_[t] = 0;
                --living_;
                continue;
            }
            for (Index& w : f) {
                if (w == v) w = u;
            }
            faces_of_[u].push_back(t);
        }
        std::vector<Index>().swap(faces_of_[v]);
        std::vector<Index>& own = faces_of_[u];
        own.erase(std::remove_if(own.begin(), own.end(), [&](Index t) { return !alive_[t]; }), own.end());
        quadric_[u] += quadric_[v];
        positions_[u] = to;
        border_[u] = border_[u] || border_[v];
        dead_[v] = 1;
    }

    std::vector<glm::dvec3> positions_;
    std::vector<std::array<Index, 3>> faces_;
    std::vector<char> alive_;
    std::vector<std::vector<Index>> faces_of_;
    std::vector<Quadric> quadric_;
    std::vector<char> dead_;
    std::vector<char> border_;
    std::size_t living_ = 0;
    std::vector<Index> scratch_u_, scratch_v_;
};

// ---- voxel remesh ---------------------------------------------------------------------------------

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
    const float denominator = 1.0f / (va + vb + vc);
    return a + ab * (vb * denominator) + ac * (vc * denominator);
}

// For each pattern of inside corners of a cell (bit k: corner k = x + 2y + 4z is inside): whether
// the inside corners hang together along the cell's edges, and the outside ones too. Then the cell
// holds one piece of surface, and the mesh built from it is closed and has no pinched edges.
const std::array<bool, 256>& simple_cells() {
    static const std::array<bool, 256> table = [] {
        std::array<bool, 256> t{};
        for (int mask = 0; mask < 256; ++mask) {
            const auto connected = [&](bool inside) {
                int first = -1, count = 0;
                for (int k = 0; k < 8; ++k) {
                    if (((mask >> k) & 1) == static_cast<int>(inside)) {
                        if (first < 0) first = k;
                        ++count;
                    }
                }
                if (count <= 1) return true;
                int reached = 1 << first, frontier = reached;
                while (frontier) {
                    int next = 0;
                    for (int k = 0; k < 8; ++k) {
                        if (!((frontier >> k) & 1)) continue;
                        for (const int bit : {1, 2, 4}) {
                            const int n = k ^ bit;
                            if (((mask >> n) & 1) == static_cast<int>(inside) && !((reached >> n) & 1)) next |= 1 << n;
                        }
                    }
                    reached |= next;
                    frontier = next;
                }
                int all = 0;
                for (int k = 0; k < 8; ++k) {
                    if (((mask >> k) & 1) == static_cast<int>(inside)) all |= 1 << k;
                }
                return reached == all;
            };
            t[static_cast<std::size_t>(mask)] = connected(true) && connected(false);
        }
        return t;
    }();
    return table;
}

struct Grid {
    glm::vec3 origin{0.0f};
    float step = 1.0f;
    std::int64_t nx = 0, ny = 0, nz = 0;
    std::size_t at(std::int64_t i, std::int64_t j, std::int64_t k) const {
        return static_cast<std::size_t>((k * ny + j) * nx + i);
    }
    glm::vec3 point(std::int64_t i, std::int64_t j, std::int64_t k) const {
        return origin + glm::vec3(static_cast<float>(i), static_cast<float>(j), static_cast<float>(k)) * step;
    }
};

Grid grid_for(const Bounds& b, float voxel) {
    Grid g;
    g.step = voxel;
    // Two cells of margin, and a small odd shift so grid lines do not run exactly through the
    // vertices and edges of axis-aligned shapes.
    g.origin = b.min - glm::vec3(2.0f * voxel) - voxel * glm::vec3(0.01373f, 0.02131f, 0.03119f);
    const glm::vec3 span = (b.max - g.origin) / voxel + 2.0f;
    g.nx = static_cast<std::int64_t>(std::ceil(span.x)) + 1;
    g.ny = static_cast<std::int64_t>(std::ceil(span.y)) + 1;
    g.nz = static_cast<std::int64_t>(std::ceil(span.z)) + 1;
    return g;
}

double cells_needed(const Bounds& b, float voxel) {
    const glm::dvec3 span = glm::dvec3(b.size()) / static_cast<double>(voxel) + 6.0;
    return span.x * span.y * span.z;
}

}  // namespace

WeldResult merge_by_distance(const Mesh& mesh, float distance) {
    if (!(distance >= 0.0f) || !std::isfinite(distance)) throw std::invalid_argument("merge distance must be 0 or more");
    WeldResult result;
    const Bounds bounds = mesh.bounds();
    const float size = bounds.empty ? 1.0f : std::max(glm::length(bounds.size()), 1e-6f);
    const float tolerance = std::max(distance, 1e-7f * size);
    const float cell = tolerance;
    std::unordered_map<std::uint64_t, std::vector<Index>> grid;
    SharedVertexMesh shared;
    std::vector<Index> remap(mesh.positions.size());
    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        const glm::vec3& p = mesh.positions[i];
        const auto x = static_cast<std::int64_t>(std::floor(p.x / cell)), y = static_cast<std::int64_t>(std::floor(p.y / cell)),
                   z = static_cast<std::int64_t>(std::floor(p.z / cell));
        Index found = UINT32_MAX;
        for (std::int64_t dx = -1; dx <= 1 && found == UINT32_MAX; ++dx) {
            for (std::int64_t dy = -1; dy <= 1 && found == UINT32_MAX; ++dy) {
                for (std::int64_t dz = -1; dz <= 1 && found == UINT32_MAX; ++dz) {
                    const auto it = grid.find(cell_key(x + dx, y + dy, z + dz));
                    if (it == grid.end()) continue;
                    for (const Index candidate : it->second) {
                        if (glm::length(shared.positions[candidate] - p) <= tolerance) {
                            found = candidate;
                            break;
                        }
                    }
                }
            }
        }
        if (found == UINT32_MAX) {
            found = static_cast<Index>(shared.positions.size());
            shared.positions.push_back(p);
            grid[cell_key(x, y, z)].push_back(found);
        }
        remap[i] = found;
    }
    std::vector<Index> indices(mesh.indices.size());
    for (std::size_t i = 0; i < mesh.indices.size(); ++i) indices[i] = remap[mesh.indices[i]];
    shared.indices = clean_triangles(indices);

    result.merged = mesh.positions.size() - shared.positions.size();
    result.mesh = with_auto_smooth_normals(shared);
    return result;
}

Mesh decimate(const Mesh& mesh, float ratio) {
    if (!(ratio > 0.0f && ratio <= 1.0f)) throw std::invalid_argument("decimate ratio must be greater than 0 and at most 1");
    const SharedVertexMesh welded = weld(mesh);
    if (ratio >= 1.0f || welded.indices.empty()) return mesh;
    Decimator d(welded);
    const auto target = static_cast<std::size_t>(std::ceil(static_cast<double>(welded.indices.size() / 3) * ratio));
    d.run(std::max<std::size_t>(target, 4));
    return with_auto_smooth_normals(d.result());
}

float smallest_voxel_size(const Mesh& mesh) {
    const Bounds b = mesh.bounds();
    if (b.empty) return 0.0f;
    // cells_needed(v) = (sx/v + 6)(sy/v + 6)(sz/v + 6): find the v where it reaches the limit.
    float lo = 1e-9f, hi = std::max({b.size().x, b.size().y, b.size().z, 1e-6f});
    for (int i = 0; i < 100; ++i) {
        const float mid = std::sqrt(lo * hi);
        (cells_needed(b, mid) > static_cast<double>(kMaxRemeshCells) ? lo : hi) = mid;
    }
    return hi * 1.001f;
}

Mesh voxel_remesh(const Mesh& mesh, float voxel_size) {
    if (!(voxel_size > 0.0f) || !std::isfinite(voxel_size)) throw std::invalid_argument("voxel size must be greater than 0");
    const Bounds bounds = mesh.bounds();
    if (bounds.empty || mesh.indices.empty()) throw std::invalid_argument("there is no surface to remesh");
    if (cells_needed(bounds, voxel_size) > static_cast<double>(kMaxRemeshCells)) {
        char text[160];
        std::snprintf(text, sizeof text, "voxel size %.4g m is too small for an object this size: use at least %.4g m", voxel_size,
                      smallest_voxel_size(mesh));
        throw std::invalid_argument(text);
    }
    const Grid g = grid_for(bounds, voxel_size);
    const std::size_t points = static_cast<std::size_t>(g.nx * g.ny * g.nz);
    // Only the corners of cells the surface passes through need an exact distance, and they lie
    // within a cell of it.
    const float band = 1.05f * voxel_size;

    // Distance to the surface, near it. Each triangle visits the grid points within the band of its
    // plane: columns along the axis its normal is closest to, those near its outline, and in each
    // only the few points near the plane.
    std::vector<float> field(points, band);
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const glm::vec3 a = mesh.positions[mesh.indices[t]], b = mesh.positions[mesh.indices[t + 1]], c = mesh.positions[mesh.indices[t + 2]];
        glm::vec3 n = glm::cross(b - a, c - a);
        const float length = glm::length(n);
        if (!(length > 0.0f)) continue;
        n /= length;
        const int d = std::abs(n.x) >= std::abs(n.y) && std::abs(n.x) >= std::abs(n.z) ? 0 : std::abs(n.y) >= std::abs(n.z) ? 1 : 2;
        const int u = (d + 1) % 3, v = (d + 2) % 3;
        const float offset = glm::dot(n, a);
        const glm::vec3 lo = (glm::min(glm::min(a, b), c) - band - g.origin) / g.step;
        const glm::vec3 hi = (glm::max(glm::max(a, b), c) + band - g.origin) / g.step;
        const std::int64_t size[3] = {g.nx, g.ny, g.nz};
        const auto first = [&](int axis) { return std::max<std::int64_t>(0, static_cast<std::int64_t>(std::ceil(lo[axis]))); };
        const auto last = [&](int axis) { return std::min<std::int64_t>(size[axis] - 1, static_cast<std::int64_t>(std::floor(hi[axis]))); };
        // The outline seen along d, its edges as lines with the inside on the positive side.
        const glm::vec2 corner[3] = {{a[u], a[v]}, {b[u], b[v]}, {c[u], c[v]}};
        const float turn = n[d] > 0.0f ? 1.0f : -1.0f;
        glm::vec3 edge_line[3];  // x * q.x + y * q.y + z: distance from the edge's line, inside positive
        for (int k = 0; k < 3; ++k) {
            const glm::vec2 e = corner[(k + 1) % 3] - corner[k];
            const float l = glm::length(e);
            const glm::vec2 inward = l > 0.0f ? turn * glm::vec2(-e.y, e.x) / l : glm::vec2(0.0f);
            edge_line[k] = {inward.x, inward.y, -glm::dot(inward, corner[k])};
        }
        const float reach = band / std::abs(n[d]);
        std::int64_t index[3];
        for (index[u] = first(u); index[u] <= last(u); ++index[u]) {
            for (index[v] = first(v); index[v] <= last(v); ++index[v]) {
                const float qu = g.origin[u] + static_cast<float>(index[u]) * g.step;
                const float qv = g.origin[v] + static_cast<float>(index[v]) * g.step;
                bool near = true;
                for (const glm::vec3& line : edge_line) {
                    if (line.x * qu + line.y * qv + line.z < -band) near = false;
                }
                if (!near) continue;
                const float on_plane = (offset - n[u] * qu - n[v] * qv) / n[d];
                const auto k0 = std::max(first(d), static_cast<std::int64_t>(std::ceil((on_plane - reach - g.origin[d]) / g.step)));
                const auto k1 = std::min(last(d), static_cast<std::int64_t>(std::floor((on_plane + reach - g.origin[d]) / g.step)));
                for (index[d] = k0; index[d] <= k1; ++index[d]) {
                    const glm::vec3 p = g.point(index[0], index[1], index[2]);
                    float& f = field[g.at(index[0], index[1], index[2])];
                    if (std::abs(glm::dot(n, p) - offset) >= f) continue;
                    f = std::min(f, glm::length(closest_on_triangle(p, a, b, c) - p));
                }
            }
        }
    }

    // Inside or out: how many times the surface winds round each point, counted along lines through
    // the grid (entering through a face that looks back along the line adds one). Along each axis in
    // turn, and two of three decide: a hole in the surface misleads only the lines through it.
    std::vector<std::uint8_t> votes(points, 0);
    const std::int64_t size[3] = {g.nx, g.ny, g.nz};
    for (int d = 0; d < 3; ++d) {
        const int u = (d + 1) % 3, v = (d + 2) % 3;  // seen along d, u to the right and v up
        std::vector<std::vector<std::pair<float, int>>> crossings(static_cast<std::size_t>(size[u] * size[v]));
        for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
            glm::vec3 p[3] = {mesh.positions[mesh.indices[t]], mesh.positions[mesh.indices[t + 1]], mesh.positions[mesh.indices[t + 2]]};
            const glm::vec3 n = glm::cross(p[1] - p[0], p[2] - p[0]);
            if (n[d] == 0.0f) continue;
            const int sign = n[d] < 0.0f ? 1 : -1;
            if (n[d] < 0.0f) std::swap(p[1], p[2]);  // counter-clockwise as seen
            const glm::vec2 a(p[0][u], p[0][v]), b(p[1][u], p[1][v]), c(p[2][u], p[2][v]);
            const glm::vec2 origin(g.origin[u], g.origin[v]);
            const glm::vec2 lo = (glm::min(glm::min(a, b), c) - origin) / g.step;
            const glm::vec2 hi = (glm::max(glm::max(a, b), c) - origin) / g.step;
            const auto i0 = std::max<std::int64_t>(0, static_cast<std::int64_t>(std::ceil(lo.x)));
            const auto j0 = std::max<std::int64_t>(0, static_cast<std::int64_t>(std::ceil(lo.y)));
            const auto i1 = std::min<std::int64_t>(size[u] - 1, static_cast<std::int64_t>(std::floor(hi.x)));
            const auto j1 = std::min<std::int64_t>(size[v] - 1, static_cast<std::int64_t>(std::floor(hi.y)));
            // An edge owns the points exactly on it when it is a top or left edge, so a line that
            // hits a shared edge counts it once.
            const auto owns = [](const glm::vec2& from, const glm::vec2& to) { return to.y > from.y || (to.y == from.y && to.x < from.x); };
            const auto edge = [](const glm::vec2& from, const glm::vec2& to, const glm::vec2& q) {
                return static_cast<double>(to.x - from.x) * (q.y - from.y) - static_cast<double>(to.y - from.y) * (q.x - from.x);
            };
            for (std::int64_t j = j0; j <= j1; ++j) {
                for (std::int64_t i = i0; i <= i1; ++i) {
                    const glm::vec2 q = origin + glm::vec2(static_cast<float>(i), static_cast<float>(j)) * g.step;
                    const double w0 = edge(b, c, q), w1 = edge(c, a, q), w2 = edge(a, b, q);
                    if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                    if ((w0 == 0 && !owns(b, c)) || (w1 == 0 && !owns(c, a)) || (w2 == 0 && !owns(a, b))) continue;
                    const double sum = w0 + w1 + w2;
                    if (!(sum > 0)) continue;
                    const float at = static_cast<float>((w0 * p[0][d] + w1 * p[1][d] + w2 * p[2][d]) / sum);
                    crossings[static_cast<std::size_t>(j * size[u] + i)].emplace_back(at, sign);
                }
            }
        }
        std::int64_t index[3];
        for (index[v] = 0; index[v] < size[v]; ++index[v]) {
            for (index[u] = 0; index[u] < size[u]; ++index[u]) {
                std::vector<std::pair<float, int>>& line = crossings[static_cast<std::size_t>(index[v] * size[u] + index[u])];
                if (line.empty()) continue;
                std::sort(line.begin(), line.end());
                int winding = 0;
                std::size_t next = 0;
                for (index[d] = 0; index[d] < size[d]; ++index[d]) {
                    const float at = g.origin[d] + static_cast<float>(index[d]) * g.step;
                    while (next < line.size() && line[next].first < at) winding += line[next++].second;
                    if (winding > 0) ++votes[g.at(index[0], index[1], index[2])];
                }
                std::vector<std::pair<float, int>>().swap(line);
            }
        }
    }
    for (std::size_t q = 0; q < points; ++q) {
        if (votes[q] >= 2) field[q] = -std::max(field[q], 1e-6f * voxel_size);
    }
    std::vector<std::uint8_t>().swap(votes);

    // Cells holding more than one piece of surface (a crack or a thread about one cell wide) are made
    // simple by moving their nearest outside corners inside.
    const std::array<bool, 256>& simple = simple_cells();
    const auto corner = [&](std::int64_t i, std::int64_t j, std::int64_t k, int c) {
        return g.at(i + (c & 1), j + ((c >> 1) & 1), k + ((c >> 2) & 1));
    };
    const auto mask_of = [&](std::int64_t i, std::int64_t j, std::int64_t k) {
        int mask = 0;
        for (int c = 0; c < 8; ++c) {
            if (field[corner(i, j, k, c)] < 0.0f) mask |= 1 << c;
        }
        return mask;
    };
    std::vector<std::array<std::int64_t, 3>> work;
    for (std::int64_t k = 0; k + 1 < g.nz; ++k) {
        for (std::int64_t j = 0; j + 1 < g.ny; ++j) {
            for (std::int64_t i = 0; i + 1 < g.nx; ++i) {
                if (!simple[static_cast<std::size_t>(mask_of(i, j, k))]) work.push_back({i, j, k});
            }
        }
    }
    for (std::size_t guard = 0; !work.empty() && guard < points; ++guard) {
        const auto [i, j, k] = work.back();
        work.pop_back();
        const int mask = mask_of(i, j, k);
        if (simple[static_cast<std::size_t>(mask)]) continue;
        int pick = -1;
        float nearest = std::numeric_limits<float>::max();
        bool pick_fixes = false;
        for (int c = 0; c < 8; ++c) {
            if ((mask >> c) & 1) continue;
            const bool fixes = simple[static_cast<std::size_t>(mask | (1 << c))];
            const float f = field[corner(i, j, k, c)];
            if ((fixes && !pick_fixes) || (fixes == pick_fixes && f < nearest)) {
                pick = c;
                nearest = f;
                pick_fixes = fixes;
            }
        }
        if (pick < 0) continue;
        const std::int64_t pi = i + (pick & 1), pj = j + ((pick >> 1) & 1), pk = k + ((pick >> 2) & 1);
        float& f = field[g.at(pi, pj, pk)];
        f = -std::max(std::min(f, 0.05f * voxel_size), 1e-6f * voxel_size);
        for (int c = 0; c < 8; ++c) {
            const std::int64_t ci = pi - (c & 1), cj = pj - ((c >> 1) & 1), ck = pk - ((c >> 2) & 1);
            if (ci < 0 || cj < 0 || ck < 0 || ci + 1 >= g.nx || cj + 1 >= g.ny || ck + 1 >= g.nz) continue;
            work.push_back({ci, cj, ck});
        }
    }

    // Surface nets: a vertex in every cell the surface passes through, at the mean of where it
    // crosses the cell's edges; a quad across every grid edge it crosses.
    static constexpr int kEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    std::vector<Index> vertex_of_cell(points, UINT32_MAX);  // by the cell's low corner
    SharedVertexMesh out;
    const auto cell_index = [&](std::int64_t i, std::int64_t j, std::int64_t k) { return static_cast<std::size_t>((k * g.ny + j) * g.nx + i); };
    for (std::int64_t k = 0; k + 1 < g.nz; ++k) {
        for (std::int64_t j = 0; j + 1 < g.ny; ++j) {
            for (std::int64_t i = 0; i + 1 < g.nx; ++i) {
                const int mask = mask_of(i, j, k);
                if (mask == 0 || mask == 255) continue;
                glm::vec3 sum(0.0f);
                int count = 0;
                for (const auto& e : kEdges) {
                    const float f0 = field[corner(i, j, k, e[0])], f1 = field[corner(i, j, k, e[1])];
                    if ((f0 < 0.0f) == (f1 < 0.0f)) continue;
                    const float t = f0 / (f0 - f1);
                    const glm::vec3 p0 = g.point(i + (e[0] & 1), j + ((e[0] >> 1) & 1), k + ((e[0] >> 2) & 1));
                    const glm::vec3 p1 = g.point(i + (e[1] & 1), j + ((e[1] >> 1) & 1), k + ((e[1] >> 2) & 1));
                    sum += p0 + (p1 - p0) * t;
                    ++count;
                }
                vertex_of_cell[cell_index(i, j, k)] = static_cast<Index>(out.positions.size());
                out.positions.push_back(sum / static_cast<float>(count));
            }
        }
    }
    const auto add_quad = [&](Index a, Index b, Index c, Index d) {
        // Split along the shorter diagonal.
        if (glm::length(out.positions[a] - out.positions[c]) <= glm::length(out.positions[b] - out.positions[d])) {
            out.indices.insert(out.indices.end(), {a, b, c, a, c, d});
        } else {
            out.indices.insert(out.indices.end(), {a, b, d, b, c, d});
        }
    };
    for (std::int64_t k = 1; k + 1 < g.nz; ++k) {
        for (std::int64_t j = 1; j + 1 < g.ny; ++j) {
            for (std::int64_t i = 1; i + 1 < g.nx; ++i) {
                const bool inside = field[g.at(i, j, k)] < 0.0f;
                for (int axis = 0; axis < 3; ++axis) {
                    std::int64_t o[3] = {0, 0, 0};
                    o[axis] = 1;
                    if (inside == (field[g.at(i + o[0], j + o[1], k + o[2])] < 0.0f)) continue;
                    // The four cells around the edge, counter-clockwise seen from the axis's positive end.
                    const int b = (axis + 1) % 3, c = (axis + 2) % 3;
                    Index around[4];
                    bool ok = true;
                    static constexpr int kSteps[4][2] = {{-1, -1}, {0, -1}, {0, 0}, {-1, 0}};
                    for (int q = 0; q < 4; ++q) {
                        std::int64_t cell[3] = {i, j, k};
                        cell[b] += kSteps[q][0];
                        cell[c] += kSteps[q][1];
                        around[q] = vertex_of_cell[cell_index(cell[0], cell[1], cell[2])];
                        if (around[q] == UINT32_MAX) {
                            ok = false;
                            break;
                        }
                    }
                    if (!ok) continue;
                    if (inside) add_quad(around[0], around[1], around[2], around[3]);
                    else add_quad(around[3], around[2], around[1], around[0]);
                }
            }
        }
    }
    if (out.indices.empty()) throw std::invalid_argument("nothing is left: the object is thinner than the voxel size everywhere");
    return with_auto_smooth_normals(out);
}

}  // namespace shapeword::ops
