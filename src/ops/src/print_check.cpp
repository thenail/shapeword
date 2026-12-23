#include "shapeword/ops/print_check.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include "shapeword/ops/bvh.hpp"

namespace shapeword::ops {
namespace {

std::string mm(double meters) {
    char b[32];
    const double v = meters * 1000.0;
    std::snprintf(b, sizeof b, std::abs(v) < 10.0 ? "%.2g" : "%.0f", v);
    if (std::abs(v) < 10.0 && std::abs(v) >= 1.0) std::snprintf(b, sizeof b, "%.1f", v);
    return std::string(b) + " mm";
}

std::string mm2(double square_meters) {
    char b[32];
    std::snprintf(b, sizeof b, "%.0f mm\xC2\xB2", square_meters * 1e6);
    return b;
}

std::string point_mm(const glm::vec3& p) {
    char b[80];
    std::snprintf(b, sizeof b, "[%.0f, %.0f, %.0f] mm", p.x * 1000.0, p.y * 1000.0, p.z * 1000.0);
    return b;
}

// A low-discrepancy pair for sample i (the plastic sequence), so results are the same every run.
void sequence(std::size_t i, float& a, float& b) {
    const double g = 1.32471795724474602596;
    a = static_cast<float>(std::fmod(0.5 + static_cast<double>(i) / g, 1.0));
    b = static_cast<float>(std::fmod(0.5 + static_cast<double>(i) / (g * g), 1.0));
}

struct Triangle {
    glm::vec3 a, b, c, n;  // n: unit normal
    float area;
};

std::vector<Triangle> triangles_of(const Mesh& m) {
    std::vector<Triangle> out;
    out.reserve(m.indices.size() / 3);
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        Triangle t{m.positions[m.indices[i]], m.positions[m.indices[i + 1]], m.positions[m.indices[i + 2]], {}, 0.0f};
        const glm::vec3 cross = glm::cross(t.b - t.a, t.c - t.a);
        const float length = glm::length(cross);
        if (!(length > 0.0f)) continue;
        t.n = cross / length;
        t.area = 0.5f * length;
        out.push_back(t);
    }
    return out;
}

// Area of surface hanging over more than `limit` from vertical once `down` points to the bed,
// leaving out what lies on the bed itself.
double support_area(const std::vector<Triangle>& tris, const glm::vec3& down, float sin_limit, float bed_tolerance) {
    float lowest = INFINITY;
    for (const Triangle& t : tris) lowest = std::min({lowest, -glm::dot(t.a, down), -glm::dot(t.b, down), -glm::dot(t.c, down)});
    double area = 0.0;
    for (const Triangle& t : tris) {
        if (glm::dot(t.n, down) <= sin_limit) continue;
        const float top = std::max({-glm::dot(t.a, down), -glm::dot(t.b, down), -glm::dot(t.c, down)});
        if (top <= lowest + bed_tolerance) continue;
        area += t.area;
    }
    return area;
}

}  // namespace

