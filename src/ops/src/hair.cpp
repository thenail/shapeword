#include "shapeword/ops/hair.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>

namespace shapeword::ops {
namespace {

// Small deterministic random numbers (splitmix64), the same on every machine.
class Random {
public:
    explicit Random(std::uint64_t seed) : state_(seed * 0x9e3779b97f4a7c15ull + 0x632be59bd9b4e019ull) {}
    float next() {
        std::uint64_t z = (state_ += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        z ^= z >> 31;
        return static_cast<float>(z >> 40) * (1.0f / 16777216.0f);
    }
    float range(float low, float high) { return low + (high - low) * next(); }

private:
    std::uint64_t state_;
};

// Two directions at right angles to n and each other.
void across(const glm::vec3& n, glm::vec3& t1, glm::vec3& t2) {
    const glm::vec3 helper = std::abs(n.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0);
    t1 = glm::normalize(glm::cross(helper, n));
    t2 = glm::cross(n, t1);
}

struct Strand {
    std::vector<glm::vec3> points;  // root to tip
    glm::vec3 side{1, 0, 0};        // which way a blade is wide
    float width = 0.0f;
};

std::uint64_t cell_key(const glm::vec3& p, float cell) {
    const auto part = [&](float v) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(v / cell)) & 0x1fffff); };
    return part(p.x) | (part(p.y) << 21) | (part(p.z) << 42);
}

// How much of the asked density a view needs at a place: all of it up to `full_to`, less with the square of the
// distance beyond, none outside the picture. `radius`: anywhere within so much of the place.
float needed(const HairView& view, const glm::vec3& p, float full_to, float radius = 0.0f) {
    const glm::vec3 to = p - view.eye;
    const float along = glm::dot(to, view.forward), off = glm::length(to - view.forward * along);
    if (along < -radius || off > (along + radius) * view.widening + radius + 0.3f) return 0.0f;
    const float ratio = full_to / std::max(glm::length(to) - radius, 1e-3f);
    return std::min(1.0f, ratio * ratio);
}

// A piece of a surface triangle, about a meter large at most: strands for a view are dealt out piece by piece.
struct Piece {
    std::size_t face = 0;
    glm::vec2 corner{0.0f};  // weights of the triangle's second and third corners
    float size = 1.0f;       // of the triangle's; negative for the ones that stand on their head
};

}  // namespace