PrintCheck check_print(const std::vector<PrintPart>& parts, const PrintSettings& settings) {
    PrintCheck check;
    const float bed_tolerance = 0.0002f;  // 0.2 mm: what counts as on the bed or touching
    std::vector<std::vector<Triangle>> tris(parts.size());
    for (std::size_t p = 0; p < parts.size(); ++p) {
        tris[p] = triangles_of(*parts[p].mesh);
        check.bounds.expand(parts[p].mesh->bounds());
    }
    if (check.bounds.empty) return check;
    const float bed = check.bounds.min.z;

    // One ray tree per part: for its walls, and to find what holds another part up.
    std::vector<std::unique_ptr<Bvh>> trees(parts.size());
    for (std::size_t p = 0; p < parts.size(); ++p) {
        std::vector<glm::vec3> corners;
        corners.reserve(tris[p].size() * 3);
        for (const Triangle& t : tris[p]) corners.insert(corners.end(), {t.a, t.b, t.c});
        trees[p] = std::make_unique<Bvh>(std::move(corners));
    }

    // Build volume, as it stands or turned a quarter about Z.
    const glm::vec3 size = check.bounds.size();
    const glm::vec3& v = settings.build_volume;
    const bool fits_as_is = size.x <= v.x && size.y <= v.y && size.z <= v.z;
    const bool fits_turned = size.y <= v.x && size.x <= v.y && size.z <= v.z;
    check.fits = fits_as_is || fits_turned;
    if (!check.fits) {
        PrintIssue issue{"too_big", {}, ""};
        for (const PrintPart& part : parts) issue.objects.push_back(part.id);
        issue.message = "the print is " + mm(size.x) + " x " + mm(size.y) + " x " + mm(size.z) + ", larger than the build volume of " + mm(v.x) +
                        " x " + mm(v.y) + " x " + mm(v.z) + ": scale it down, or split it into parts printed one by one";
        check.issues.push_back(std::move(issue));
    } else if (!fits_as_is) {
        check.issues.push_back({"turn_to_fit", {}, "the print fits the build volume only turned 90 degrees about Z (the slicer can turn it)"});
    }

    const float sin_limit = std::sin(glm::radians(std::clamp(settings.max_overhang, 0.0f, 89.0f)));
    for (std::size_t p = 0; p < parts.size(); ++p) {
        const PrintPart& part = parts[p];
        PrintPartReport r;
        r.id = part.id;
        r.name = part.name;
        r.closed = part.closed;
        r.bounds = part.mesh->bounds();
        double volume = 0.0;
        for (const Triangle& t : tris[p]) {
            r.area += t.area;
            volume += glm::dot(t.a, glm::cross(t.b, t.c)) / 6.0;
        }
        r.volume = part.closed ? std::abs(volume) : 0.0;
        const std::string name = "'" + part.name + "'";

        if (!part.closed) {
            check.issues.push_back({"not_watertight", {part.id},
                                    name + " is not watertight (its surface has holes or open edges): slicers may refuse it or fill it wrongly. "
                                           "Build it from closed solids (solidify an open surface) or export with repair: true"});
        }

        // Overhangs, with the bed where the whole print stands.
        glm::vec3 overhang_center(0.0f);
        double overhang_weight = 0.0;
        for (const Triangle& t : tris[p]) {
            if (-t.n.z <= sin_limit) continue;
            const float top = std::max({t.a.z, t.b.z, t.c.z});
            if (top <= bed + bed_tolerance) continue;
            r.support_area += t.area;
            overhang_center += (t.a + t.b + t.c) / 3.0f * t.area;
            overhang_weight += t.area;
        }
        for (const Triangle& t : tris[p]) {
            if (t.n.z < -0.98f && std::max({t.a.z, t.b.z, t.c.z}) <= bed + bed_tolerance) r.bed_area += t.area;
        }
        if (r.support_area > 25e-6 && r.support_area > 0.01 * r.area) {
            std::string message = name + " has " + mm2(r.support_area) + " of surface hanging more than " +
                                  std::to_string(static_cast<int>(std::lround(settings.max_overhang))) + " degrees (around " +
                                  point_mm(overhang_center / static_cast<float>(overhang_weight)) +
                                  "): the slicer adds supports there (short level spans print as bridges without them).";
            // Which side down needs the least: the six directions of the axes.
            struct Side {
                glm::vec3 down;
                const char* side;
                const char* turn;
            };
            static const std::array<Side, 6> sides = {{{{0, 0, -1}, "bottom", ""},
                                                       {{0, 0, 1}, "top", "turned 180 degrees about X"},
                                                       {{1, 0, 0}, "+X side", "turned 90 degrees about Y"},
                                                       {{-1, 0, 0}, "-X side", "turned -90 degrees about Y"},
                                                       {{0, 1, 0}, "+Y side", "turned -90 degrees about X"},
                                                       {{0, -1, 0}, "-Y side", "turned 90 degrees about X"}}};
            double best = r.support_area;
            const Side* pick = nullptr;
            for (std::size_t s = 1; s < sides.size(); ++s) {
                const double a = support_area(tris[p], sides[s].down, sin_limit, bed_tolerance);
                if (a < best) {
                    best = a;
                    pick = &sides[s];
                }
            }
            if (pick && best < 0.5 * r.support_area) {
                message += std::string(" With its ") + pick->side + " on the bed (" + pick->turn + ") it needs " + mm2(best) + ".";
            }
            check.issues.push_back({"overhang", {part.id}, message});
        }

        // Walls: from points over the surface, how far inward until the far side.
        if (part.closed && !tris[p].empty()) {
            const Bvh& own = *trees[p];
            std::vector<double> cumulative(tris[p].size());
            double total = 0.0;
            for (std::size_t t = 0; t < tris[p].size(); ++t) cumulative[t] = total += tris[p][t].area;
            const std::size_t samples = std::clamp<std::size_t>(static_cast<std::size_t>(total / (settings.min_wall * settings.min_wall)), 256, 6000);
            const float epsilon = 1e-6f * std::max(glm::length(r.bounds.size()), 1e-3f);
            std::size_t thin = 0, too_thin = 0;
            glm::vec3 thin_center(0.0f);
            for (std::size_t i = 0; i < samples; ++i) {
                float u = 0.0f, w = 0.0f;
                sequence(i, u, w);
                const double target = (static_cast<double>(i) + 0.5) / static_cast<double>(samples) * total;
                const std::size_t t = std::min<std::size_t>(static_cast<std::size_t>(std::lower_bound(cumulative.begin(), cumulative.end(), target) - cumulative.begin()),
                                                            tris[p].size() - 1);
                if (u + w > 1.0f) {
                    u = 1.0f - u;
                    w = 1.0f - w;
                }
                const Triangle& tri = tris[p][t];
                const glm::vec3 point = tri.a + (tri.b - tri.a) * u + (tri.c - tri.a) * w;
                Ray ray{point - tri.n * epsilon, -tri.n, settings.min_wall};
                Hit hit;
                if (!own.intersect(ray, hit)) continue;
                const Triangle& far = tris[p][hit.triangle];
                // A wall: the far side faces back within 30 degrees. Near an edge sharper than a right
                // angle (a rim's flared lip) the neighboring face is close too, but that is an edge,
                // not a wall; a knife edge under 30 degrees still counts, as it does not print.
                if (glm::dot(far.n, tri.n) > -0.866f) continue;
                ++thin;
                thin_center += point;
                if (hit.t < settings.nozzle) ++too_thin;
            }
            r.thin_area = total * static_cast<double>(thin) / static_cast<double>(samples);
            if (r.thin_area > 1e-6 && thin * 200 > samples) {
                const double fraction = static_cast<double>(thin) / static_cast<double>(samples);
                char share[16];
                std::snprintf(share, sizeof share, "%.0f%%", fraction * 100.0);
                std::string message = name + " has walls thinner than " + mm(settings.min_wall) + " over " + share + " of its surface (around " +
                                      point_mm(thin_center / static_cast<float>(thin)) + ")";
                message += too_thin * 2 > thin ? ", most of them thinner than the " + mm(settings.nozzle) + " nozzle: they will not print at all"
                                               : ": they print weak or with gaps";
                message += ". Make them thicker (solidify thickness, a larger profile) or scale the part up";
                check.issues.push_back({"thin_wall", {part.id}, message});
            }
        }

        // Standing on the bed, or on something.
        const bool on_bed = r.bounds.min.z <= bed + bed_tolerance;
        if (on_bed) {
            const float height = r.bounds.size().z;
            if (r.bed_area < 10e-6 && height > 0.01f) {
                check.issues.push_back({"small_contact", {part.id},
                                        name + " touches the bed on only " + mm2(r.bed_area) + ": it may come loose while printing. Flatten its bottom "
                                               "(a boolean cut a little above the bed), turn it onto a flat side, or print with a brim"});
            }
        } else {
            bool held = false;
            const Mesh& m = *part.mesh;
            const float lowest = r.bounds.min.z;
            for (std::size_t i = 0; i < m.positions.size() && !held; ++i) {
                const glm::vec3& q = m.positions[i];
                if (q.z > lowest + 0.0005f) continue;
                // Resting on another part (just below the lowest corners), or sunk into one.
                for (std::size_t o = 0; o < parts.size() && !held; ++o) {
                    if (o == p) continue;
                    const Bounds& b = parts[o].mesh->bounds();
                    const float reach = 0.0005f;
                    if (q.x < b.min.x || q.x > b.max.x || q.y < b.min.y || q.y > b.max.y || q.z < b.min.z || q.z > b.max.z + reach) continue;
                    if (q.z <= b.max.z) {
                        held = true;
                        break;
                    }
                    Ray ray{q + glm::vec3(0, 0, 1e-5f), {0, 0, -1}, reach};
                    Hit hit;
                    held = trees[o]->intersect(ray, hit);
                }
            }
            if (!held) {
                check.issues.push_back({"floating", {part.id},
                                        name + " stands " + mm(lowest - bed) + " above the bed and touches no other part: printed together it would "
                                               "start in mid-air. Put it on the bed or on what holds it (place_on), or export it as a print of its own"});
            }
        }
        check.parts.push_back(std::move(r));
    }
    return check;
}

}  // namespace shapeword::ops