HairResult grow_hair(const Mesh& surface, const HairOptions& o) {
    if (!(o.length > 0.0f && o.length <= 100.0f)) throw std::invalid_argument("hair length must be between 0 and 100 meters");
    if (!(o.density > 0.0f && o.density <= 1e7f)) throw std::invalid_argument("hair density must be between 0 and 10 million strands per square meter");
    if (!(o.thickness > 0.0f && o.thickness <= o.length)) throw std::invalid_argument("hair thickness must be greater than 0 and no more than its length");
    for (const float v : {o.droop, o.curl, o.clump, o.randomness}) {
        if (!(v >= 0.0f && v <= 1.0f)) throw std::invalid_argument("droop, curl, clump and randomness must be between 0 and 1");
    }
    if (o.segments < 1 || o.segments > 32) throw std::invalid_argument("hair segments must be between 1 and 32");
    if (o.max_strands < 1) throw std::invalid_argument("max_strands must be at least 1");

    // Where strands may grow, by area.
    const float min_up = std::cos(glm::radians(std::clamp(o.max_slope, 0.0f, 180.0f))) - 1e-6f;
    const bool smooth = surface.normals.size() == surface.positions.size();
    std::vector<std::size_t> faces;
    std::vector<double> cdf;
    double area = 0.0;
    for (std::size_t t = 0; t + 2 < surface.indices.size(); t += 3) {
        const glm::vec3& a = surface.positions[surface.indices[t]];
        const glm::vec3 cross = glm::cross(surface.positions[surface.indices[t + 1]] - a, surface.positions[surface.indices[t + 2]] - a);
        const float twice = glm::length(cross);
        if (!(twice > 0.0f) || cross.z / twice < min_up) continue;
        area += 0.5 * twice;
        faces.push_back(t);
        cdf.push_back(area);
    }
    if (faces.empty()) throw std::invalid_argument("no part of the surface faces up within max_slope to grow on");

    HairResult result;
    result.wanted = static_cast<std::size_t>(std::llround(std::min(area * static_cast<double>(o.density), 1e12)));
    std::size_t count = std::clamp<std::size_t>(result.wanted, 1, o.max_strands);

    // For a view: which pieces of the surface it sees, and how far the full density can reach.
    std::vector<Piece> pieces;
    const auto place = [&](std::size_t f, float u, float v) {
        const glm::vec3& a = surface.positions[surface.indices[f]];
        return a + (surface.positions[surface.indices[f + 1]] - a) * u + (surface.positions[surface.indices[f + 2]] - a) * v;
    };
    const auto middle_of = [&](const Piece& p) { return place(p.face, p.corner.x + p.size / 3.0f, p.corner.y + p.size / 3.0f); };
    std::vector<float> radii, most;  // of the pieces: their extent round the middle, the highest share of the density in them
    if (o.view && result.wanted > o.max_strands) {
        const float edge = std::max(0.7f, static_cast<float>(std::sqrt(area / 100'000.0)));
        std::vector<double> areas;
        for (const std::size_t f : faces) {
            const glm::vec3 a = place(f, 0, 0), b = place(f, 1, 0), c = place(f, 0, 1);
            const float longest = std::max({glm::length(b - a), glm::length(c - a), glm::length(c - b)});
            const int k = std::clamp(static_cast<int>(std::ceil(longest / edge)), 1, 400);
            const float size = 1.0f / static_cast<float>(k);
            const double each = 0.5 * static_cast<double>(glm::length(glm::cross(b - a, c - a))) / (static_cast<double>(k) * k);
            for (int i = 0; i < k; ++i) {
                for (int j = 0; i + j < k; ++j) {
                    for (int half = 0; half < (i + j + 1 < k ? 2 : 1); ++half) {
                        const Piece p{f, glm::vec2(static_cast<float>(i + half), static_cast<float>(j + half)) * size, half == 0 ? size : -size};
                        const float radius = longest * size * 0.67f;
                        if (needed(*o.view, middle_of(p), 1.0f, radius) <= 0.0f) continue;
                        pieces.push_back(p);
                        radii.push_back(radius);
                        areas.push_back(each);
                    }
                }
            }
        }
        const auto strands_for = [&](float full_to) {
            double sum = 0.0;
            for (std::size_t k = 0; k < pieces.size(); ++k) sum += areas[k] * static_cast<double>(needed(*o.view, middle_of(pieces[k]), full_to));
            return sum * static_cast<double>(o.density);
        };
        float low = 0.0f, high = 1e5f;
        if (strands_for(high) >= 1.0) {
            for (int k = 0; k < 40; ++k) {
                const float full_to = 0.5f * (low + high);
                (strands_for(full_to) < static_cast<double>(o.max_strands) ? low : high) = full_to;
            }
            result.full_to = std::max(low, 1e-3f);
            count = std::clamp<std::size_t>(static_cast<std::size_t>(strands_for(result.full_to)), 1, o.max_strands);
            cdf.clear();
            double sum = 0.0;
            for (std::size_t k = 0; k < pieces.size(); ++k) {
                most.push_back(needed(*o.view, middle_of(pieces[k]), result.full_to, radii[k]));
                sum += areas[k] * static_cast<double>(most.back());
                cdf.push_back(sum);
            }
            area = sum;
        }
    }

    const bool blades = o.style == HairStyle::Grass;
    const float tilt = blades ? 0.35f : (o.style == HairStyle::Fur ? 0.4f : 0.15f);
    Random random(o.seed);
    std::vector<Strand> strands(count);
    std::vector<glm::vec3> roots(count), normals(count);
    const int n = o.segments;
    for (std::size_t s = 0; s < count; ++s) {
        // A point on a triangle chosen by area, and the surface's normal there.
        std::size_t f = 0;
        float u = 0.0f, v = 0.0f, share = 1.0f;
        for (int attempt = 0; attempt < 200; ++attempt) {
            const double pick = (static_cast<double>(random.next()) + (result.full_to > 0.0f ? static_cast<double>(random.next()) / 16777216.0 : 0.0)) * area;
            const std::size_t k = std::min<std::size_t>(static_cast<std::size_t>(std::lower_bound(cdf.begin(), cdf.end(), pick) - cdf.begin()), cdf.size() - 1);
            u = random.next(), v = random.next();
            if (u + v > 1.0f) u = 1.0f - u, v = 1.0f - v;
            if (!(result.full_to > 0.0f)) {
                f = faces[k];
                break;
            }
            f = pieces[k].face;
            u = pieces[k].corner.x + pieces[k].size * u;
            v = pieces[k].corner.y + pieces[k].size * v;
            share = needed(*o.view, place(f, u, v), result.full_to);
            if (random.next() * most[k] < share) break;
        }
        const std::uint32_t i0 = surface.indices[f], i1 = surface.indices[f + 1], i2 = surface.indices[f + 2];
        const glm::vec3 root = surface.positions[i0] + (surface.positions[i1] - surface.positions[i0]) * u + (surface.positions[i2] - surface.positions[i0]) * v;
        glm::vec3 normal = glm::normalize(glm::cross(surface.positions[i1] - surface.positions[i0], surface.positions[i2] - surface.positions[i0]));
        if (smooth) {
            const glm::vec3 blended = surface.normals[i0] * (1.0f - u - v) + surface.normals[i1] * u + surface.normals[i2] * v;
            if (glm::length(blended) > 1e-6f) normal = glm::normalize(blended);
        }
        glm::vec3 t1, t2;
        across(normal, t1, t2);
        const float turn = random.range(0.0f, glm::two_pi<float>());
        const glm::vec3 lean = std::cos(turn) * t1 + std::sin(turn) * t2;
        glm::vec3 direction = glm::normalize(normal + lean * (tilt * (0.3f + 0.7f * o.randomness) * random.next()));
        // Fur and hair are combed: with droop they leave the surface lying down it, as they would after
        // brushing, rather than standing out from it and bending over.
        // Where the surface faces straight up there is no downhill: strands part from the crown.
        const glm::vec3 downhill = glm::vec3(0, 0, -1) - normal * -normal.z + lean * 0.1f;
        if (!blades) {
            const float comb = std::min(0.9f, (o.style == HairStyle::Hair ? 1.1f : 0.6f) * o.droop);
            direction = glm::normalize(glm::mix(direction, glm::normalize(downhill), comb));
        }
        const float length = o.length * (1.0f - 0.6f * o.randomness * random.next());
        const float step = length / static_cast<float>(n);

        // Out from the surface, bending down a little more each step.
        Strand& strand = strands[s];
        strand.points.resize(static_cast<std::size_t>(n) + 1);
        strand.points[0] = root;
        const float bend = (blades ? 2.5f : 4.0f) * o.droop * o.droop + 0.5f * o.droop;
        for (int i = 1; i <= n; ++i) {
            strand.points[static_cast<std::size_t>(i)] = strand.points[static_cast<std::size_t>(i - 1)] + direction * step;
            direction = glm::normalize(direction + glm::vec3(0, 0, -1) * (bend / static_cast<float>(n)));
        }
        // Curls: round the strand's first direction, growing from the root.
        if (o.curl > 0.0f) {
            glm::vec3 c1, c2;
            across(glm::normalize(strand.points[1] - root), c1, c2);
            const float radius = length * 0.08f * o.curl, turns = 1.0f + 3.0f * o.curl, phase = random.range(0.0f, glm::two_pi<float>());
            for (int i = 1; i <= n; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(n), angle = phase + turns * glm::two_pi<float>() * t;
                strand.points[static_cast<std::size_t>(i)] += (std::cos(angle) * c1 + std::sin(angle) * c2) * (radius * std::min(1.0f, 3.0f * t));
            }
        }
        strand.side = glm::normalize(glm::cross(normal, lean)) ;
        strand.width = o.thickness * (1.0f - 0.3f * o.randomness * random.next());
        // Fewer strands far away cover as much of the picture when they are wider.
        if (share < 1.0f) strand.width = std::min(strand.width * std::min(5.0f, std::pow(1.0f / std::max(share, 1e-4f), 0.6f)), 0.5f * length);
        roots[s] = root;
        normals[s] = normal;
        result.root_faces.push_back(f);
        result.root_points.emplace_back(u, v);
    }

    // Clumps: strands whose roots are close together pull their tips towards the clump's average.
    if (o.clump > 0.0f && count > 1) {
        const float spacing = static_cast<float>(std::sqrt(area / static_cast<double>(count)));
        const float cell = std::max(o.length * 0.25f, 3.0f * spacing);
        std::unordered_map<std::uint64_t, std::pair<glm::vec3, int>> tips;
        for (std::size_t s = 0; s < count; ++s) {
            auto& [sum, members] = tips[cell_key(roots[s], cell)];
            sum += strands[s].points.back() - roots[s];
            ++members;
        }
        for (std::size_t s = 0; s < count; ++s) {
            const auto& [sum, members] = tips.at(cell_key(roots[s], cell));
            const glm::vec3 shift = (sum / static_cast<float>(members) - (strands[s].points.back() - roots[s])) * o.clump;
            for (int i = 1; i <= n; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(n);
                strands[s].points[static_cast<std::size_t>(i)] += shift * (t * t);
            }
        }
    }

    // The mesh.
    Mesh& mesh = result.mesh;
    const std::size_t per_strand = blades ? static_cast<std::size_t>(n) * 3 + 1 : static_cast<std::size_t>(n) * 3 + 1;
    mesh.positions.reserve(count * per_strand);
    mesh.normals.reserve(count * per_strand);
    mesh.uvs.reserve(count * per_strand);
    mesh.indices.reserve(count * static_cast<std::size_t>(n) * 12);
    for (std::size_t s = 0; s < count; ++s) {
        const Strand& strand = strands[s];
        const auto base = static_cast<std::uint32_t>(mesh.positions.size());
        for (int i = 0; i < n; ++i) {
            const std::size_t k = static_cast<std::size_t>(i);
            const float t = static_cast<float>(i) / static_cast<float>(n);
            const glm::vec3 along = glm::normalize(strand.points[k + 1] - strand.points[k]);
            glm::vec3 side = strand.side - along * glm::dot(strand.side, along);
            side = glm::length(side) > 1e-6f ? glm::normalize(side) : glm::normalize(glm::cross(along, normals[s]) + glm::vec3(1e-6f, 0, 0));
            const glm::vec3 face = glm::cross(side, along);
            if (blades) {
                // Left edge, a fold raised a little along the face, right edge.
                const float w = strand.width * std::pow(1.0f - t, 0.6f);
                const glm::vec3& p = strand.points[k];
                mesh.positions.insert(mesh.positions.end(), {p - side * (0.5f * w), p + face * (0.12f * w), p + side * (0.5f * w)});
                mesh.normals.insert(mesh.normals.end(), {glm::normalize(face - side * 0.35f), face, glm::normalize(face + side * 0.35f)});
                mesh.uvs.insert(mesh.uvs.end(), {glm::vec2(0.0f, t), glm::vec2(0.5f, t), glm::vec2(1.0f, t)});
            } else {
                // Three sides round the strand.
                const float r = 0.5f * strand.width * (1.0f - 0.75f * t);
                for (int j = 0; j < 3; ++j) {
                    const float a = glm::two_pi<float>() * static_cast<float>(j) / 3.0f;
                    const glm::vec3 out = std::cos(a) * side + std::sin(a) * face;
                    mesh.positions.push_back(strand.points[k] + out * r);
                    mesh.normals.push_back(out);
                    mesh.uvs.emplace_back(static_cast<float>(j) / 3.0f, t);
                }
            }
        }
        // The tip.
        const glm::vec3 last = glm::normalize(strand.points[static_cast<std::size_t>(n)] - strand.points[static_cast<std::size_t>(n) - 1]);
        mesh.positions.push_back(strand.points[static_cast<std::size_t>(n)]);
        mesh.normals.push_back(blades ? glm::normalize(glm::cross(strand.side - last * glm::dot(strand.side, last), last)) : last);
        mesh.uvs.emplace_back(0.5f, 1.0f);
        const std::uint32_t tip = base + static_cast<std::uint32_t>(n) * 3;
        const int columns = blades ? 2 : 3;  // a blade's two halves; a tube's three sides
        for (int i = 0; i < n; ++i) {
            const std::uint32_t row = base + static_cast<std::uint32_t>(i) * 3;
            for (int j = 0; j < columns; ++j) {
                const std::uint32_t a = row + static_cast<std::uint32_t>(j), b = row + static_cast<std::uint32_t>((j + 1) % 3);
                if (i + 1 < n) {
                    const std::uint32_t c = a + 3, d = b + 3;
                    mesh.indices.insert(mesh.indices.end(), {a, b, d, a, d, c});
                } else {
                    mesh.indices.insert(mesh.indices.end(), {a, b, tip});
                }
            }
        }
    }
    result.strands = count;
    result.vertices_per_strand = per_strand;
    return result;
}

}  // namespace shapeword::ops
